/*
 * the network store interface, \Device\Nsi: the device nsi.dll asks for every table of the network stack. on windows
 * nsiproxy.sys takes the requests and netio.sys hands them to the module that owns the table; here both are this
 * file, and the tables are nsinet.c's.
 *
 * a request is one structure in the caller's memory, read and written in place, with pointers to the caller's
 * buffers for keys and for the three structures of an object. a 32-bit caller sends the layout of its own width,
 * which the device converts itself as nsiproxy does. checks and their statuses are netio's: a key of another size
 * than the table's is an invalid parameter, a structure too small a buffer too small, a size without a buffer an
 * invalid buffer size.
 */
#include "nsi_p.h"

#define STATUS_MORE_ENTRIES ((NTSTATUS)0x00000105L)
#define STATUS_NSI_BUFFER_TOO_SMALL ((NTSTATUS)0xC0000023L)
#define STATUS_NSI_INVALID_BUFFER_SIZE ((NTSTATUS)0xC0000206L)
#define STATUS_NSI_CANCELLED ((NTSTATUS)0xC0000120L)
#define STATUS_NSI_INTEGER_OVERFLOW ((NTSTATUS)0xC0000095L)

#define NSI_MAX_BYTES (16u << 20)
/* the state the network list manager publishes its connectivity under. */
#define WNF_NLM_GLOBAL_CONNECTIVITY_STATE 0x418B0223A3BC2075ull

/* a request in one shape for both widths of caller. */
typedef struct NSI_CALL {
    ULONG64 Reserved;
    ULONG64 Module;
    ULONG Table;
    ULONG Store;
    ULONG Action;
    ULONG64 Key;
    ULONG KeySize;
    ULONG64 Rw;
    ULONG RwSize;
    ULONG64 Dynamic;
    ULONG DynamicSize;
    ULONG64 Static;
    ULONG StaticSize;
    ULONG Count;
    ULONG Type;
    ULONG64 Data;
    ULONG DataSize;
    ULONG DataOffset;
} NSI_CALL;

/* a thread waiting for a table to change. */
typedef struct NSI_WAITER {
    LIST_ENTRY Links;
    IO_USER_REQUEST *Request;
    ULONG Module;
    ULONG Table;
    ULONG64 Signature;
} NSI_WAITER;

static PDEVICE_OBJECT g_device;
static PDEVICE_OBJECT g_ndis;
static KMUTEX g_lock;
static LIST_ENTRY g_waiters;
static KEVENT g_wake;
static ULONG64 g_connectivity = ~0ull;

static void lock(void)
{
    KeWaitForSingleObject(&g_lock, Executive, KernelMode, FALSE, nullptr);
}

static void unlock(void)
{
    KeReleaseMutex(&g_lock, FALSE);
}

static BOOLEAN narrow(void)
{
    return KiCurrentThread()->PreviousMode != KernelMode && PspIsWow64Process(PsCurrentProcess());
}

static ULONG64 field(const UCHAR *request, ULONG at64, ULONG at32, BOOLEAN pointer)
{
    if (narrow()) {
        ULONG v;
        memcpy(&v, request + at32, 4);
        return v;
    }
    ULONG64 v = 0;
    memcpy(&v, request + at64, pointer ? 8 : 4);
    return v;
}

/* the fields every request starts with, up to the key. */
static void common(NSI_CALL *c, const UCHAR *r)
{
    memset(c, 0, sizeof(*c));
    c->Reserved = field(r, 0, 0, TRUE);
    c->Module = field(r, 0x10, 0x08, TRUE);
    c->Table = (ULONG)field(r, 0x18, 0x0C, FALSE);
    c->Store = (ULONG)field(r, 0x20, 0x10, FALSE);
    c->Action = (ULONG)field(r, 0x24, 0x14, FALSE);
    c->Key = field(r, 0x28, 0x18, TRUE);
    c->KeySize = (ULONG)field(r, 0x30, 0x1C, FALSE);
}

static void structures(NSI_CALL *c, const UCHAR *r)
{
    c->Rw = field(r, 0x38, 0x20, TRUE);
    c->RwSize = (ULONG)field(r, 0x40, 0x24, FALSE);
    c->Dynamic = field(r, 0x48, 0x28, TRUE);
    c->DynamicSize = (ULONG)field(r, 0x50, 0x2C, FALSE);
    c->Static = field(r, 0x58, 0x30, TRUE);
    c->StaticSize = (ULONG)field(r, 0x60, 0x34, FALSE);
}

static void parameter(NSI_CALL *c, const UCHAR *r)
{
    c->Type = (ULONG)field(r, 0x38, 0x20, FALSE);
    c->Data = field(r, 0x40, 0x24, TRUE);
    c->DataSize = (ULONG)field(r, 0x48, 0x28, FALSE);
    c->DataOffset = (ULONG)field(r, 0x4C, 0x2C, FALSE);
}

static NTSTATUS write32(PVOID request, ULONG at64, ULONG at32, ULONG value)
{
    return KiCopyToUser((PUCHAR)request + (narrow() ? at32 : at64), &value, sizeof(value));
}

/* the module a request names, by the byte that tells the modules' guids apart. */
static NTSTATUS module_of(ULONG64 pointer, ULONG *module)
{
    static const GUID stem = {0xEB004A00, 0x9B1A, 0x11D4, {0x91, 0x23, 0x00, 0x50, 0x04, 0x77, 0x59, 0xBC}};
    NSI_MODULEID id;
    if (!pointer)
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = KiCopyFromUser(&id, (PVOID)(ULONG_PTR)pointer, sizeof(id));
    if (!NT_SUCCESS(status))
        return status;
    GUID guid = id.Guid;
    ULONG low = guid.Data1 & 0xFF;
    guid.Data1 &= ~0xFFu;
    ULONG tables;
    if (id.Type != 1 || memcmp(&guid, &stem, sizeof(guid)) || (!NsiNetTable(low, 0, &tables) && !tables))
        return STATUS_NOT_SUPPORTED;
    *module = low;
    return STATUS_SUCCESS;
}

static void *zeroed(SIZE_T size)
{
    void *p = ExAllocatePool2(POOL_FLAG_NON_PAGED, size ? size : 1, KI_TAG('N', 's', 'i', 'B'));
    if (p)
        memset(p, 0, size ? size : 1);
    return p;
}

/* one object's structures, each of the table's size. */
typedef struct NSI_SCRATCH {
    PUCHAR Key, Rw, Dynamic, Static;
} NSI_SCRATCH;

static BOOLEAN scratch_new(NSI_SCRATCH *s, const NSI_TABLE *t)
{
    s->Key = zeroed((SIZE_T)t->Key + t->Rw + t->Dynamic + t->Static);
    if (!s->Key)
        return FALSE;
    s->Rw = s->Key + t->Key;
    s->Dynamic = s->Rw + t->Rw;
    s->Static = s->Dynamic + t->Dynamic;
    return TRUE;
}

static void scratch_clear(NSI_SCRATCH *s, const NSI_TABLE *t)
{
    memset(s->Key, 0, (SIZE_T)t->Key + t->Rw + t->Dynamic + t->Static);
}

/* the object of a key: computed by the table, or found among its objects. */
static NTSTATUS find(const NSI_NET *net, const NSI_TABLE *t, ULONG module, ULONG table, const UCHAR *key,
                     NSI_SCRATCH *s)
{
    if (t->Get)
        return t->Get(net, module, table, key, s->Rw, s->Dynamic, s->Static);
    if (!t->Count)
        return STATUS_NOT_SUPPORTED;
    ULONG count = t->Count(net, module, table);
    for (ULONG i = 0; i < count; i++) {
        scratch_clear(s, t);
        t->Object(net, module, table, i, s->Key, s->Rw, s->Dynamic, s->Static);
        if (!memcmp(s->Key, key, t->Key))
            return STATUS_SUCCESS;
    }
    return module == NSI_MODULE_NDIS ? STATUS_NSI_NO_OBJECT : STATUS_NSI_NOT_FOUND;
}

/* a hash of what an object holds apart from its key, without what is no change: counters, ages and lifetimes. */
static ULONG64 object_hash(const NSI_TABLE *t, ULONG module, ULONG table, const NSI_SCRATCH *s)
{
    ULONG64 h = 0xCBF29CE484222325ull;
    BOOLEAN ip = module == NSI_MODULE_IPV4 || module == NSI_MODULE_IPV6;
    BOOLEAN route = ip && table == NSI_IP_FORWARD, address = ip && table == NSI_IP_UNICAST;
    for (const UCHAR *p = s->Rw; p < s->Static + t->Static; p++) {
        if ((t->Flags & NSI_T_COUNTERS) && p >= s->Dynamic && p < s->Static)
            continue;
        if (route && p >= s->Dynamic && p < s->Dynamic + 4)
            continue;
        /* the lifetimes of an address run down every second. */
        if (address && p < s->Rw + 8)
            continue;
        h = (h ^ *p) * 0x100000001B3ull;
    }
    return h;
}

/* a hash of everything a table holds that a change notification is about. */
static ULONG64 signature(const NSI_NET *net, ULONG module, ULONG table)
{
    ULONG tables;
    const NSI_TABLE *t = NsiNetTable(module, table, &tables);
    ULONG64 h = 0xCBF29CE484222325ull;
    NSI_SCRATCH s;
    if (!net || !t || !t->Count || !scratch_new(&s, t))
        return h;
    ULONG count = t->Count(net, module, table);
    for (ULONG i = 0; i < count; i++) {
        scratch_clear(&s, t);
        t->Object(net, module, table, i, s.Key, s.Rw, s.Dynamic, s.Static);
        for (ULONG k = 0; k < t->Key; k++)
            h = (h ^ s.Key[k]) * 0x100000001B3ull;
        h = (h ^ object_hash(t, module, table, &s)) * 0x100000001B3ull;
    }
    ExFreePool(s.Key);
    return h;
}

/* mime's request for its nsi service: the keys of a table with a hash of each object. */
static NTSTATUS list_objects(PVOID input, ULONG in_len, PVOID output, ULONG out_len, ULONG_PTR *information)
{
    NSI_MIME_OBJECTS_QUERY query;
    if (!input || in_len < sizeof(query) || !output || out_len < sizeof(NSI_MIME_OBJECTS))
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = KiCopyFromUser(&query, input, sizeof(query));
    if (!NT_SUCCESS(status))
        return status;
    static const GUID stem = {0xEB004A00, 0x9B1A, 0x11D4, {0x91, 0x23, 0x00, 0x50, 0x04, 0x77, 0x59, 0xBC}};
    GUID guid = query.Module.Guid;
    ULONG module = guid.Data1 & 0xFF, tables;
    guid.Data1 &= ~0xFFu;
    const NSI_TABLE *t = memcmp(&guid, &stem, sizeof(guid)) ? nullptr : NsiNetTable(module, query.Table, &tables);
    if (!t || !t->Count)
        return STATUS_NOT_SUPPORTED;
    NSI_SCRATCH s;
    if (!scratch_new(&s, t))
        return STATUS_INSUFFICIENT_RESOURCES;
    lock();
    const NSI_NET *net = NsiNetCurrent(FALSE, module);
    ULONG count = net ? t->Count(net, module, query.Table) : 0;
    SIZE_T each = (SIZE_T)t->Key + sizeof(ULONG64);
    SIZE_T size = sizeof(NSI_MIME_OBJECTS) + count * each;
    NSI_MIME_OBJECTS *list = zeroed(size);
    if (list) {
        list->KeySize = t->Key;
        list->Count = count;
        for (ULONG i = 0; i < count; i++) {
            scratch_clear(&s, t);
            t->Object(net, module, query.Table, i, s.Key, s.Rw, s.Dynamic, s.Static);
            ULONG64 h = object_hash(t, module, query.Table, &s);
            memcpy(list->Objects + i * each, s.Key, t->Key);
            memcpy(list->Objects + i * each + t->Key, &h, sizeof(h));
        }
    }
    unlock();
    ExFreePool(s.Key);
    if (!list)
        return STATUS_INSUFFICIENT_RESOURCES;
    status = KiCopyToUser(output, list, size <= out_len ? size : sizeof(NSI_MIME_OBJECTS));
    if (NT_SUCCESS(status)) {
        *information = size;
        if (size > out_len)
            status = (NTSTATUS)0x80000005L; /* STATUS_BUFFER_OVERFLOW */
    }
    ExFreePool(list);
    return status;
}

/* ------------------------------------------------------------------ requests */

/* netio's checks of a structure's buffer against the size the table has for it. */
static NTSTATUS check_structure(ULONG64 *pointer, ULONG size, ULONG wanted)
{
    if (!*pointer)
        return size ? STATUS_NSI_INVALID_BUFFER_SIZE : STATUS_SUCCESS;
    if (size < wanted)
        return STATUS_NSI_BUFFER_TOO_SMALL;
    if (!size)
        *pointer = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS check_store(const NSI_CALL *c)
{
    if (c->Reserved)
        return STATUS_NOT_IMPLEMENTED;
    /* the persistent store is the registry of a machine set up by hand, which this one is not. */
    if (c->Store != NSI_STORE_ACTIVE)
        return c->Store > 3 || c->Store == 2 ? STATUS_INVALID_PARAMETER : STATUS_NSI_NOT_FOUND;
    return STATUS_SUCCESS;
}

static NTSTATUS enumerate(PVOID request, ULONG in_len, ULONG_PTR *information)
{
    UCHAR r[sizeof(NSI_ENUMERATE_ALL)];
    ULONG length = narrow() ? 0x3C : sizeof(r);
    if (!request || in_len < length)
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = KiCopyFromUser(r, request, length);
    if (!NT_SUCCESS(status))
        return status;
    NSI_CALL c;
    common(&c, r);
    structures(&c, r);
    c.Count = (ULONG)field(r, 0x68, 0x38, FALSE);
    /* with no room for an object the sizes are not looked at. */
    if (!c.Count)
        c.KeySize = c.RwSize = c.DynamicSize = c.StaticSize = 0;
    if ((c.Store & ~3u) || c.Store == 2 || c.Action - 1 > 1)
        return STATUS_INVALID_PARAMETER;
    status = check_store(&c);
    if (!NT_SUCCESS(status))
        return status;
    ULONG module, tables;
    status = module_of(c.Module, &module);
    if (!NT_SUCCESS(status))
        return status;
    const NSI_TABLE *t = NsiNetTable(module, c.Table, &tables);
    if (!t)
        return STATUS_INVALID_PARAMETER;
    if (c.KeySize) {
        if (c.KeySize != t->Key || !c.Key)
            return STATUS_INVALID_PARAMETER;
    } else if (c.Key) {
        c.Key = 0;
    } else if (c.Count) {
        return STATUS_INVALID_PARAMETER;
    }
    if (!NT_SUCCESS(status = check_structure(&c.Rw, c.RwSize, t->Rw)) ||
        !NT_SUCCESS(status = check_structure(&c.Dynamic, c.DynamicSize, t->Dynamic)) ||
        !NT_SUCCESS(status = check_structure(&c.Static, c.StaticSize, t->Static)))
        return status;
    ULONG64 each = (ULONG64)c.KeySize + c.RwSize + c.DynamicSize + c.StaticSize;
    if (each * c.Count > 0xFFFFFFFFull)
        return STATUS_NSI_INTEGER_OVERFLOW;
    if (!t->Count)
        return (t->Flags & NSI_T_UNSUPPORTED) ? STATUS_NOT_SUPPORTED : STATUS_NOT_IMPLEMENTED;
    if (each * c.Count > NSI_MAX_BYTES)
        return STATUS_INSUFFICIENT_RESOURCES;

    lock();
    const NSI_NET *net = NsiNetCurrent(FALSE, module);
    NSI_SCRATCH s = {};
    PUCHAR keys = nullptr, rw = nullptr, dynamic = nullptr, fixed = nullptr, all_keys = nullptr;
    ULONG *order = nullptr;
    ULONG total = 0, taken = 0, count = 0;
    if (!net || !scratch_new(&s, t)) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }
    total = t->Count(net, module, c.Table);
    taken = total < c.Count ? total : c.Count;
    if (c.Key) {
        keys = zeroed((SIZE_T)c.Count * c.KeySize);
        rw = c.Rw ? zeroed((SIZE_T)c.Count * c.RwSize) : nullptr;
        dynamic = c.Dynamic ? zeroed((SIZE_T)c.Count * c.DynamicSize) : nullptr;
        fixed = c.Static ? zeroed((SIZE_T)c.Count * c.StaticSize) : nullptr;
        order = zeroed((SIZE_T)(total + 1) * sizeof(ULONG));
        all_keys = zeroed((SIZE_T)(total + 1) * (t->Key ? t->Key : 1));
        if (!keys || (c.Rw && !rw) || (c.Dynamic && !dynamic) || (c.Static && !fixed) || !order || !all_keys) {
            status = STATUS_INSUFFICIENT_RESOURCES;
            goto done;
        }
        for (ULONG i = 0; i < total; i++) {
            scratch_clear(&s, t);
            t->Object(net, module, c.Table, i, s.Key, s.Rw, s.Dynamic, s.Static);
            memcpy(all_keys + (SIZE_T)i * t->Key, s.Key, t->Key);
            ULONG at = i;
            if (t->Flags & NSI_T_SORT)
                for (; at && memcmp(all_keys + (SIZE_T)order[at - 1] * t->Key, s.Key, t->Key) > 0; at--)
                    order[at] = order[at - 1];
            order[at] = i;
        }
        for (ULONG i = 0; i < taken; i++) {
            scratch_clear(&s, t);
            t->Object(net, module, c.Table, order[i], s.Key, s.Rw, s.Dynamic, s.Static);
            memcpy(keys + (SIZE_T)i * c.KeySize, s.Key, t->Key);
            if (rw)
                memcpy(rw + (SIZE_T)i * c.RwSize, s.Rw, t->Rw);
            if (dynamic)
                memcpy(dynamic + (SIZE_T)i * c.DynamicSize, s.Dynamic, t->Dynamic);
            if (fixed)
                memcpy(fixed + (SIZE_T)i * c.StaticSize, s.Static, t->Static);
        }
    }
    /* a table too long for the buffers is told by the status. its count is the room that was there, or all its
       objects for the tables whose module counts them. */
    if (total > c.Count && (c.Key || (t->Flags & NSI_T_COUNT_MORE)))
        status = STATUS_MORE_ENTRIES;
    else
        status = STATUS_SUCCESS;
    count = !c.Key || (t->Flags & NSI_T_COUNT_MORE) ? total : taken;
done:
    unlock();
    if (NT_SUCCESS(status)) {
        NTSTATUS copied = write32(request, 0x68, 0x38, count);
        if (NT_SUCCESS(copied) && keys)
            copied = KiCopyToUser((PVOID)(ULONG_PTR)c.Key, keys, (SIZE_T)c.Count * c.KeySize);
        if (NT_SUCCESS(copied) && rw)
            copied = KiCopyToUser((PVOID)(ULONG_PTR)c.Rw, rw, (SIZE_T)c.Count * c.RwSize);
        if (NT_SUCCESS(copied) && dynamic)
            copied = KiCopyToUser((PVOID)(ULONG_PTR)c.Dynamic, dynamic, (SIZE_T)c.Count * c.DynamicSize);
        if (NT_SUCCESS(copied) && fixed)
            copied = KiCopyToUser((PVOID)(ULONG_PTR)c.Static, fixed, (SIZE_T)c.Count * c.StaticSize);
        if (!NT_SUCCESS(copied))
            status = copied;
        else
            *information = sizeof(NSI_ENUMERATE_ALL);
    }
    void *blocks[] = {s.Key, keys, rw, dynamic, fixed, order, all_keys};
    for (ULONG i = 0; i < RTL_NUMBER_OF(blocks); i++)
        if (blocks[i])
            ExFreePool(blocks[i]);
    return status;
}

/* the key of a request in a pool block, checked against the table's. */
static NTSTATUS take_key(const NSI_CALL *c, const NSI_TABLE *t, PUCHAR *key)
{
    *key = nullptr;
    if (c->KeySize != t->Key || (c->KeySize && !c->Key))
        return STATUS_INVALID_PARAMETER;
    *key = zeroed(t->Key);
    if (!*key)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = t->Key ? KiCopyFromUser(*key, (PVOID)(ULONG_PTR)c->Key, t->Key) : STATUS_SUCCESS;
    if (!NT_SUCCESS(status)) {
        ExFreePool(*key);
        *key = nullptr;
    }
    return status;
}

static NTSTATUS get_all(PVOID request, ULONG in_len, ULONG_PTR *information)
{
    UCHAR r[sizeof(NSI_GET_ALL_PARAMETERS)];
    ULONG length = narrow() ? 0x38 : sizeof(r);
    if (!request || in_len < length)
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = KiCopyFromUser(r, request, length);
    if (!NT_SUCCESS(status))
        return status;
    NSI_CALL c;
    common(&c, r);
    structures(&c, r);
    if (c.Store > 4 || c.Action > 2 || c.Store == 2)
        return STATUS_INVALID_PARAMETER;
    status = check_store(&c);
    if (!NT_SUCCESS(status))
        return status;
    ULONG module, tables;
    status = module_of(c.Module, &module);
    if (!NT_SUCCESS(status))
        return status;
    const NSI_TABLE *t = NsiNetTable(module, c.Table, &tables);
    if (!t)
        return STATUS_INVALID_PARAMETER;
    /* a table that has objects only by enumeration, or none at all. */
    if (!t->Get && !t->Count)
        return STATUS_NOT_SUPPORTED;
    PUCHAR key;
    status = take_key(&c, t, &key);
    if (!NT_SUCCESS(status))
        return status;
    if (!NT_SUCCESS(status = check_structure(&c.Rw, c.RwSize, t->Rw)) ||
        !NT_SUCCESS(status = check_structure(&c.Dynamic, c.DynamicSize, t->Dynamic)) ||
        !NT_SUCCESS(status = check_structure(&c.Static, c.StaticSize, t->Static))) {
        ExFreePool(key);
        return status;
    }
    NSI_SCRATCH s;
    if (!scratch_new(&s, t)) {
        ExFreePool(key);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    lock();
    const NSI_NET *net = NsiNetCurrent(FALSE, module);
    status = net ? find(net, t, module, c.Table, key, &s) : STATUS_INSUFFICIENT_RESOURCES;
    unlock();
    if (NT_SUCCESS(status)) {
        /* a larger buffer takes the table's size, which the request then tells. */
        NTSTATUS copied = STATUS_SUCCESS;
        if (c.Rw)
            copied = KiCopyToUser((PVOID)(ULONG_PTR)c.Rw, s.Rw, t->Rw);
        if (NT_SUCCESS(copied) && c.Dynamic)
            copied = KiCopyToUser((PVOID)(ULONG_PTR)c.Dynamic, s.Dynamic, t->Dynamic);
        if (NT_SUCCESS(copied) && c.Static)
            copied = KiCopyToUser((PVOID)(ULONG_PTR)c.Static, s.Static, t->Static);
        if (NT_SUCCESS(copied) && c.Rw && c.RwSize != t->Rw)
            copied = write32(request, 0x40, 0x24, t->Rw);
        if (NT_SUCCESS(copied) && c.Dynamic && c.DynamicSize != t->Dynamic)
            copied = write32(request, 0x50, 0x2C, t->Dynamic);
        if (NT_SUCCESS(copied) && c.Static && c.StaticSize != t->Static)
            copied = write32(request, 0x60, 0x34, t->Static);
        if (!NT_SUCCESS(copied))
            status = copied;
        else
            *information = sizeof(NSI_GET_ALL_PARAMETERS);
    }
    ExFreePool(s.Key);
    ExFreePool(key);
    return status;
}

static NTSTATUS get_parameter(PVOID request, ULONG in_len, ULONG_PTR *information)
{
    UCHAR r[sizeof(NSI_GET_PARAMETER)];
    ULONG length = narrow() ? 0x30 : sizeof(r);
    if (!request || in_len < length)
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = KiCopyFromUser(r, request, length);
    if (!NT_SUCCESS(status))
        return status;
    NSI_CALL c;
    common(&c, r);
    parameter(&c, r);
    if (c.Store > 3 || c.Action > 2 || c.Store == 2 || c.Type > NSI_PARAM_STATIC)
        return STATUS_INVALID_PARAMETER;
    if ((ULONG64)c.DataSize + c.DataOffset > 0xFFFFFFFFull)
        return STATUS_INVALID_PARAMETER;
    status = check_store(&c);
    if (!NT_SUCCESS(status))
        return status;
    ULONG module, tables;
    status = module_of(c.Module, &module);
    if (!NT_SUCCESS(status))
        return status;
    const NSI_TABLE *t = NsiNetTable(module, c.Table, &tables);
    if (!t)
        return STATUS_INVALID_PARAMETER;
    PUCHAR key;
    status = take_key(&c, t, &key);
    if (!NT_SUCCESS(status))
        return status;
    if (c.Data && !c.DataSize)
        c.Data = 0;
    ULONG size = c.Type == NSI_PARAM_RW ? t->Rw : c.Type == NSI_PARAM_DYNAMIC ? t->Dynamic : t->Static;
    if (!size || (!t->Get && !t->Count))
        status = STATUS_NOT_SUPPORTED;
    else if (c.DataSize + c.DataOffset > size)
        status = STATUS_INVALID_PARAMETER;
    NSI_SCRATCH s = {};
    if (NT_SUCCESS(status) && !scratch_new(&s, t))
        status = STATUS_INSUFFICIENT_RESOURCES;
    if (NT_SUCCESS(status)) {
        lock();
        const NSI_NET *net = NsiNetCurrent(FALSE, module);
        status = net ? find(net, t, module, c.Table, key, &s) : STATUS_INSUFFICIENT_RESOURCES;
        unlock();
    }
    if (NT_SUCCESS(status) && c.Data) {
        const UCHAR *from = c.Type == NSI_PARAM_RW ? s.Rw : c.Type == NSI_PARAM_DYNAMIC ? s.Dynamic : s.Static;
        status = KiCopyToUser((PVOID)(ULONG_PTR)c.Data, from + c.DataOffset, c.DataSize);
    }
    if (NT_SUCCESS(status))
        *information = sizeof(NSI_GET_PARAMETER);
    if (s.Key)
        ExFreePool(s.Key);
    ExFreePool(key);
    return status;
}

/*
 * a parameter or the parameters of an object set. the stack is the host's, which no program of the machine
 * configures: only the tables that keep a state of their own take a value, the rest refuse like windows refuses a
 * caller that is no network operator.
 */
static NTSTATUS set(PVOID request, ULONG in_len, BOOLEAN all)
{
    UCHAR r[sizeof(NSI_GET_PARAMETER)] = {};
    ULONG length = narrow() ? (all ? 0x28 : 0x30) : (all ? 0x48 : 0x50);
    if (!request || in_len < length)
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = KiCopyFromUser(r, request, length);
    if (!NT_SUCCESS(status))
        return status;
    NSI_CALL c;
    common(&c, r);
    if (all) {
        c.Type = NSI_PARAM_RW;
        c.Data = field(r, 0x38, 0x20, TRUE);
        c.DataSize = (ULONG)field(r, 0x40, 0x24, FALSE);
    } else {
        parameter(&c, r);
    }
    if (c.Reserved)
        return STATUS_NOT_IMPLEMENTED;
    if (c.Store > 3 || c.Store == 2)
        return STATUS_INVALID_PARAMETER;
    ULONG module, tables;
    status = module_of(c.Module, &module);
    if (!NT_SUCCESS(status))
        return status;
    const NSI_TABLE *t = NsiNetTable(module, c.Table, &tables);
    if (!t)
        return STATUS_INVALID_PARAMETER;
    if (c.KeySize > t->Key || (c.KeySize && !c.Key))
        return STATUS_INVALID_PARAMETER;
    if (!t->Set)
        return STATUS_ACCESS_DENIED;
    UCHAR data[64] = {}, key[80] = {};
    if (c.DataSize > sizeof(data) || (c.DataSize && !c.Data) || c.KeySize > sizeof(key))
        return STATUS_INVALID_PARAMETER;
    status = c.DataSize ? KiCopyFromUser(data, (PVOID)(ULONG_PTR)c.Data, c.DataSize) : STATUS_SUCCESS;
    if (NT_SUCCESS(status) && c.KeySize)
        status = KiCopyFromUser(key, (PVOID)(ULONG_PTR)c.Key, c.KeySize);
    if (!NT_SUCCESS(status))
        return status;
    lock();
    const NSI_NET *net = NsiNetCurrent(FALSE, module);
    status = net ? t->Set(net, module, c.Table, c.Action, key, c.KeySize, c.Type, data, c.DataSize, c.DataOffset)
                 : STATUS_INSUFFICIENT_RESOURCES;
    unlock();
    return status;
}

/* ------------------------------------------------------------------ change notifications */

/*
 * a request that stays pending until the table changes, then completes with success and nothing else: the caller
 * reads the table again. NotifyAddrChange and NotifyRouteChange are this on the unicast and the route table.
 */
static NTSTATUS request_change(PFILE_OBJECT file, HANDLE event, PVOID apc, PVOID context, PIO_STATUS_BLOCK iosb,
                               PVOID request, ULONG in_len)
{
    UCHAR r[sizeof(NSI_REQUEST_CHANGE)];
    ULONG length = narrow() ? 0x14 : sizeof(r);
    if (!request || in_len < length)
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = KiCopyFromUser(r, request, length);
    if (!NT_SUCCESS(status))
        return status;
    ULONG module;
    status = module_of(field(r, 0x08, 0x04, TRUE), &module);
    if (!NT_SUCCESS(status))
        return status;
    ULONG table = (ULONG)field(r, 0x10, 0x08, FALSE), tables;
    if (!NsiNetTable(module, table, &tables))
        return STATUS_INVALID_PARAMETER;
    NSI_WAITER *w = zeroed(sizeof(*w));
    if (!w)
        return STATUS_INSUFFICIENT_RESOURCES;
    IO_USER_REQUEST *u = IopNewUserRequest(file, event, apc, context, iosb, nullptr, 0, &status);
    if (!u) {
        ExFreePool(w);
        return status;
    }
    w->Request = u;
    w->Module = module;
    w->Table = table;
    lock();
    w->Signature = signature(NsiNetCurrent(FALSE, module), module, table);
    InsertTailList(&g_waiters, &w->Links);
    unlock();
    KeSetEvent(&g_wake, IO_NO_INCREMENT, FALSE);
    return IopPendUserRequest(u);
}

/* completes the waiters a predicate picks; the lock is held. */
static ULONG complete_waiters(PFILE_OBJECT file, PETHREAD thread, PVOID iosb, PVOID context, BOOLEAN by_context,
                              NTSTATUS status)
{
    ULONG count = 0;
    for (PLIST_ENTRY e = g_waiters.Flink; e != &g_waiters;) {
        NSI_WAITER *w = CONTAINING_RECORD(e, NSI_WAITER, Links);
        e = e->Flink;
        IO_USER_REQUEST *u = w->Request;
        if ((file && u->File != file) || (thread && u->Thread != thread) || (iosb && u->Iosb != iosb) ||
            (by_context && u->ApcContext != context))
            continue;
        RemoveEntryList(&w->Links);
        IopCompleteUserRequest(u, status, 0);
        ExFreePool(w);
        count++;
    }
    return count;
}

/* the request is named by the address of its OVERLAPPED, the apc context it was made with. */
static NTSTATUS cancel_change(PVOID request, ULONG in_len)
{
    ULONG64 value = 0;
    ULONG length = narrow() ? 4 : 8;
    if (!request || in_len < length)
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = KiCopyFromUser(&value, request, length);
    if (!NT_SUCCESS(status))
        return status;
    if (!value)
        return STATUS_NSI_NOT_FOUND;
    lock();
    ULONG count = complete_waiters(nullptr, nullptr, nullptr, (PVOID)(ULONG_PTR)value, TRUE, STATUS_NSI_CANCELLED);
    unlock();
    return count ? STATUS_SUCCESS : STATUS_NSI_NOT_FOUND;
}

NTSTATUS NsiCancel(PFILE_OBJECT file, PETHREAD thread, PVOID iosb)
{
    lock();
    ULONG count = complete_waiters(file, thread, iosb, nullptr, FALSE, STATUS_NSI_CANCELLED);
    unlock();
    return count ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

/* the connectivity of the machine, published like the network list manager's when it changes. */
static void publish_connectivity(const NSI_NET *net)
{
    ULONG64 state = NsiNetConnectivity(net);
    if (state == g_connectivity)
        return;
    g_connectivity = state;
    WNF_STATE_NAME name;
    ULONG64 value = WNF_NLM_GLOBAL_CONNECTIVITY_STATE;
    memcpy(&name, &value, sizeof(name));
    NtUpdateWnfStateData(&name, &state, sizeof(state), nullptr, nullptr, 0, 0);
}

/* reads the host's network again every second while a thread waits for a change, else now and then. */
static void NTAPI worker(PVOID context)
{
    for (;;) {
        lock();
        BOOLEAN waiting = !IsListEmpty(&g_waiters);
        const NSI_NET *net = NsiNetCurrent(TRUE, NSI_MODULE_NDIS);
        if (net) {
            publish_connectivity(net);
            for (PLIST_ENTRY e = g_waiters.Flink; e != &g_waiters;) {
                NSI_WAITER *w = CONTAINING_RECORD(e, NSI_WAITER, Links);
                e = e->Flink;
                if (signature(NsiNetCurrent(FALSE, w->Module), w->Module, w->Table) == w->Signature)
                    continue;
                RemoveEntryList(&w->Links);
                IopCompleteUserRequest(w->Request, STATUS_SUCCESS, 0);
                ExFreePool(w);
            }
        }
        unlock();
        LARGE_INTEGER timeout;
        timeout.QuadPart = waiting ? -10000000ll : -50000000ll;
        KeWaitForSingleObject(&g_wake, Executive, KernelMode, FALSE, &timeout);
    }
}

/* ------------------------------------------------------------------ the device */

BOOLEAN IopIsNsi(PFILE_OBJECT file)
{
    return g_device && file->DeviceObject == g_device;
}

NTSTATUS NsiDeviceControl(PFILE_OBJECT file, HANDLE event, PVOID apc, PVOID context, PIO_STATUS_BLOCK iosb,
                          ULONG code, PVOID input, ULONG in_len, PVOID output, ULONG out_len)
{
    if (code == IOCTL_NSI_REQUEST_CHANGE)
        return request_change(file, event, apc, context, iosb, input, in_len);
    NTSTATUS status;
    ULONG_PTR information = 0;
    switch (code) {
    case IOCTL_NSI_ENUMERATE_ALL:
        status = enumerate(input, in_len, &information);
        break;
    case IOCTL_NSI_GET_ALL_PARAMETERS:
        status = get_all(input, in_len, &information);
        break;
    case IOCTL_NSI_GET_PARAMETER:
        status = get_parameter(input, in_len, &information);
        break;
    case IOCTL_NSI_SET_PARAMETER:
        status = set(input, in_len, FALSE);
        break;
    case IOCTL_NSI_SET_ALL_PARAMETERS:
        status = set(input, in_len, TRUE);
        break;
    case IOCTL_NSI_CANCEL_CHANGE:
        status = cancel_change(input, in_len);
        break;
    case IOCTL_NSI_MIME_OBJECTS:
        status = list_objects(input, in_len, output, out_len, &information);
        break;
    case IOCTL_NSI_REGISTER_CHANGE:
    case IOCTL_NSI_DEREGISTER_CHANGE:
        /* the registrations of the nsi service of windows, which netio calls back by rpc. */
        status = STATUS_ACCESS_DENIED;
        break;
    case IOCTL_NSI_ENUMERATE_PERSISTENT:
    case IOCTL_NSI_GET_PERSISTENT:
        status = STATUS_NSI_NOT_FOUND;
        break;
    case IOCTL_NSI_SET_PERSISTENT:
        status = STATUS_ACCESS_DENIED;
        break;
    default:
        status = STATUS_NOT_IMPLEMENTED;
        break;
    }
    NTSTATUS created;
    IO_USER_REQUEST *r = IopNewUserRequest(file, event, apc, context, iosb, nullptr, 0, &created);
    if (!r)
        return created;
    return IopImmediateUserRequest(r, status, information);
}

static NTSTATUS complete_irp(PIRP irp, NTSTATUS status)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI nsi_create(PDEVICE_OBJECT device, PIRP irp)
{
    return complete_irp(irp, STATUS_SUCCESS);
}

/* the last handle of a file closed: its waits end. */
static NTSTATUS NTAPI nsi_cleanup(PDEVICE_OBJECT device, PIRP irp)
{
    lock();
    complete_waiters(IoGetCurrentIrpStackLocation(irp)->FileObject, nullptr, nullptr, nullptr, FALSE,
                     STATUS_NSI_CANCELLED);
    unlock();
    return complete_irp(irp, STATUS_SUCCESS);
}

/*
 * the global statistics of the ndis device. a query carries the oid in the request and the answer in the output, the
 * hardware addresses of the adapter and the values of its driver.
 */
#define IOCTL_NDIS_QUERY_GLOBAL_STATS 0x00170002u
#define IOCTL_NDIS_QUERY_ALL_STATS 0x00170006u
#define IOCTL_NDIS_QUERY_SELECTED_STATS 0x0017000Eu
#define OID_GEN_HARDWARE_STATUS 0x00010102u
#define OID_GEN_MEDIA_SUPPORTED 0x00010103u
#define OID_GEN_MEDIA_IN_USE 0x00010104u
#define OID_GEN_MAXIMUM_LOOKAHEAD 0x00010105u
#define OID_GEN_MAXIMUM_FRAME_SIZE 0x00010106u
#define OID_GEN_LINK_SPEED 0x00010107u
#define OID_GEN_TRANSMIT_BUFFER_SPACE 0x00010108u
#define OID_GEN_RECEIVE_BUFFER_SPACE 0x00010109u
#define OID_GEN_VENDOR_ID 0x0001010Cu
#define OID_GEN_VENDOR_DESCRIPTION 0x0001010Du
#define OID_GEN_CURRENT_PACKET_FILTER 0x0001010Eu
#define OID_GEN_DRIVER_VERSION 0x00010110u
#define OID_GEN_MAXIMUM_TOTAL_SIZE 0x00010111u
#define OID_GEN_MAC_OPTIONS 0x00010113u
#define OID_GEN_MEDIA_CONNECT_STATUS 0x00010114u
#define OID_GEN_VENDOR_DRIVER_VERSION 0x00010116u
#define OID_GEN_PHYSICAL_MEDIUM 0x00010202u
#define OID_GEN_MAX_LINK_SPEED 0x00010206u
#define OID_GEN_LINK_STATE 0x00010207u
#define OID_GEN_PHYSICAL_MEDIUM_EX 0x00010213u
#define OID_GEN_PROMISCUOUS_MODE 0x00010280u
#define OID_GEN_MEDIA_CONNECT_STATUS_EX 0x0001028Au
#define OID_GEN_MEDIA_DUPLEX_STATE 0x0001028Cu
#define OID_GEN_XMIT_OK 0x00020101u
#define OID_GEN_RCV_OK 0x00020102u
#define OID_GEN_STATISTICS 0x00020106u
#define OID_GEN_FRIENDLY_NAME 0x00020216u
#define OID_802_3_PERMANENT_ADDRESS 0x01010101u
#define OID_802_3_CURRENT_ADDRESS 0x01010102u
#define OID_802_3_MULTICAST_LIST 0x01010103u
#define OID_802_3_MAXIMUM_LIST_SIZE 0x01010104u
#define OID_802_11_MAC_ADDRESS 0x0D01011Cu

typedef struct MIME_NDIS_LINK_STATE {
  UCHAR Type;
  UCHAR Revision;
  USHORT Size;
  ULONG MediaConnectState;
  ULONG MediaDuplexState;
  ULONG Reserved;
  ULONG64 XmitLinkSpeed;
  ULONG64 RcvLinkSpeed;
  ULONG PauseFunctions;
  ULONG AutoNegotiationFlags;
} MIME_NDIS_LINK_STATE;

typedef struct MIME_NDIS_STATISTICS_INFO {
  UCHAR Type;
  UCHAR Revision;
  USHORT Size;
  ULONG SupportedStatistics;
  ULONG64 Counters[18];
} MIME_NDIS_STATISTICS_INFO;

static GUID g_ndis_links[16];
static ULONG g_ndis_link_count;

void NdisSync(const NSI_NET *net)
{
  if (!g_ndis || !net)
    return;
  for (ULONG i = 0; i < net->IfCount; i++) {
    const NSI_IF *a = &net->Ifs[i];
    if (a->Loopback || !a->MacLength)
      continue;
    BOOLEAN exists = FALSE;
    for (ULONG j = 0; j < g_ndis_link_count && !exists; j++)
      exists = !memcmp(&g_ndis_links[j], &a->Guid, sizeof(GUID));
    if (exists || g_ndis_link_count >= RTL_NUMBER_OF(g_ndis_links))
      continue;
    WCHAR guid[48], devname[64], link[64];
    _snwprintf(guid, RTL_NUMBER_OF(guid) - 1,
               L"{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
               a->Guid.Data1, a->Guid.Data2, a->Guid.Data3,
               a->Guid.Data4[0], a->Guid.Data4[1], a->Guid.Data4[2],
               a->Guid.Data4[3], a->Guid.Data4[4], a->Guid.Data4[5],
               a->Guid.Data4[6], a->Guid.Data4[7]);
    guid[RTL_NUMBER_OF(guid) - 1] = 0;
    _snwprintf(devname, RTL_NUMBER_OF(devname) - 1, L"\\Device\\%ls", guid);
    devname[RTL_NUMBER_OF(devname) - 1] = 0;
    UNICODE_STRING dn;
    RtlInitUnicodeString(&dn, devname);
    PDEVICE_OBJECT ad = nullptr;
    PCWSTR target = L"\\Device\\Ndis";
    if (NT_SUCCESS(IoCreateDevice(g_ndis->DriverObject, sizeof(GUID), &dn,
                                  FILE_DEVICE_NETWORK, 0, FALSE, &ad))) {
      *(GUID *)ad->DeviceExtension = a->Guid;
      ad->Flags |= DO_BUFFERED_IO;
      ad->Flags &= ~DO_DEVICE_INITIALIZING;
      target = devname;
    }
    _snwprintf(link, RTL_NUMBER_OF(link) - 1, L"\\GLOBAL??\\%ls", guid);
    link[RTL_NUMBER_OF(link) - 1] = 0;
    ObCreateSymbolicLink(link, target);
    g_ndis_links[g_ndis_link_count++] = a->Guid;
  }
}

static NTSTATUS complete_irp_info(PIRP irp, NTSTATUS status,
                                  ULONG_PTR information)
{
  irp->IoStatus.Status = status;
  irp->IoStatus.Information = information;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return status;
}

static BOOLEAN ndis_find_if(const GUID *guid, NSI_IF *out)
{
  lock();
  const NSI_NET *net = NsiNetCurrent(TRUE, NSI_MODULE_NDIS);
  const NSI_IF *best = nullptr;
  if (net) {
    if (guid) {
      for (ULONG i = 0; i < net->IfCount; i++) {
        const NSI_IF *a = &net->Ifs[i];
        if (!a->Loopback && a->MacLength &&
            !memcmp(&a->Guid, guid, sizeof(GUID))) {
          best = a;
          break;
        }
      }
    }
    for (ULONG pass = 0; pass < 3 && !best; pass++) {
      for (ULONG i = 0; i < net->IfCount; i++) {
        const NSI_IF *a = &net->Ifs[i];
        if (a->Loopback || !a->MacLength)
          continue;
        if (pass == 0 && !(a->Up && a->Hardware))
          continue;
        if (pass == 1 && !a->Hardware)
          continue;
        best = a;
        break;
      }
    }
    if (best)
      *out = *best;
  }
  unlock();
  return best != nullptr;
}

NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access,
                         POBJECT_ATTRIBUTES attributes);
NTSTATUS NTAPI ZwEnumerateKey(HANDLE key, ULONG index, ULONG klass, PVOID info,
                              ULONG length, PULONG returned);
NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass,
                               PVOID info, ULONG length, PULONG returned);

static BOOLEAN ndis_lookup_perm_mac(ULONG index, UCHAR out[6])
{
  MIME_AFD_CONFIG *c = AfdCopyConfig();
  if (!c) {
    return FALSE;
  }
  BOOLEAN found = FALSE;
  SIZE_T room = c->Size > sizeof(*c) ? c->Size - sizeof(*c) : 0;
  ULONG count = c->Links;
  if (count > room / sizeof(MimeNetLink)) {
    count = (ULONG)(room / sizeof(MimeNetLink));
  }
  const MimeNetLink *links = (const MimeNetLink *)(c + 1);
  for (ULONG i = 0; i < count; i++) {
    if (links[i].index != index) {
      continue;
    }
    const UCHAR *p = links[i].perm_mac;
    if ((p[0] | p[1] | p[2] | p[3] | p[4] | p[5]) != 0) {
      memcpy(out, p, 6);
      found = TRUE;
    }
    break;
  }
  ExFreePool(c);
  return found;
}

static int hex_nibble(WCHAR ch)
{
  if (ch >= L'0' && ch <= L'9') {
    return ch - L'0';
  }
  if (ch >= L'a' && ch <= L'f') {
    return ch - L'a' + 10;
  }
  if (ch >= L'A' && ch <= L'F') {
    return ch - L'A' + 10;
  }
  return -1;
}

static BOOLEAN parse_reg_mac(PCWSTR text, ULONG chars, UCHAR out[6])
{
  UCHAR bytes[6] = {};
  ULONG nibs = 0;
  for (ULONG i = 0; i < chars && text[i]; i++) {
    WCHAR ch = text[i];
    if (ch == L'-' || ch == L':' || ch == L' ') {
      continue;
    }
    int v = hex_nibble(ch);
    if (v < 0 || nibs >= 12) {
      return FALSE;
    }
    if ((nibs & 1u) == 0) {
      bytes[nibs >> 1] = (UCHAR)(v << 4);
    }
    else {
      bytes[nibs >> 1] |= (UCHAR)v;
    }
    nibs++;
  }
  if (nibs != 12) {
    return FALSE;
  }
  if ((bytes[0] & 1u) != 0 ||
      (bytes[0] | bytes[1] | bytes[2] | bytes[3] | bytes[4] | bytes[5]) == 0) {
    return FALSE;
  }
  memcpy(out, bytes, 6);
  return TRUE;
}

static BOOLEAN ndis_lookup_reg_mac(const GUID *guid, UCHAR out[6])
{
  static const WCHAR class_path[] =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class"
    L"\\{4d36e972-e325-11ce-bfc1-08002be10318}";
  WCHAR want[48];
  _snwprintf(want, RTL_NUMBER_OF(want) - 1,
             L"{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
             guid->Data1, guid->Data2, guid->Data3, guid->Data4[0],
             guid->Data4[1], guid->Data4[2], guid->Data4[3], guid->Data4[4],
             guid->Data4[5], guid->Data4[6], guid->Data4[7]);
  want[RTL_NUMBER_OF(want) - 1] = 0;

  UNICODE_STRING root_u;
  RtlInitUnicodeString(&root_u, class_path);
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &root_u,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                             nullptr);
  HANDLE root = nullptr;
  if (!NT_SUCCESS(ZwOpenKey(&root, 0x00020019u, &oa))) {
    return FALSE;
  }

  BOOLEAN found = FALSE;
  UCHAR kbuf[256];
  UCHAR vbuf[256];
  UNICODE_STRING id_val = RTL_CONSTANT_STRING(L"NetCfgInstanceId");
  UNICODE_STRING addr_val = RTL_CONSTANT_STRING(L"NetworkAddress");
  for (ULONG idx = 0; idx < 64 && !found; idx++) {
    ULONG got = 0;
    if (!NT_SUCCESS(ZwEnumerateKey(root, idx, 0, kbuf, sizeof(kbuf), &got))) {
      break;
    }
    ULONG name_len = 0;
    memcpy(&name_len, kbuf + 12, sizeof(name_len));
    if (!name_len || 16u + name_len > sizeof(kbuf) - 2u) {
      continue;
    }
    WCHAR sub[64] = {};
    ULONG chars = name_len / sizeof(WCHAR);
    if (chars >= RTL_NUMBER_OF(sub)) {
      continue;
    }
    memcpy(sub, kbuf + 16, chars * sizeof(WCHAR));
    UNICODE_STRING sub_u;
    RtlInitUnicodeString(&sub_u, sub);
    OBJECT_ATTRIBUTES sub_oa;
    InitializeObjectAttributes(&sub_oa, &sub_u,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, root,
                               nullptr);
    HANDLE sk = nullptr;
    if (!NT_SUCCESS(ZwOpenKey(&sk, 0x00020019u, &sub_oa))) {
      continue;
    }
    ULONG vgot = 0;
    if (NT_SUCCESS(ZwQueryValueKey(sk, &id_val, 2, vbuf, sizeof(vbuf) - 2,
                                   &vgot)) &&
        vgot > 12u) {
      ULONG vtype = 0, vlen = 0;
      memcpy(&vtype, vbuf + 4, 4);
      memcpy(&vlen, vbuf + 8, 4);
      if (vtype == 1u && vlen >= 2u && 12u + vlen <= sizeof(vbuf) - 2u) {
        vbuf[12u + vlen] = 0;
        vbuf[12u + vlen + 1] = 0;
        if (_wcsicmp((PCWSTR)(vbuf + 12), want) == 0) {
          ULONG agot = 0;
          if (NT_SUCCESS(ZwQueryValueKey(sk, &addr_val, 2, vbuf,
                                         sizeof(vbuf) - 2, &agot)) &&
              agot > 12u) {
            ULONG atype = 0, alen = 0;
            memcpy(&atype, vbuf + 4, 4);
            memcpy(&alen, vbuf + 8, 4);
            if (atype == 1u && alen >= 2u &&
                12u + alen <= sizeof(vbuf) - 2u) {
              vbuf[12u + alen] = 0;
              vbuf[12u + alen + 1] = 0;
              found = parse_reg_mac((PCWSTR)(vbuf + 12),
                                    alen / sizeof(WCHAR), out);
            }
          }
          ZwClose(sk);
          break;
        }
      }
    }
    ZwClose(sk);
  }
  ZwClose(root);
  return found;
}

static BOOLEAN ndis_query_oid(const NSI_ADAPTER_INFO *info,
                              const UCHAR *perm_mac, ULONG perm_len,
                              const NSI_IF *iface, ULONG oid, ULONG max_out,
                              UCHAR reply[256], const void **out_src,
                              ULONG *out_need)
{
  memset(reply, 0, 256);
  const void *src = reply;
  ULONG need = sizeof(ULONG);

  switch (oid) {
  case OID_802_3_PERMANENT_ADDRESS:
    src = perm_mac;
    need = perm_len;
    break;
  case OID_802_3_CURRENT_ADDRESS:
  case OID_802_11_MAC_ADDRESS:
    src = info->Mac;
    need = info->MacLength;
    break;
  case OID_802_3_MULTICAST_LIST:
    need = 0;
    break;
  case OID_802_3_MAXIMUM_LIST_SIZE:
    *(ULONG *)reply = 32u;
    break;
  case OID_GEN_HARDWARE_STATUS:
    *(ULONG *)reply = 0u;
    break;
  case OID_GEN_MEDIA_SUPPORTED:
  case OID_GEN_MEDIA_IN_USE:
    *(ULONG *)reply = 0u;
    break;
  case OID_GEN_MAXIMUM_LOOKAHEAD:
  case OID_GEN_MAXIMUM_FRAME_SIZE:
    *(ULONG *)reply = info->Mtu;
    break;
  case OID_GEN_MAXIMUM_TOTAL_SIZE:
    *(ULONG *)reply = info->Mtu + 14u;
    break;
  case OID_GEN_LINK_SPEED: {
    ULONG64 units = info->Speed / 100ull;
    *(ULONG *)reply = units > 0xFFFFFFFFull ? 0xFFFFFFFFu : (ULONG)units;
    break;
  }
  case OID_GEN_MAX_LINK_SPEED: {
    ULONG64 speeds[2] = {info->Speed, info->Speed};
    memcpy(reply, speeds, sizeof(speeds));
    need = sizeof(speeds);
    break;
  }
  case OID_GEN_LINK_STATE: {
    MIME_NDIS_LINK_STATE ls = {};
    ls.Type = 0x80;
    ls.Revision = 1;
    ls.Size = sizeof(ls);
    ls.MediaConnectState = info->Connected ? 1u : 2u;
    ls.MediaDuplexState = info->Connected ? 2u : 0u;
    ls.XmitLinkSpeed = info->Connected ? info->Speed : ~0ull;
    ls.RcvLinkSpeed = info->Connected ? info->Speed : ~0ull;
    ls.PauseFunctions = 0u;
    ls.AutoNegotiationFlags = 0x0000000Fu;
    memcpy(reply, &ls, sizeof(ls));
    need = sizeof(ls);
    break;
  }
  case OID_GEN_TRANSMIT_BUFFER_SPACE:
  case OID_GEN_RECEIVE_BUFFER_SPACE:
    *(ULONG *)reply = 65536u;
    break;
  case OID_GEN_VENDOR_ID:
    reply[0] = perm_len >= 1 ? perm_mac[0] : 0;
    reply[1] = perm_len >= 2 ? perm_mac[1] : 0;
    reply[2] = perm_len >= 3 ? perm_mac[2] : 0;
    reply[3] = 0;
    break;
  case OID_GEN_VENDOR_DESCRIPTION:
    src = info->Description;
    need = (ULONG)strlen(info->Description) + 1;
    break;
  case OID_GEN_CURRENT_PACKET_FILTER:
    *(ULONG *)reply = 0x0000000Bu;
    break;
  case OID_GEN_FRIENDLY_NAME:
    src = info->FriendlyName;
    need = (ULONG)(wcslen(info->FriendlyName) + 1) * sizeof(WCHAR);
    break;
  case OID_GEN_DRIVER_VERSION:
    *(USHORT *)reply = 0x0650u;
    need = sizeof(USHORT);
    break;
  case OID_GEN_VENDOR_DRIVER_VERSION:
    *(ULONG *)reply = 0x00010000u;
    break;
  case OID_GEN_MAC_OPTIONS:
    *(ULONG *)reply = 0x0000003Du;
    break;
  case OID_GEN_PHYSICAL_MEDIUM:
  case OID_GEN_PHYSICAL_MEDIUM_EX:
    *(ULONG *)reply = info->PhysicalMedium;
    break;
  case OID_GEN_PROMISCUOUS_MODE:
    reply[0] = 0;
    need = 1;
    break;
  case OID_GEN_MEDIA_CONNECT_STATUS:
    *(ULONG *)reply = info->Connected ? 0u : 1u;
    break;
  case OID_GEN_MEDIA_CONNECT_STATUS_EX:
    *(ULONG *)reply = info->Connected ? 1u : 2u;
    break;
  case OID_GEN_MEDIA_DUPLEX_STATE:
    *(ULONG *)reply = info->Connected ? 2u : 0u;
    break;
  case OID_GEN_XMIT_OK: {
    ULONG64 tx = iface->TxPackets;
    if (max_out >= sizeof(ULONG64)) {
      memcpy(reply, &tx, sizeof(tx));
      need = sizeof(ULONG64);
    }
    else {
      ULONG tx32 = (ULONG)tx;
      memcpy(reply, &tx32, sizeof(tx32));
      need = sizeof(ULONG);
    }
    break;
  }
  case OID_GEN_RCV_OK: {
    ULONG64 rx = iface->RxPackets;
    if (max_out >= sizeof(ULONG64)) {
      memcpy(reply, &rx, sizeof(rx));
      need = sizeof(ULONG64);
    }
    else {
      ULONG rx32 = (ULONG)rx;
      memcpy(reply, &rx32, sizeof(rx32));
      need = sizeof(ULONG);
    }
    break;
  }
  case OID_GEN_STATISTICS: {
    MIME_NDIS_STATISTICS_INFO st = {};
    st.Type = 0x80;
    st.Revision = 1;
    st.Size = sizeof(st);
    st.SupportedStatistics = 0x0003FFFFu;
    st.Counters[0] = iface->RxDropped;
    st.Counters[1] = iface->RxErrors;
    st.Counters[2] = iface->RxBytes;
    st.Counters[3] = iface->RxPackets > iface->RxMulticast
                         ? iface->RxPackets - iface->RxMulticast
                         : 0ull;
    st.Counters[4] = iface->RxMulticast;
    st.Counters[6] = iface->TxBytes;
    st.Counters[7] = iface->TxPackets;
    st.Counters[10] = iface->TxErrors;
    st.Counters[11] = iface->TxDropped;
    st.Counters[12] = iface->RxBytes;
    st.Counters[15] = iface->TxBytes;
    memcpy(reply, &st, sizeof(st));
    need = sizeof(st);
    break;
  }
  default:
    return FALSE;
  }

  *out_src = src;
  *out_need = need;
  return TRUE;
}

static NTSTATUS NTAPI ndis_device_control(PDEVICE_OBJECT device, PIRP irp)
{
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
  if (code != IOCTL_NDIS_QUERY_GLOBAL_STATS &&
      code != IOCTL_NDIS_QUERY_SELECTED_STATS &&
      code != IOCTL_NDIS_QUERY_ALL_STATS)
    return complete_irp(irp, STATUS_NOT_SUPPORTED);

  ULONG in = stack->Parameters.DeviceIoControl.InputBufferLength;
  ULONG out = stack->Parameters.DeviceIoControl.OutputBufferLength;
  PUCHAR in_buf = irp->AssociatedIrp.SystemBuffer;

  const GUID *adapter_guid =
      device != g_ndis ? (const GUID *)device->DeviceExtension : nullptr;
  NSI_IF iface;
  if (!ndis_find_if(adapter_guid, &iface))
    return complete_irp(irp, STATUS_DEVICE_NOT_READY);

  NSI_ADAPTER_INFO info = {};
  ULONG mac_bytes = iface.MacLength > 8 ? 8 : iface.MacLength;
  memcpy(info.Mac, iface.Mac, mac_bytes);
  info.MacLength = mac_bytes;
  UCHAR perm_mac[8] = {};
  ULONG perm_len = mac_bytes;
  if (ndis_lookup_perm_mac(iface.Index, perm_mac)) {
    perm_len = 6;
  }
  else {
    memcpy(perm_mac, info.Mac, mac_bytes);
  }
  UCHAR reg_mac[6] = {};
  if (ndis_lookup_reg_mac(&iface.Guid, reg_mac)) {
    memcpy(info.Mac, reg_mac, 6);
    info.MacLength = 6;
  }
  ULONG di = 0;
  while (di < 63 && iface.Description[di]) {
    info.Description[di] =
        iface.Description[di] < 0x80 ? (char)iface.Description[di] : '?';
    di++;
  }
  info.Description[di] = 0;
  memcpy(info.FriendlyName, iface.Description, sizeof(info.FriendlyName));
  info.FriendlyName[95] = 0;
  info.PhysicalMedium = iface.Type == 71u ? 9u : 14u;
  info.Mtu = iface.Mtu;
  info.Speed = iface.Speed;
  info.Connected = iface.Up ? TRUE : FALSE;

  PMDL mdl = irp->MdlAddress;
  PUCHAR dst = nullptr;
  if (out) {
    if (!mdl || mdl->ByteCount < out)
      return complete_irp_info(irp, STATUS_BUFFER_OVERFLOW, 0);
    dst = (mdl->MdlFlags &
           (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL))
              ? mdl->MappedSystemVa
              : MmMapLockedPagesSpecifyCache(mdl, KernelMode, MmCached,
                                             nullptr, FALSE, 16);
    if (!dst)
      return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES);
  }

  if (code == IOCTL_NDIS_QUERY_GLOBAL_STATS) {
    if (in < sizeof(ULONG) || !in_buf)
      return complete_irp(irp, STATUS_INVALID_PARAMETER);
    ULONG oid = *(ULONG *)in_buf;
    UCHAR reply[256];
    const void *src = nullptr;
    ULONG need = 0;
    if (!ndis_query_oid(&info, perm_mac, perm_len, &iface, oid, out, reply,
                        &src, &need))
      return complete_irp(irp, STATUS_NOT_SUPPORTED);
    if (!need)
      return complete_irp_info(irp, STATUS_SUCCESS, 0);
    if (out < need || !dst)
      return complete_irp_info(irp, STATUS_BUFFER_OVERFLOW, 0);
    memcpy(dst, src, need);
    return complete_irp_info(irp, STATUS_SUCCESS, need);
  }

  static const ULONG all_oids[] = {
      OID_GEN_HARDWARE_STATUS,      OID_GEN_MEDIA_SUPPORTED,
      OID_GEN_MEDIA_IN_USE,         OID_GEN_MAXIMUM_LOOKAHEAD,
      OID_GEN_MAXIMUM_FRAME_SIZE,   OID_GEN_LINK_SPEED,
      OID_GEN_TRANSMIT_BUFFER_SPACE, OID_GEN_RECEIVE_BUFFER_SPACE,
      OID_GEN_VENDOR_ID,            OID_GEN_VENDOR_DESCRIPTION,
      OID_GEN_CURRENT_PACKET_FILTER, OID_GEN_DRIVER_VERSION,
      OID_GEN_MAXIMUM_TOTAL_SIZE,   OID_GEN_MAC_OPTIONS,
      OID_GEN_MEDIA_CONNECT_STATUS, OID_GEN_VENDOR_DRIVER_VERSION,
      OID_GEN_PHYSICAL_MEDIUM,      OID_GEN_MAX_LINK_SPEED,
      OID_GEN_LINK_STATE,           OID_GEN_XMIT_OK,
      OID_GEN_RCV_OK,               OID_GEN_STATISTICS,
      OID_802_3_PERMANENT_ADDRESS,  OID_802_3_CURRENT_ADDRESS,
  };
  const ULONG *oids = all_oids;
  ULONG oid_count = RTL_NUMBER_OF(all_oids);
  if (code == IOCTL_NDIS_QUERY_SELECTED_STATS) {
    if (in < sizeof(ULONG) || (in & 3u) || !in_buf)
      return complete_irp(irp, STATUS_INVALID_PARAMETER);
    oids = (const ULONG *)in_buf;
    oid_count = in / sizeof(ULONG);
  }

  ULONG pos = 0;
  BOOLEAN overflow = FALSE;
  for (ULONG i = 0; i < oid_count; i++) {
    UCHAR reply[256];
    const void *src = nullptr;
    ULONG need = 0;
    if (!ndis_query_oid(&info, perm_mac, perm_len, &iface, oids[i],
                        sizeof(ULONG64), reply, &src, &need))
      continue;
    ULONG entry = 8u + need;
    ULONG aligned = (entry + 3u) & ~3u;
    if (pos + entry > out || !dst) {
      overflow = TRUE;
      break;
    }
    *(ULONG *)(dst + pos) = oids[i];
    *(ULONG *)(dst + pos + 4u) = need;
    if (need)
      memcpy(dst + pos + 8u, src, need);
    if (aligned > entry && pos + aligned <= out)
      memset(dst + pos + entry, 0, aligned - entry);
    pos += (pos + aligned <= out) ? aligned : entry;
  }
  return complete_irp_info(
      irp, overflow ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS, pos);
}

static NTSTATUS NTAPI NdisDriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    driver->MajorFunction[IRP_MJ_CREATE] = nsi_create;
    driver->MajorFunction[IRP_MJ_CLEANUP] = nsi_create;
    driver->MajorFunction[IRP_MJ_CLOSE] = nsi_create;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = ndis_device_control;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\Ndis");
    NTSTATUS status = IoCreateDevice(driver, 0, &name, FILE_DEVICE_NETWORK, 0, FALSE, &g_ndis);
    if (NT_SUCCESS(status)) {
        g_ndis->Flags |= DO_BUFFERED_IO;
        g_ndis->Flags &= ~DO_DEVICE_INITIALIZING;
    }
    return status;
}

static NTSTATUS NTAPI NsiDriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    driver->MajorFunction[IRP_MJ_CREATE] = nsi_create;
    driver->MajorFunction[IRP_MJ_CLEANUP] = nsi_cleanup;
    driver->MajorFunction[IRP_MJ_CLOSE] = nsi_create;
    UNICODE_STRING name = RTL_CONSTANT_STRING(MIME_NSI_DEVICE);
    return IoCreateDevice(driver, 0, &name, FILE_DEVICE_NETWORK, 0, FALSE, &g_device);
}

void IopInitializeNsi(void)
{
    KeInitializeMutex(&g_lock, 0);
    KeInitializeEvent(&g_wake, SynchronizationEvent, FALSE);
    InitializeListHead(&g_waiters);
    NsiNetInitialize();
    NTSTATUS status = IoCreateDriver(L"\\Driver\\nsiproxy", NsiDriverEntry, nullptr);
    if (!NT_SUCCESS(status)) {
        KiLogPrintf("nsi failed to start: %08x", status);
        return;
    }
    status = IoCreateDriver(L"\\Driver\\ndis", NdisDriverEntry, nullptr);
    if (!NT_SUCCESS(status))
        KiLogPrintf("ndis failed to start: %08x", status);
    else
        ObCreateSymbolicLink(L"\\GLOBAL??\\NDIS", L"\\Device\\Ndis");
    status = PsCreateSystemThread(nullptr, 0, nullptr, nullptr, nullptr, worker, nullptr);
    if (!NT_SUCCESS(status))
        KiLogPrintf("nsi has no worker: %08x", status);
}
