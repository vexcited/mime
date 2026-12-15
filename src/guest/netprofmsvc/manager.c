#include "netprofmsvc.h"
#include <mime/win32/objidl.h>

/*
 * The private interfaces of the network list service of Windows 11.
 * npmproxy.dll marshals them. iphlpapi asks the service for the interfaces of the machine and for the state and the
 * cost of one in GetNetworkConnectivityHintForInterface.
 */
enum {
    MANAGER_ENUM_NETWORK_INTERFACES = 5,
    MANAGER_IS_CONNECTED_TO_INTERNET = 15,
    MANAGER_IS_CONNECTED = 16,
    MANAGER_GET_CONNECTIVITY = 17,
    MANAGER_GET_COST = 18,
    MANAGER_ENUM_NETWORK_INTERFACES_EX = 29,
    MANAGER_METHODS = 34,
};
enum { INTERFACE_GET_INTERFACE_GUID = 4, INTERFACE_GET_STATE = 7, INTERFACE_GET_COST = 8, INTERFACE_METHODS = 10 };
enum { ENUM_NEXT = 3, ENUM_SKIP, ENUM_RESET, ENUM_CLONE, ENUM_METHODS };

typedef struct NP_INTERFACE_INFO {
    GUID Guid;
    ULONG State;
    ULONG Cost;
} NP_INTERFACE_INFO;

typedef struct NP_OBJECT NP_OBJECT;
typedef struct NP_MANAGER NP_MANAGER;
typedef struct NP_CONN_POINT NP_CONN_POINT;

struct NP_OBJECT {
  const void *const *Table;
  LIST_ENTRY Links;
  LONG Refs;
  const GUID *Iid;
  void (*Destroy)(NP_OBJECT *);
};

typedef struct NP_INTERFACE {
    NP_OBJECT Object;
    NP_INTERFACE_INFO Info;
} NP_INTERFACE;

typedef struct NP_ENUM {
    NP_OBJECT Object;
    ULONG At, Count;
    NP_INTERFACE_INFO Items[];
} NP_ENUM;

static SRWLOCK g_lock = SRWLOCK_INIT;
static LIST_ENTRY g_objects = {&g_objects, &g_objects};

static void *object_new(SIZE_T size, const void *const *table, const GUID *iid)
{
    NP_OBJECT *o = LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, size);
    if (!o)
        return nullptr;
    o->Table = table;
    o->Refs = 1;
    o->Iid = iid;
    AcquireSRWLockExclusive(&g_lock);
    InsertTailList(&g_objects, &o->Links);
    ReleaseSRWLockExclusive(&g_lock);
    return o;
}

static HRESULT STDMETHODCALLTYPE object_qi(NP_OBJECT *o, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (!IsEqualGUID(iid, &IID_IUnknown) && !IsEqualGUID(iid, o->Iid)) {
        *out = nullptr;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&o->Refs);
    *out = o;
    return S_OK;
}

static ULONG STDMETHODCALLTYPE object_addref(NP_OBJECT *o)
{
    return (ULONG)InterlockedIncrement(&o->Refs);
}

static ULONG STDMETHODCALLTYPE object_release(NP_OBJECT *o) {
  AcquireSRWLockExclusive(&g_lock);
  LONG refs = InterlockedDecrement(&o->Refs);
  if (!refs)
    RemoveEntryList(&o->Links);
  ReleaseSRWLockExclusive(&g_lock);
  if (!refs) {
    if (o->Destroy)
      o->Destroy(o);
    LocalFree(o);
  }
  return (ULONG)refs;
}

void NpDisconnectObjects(void)
{
    for (;;) {
        NP_OBJECT *o = nullptr;
        AcquireSRWLockExclusive(&g_lock);
        if (!IsListEmpty(&g_objects)) {
            o = CONTAINING_RECORD(g_objects.Flink, NP_OBJECT, Links);
            /* Out of the list, so the loop ends, and an entry of its own, so the release unlinks nothing else. */
            RemoveEntryList(&o->Links);
            InitializeListHead(&o->Links);
            InterlockedIncrement(&o->Refs);
        }
        ReleaseSRWLockExclusive(&g_lock);
        if (!o)
            return;
        CoDisconnectObject((IUnknown *)o, 0);
        object_release(o);
    }
}

/* A method of the tables that the service does not have. The stub of the proxy has zeroed what it marshals back. */
static HRESULT STDMETHODCALLTYPE not_implemented(void *self)
{
    return E_NOTIMPL;
}

/*
 * The state of an interface, in the bits of the state the kernel publishes for the machine: a default route makes
 * the family reach the internet, an address alone a local network. a leased ipv4
 * address with a gateway and a link local ipv6 address are 0x19, with the unrestricted cost of 1.
 */
static ULONG state_of(const IP_ADAPTER_ADDRESSES *a)
{
    ULONG state = 0;
    for (const IP_ADAPTER_GATEWAY_ADDRESS_LH *g = a->FirstGatewayAddress; g; g = g->Next)
        if (g->Address.lpSockaddr)
            state |= g->Address.lpSockaddr->sa_family == AF_INET ? NP_STATE_IPV4_INTERNET : NP_STATE_IPV6_INTERNET;
    for (const IP_ADAPTER_UNICAST_ADDRESS_LH *u = a->FirstUnicastAddress; u; u = u->Next) {
        if (!u->Address.lpSockaddr)
            continue;
        if (u->Address.lpSockaddr->sa_family == AF_INET && !(state & NP_STATE_IPV4_INTERNET))
            state |= NP_STATE_IPV4_LOCAL;
        if (u->Address.lpSockaddr->sa_family == AF_INET6 && !(state & NP_STATE_IPV6_INTERNET))
            state |= NP_STATE_IPV6_LOCAL;
    }
    return state ? state | NP_STATE_CONNECTED : 0;
}

/* The interfaces a network is connected through: the loopback and an adapter with no address are none. */
static HRESULT take_interfaces(NP_INTERFACE_INFO **out, ULONG *count)
{
    *out = nullptr;
    *count = 0;
    ULONG size = 16384, error;
    IP_ADAPTER_ADDRESSES *list = nullptr;
    for (int i = 0; i < 4; i++) {
        list = LocalAlloc(LMEM_FIXED, size);
        if (!list)
            return E_OUTOFMEMORY;
        error = GetAdaptersAddresses(AF_UNSPEC,
                                     GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                         GAA_FLAG_SKIP_DNS_SERVER,
                                     nullptr, list, &size);
        if (error != ERROR_BUFFER_OVERFLOW)
            break;
        LocalFree(list);
        list = nullptr;
    }
    if (error == ERROR_NO_DATA) {
        LocalFree(list);
        return S_OK;
    }
    if (error) {
        LocalFree(list);
        return HRESULT_FROM_WIN32(error);
    }
    ULONG adapters = 0;
    for (const IP_ADAPTER_ADDRESSES *a = list; a; a = a->Next)
        adapters++;
    NP_INTERFACE_INFO *items = LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, (adapters ? adapters : 1) * sizeof(*items));
    if (!items) {
        LocalFree(list);
        return E_OUTOFMEMORY;
    }
    ULONG n = 0;
    for (const IP_ADAPTER_ADDRESSES *a = list; a; a = a->Next) {
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->OperStatus != IfOperStatusUp)
            continue;
        ULONG state = state_of(a);
        if (!state || ConvertInterfaceLuidToGuid(&a->Luid, &items[n].Guid))
            continue;
        items[n].State = state;
        items[n].Cost = NP_COST_UNRESTRICTED;
        n++;
    }
    LocalFree(list);
    *out = items;
    *count = n;
    return S_OK;
}

/* ------------------------------------------------------------------ INetworkInterfacePrivate */

static HRESULT STDMETHODCALLTYPE interface_guid(NP_INTERFACE *i, GUID *out)
{
    if (!out)
        return E_POINTER;
    *out = i->Info.Guid;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE interface_state(NP_INTERFACE *i, ULONG *out)
{
    if (!out)
        return E_POINTER;
    *out = i->Info.State;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE interface_cost(NP_INTERFACE *i, ULONG *out)
{
    if (!out)
        return E_POINTER;
    *out = i->Info.Cost;
    return S_OK;
}

static const void *const g_interface_table[INTERFACE_METHODS] = {
    object_qi,
    object_addref,
    object_release,
    not_implemented,
    [INTERFACE_GET_INTERFACE_GUID] = interface_guid,
    not_implemented,
    not_implemented,
    [INTERFACE_GET_STATE] = interface_state,
    [INTERFACE_GET_COST] = interface_cost,
    not_implemented,
};

/* ------------------------------------------------------------------ IEnumNetworkInterfacePrivate */

static const void *const g_enum_table[ENUM_METHODS];

static NP_ENUM *enum_new(const NP_INTERFACE_INFO *items, ULONG count, ULONG at)
{
    NP_ENUM *e = object_new(sizeof(*e) + count * sizeof(*items), g_enum_table, &IID_IEnumNetworkInterfacePrivate);
    if (!e)
        return nullptr;
    e->Count = count;
    e->At = at;
    if (count)
        memcpy(e->Items, items, count * sizeof(*items));
    return e;
}

/* Measured: fewer than asked is S_FALSE with the count that came, and none asked is S_OK. */
static HRESULT STDMETHODCALLTYPE enum_next(NP_ENUM *e, ULONG count, NP_INTERFACE **out, ULONG *fetched)
{
    if (!out || (!fetched && count != 1))
        return E_POINTER;
    ULONG done = 0;
    HRESULT hr = S_OK;
    AcquireSRWLockExclusive(&g_lock);
    ULONG at = e->At;
    ULONG available = e->Count - at < count ? e->Count - at : count;
    e->At += available;
    ReleaseSRWLockExclusive(&g_lock);
    for (; done < available; done++) {
        NP_INTERFACE *i = object_new(sizeof(*i), g_interface_table, &IID_INetworkInterfacePrivate);
        if (!i) {
            hr = E_OUTOFMEMORY;
            break;
        }
        i->Info = e->Items[at + done];
        out[done] = i;
    }
    if (FAILED(hr)) {
        while (done)
            object_release(&out[--done]->Object);
    }
    if (fetched)
        *fetched = done;
    return FAILED(hr) ? hr : done == count ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE enum_skip(NP_ENUM *e, ULONG count)
{
    AcquireSRWLockExclusive(&g_lock);
    ULONG available = e->Count - e->At < count ? e->Count - e->At : count;
    e->At += available;
    ReleaseSRWLockExclusive(&g_lock);
    return available == count ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE enum_reset(NP_ENUM *e)
{
    AcquireSRWLockExclusive(&g_lock);
    e->At = 0;
    ReleaseSRWLockExclusive(&g_lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE enum_clone(NP_ENUM *e, NP_ENUM **out)
{
    if (!out)
        return E_POINTER;
    *out = enum_new(e->Items, e->Count, e->At);
    return *out ? S_OK : E_OUTOFMEMORY;
}

static const void *const g_enum_table[ENUM_METHODS] = {
    object_qi, object_addref, object_release, enum_next, enum_skip, enum_reset, enum_clone,
};

/* ------------------------------------------------------------------ INetworkListManagerPrivate */

/*
 * Measured on a machine with one adapter: every kind of the extended enumeration lists the same interfaces as the
 * plain one. iphlpapi asks kind 1 for an interface the plain one has not, and tells that one as hidden.
 */
static HRESULT STDMETHODCALLTYPE manager_enum_ex(NP_OBJECT *m, int kind, NP_ENUM **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    NP_INTERFACE_INFO *items;
    ULONG count;
    HRESULT hr = take_interfaces(&items, &count);
    if (FAILED(hr))
        return hr;
    *out = enum_new(items, count, 0);
    LocalFree(items);
    return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE manager_enum(NP_OBJECT *m, NP_ENUM **out)
{
    return manager_enum_ex(m, 0, out);
}

static HRESULT machine_state(ULONG *state)
{
    NP_INTERFACE_INFO *items;
    ULONG count;
    *state = 0;
    HRESULT hr = take_interfaces(&items, &count);
    if (FAILED(hr))
        return hr;
    for (ULONG i = 0; i < count; i++)
        *state |= items[i].State;
    /* the machine reaches as far as its best interface: netprofm reads a local bit before the internet one. */
    if (*state & NP_STATE_IPV4_INTERNET)
        *state &= ~NP_STATE_IPV4_LOCAL;
    if (*state & NP_STATE_IPV6_INTERNET)
        *state &= ~NP_STATE_IPV6_LOCAL;
    LocalFree(items);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE manager_connected_to_internet(NP_OBJECT *m, VARIANT_BOOL *out)
{
    if (!out)
        return E_POINTER;
    ULONG state;
    HRESULT hr = machine_state(&state);
    *out = state & (NP_STATE_IPV4_INTERNET | NP_STATE_IPV6_INTERNET) ? VARIANT_TRUE : VARIANT_FALSE;
    return hr;
}

static HRESULT STDMETHODCALLTYPE manager_connected(NP_OBJECT *m, VARIANT_BOOL *out)
{
    if (!out)
        return E_POINTER;
    ULONG state;
    HRESULT hr = machine_state(&state);
    *out = state ? VARIANT_TRUE : VARIANT_FALSE;
    return hr;
}

static HRESULT STDMETHODCALLTYPE manager_connectivity(NP_OBJECT *m, ULONG *out)
{
    if (!out)
        return E_POINTER;
    return machine_state(out);
}

static HRESULT STDMETHODCALLTYPE manager_cost(NP_OBJECT *m, ULONG *out)
{
    if (!out)
        return E_POINTER;
    *out = NP_COST_UNRESTRICTED;
    return S_OK;
}

#define NP_CP_COUNT 6

typedef struct NP_SINK_NODE {
  LIST_ENTRY Link;
  IUnknown *Sink;
  DWORD Cookie;
} NP_SINK_NODE;

struct NP_CONN_POINT {
  NP_OBJECT Object;
  NP_MANAGER *Manager;
  GUID EventIid;
  LIST_ENTRY Sinks;
  DWORD NextCookie;
};

struct NP_MANAGER {
  NP_OBJECT Object;
  const void *const *CpcTable;
  NP_CONN_POINT *Points[NP_CP_COUNT];
};

typedef struct NP_ENUM_CPS {
  NP_OBJECT Object;
  ULONG At;
  ULONG Count;
  NP_CONN_POINT *Items[NP_CP_COUNT];
} NP_ENUM_CPS;

typedef struct NP_ENUM_CONNS {
  NP_OBJECT Object;
  ULONG At;
  ULONG Count;
  CONNECTDATA Items[];
} NP_ENUM_CONNS;

static const GUID *const g_cp_iids[NP_CP_COUNT] = {
  &IID_INotifyNetworkListManagerEventsPrivate,
  &IID_INotifyNetworkEventsPrivate,
  &IID_INotifyNetworkSignatureEventsPrivate,
  &IID_INotifyNetworkInterfaceEventsPrivate,
  &IID_INotifyNetworkGlobalCostEventsPrivate,
  &IID_INotifyNetworkGlobalStateEventsPrivate,
};

static const void *const g_cpc_table[5];
static const void *const g_cp_table[8];
static const void *const g_enum_cps_table[7];
static const void *const g_enum_conns_table[7];

static void enum_conns_destroy(NP_OBJECT *o) {
  NP_ENUM_CONNS *e = (NP_ENUM_CONNS *)o;
  for (ULONG i = 0; i < e->Count; i++) {
    if (e->Items[i].pUnk)
      e->Items[i].pUnk->lpVtbl->Release(e->Items[i].pUnk);
  }
}

static NP_ENUM_CONNS *enum_conns_new(const CONNECTDATA *items, ULONG count,
                                     ULONG at) {
  NP_ENUM_CONNS *e = object_new(sizeof(*e) + count * sizeof(*items),
                                g_enum_conns_table, &IID_IEnumConnections);
  if (!e)
    return nullptr;
  e->Object.Destroy = enum_conns_destroy;
  e->At = at;
  e->Count = count;
  for (ULONG i = 0; i < count; i++) {
    e->Items[i] = items[i];
    if (e->Items[i].pUnk)
      e->Items[i].pUnk->lpVtbl->AddRef(e->Items[i].pUnk);
  }
  return e;
}

static HRESULT STDMETHODCALLTYPE enum_conns_next(NP_ENUM_CONNS *e, ULONG count,
                                                 CONNECTDATA *out,
                                                 ULONG *fetched) {
  if (!out || (!fetched && count != 1))
    return E_POINTER;
  AcquireSRWLockExclusive(&g_lock);
  ULONG at = e->At;
  ULONG avail = e->Count - at < count ? e->Count - at : count;
  e->At += avail;
  ReleaseSRWLockExclusive(&g_lock);
  for (ULONG i = 0; i < avail; i++) {
    out[i] = e->Items[at + i];
    if (out[i].pUnk)
      out[i].pUnk->lpVtbl->AddRef(out[i].pUnk);
  }
  if (fetched)
    *fetched = avail;
  return avail == count ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE enum_conns_skip(NP_ENUM_CONNS *e,
                                                 ULONG count) {
  AcquireSRWLockExclusive(&g_lock);
  ULONG avail = e->Count - e->At < count ? e->Count - e->At : count;
  e->At += avail;
  ReleaseSRWLockExclusive(&g_lock);
  return avail == count ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE enum_conns_reset(NP_ENUM_CONNS *e) {
  AcquireSRWLockExclusive(&g_lock);
  e->At = 0;
  ReleaseSRWLockExclusive(&g_lock);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE enum_conns_clone(NP_ENUM_CONNS *e,
                                                  IEnumConnections **out) {
  if (!out)
    return E_POINTER;
  *out = (IEnumConnections *)enum_conns_new(e->Items, e->Count, e->At);
  return *out ? S_OK : E_OUTOFMEMORY;
}

static const void *const g_enum_conns_table[7] = {
  object_qi,        object_addref,    object_release,  enum_conns_next,
  enum_conns_skip,  enum_conns_reset, enum_conns_clone,
};

static void cp_destroy(NP_OBJECT *o) {
  NP_CONN_POINT *cp = (NP_CONN_POINT *)o;
  LIST_ENTRY dead;
  InitializeListHead(&dead);
  AcquireSRWLockExclusive(&g_lock);
  while (!IsListEmpty(&cp->Sinks)) {
    LIST_ENTRY *e = RemoveHeadList(&cp->Sinks);
    InsertTailList(&dead, e);
  }
  ReleaseSRWLockExclusive(&g_lock);
  while (!IsListEmpty(&dead)) {
    NP_SINK_NODE *n = CONTAINING_RECORD(RemoveHeadList(&dead), NP_SINK_NODE,
                                        Link);
    if (n->Sink)
      n->Sink->lpVtbl->Release(n->Sink);
    LocalFree(n);
  }
}

static HRESULT STDMETHODCALLTYPE cp_get_interface(NP_CONN_POINT *cp,
                                                  GUID *out) {
  if (!out)
    return E_POINTER;
  *out = cp->EventIid;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE
cp_get_container(NP_CONN_POINT *cp, IConnectionPointContainer **out) {
  if (!out)
    return E_POINTER;
  *out = nullptr;
  AcquireSRWLockExclusive(&g_lock);
  NP_MANAGER *m = cp->Manager;
  if (m && InterlockedIncrement(&m->Object.Refs) > 1) {
    *out = (IConnectionPointContainer *)&m->CpcTable;
  }
  else {
    if (m)
      InterlockedDecrement(&m->Object.Refs);
    m = nullptr;
  }
  ReleaseSRWLockExclusive(&g_lock);
  return m ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_READY);
}

static HRESULT set_proxy_blanket(IUnknown *proxy)
{
  HRESULT hr = CoSetProxyBlanket(
    proxy, 0xFFFFFFFFu, 0u, (OLECHAR *)(LONG_PTR)-1, 0u, 3u, nullptr, 0x20u);
  return hr == E_NOINTERFACE ? S_OK : hr;
}

static HRESULT STDMETHODCALLTYPE cp_advise(NP_CONN_POINT *cp, IUnknown *unk,
                                           DWORD *cookie)
{
  if (!cookie)
    return E_POINTER;
  *cookie = 0;
  if (!unk)
    return E_INVALIDARG;
  HRESULT imp = CoImpersonateClient();
  BOOL impersonated = (imp == S_OK);
  if (FAILED(imp) && imp != (HRESULT)0x80010117L)
    return imp;
  set_proxy_blanket(unk);
  void *sink = nullptr;
  HRESULT hr = unk->lpVtbl->QueryInterface(unk, &cp->EventIid, &sink);
  if (hr == E_NOINTERFACE)
    hr = CONNECT_E_CANNOTCONNECT;
  if (SUCCEEDED(hr))
    set_proxy_blanket((IUnknown *)sink);
  if (impersonated)
    CoRevertToSelf();
  if (FAILED(hr))
    return hr;
  NP_SINK_NODE *node = LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, sizeof(*node));
  if (!node) {
    ((IUnknown *)sink)->lpVtbl->Release((IUnknown *)sink);
    return E_OUTOFMEMORY;
  }
  node->Sink = (IUnknown *)sink;
  AcquireSRWLockExclusive(&g_lock);
  for (;;) {
    DWORD c = cp->NextCookie++;
    if (c == 0 || c == (DWORD)-1)
      continue;
    node->Cookie = c;
    break;
  }
  InsertTailList(&cp->Sinks, &node->Link);
  ReleaseSRWLockExclusive(&g_lock);
  *cookie = node->Cookie;
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE cp_unadvise(NP_CONN_POINT *cp, DWORD cookie) {
  NP_SINK_NODE *found = nullptr;
  AcquireSRWLockExclusive(&g_lock);
  for (LIST_ENTRY *e = cp->Sinks.Flink; e != &cp->Sinks; e = e->Flink) {
    NP_SINK_NODE *n = CONTAINING_RECORD(e, NP_SINK_NODE, Link);
    if (n->Cookie == cookie) {
      RemoveEntryList(&n->Link);
      found = n;
      break;
    }
  }
  ReleaseSRWLockExclusive(&g_lock);
  if (!found)
    return (HRESULT)0x80070490L;
  if (found->Sink)
    found->Sink->lpVtbl->Release(found->Sink);
  LocalFree(found);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE cp_enum_connections(NP_CONN_POINT *cp,
                                                     IEnumConnections **out) {
  if (!out)
    return E_POINTER;
  *out = nullptr;
  AcquireSRWLockExclusive(&g_lock);
  ULONG count = 0;
  for (LIST_ENTRY *e = cp->Sinks.Flink; e != &cp->Sinks; e = e->Flink)
    count++;
  CONNECTDATA *items = count ? LocalAlloc(LMEM_FIXED, count * sizeof(*items))
                             : nullptr;
  if (count && !items) {
    ReleaseSRWLockExclusive(&g_lock);
    return E_OUTOFMEMORY;
  }
  ULONG n = 0;
  for (LIST_ENTRY *e = cp->Sinks.Flink; e != &cp->Sinks; e = e->Flink) {
    NP_SINK_NODE *node = CONTAINING_RECORD(e, NP_SINK_NODE, Link);
    items[n].pUnk = node->Sink;
    items[n].dwCookie = node->Cookie;
    if (items[n].pUnk)
      items[n].pUnk->lpVtbl->AddRef(items[n].pUnk);
    n++;
  }
  ReleaseSRWLockExclusive(&g_lock);
  NP_ENUM_CONNS *en = enum_conns_new(items, n, 0);
  for (ULONG i = 0; i < n; i++) {
    if (items[i].pUnk)
      items[i].pUnk->lpVtbl->Release(items[i].pUnk);
  }
  if (items)
    LocalFree(items);
  if (!en)
    return E_OUTOFMEMORY;
  *out = (IEnumConnections *)en;
  return S_OK;
}

static const void *const g_cp_table[8] = {
  object_qi,       object_addref,  object_release,      cp_get_interface,
  cp_get_container, cp_advise,     cp_unadvise,         cp_enum_connections,
};

static void enum_cps_destroy(NP_OBJECT *o) {
  NP_ENUM_CPS *e = (NP_ENUM_CPS *)o;
  for (ULONG i = 0; i < e->Count; i++) {
    if (e->Items[i])
      object_release(&e->Items[i]->Object);
  }
}

static NP_ENUM_CPS *enum_cps_new(NP_CONN_POINT *const *items, ULONG count,
                                 ULONG at) {
  NP_ENUM_CPS *e =
      object_new(sizeof(*e), g_enum_cps_table, &IID_IEnumConnectionPoints);
  if (!e)
    return nullptr;
  e->Object.Destroy = enum_cps_destroy;
  e->At = at;
  e->Count = count;
  for (ULONG i = 0; i < count; i++) {
    e->Items[i] = items[i];
    object_addref(&items[i]->Object);
  }
  return e;
}

static HRESULT STDMETHODCALLTYPE enum_cps_next(NP_ENUM_CPS *e, ULONG count,
                                               IConnectionPoint **out,
                                               ULONG *fetched) {
  if (!out || (!fetched && count != 1))
    return E_POINTER;
  AcquireSRWLockExclusive(&g_lock);
  ULONG at = e->At;
  ULONG avail = e->Count - at < count ? e->Count - at : count;
  e->At += avail;
  ReleaseSRWLockExclusive(&g_lock);
  for (ULONG i = 0; i < avail; i++) {
    object_addref(&e->Items[at + i]->Object);
    out[i] = (IConnectionPoint *)e->Items[at + i];
  }
  if (fetched)
    *fetched = avail;
  return avail == count ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE enum_cps_skip(NP_ENUM_CPS *e, ULONG count) {
  AcquireSRWLockExclusive(&g_lock);
  ULONG avail = e->Count - e->At < count ? e->Count - e->At : count;
  e->At += avail;
  ReleaseSRWLockExclusive(&g_lock);
  return avail == count ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE enum_cps_reset(NP_ENUM_CPS *e) {
  AcquireSRWLockExclusive(&g_lock);
  e->At = 0;
  ReleaseSRWLockExclusive(&g_lock);
  return S_OK;
}

static HRESULT STDMETHODCALLTYPE enum_cps_clone(NP_ENUM_CPS *e,
                                                IEnumConnectionPoints **out) {
  if (!out)
    return E_POINTER;
  *out = (IEnumConnectionPoints *)enum_cps_new(e->Items, e->Count, e->At);
  return *out ? S_OK : E_OUTOFMEMORY;
}

static const void *const g_enum_cps_table[7] = {
  object_qi,      object_addref,  object_release, enum_cps_next,
  enum_cps_skip,  enum_cps_reset, enum_cps_clone,
};

static HRESULT STDMETHODCALLTYPE manager_qi(NP_MANAGER *m, REFIID iid,
                                            void **out) {
  if (!out)
    return E_POINTER;
  if (IsEqualGUID(iid, &IID_IUnknown) ||
      IsEqualGUID(iid, &IID_INetworkListManagerPrivate)) {
    InterlockedIncrement(&m->Object.Refs);
    *out = &m->Object;
    return S_OK;
  }
  if (IsEqualGUID(iid, &IID_IConnectionPointContainer)) {
    InterlockedIncrement(&m->Object.Refs);
    *out = &m->CpcTable;
    return S_OK;
  }
  *out = nullptr;
  return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE cpc_qi(void *self, REFIID iid, void **out) {
  return manager_qi(CONTAINING_RECORD(self, NP_MANAGER, CpcTable), iid, out);
}

static ULONG STDMETHODCALLTYPE cpc_addref(void *self) {
  return object_addref(&CONTAINING_RECORD(self, NP_MANAGER, CpcTable)->Object);
}

static ULONG STDMETHODCALLTYPE cpc_release(void *self) {
  return object_release(&CONTAINING_RECORD(self, NP_MANAGER, CpcTable)->Object);
}

static HRESULT STDMETHODCALLTYPE
cpc_enum_points(void *self, IEnumConnectionPoints **out) {
  if (!out)
    return E_POINTER;
  NP_MANAGER *m = CONTAINING_RECORD(self, NP_MANAGER, CpcTable);
  *out = (IEnumConnectionPoints *)enum_cps_new(m->Points, NP_CP_COUNT, 0);
  return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE cpc_find_point(void *self, REFIID iid,
                                                IConnectionPoint **out) {
  if (!out)
    return E_POINTER;
  *out = nullptr;
  NP_MANAGER *m = CONTAINING_RECORD(self, NP_MANAGER, CpcTable);
  for (ULONG i = 0; i < NP_CP_COUNT; i++) {
    if (IsEqualGUID(iid, &m->Points[i]->EventIid)) {
      object_addref(&m->Points[i]->Object);
      *out = (IConnectionPoint *)m->Points[i];
      return S_OK;
    }
  }
  return CONNECT_E_NOCONNECTION;
}

static const void *const g_cpc_table[5] = {
  cpc_qi, cpc_addref, cpc_release, cpc_enum_points, cpc_find_point,
};

static void manager_destroy(NP_OBJECT *o) {
  NP_MANAGER *m = (NP_MANAGER *)o;
  NP_CONN_POINT *points[NP_CP_COUNT];
  AcquireSRWLockExclusive(&g_lock);
  for (ULONG i = 0; i < NP_CP_COUNT; i++) {
    points[i] = m->Points[i];
    if (points[i])
      points[i]->Manager = nullptr;
    m->Points[i] = nullptr;
  }
  ReleaseSRWLockExclusive(&g_lock);
  for (ULONG i = 0; i < NP_CP_COUNT; i++) {
    if (points[i])
      object_release(&points[i]->Object);
  }
}

static const void *const g_manager_table[MANAGER_METHODS] = {
    manager_qi,      object_addref,   object_release,  not_implemented, not_implemented,
    [MANAGER_ENUM_NETWORK_INTERFACES] = manager_enum,
    not_implemented, not_implemented, not_implemented, not_implemented, not_implemented,
    not_implemented, not_implemented, not_implemented, not_implemented,
    [MANAGER_IS_CONNECTED_TO_INTERNET] = manager_connected_to_internet,
    [MANAGER_IS_CONNECTED] = manager_connected,
    [MANAGER_GET_CONNECTIVITY] = manager_connectivity,
    [MANAGER_GET_COST] = manager_cost,
    not_implemented, not_implemented, not_implemented, not_implemented, not_implemented,
    not_implemented, not_implemented, not_implemented, not_implemented, not_implemented,
    [MANAGER_ENUM_NETWORK_INTERFACES_EX] = manager_enum_ex,
    not_implemented, not_implemented, not_implemented, not_implemented,
};

HRESULT NpManagerCreate(REFIID iid, void **out) {
  if (!IsEqualGUID(iid, &IID_IUnknown) &&
      !IsEqualGUID(iid, &IID_INetworkListManagerPrivate) &&
      !IsEqualGUID(iid, &IID_IConnectionPointContainer)) {
    return E_NOINTERFACE;
  }
  NP_MANAGER *m =
      object_new(sizeof(*m), g_manager_table, &IID_INetworkListManagerPrivate);
  if (!m)
    return E_OUTOFMEMORY;
  m->Object.Destroy = manager_destroy;
  m->CpcTable = g_cpc_table;
  for (ULONG i = 0; i < NP_CP_COUNT; i++) {
    NP_CONN_POINT *cp =
        object_new(sizeof(*cp), g_cp_table, &IID_IConnectionPoint);
    if (!cp) {
      object_release(&m->Object);
      return E_OUTOFMEMORY;
    }
    cp->Object.Destroy = cp_destroy;
    cp->Manager = m;
    cp->EventIid = *g_cp_iids[i];
    InitializeListHead(&cp->Sinks);
    cp->NextCookie = 1;
    m->Points[i] = cp;
  }
  if (IsEqualGUID(iid, &IID_IConnectionPointContainer))
    *out = &m->CpcTable;
  else
    *out = &m->Object;
  return S_OK;
}
