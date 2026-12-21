#include <mime/win32/winbase.h>
#include <mime/afd.h>
#include <mime/netguid.h>

#ifndef ERROR_BAD_PROFILE
#define ERROR_BAD_PROFILE 1206L
#endif

#ifndef ERROR_INVALID_HANDLE_STATE
#define ERROR_INVALID_HANDLE_STATE 1609L
#endif

#ifndef ERROR_NOT_READY
#define ERROR_NOT_READY 21L
#endif

#ifndef ERROR_NO_SYSTEM_RESOURCES
#define ERROR_NO_SYSTEM_RESOURCES 1450L
#endif

#define WLAN_MAX_CLIENTS 64
#define WLAN_MAX_INTERFACES 8
#define WLAN_MAX_PROFILES 32
#define WLAN_MAX_FILTERS 32
#define WLAN_MAX_SECURABLE 16
#define WLAN_MAX_WFD_CLIENTS 32
#define WLAN_MAX_WFD_SESSIONS 32
#define WLAN_MAX_WFD_OOB 16
#define WLAN_MAX_WFD_SERVICES 16
#define WLAN_MAX_ANQP_ENTRIES 16

#define WLAN_CLIENT_MAGIC 0x574C0000u
#define WFD_CLIENT_MAGIC 0x57460000u
#define WFD_SESSION_MAGIC 0x57530000u
#define WFD_OOB_MAGIC 0x574F0000u

typedef struct _WLAN_DOT11_SSID {
  ULONG uSSIDLength;
  UCHAR ucSSID[32];
} WLAN_DOT11_SSID;

typedef struct _WLAN_SSID_LIST {
  ULONG ulVersion;
  ULONG ulTotalNumberOfEntries;
  ULONG ulNumberOfEntries;
  WLAN_DOT11_SSID Ssid[1];
} WLAN_SSID_LIST;

typedef struct _WLAN_DOT11_NETWORK {
  WLAN_DOT11_SSID dot11Ssid;
  ULONG dot11BssType;
} WLAN_DOT11_NETWORK;

typedef struct _WLAN_DOT11_NETWORK_LIST {
  DWORD dwNumberOfItems;
  DWORD dwIndex;
  WLAN_DOT11_NETWORK Network[1];
} WLAN_DOT11_NETWORK_LIST;

typedef struct _WLAN_INTERFACE_INFO_ {
  GUID InterfaceGuid;
  WCHAR strInterfaceDescription[256];
  DWORD isState;
} WLAN_INTERFACE_INFO_;

typedef struct _WLAN_INTERFACE_INFO_LIST_ {
  DWORD dwNumberOfItems;
  DWORD dwIndex;
  WLAN_INTERFACE_INFO_ InterfaceInfo[1];
} WLAN_INTERFACE_INFO_LIST_;

typedef struct _WLAN_PROFILE_INFO_ {
  WCHAR strProfileName[256];
  DWORD dwFlags;
} WLAN_PROFILE_INFO_;

typedef struct _WLAN_PROFILE_INFO_LIST_ {
  DWORD dwNumberOfItems;
  DWORD dwIndex;
  WLAN_PROFILE_INFO_ ProfileInfo[1];
} WLAN_PROFILE_INFO_LIST_;

typedef struct _WLAN_INTERFACE_CAPABILITY_ {
  DWORD interfaceType;
  BOOL bDot11DSupported;
  DWORD dwMaxDesiredSsidListSize;
  DWORD dwMaxDesiredBssidListSize;
  DWORD dwNumberOfSupportedPhys;
  DWORD dot11PhyTypes[64];
} WLAN_INTERFACE_CAPABILITY_;

typedef struct _WLAN_RAW_DATA_ {
  DWORD dwDataSize;
  BYTE DataBlob[1];
} WLAN_RAW_DATA_;

typedef struct _WLAN_RAW_DATA_LIST_ {
  DWORD dwTotalSize;
  DWORD dwNumberOfItems;
  struct {
    DWORD dwDataOffset;
    DWORD dwDataSize;
  } DataList[1];
} WLAN_RAW_DATA_LIST_;

typedef struct _WLAN_EAP_TYPE {
  BYTE type;
  DWORD dwAuthorId;
} WLAN_EAP_TYPE;

typedef struct _WLAN_EAP_METHOD_TYPE {
  WLAN_EAP_TYPE eapType;
  DWORD dwVendorId;
  DWORD dwVendorType;
} WLAN_EAP_METHOD_TYPE;

typedef struct _WLAN_HOSTED_NETWORK_CONNECTION_SETTINGS_ {
  WLAN_DOT11_SSID hostedNetworkSSID;
  DWORD dwMaxNumberOfPeers;
} WLAN_HOSTED_NETWORK_CONNECTION_SETTINGS_;

typedef struct _WLAN_HOSTED_NETWORK_STATUS_ {
  DWORD HostedNetworkState;
  GUID IPDeviceID;
  UCHAR wlanHostedNetworkBSSID[6];
  DWORD dot11PhyType;
  ULONG ulChannelFrequency;
  DWORD dwNumberOfPeers;
  UCHAR PeerList[16];
} WLAN_HOSTED_NETWORK_STATUS_;

typedef struct _WLAN_PROFILE_IP_CONFIG {
  DWORD dwVersion;
  DWORD dwAddressCount;
  DWORD dwAddressOffset;
  DWORD dwGatewayCount;
  DWORD dwGatewayOffset;
  DWORD dwDnsServerCount;
  DWORD dwDnsServerOffset;
} WLAN_PROFILE_IP_CONFIG;

typedef struct _WLAN_CLIENT_SLOT {
  BOOL in_use;
  BOOL low_priv;
  USHORT gen;
  DWORD client_version;
  DWORD notif_sources;
  BOOL ignore_duplicates;
  PVOID notif_callback;
  PVOID notif_context;
  BOOL virtual_station_notif;
  DWORD device_service_count;
  GUID device_services[8];
} WLAN_CLIENT_SLOT;

typedef struct _WLAN_PROFILE_ENTRY {
  BOOL in_use;
  BOOL temporary;
  DWORD flags;
  GUID profile_guid;
  WCHAR name[256];
  PWSTR xml;
  PWSTR sddl;
  PBYTE custom_data;
  DWORD custom_data_size;
  WLAN_EAP_METHOD_TYPE eap_type;
  PBYTE eap_data;
  DWORD eap_data_size;
  PWSTR eap_xml;
  PBYTE metadata;
  DWORD metadata_size;
} WLAN_PROFILE_ENTRY;

typedef struct _WLAN_INTERFACE_ENTRY {
  BOOL in_use;
  GUID guid;
  WCHAR description[256];
  DWORD state;
  DWORD virtual_type;
  BOOL autoconf_enabled;
  BOOL bg_scan_enabled;
  DWORD bss_type;
  BOOL media_streaming;
  DWORD power_setting;
  DWORD radio_sw_state;
  DWORD stored_radio_state;
  ULONG channel;
  BOOL mfp_negotiated;
  DWORD signal_quality;
  DWORD wifi_phy_mask;
  DWORD location_privacy_flags;
  DWORD protected_scenario;
  BOOL movement_detector_active;
  BOOL ap_active;
  WLAN_DOT11_SSID ap_ssid;
  DWORD psd_ie_size;
  BYTE psd_ie_data[256];
  DWORD profile_count;
  WLAN_PROFILE_ENTRY profiles[WLAN_MAX_PROFILES];
} WLAN_INTERFACE_ENTRY;

typedef struct _WLAN_FILTER_STORE {
  DWORD count;
  WLAN_DOT11_NETWORK items[WLAN_MAX_FILTERS];
} WLAN_FILTER_STORE;

typedef struct _WLAN_HOSTED_STATE {
  BOOL enabled;
  BOOL ever_used;
  BOOL initialized;
  DWORD start_refs;
  DWORD state;
  GUID ip_device_id;
  UCHAR bssid[6];
  WLAN_DOT11_SSID ssid;
  DWORD max_peers;
  DWORD secondary_key_len;
  BYTE secondary_key[64];
  BOOL secondary_key_is_passphrase;
  BOOL secondary_key_persistent;
  DWORD wcn_len;
  BYTE wcn_data[256];
} WLAN_HOSTED_STATE;

typedef struct _WFD_CLIENT_SLOT {
  BOOL in_use;
  BOOL low_priv;
  USHORT gen;
  DWORD version;
  PVOID notif_cb;
  PVOID notif_ctx;
  BOOL vmgr_registered;
  GUID selected_mgr;
  BOOL discovering;
  BOOL bg_discovering;
  BOOL offloaded_discovering;
  BOOL group_active;
  BOOL device_visible;
  BOOL listener_active;
  DWORD props[16];
  DWORD additional_ies_len;
  BYTE additional_ies[256];
  DWORD sec_dev_types_len;
  BYTE sec_dev_types[64];
} WFD_CLIENT_SLOT;

typedef struct _WFD_SESSION_SLOT {
  BOOL in_use;
  USHORT gen;
  DWORD client_slot;
  BOOL legacy;
  BOOL svc_session;
  BOOL cancelled;
  BOOL firewall_configured;
  UCHAR peer_mac[6];
  DWORD state;
} WFD_SESSION_SLOT;

typedef struct _WFD_OOB_SLOT {
  BOOL in_use;
  USHORT gen;
  BOOL is_listener;
  BOOL cancelled;
  DWORD blob_len;
  BYTE blob[256];
} WFD_OOB_SLOT;

typedef struct _WFD_SVC_ENTRY {
  BOOL in_use;
  DWORD client_slot;
  WCHAR name[64];
  DWORD info_len;
  BYTE info[256];
} WFD_SVC_ENTRY;

typedef struct _WLAN_ANQP_ENTRY {
  BOOL in_use;
  GUID iface_guid;
  UCHAR bssid[6];
  DWORD data_len;
  BYTE data[256];
} WLAN_ANQP_ENTRY;

static SRWLOCK g_wlan_lock = SRWLOCK_INIT;
static USHORT g_handle_gen = 1;
static WLAN_CLIENT_SLOT g_clients[WLAN_MAX_CLIENTS];
static WLAN_INTERFACE_ENTRY g_ifaces[WLAN_MAX_INTERFACES];
static DWORD g_iface_count = 0;
static BOOL g_iface_synced = FALSE;
static ULONGLONG g_iface_sync_tick = 0;

static BOOL g_autoconf_bg_scan = TRUE;
static DWORD g_autoconf_bss_type = 3;
static BOOL g_autoconf_allow_explicit_creds = TRUE;
static BOOL g_autoconf_block_period = 60;
static BOOL g_autoconf_virtual_station_ext = FALSE;
static BOOL g_autoconf_mfpc = FALSE;
static BOOL g_all_user_profile_restricted = FALSE;

static WLAN_FILTER_STORE g_filters[4];
static PWSTR g_security_sddl[WLAN_MAX_SECURABLE];
static WLAN_HOSTED_STATE g_hosted = {
  .enabled = FALSE,
  .ever_used = FALSE,
  .initialized = FALSE,
  .start_refs = 0,
  .state = 0,
  .max_peers = 100,
};

static BOOL g_plap_init = FALSE;
static BOOL g_plap_active = FALSE;
static PVOID g_plap_params = nullptr;
static DWORD g_extensibility_len = 0;
static BYTE g_extensibility_buf[256];
static BOOL g_ui_request_pending = FALSE;
static DWORD g_ui_fwd_count = 0;
static WLAN_DOT11_SSID g_ui_fwd_list[16];
static DWORD g_ftm_next_id = 1;
static DWORD g_vs_ie_notify_seq = 0;
static WLAN_ANQP_ENTRY g_anqp_cache[WLAN_MAX_ANQP_ENTRIES];

static WFD_CLIENT_SLOT g_wfd_clients[WLAN_MAX_WFD_CLIENTS];
static WFD_SESSION_SLOT g_wfd_sessions[WLAN_MAX_WFD_SESSIONS];
static WFD_OOB_SLOT g_wfd_oob[WLAN_MAX_WFD_OOB];
static WFD_SVC_ENTRY g_wfd_services[WLAN_MAX_WFD_SERVICES];
static HANDLE g_wfd_sink_client = nullptr;
static DWORD g_wfd_sink_state = 0;
static BOOL g_wfd_go_active = FALSE;
static DWORD g_wfd_go_wcn_len = 0;
static BYTE g_wfd_go_wcn[256];

static const WCHAR k_default_sddl[] =
  L"O:BAG:SYD:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGX;;;BU)";

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, PVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

PVOID WINAPI WlanAllocateMemory(DWORD size)
{
  if (!size) {
    return nullptr;
  }

  return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
}

VOID WINAPI WlanFreeMemory(PVOID memory)
{
  if (memory) {
    HeapFree(GetProcessHeap(), 0, memory);
  }
}

VOID WINAPI WlanLowPrivFreeMemory(PVOID memory)
{
  WlanFreeMemory(memory);
}

VOID WINAPI WFDFreeMemoryInt(PVOID memory)
{
  WlanFreeMemory(memory);
}

PVOID WINAPI WpAllocMemory(DWORD size)
{
  return WlanAllocateMemory(size);
}

VOID WINAPI WpFreeMemory(PVOID memory)
{
  WlanFreeMemory(memory);
}

static PWSTR wlan_dup_wstr(PCWSTR src)
{
  if (!src) {
    return nullptr;
  }

  DWORD len = (DWORD)lstrlenW(src);
  PWSTR dst = WlanAllocateMemory((len + 1u) * (DWORD)sizeof(WCHAR));
  if (!dst) {
    return nullptr;
  }

  memcpy(dst, src, (SIZE_T)(len + 1u) * sizeof(WCHAR));
  return dst;
}

static BOOL wstr_eq_ci(PCWSTR a, PCWSTR b)
{
  if (!a || !b) {
    return FALSE;
  }

  while (*a && *b) {
    WCHAR ca = *a++;
    WCHAR cb = *b++;
    if (ca >= L'A' && ca <= L'Z') {
      ca = (WCHAR)(ca + (L'a' - L'A'));
    }

    if (cb >= L'A' && cb <= L'Z') {
      cb = (WCHAR)(cb + (L'a' - L'A'));
    }

    if (ca != cb) {
      return FALSE;
    }
  }

  return *a == 0 && *b == 0;
}

static BOOL guid_eq(const GUID *a, const GUID *b)
{
  return a && b && memcmp(a, b, sizeof(GUID)) == 0;
}

static HANDLE make_handle(DWORD magic, USHORT gen, DWORD slot)
{
  ULONG_PTR v = (ULONG_PTR)(magic | (((DWORD)gen & 0xFFu) << 8) |
                            (slot & 0xFFu));
  return (HANDLE)v;
}

static WLAN_CLIENT_SLOT *lookup_client_locked(HANDLE h)
{
  ULONG_PTR v = (ULONG_PTR)h;
  if (!v || (v & 0xFFFF0000u) != WLAN_CLIENT_MAGIC) {
    return nullptr;
  }

  DWORD slot = (DWORD)(v & 0xFFu);
  USHORT gen = (USHORT)((v >> 8) & 0xFFu);
  if (slot >= WLAN_MAX_CLIENTS) {
    return nullptr;
  }

  WLAN_CLIENT_SLOT *c = &g_clients[slot];
  if (!c->in_use || (c->gen & 0xFFu) != gen) {
    return nullptr;
  }

  return c;
}

static DWORD validate_client_locked(HANDLE h)
{
  if (!h) {
    return ERROR_INVALID_PARAMETER;
  }

  return lookup_client_locked(h) ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
}

static WLAN_INTERFACE_ENTRY *find_iface_locked(const GUID *guid)
{
  if (!guid) {
    return nullptr;
  }

  for (DWORD i = 0; i < g_iface_count && i < WLAN_MAX_INTERFACES; i++) {
    if (g_ifaces[i].in_use && guid_eq(&g_ifaces[i].guid, guid)) {
      return &g_ifaces[i];
    }
  }

  return nullptr;
}

static WLAN_PROFILE_ENTRY *find_profile_locked(
  WLAN_INTERFACE_ENTRY *iface,
  PCWSTR name,
  DWORD *out_idx
) {
  if (!iface || !name) {
    return nullptr;
  }

  for (DWORD i = 0; i < iface->profile_count && i < WLAN_MAX_PROFILES; i++) {
    if (iface->profiles[i].in_use &&
        wstr_eq_ci(iface->profiles[i].name, name)) {
      if (out_idx) {
        *out_idx = i;
      }

      return &iface->profiles[i];
    }
  }

  return nullptr;
}

static void free_profile_entry(WLAN_PROFILE_ENTRY *p)
{
  if (!p) {
    return;
  }

  WlanFreeMemory(p->xml);
  WlanFreeMemory(p->sddl);
  WlanFreeMemory(p->custom_data);
  WlanFreeMemory(p->eap_data);
  WlanFreeMemory(p->eap_xml);
  WlanFreeMemory(p->metadata);
  memset(p, 0, sizeof(*p));
}

static void wlan_widen(WCHAR *out, SIZE_T count, const char *s)
{
  SIZE_T i = 0;
  for (; s[i] && i + 1 < count; i++) {
    out[i] = (BYTE)s[i];
  }

  out[i] = 0;
}

static MIME_AFD_CONFIG *wlan_read_afd_config(void)
{
  static const WCHAR device[] = MIME_AFD_DEVICE;
  UNICODE_STRING name = {
    sizeof(device) - sizeof(WCHAR),
    sizeof(device),
    (PWSTR)device,
  };
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &name, 0, nullptr, nullptr);
  IO_STATUS_BLOCK io;
  HANDLE afd = nullptr;
  NTSTATUS st = NtCreateFile(
    &afd, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &oa, &io, nullptr, 0,
    FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
    FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0
  );
  if (!NT_SUCCESS(st)) {
    return nullptr;
  }

  MIME_AFD_CONFIG *config = nullptr;
  for (ULONG size = 65536; size <= (1u << 20) && !config; size *= 2) {
    MIME_AFD_CONFIG *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
    if (!c) {
      break;
    }

    NTSTATUS io_st = NtDeviceIoControlFile(
      afd, nullptr, nullptr, nullptr, &io, IOCTL_AFD_CONFIG, nullptr, 0,
      c, size
    );
    if (NT_SUCCESS(io_st) && io.Information >= sizeof(*c) &&
        c->Size <= io.Information) {
      config = c;
    }
    else {
      HeapFree(GetProcessHeap(), 0, c);
      if (io_st != (NTSTATUS)0x80000005L) {
        break;
      }
    }
  }

  NtClose(afd);
  return config;
}

static void wlan_sync_ifaces_locked(BOOL force)
{
  ULONGLONG now = GetTickCount64();
  if (!force && g_iface_synced && now - g_iface_sync_tick < 500) {
    return;
  }

  MIME_AFD_CONFIG *c = wlan_read_afd_config();
  g_iface_synced = TRUE;
  g_iface_sync_tick = now;
  if (!c) {
    return;
  }

  const MIME_AFD_LINK *links = (const MIME_AFD_LINK *)(c + 1);
  BOOL seen_slot[WLAN_MAX_INTERFACES] = {};
  ULONG seen_idx[64];
  WCHAR seen_desc[64][96];
  ULONG seen_count = 0;

  for (ULONG i = 0; i < c->Links; i++) {
    const MIME_AFD_LINK *l = &links[i];
    if ((l->Flags & MIME_AFD_IF_LOOPBACK) ||
        l->Type == MIME_AFD_LINK_LOOPBACK || !l->Index) {
      continue;
    }

    BOOL dup = FALSE;
    for (ULONG k = 0; k < seen_count; k++) {
      if (seen_idx[k] == l->Index) {
        dup = TRUE;
        break;
      }
    }

    if (dup) {
      continue;
    }

    const char *kind;
    switch (l->Type) {
      case MIME_AFD_LINK_ETHERNET:
        kind = l->Description[0]
          ? l->Description
          : "Ethernet Network Adapter";
        break;
      case MIME_AFD_LINK_WIRELESS:
        kind = l->Description[0]
          ? l->Description
          : "Wireless Network Adapter";
        break;
      default:
        kind = l->Description[0] ? l->Description : "Network Adapter";
        break;
    }

    WCHAR wide[64];
    wlan_widen(wide, RTL_NUMBER_OF(wide), kind);
    SIZE_T wlen = wcslen(wide);
    ULONG same = 1;
    for (ULONG k = 0; k < seen_count; k++) {
      if (!wcsncmp(seen_desc[k], wide, wlen)) {
        same++;
      }
    }

    WCHAR desc[96];
    if (same > 1) {
      _snwprintf(
        desc, RTL_NUMBER_OF(desc) - 1, L"%ls #%lu", wide, (unsigned long)same
      );
      desc[RTL_NUMBER_OF(desc) - 1] = 0;
    }
    else {
      memcpy(desc, wide, (wlen + 1) * sizeof(WCHAR));
    }

    if (seen_count < 64) {
      seen_idx[seen_count] = l->Index;
      memcpy(seen_desc[seen_count], desc, sizeof(desc));
      seen_count++;
    }

    if (l->Type != MIME_AFD_LINK_WIRELESS) {
      continue;
    }

    char host[16] = {};
    memcpy(host, l->Name, sizeof(host) - 1);
    GUID guid;
    MimeNetGuid(&guid, "adapter ", host);

    BOOL admin_up = (l->Flags & MIME_AFD_IF_UP) != 0;
    BOOL up = admin_up && (l->Flags & MIME_AFD_IF_RUNNING) != 0;
    DWORD state = up ? 1u : 4u;

    DWORD slot = WLAN_MAX_INTERFACES;
    for (DWORD k = 0; k < g_iface_count && k < WLAN_MAX_INTERFACES; k++) {
      if (g_ifaces[k].in_use && guid_eq(&g_ifaces[k].guid, &guid)) {
        slot = k;
        break;
      }
    }

    if (slot < WLAN_MAX_INTERFACES) {
      WLAN_INTERFACE_ENTRY *e = &g_ifaces[slot];
      memcpy(e->description, desc, (wcslen(desc) + 1) * sizeof(WCHAR));
      e->state = state;
      e->signal_quality = up ? 85u : 0u;
      e->wifi_phy_mask = l->WifiPhyMask;
      if (up && !e->channel) {
        e->channel = 36u;
      }
      else if (!up) {
        e->channel = 0u;
      }

      seen_slot[slot] = TRUE;
      continue;
    }

    if (g_iface_count >= WLAN_MAX_INTERFACES) {
      continue;
    }

    slot = g_iface_count++;
    WLAN_INTERFACE_ENTRY *e = &g_ifaces[slot];
    memset(e, 0, sizeof(*e));
    e->in_use = TRUE;
    e->guid = guid;
    memcpy(e->description, desc, (wcslen(desc) + 1) * sizeof(WCHAR));
    e->state = state;
    e->autoconf_enabled = TRUE;
    e->bg_scan_enabled = TRUE;
    e->bss_type = 3u;
    e->radio_sw_state = admin_up ? 1u : 2u;
    e->stored_radio_state = e->radio_sw_state;
    e->channel = up ? 36u : 0u;
    e->signal_quality = up ? 85u : 0u;
    e->wifi_phy_mask = l->WifiPhyMask;
    seen_slot[slot] = TRUE;
  }

  DWORD write = 0;
  for (DWORD k = 0; k < g_iface_count && k < WLAN_MAX_INTERFACES; k++) {
    if (!seen_slot[k]) {
      for (DWORD p = 0; p < g_ifaces[k].profile_count && p < WLAN_MAX_PROFILES;
           p++) {
        if (g_ifaces[k].profiles[p].in_use) {
          free_profile_entry(&g_ifaces[k].profiles[p]);
        }
      }

      memset(&g_ifaces[k], 0, sizeof(g_ifaces[k]));
      continue;
    }

    if (write != k) {
      g_ifaces[write] = g_ifaces[k];
      memset(&g_ifaces[k], 0, sizeof(g_ifaces[k]));
    }

    write++;
  }

  g_iface_count = write;
  HeapFree(GetProcessHeap(), 0, c);
}

static DWORD open_client_common(
  DWORD client_version,
  PDWORD negotiated,
  PHANDLE client,
  BOOL low_priv
) {
  if (!negotiated || !client) {
    return ERROR_INVALID_PARAMETER;
  }

  *negotiated = 0;
  *client = nullptr;
  if (client_version != 1 && client_version != 2) {
    return ERROR_NOT_SUPPORTED;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  wlan_sync_ifaces_locked(FALSE);
  DWORD slot = WLAN_MAX_CLIENTS;
  for (DWORD i = 0; i < WLAN_MAX_CLIENTS; i++) {
    if (!g_clients[i].in_use) {
      slot = i;
      break;
    }
  }

  if (slot >= WLAN_MAX_CLIENTS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NO_SYSTEM_RESOURCES;
  }

  USHORT gen = ++g_handle_gen;
  if ((gen & 0xFFu) == 0) {
    gen = ++g_handle_gen;
  }

  WLAN_CLIENT_SLOT *c = &g_clients[slot];
  memset(c, 0, sizeof(*c));
  c->in_use = TRUE;
  c->low_priv = low_priv;
  c->gen = gen;
  c->client_version = client_version;
  *negotiated = client_version;
  *client = make_handle(WLAN_CLIENT_MAGIC, gen, slot);
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanOpenHandle(
  DWORD client_version,
  PVOID reserved,
  PDWORD negotiated,
  PHANDLE client
) {
  if (reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  return open_client_common(client_version, negotiated, client, FALSE);
}

DWORD WINAPI WlanLowPrivOpenHandle(
  DWORD client_version,
  PDWORD negotiated,
  PHANDLE client
) {
  return open_client_common(client_version, negotiated, client, TRUE);
}

static DWORD close_client_common(HANDLE client)
{
  if (!client) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WLAN_CLIENT_SLOT *c = lookup_client_locked(client);
  if (!c) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_INVALID_HANDLE;
  }

  memset(c, 0, sizeof(*c));
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanCloseHandle(HANDLE client, PVOID reserved)
{
  if (reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  return close_client_common(client);
}

DWORD WINAPI WlanLowPrivCloseHandle(HANDLE client)
{
  return close_client_common(client);
}

DWORD WINAPI WlanRegisterNotification(
  HANDLE client,
  DWORD sources,
  BOOL ignore_duplicates,
  PVOID callback,
  PVOID context,
  PVOID reserved,
  PDWORD previous_sources
) {
  if (reserved || (sources != 0 && !callback)) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WLAN_CLIENT_SLOT *c = lookup_client_locked(client);
  if (!c) {
    DWORD err = client ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  if (previous_sources) {
    *previous_sources = c->notif_sources;
  }

  c->notif_sources = sources;
  c->ignore_duplicates = ignore_duplicates;
  c->notif_callback = sources ? callback : nullptr;
  c->notif_context = sources ? context : nullptr;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanRegisterVirtualStationNotification(
  HANDLE client,
  BOOL register_notif,
  PVOID reserved
) {
  if (reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WLAN_CLIENT_SLOT *c = lookup_client_locked(client);
  if (!c) {
    DWORD err = client ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->virtual_station_notif = register_notif ? TRUE : FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanRegisterDeviceServiceNotification(
  HANDLE client,
  PVOID guid_list
) {
  AcquireSRWLockExclusive(&g_wlan_lock);
  WLAN_CLIENT_SLOT *c = lookup_client_locked(client);
  if (!c) {
    DWORD err = client ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  if (!guid_list) {
    c->device_service_count = 0;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_SUCCESS;
  }

  const DWORD *hdr = (const DWORD *)guid_list;
  DWORD count = hdr[0];
  if (count > 8) {
    count = 8;
  }

  const GUID *guids = (const GUID *)(hdr + 2);
  for (DWORD i = 0; i < count; i++) {
    c->device_services[i] = guids[i];
  }

  c->device_service_count = count;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

static DWORD enum_interfaces_common(HANDLE client, PVOID *list)
{
  if (list) {
    *list = nullptr;
  }

  if (!list) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  wlan_sync_ifaces_locked(TRUE);

  DWORD count = 0;
  for (DWORD i = 0; i < g_iface_count && i < WLAN_MAX_INTERFACES; i++) {
    if (g_ifaces[i].in_use) {
      count++;
    }
  }

  DWORD alloc_items = count ? count : 1u;
  DWORD bytes = (DWORD)(sizeof(WLAN_INTERFACE_INFO_LIST_) +
                        (alloc_items - 1u) * sizeof(WLAN_INTERFACE_INFO_));
  WLAN_INTERFACE_INFO_LIST_ *out = WlanAllocateMemory(bytes);
  if (!out) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  out->dwNumberOfItems = count;
  out->dwIndex = 0;
  DWORD dst = 0;
  for (DWORD i = 0; i < g_iface_count && i < WLAN_MAX_INTERFACES; i++) {
    if (!g_ifaces[i].in_use) {
      continue;
    }

    out->InterfaceInfo[dst].InterfaceGuid = g_ifaces[i].guid;
    memcpy(
      out->InterfaceInfo[dst].strInterfaceDescription,
      g_ifaces[i].description,
      sizeof(g_ifaces[i].description)
    );
    out->InterfaceInfo[dst].isState = g_ifaces[i].state;
    dst++;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  *list = out;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanEnumInterfaces(HANDLE client, PVOID reserved, PVOID *list)
{
  if (reserved) {
    if (list) {
      *list = nullptr;
    }

    return ERROR_INVALID_PARAMETER;
  }

  return enum_interfaces_common(client, list);
}

DWORD WINAPI WlanEnumAllInterfaces(HANDLE client, PVOID *list)
{
  return enum_interfaces_common(client, list);
}

DWORD WINAPI WlanLowPrivEnumInterfaces(HANDLE client, PVOID *list)
{
  return enum_interfaces_common(client, list);
}

static DWORD query_interface_common(
  HANDLE client,
  const GUID *interface_guid,
  DWORD op_code,
  PDWORD size,
  PVOID *data,
  PDWORD value_type
) {
  if (size) {
    *size = 0;
  }

  if (data) {
    *data = nullptr;
  }

  if (!interface_guid || !size || !data) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD val = 0;
  BOOL supported = TRUE;
  switch (op_code) {
    case 1:
      val = iface->autoconf_enabled ? 1u : 0u;
      break;
    case 2:
      val = iface->bg_scan_enabled ? 1u : 0u;
      break;
    case 3:
      val = iface->media_streaming ? 1u : 0u;
      break;
    case 5:
      val = iface->bss_type;
      break;
    case 6:
      val = iface->state;
      break;
    case 8:
      val = (DWORD)iface->channel;
      break;
    case 12:
      val = iface->power_setting;
      break;
    default:
      supported = FALSE;
      break;
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  if (!supported) {
    return ERROR_INVALID_STATE;
  }

  PDWORD buf = WlanAllocateMemory(sizeof(DWORD));
  if (!buf) {
    return ERROR_OUTOFMEMORY;
  }

  *buf = val;
  *size = sizeof(DWORD);
  *data = buf;
  if (value_type) {
    *value_type = 2;
  }

  return ERROR_SUCCESS;
}

DWORD WINAPI WlanQueryInterface(
  HANDLE client,
  const GUID *interface_guid,
  DWORD op_code,
  PVOID reserved,
  PDWORD size,
  PVOID *data,
  PDWORD value_type
) {
  if (reserved) {
    if (size) {
      *size = 0;
    }

    if (data) {
      *data = nullptr;
    }

    return ERROR_INVALID_PARAMETER;
  }

  return query_interface_common(
    client, interface_guid, op_code, size, data, value_type
  );
}

DWORD WINAPI WlanLowPrivQueryInterface(
  HANDLE client,
  const GUID *interface_guid,
  DWORD op_code,
  PDWORD size,
  PVOID *data,
  PDWORD value_type
) {
  return query_interface_common(
    client, interface_guid, op_code, size, data, value_type
  );
}

static DWORD set_interface_common(
  HANDLE client,
  const GUID *interface_guid,
  DWORD op_code,
  DWORD data_size,
  const VOID *data
) {
  if (!interface_guid || !data || data_size < sizeof(DWORD)) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD val = *(const DWORD *)data;
  switch (op_code) {
    case 1:
      iface->autoconf_enabled = val ? TRUE : FALSE;
      break;
    case 2:
      iface->bg_scan_enabled = val ? TRUE : FALSE;
      break;
    case 3:
      iface->media_streaming = val ? TRUE : FALSE;
      break;
    case 4:
      iface->radio_sw_state = val;
      break;
    case 5:
      iface->bss_type = val;
      break;
    default:
      ReleaseSRWLockExclusive(&g_wlan_lock);
      return ERROR_INVALID_PARAMETER;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetInterface(
  HANDLE client,
  const GUID *interface_guid,
  DWORD op_code,
  DWORD data_size,
  const VOID *data,
  PVOID reserved
) {
  if (reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  return set_interface_common(
    client, interface_guid, op_code, data_size, data
  );
}

DWORD WINAPI WlanLowPrivSetInterface(
  HANDLE client,
  const GUID *interface_guid,
  DWORD op_code,
  DWORD data_size,
  const VOID *data
) {
  return set_interface_common(
    client, interface_guid, op_code, data_size, data
  );
}

static DWORD wlan_fill_phy_types(
  DWORD phy_mask,
  DWORD out[64],
  DWORD *highest_phy
) {
  DWORD n = 0;
  DWORD best = 7u;
  if (!phy_mask) {
    out[0] = 4u;
    out[1] = 6u;
    out[2] = 7u;
    if (highest_phy) {
      *highest_phy = 7u;
    }
    return 3u;
  }
  if (phy_mask & MIME_AFD_WIFI_PHY_B) {
    out[n++] = 5u;
    best = 5u;
  }
  if (phy_mask & MIME_AFD_WIFI_PHY_A) {
    out[n++] = 4u;
    best = 4u;
  }
  if (phy_mask & MIME_AFD_WIFI_PHY_G) {
    out[n++] = 6u;
    best = 6u;
  }
  if (phy_mask & MIME_AFD_WIFI_PHY_N) {
    out[n++] = 7u;
    best = 7u;
  }
  if (phy_mask & MIME_AFD_WIFI_PHY_AC) {
    out[n++] = 8u;
    best = 8u;
  }
  if (phy_mask & MIME_AFD_WIFI_PHY_AX) {
    out[n++] = 10u;
    best = 10u;
  }
  if (phy_mask & MIME_AFD_WIFI_PHY_BE) {
    out[n++] = 11u;
    best = 11u;
  }
  if (!n) {
    out[0] = 4u;
    out[1] = 6u;
    out[2] = 7u;
    n = 3u;
    best = 7u;
  }
  if (highest_phy) {
    *highest_phy = best;
  }
  return n;
}

DWORD WINAPI WlanGetInterfaceCapability(
  HANDLE client,
  const GUID *interface_guid,
  PVOID reserved,
  PVOID *capability
) {
  if (capability) {
    *capability = nullptr;
  }

  if (!interface_guid || reserved || !capability) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD phy_mask = iface->wifi_phy_mask;
  ReleaseSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_CAPABILITY_ *cap =
    WlanAllocateMemory(sizeof(WLAN_INTERFACE_CAPABILITY_));
  if (!cap) {
    return ERROR_OUTOFMEMORY;
  }

  cap->interfaceType = 0;
  cap->bDot11DSupported = TRUE;
  cap->dwMaxDesiredSsidListSize = 16;
  cap->dwMaxDesiredBssidListSize = 16;
  cap->dwNumberOfSupportedPhys =
    wlan_fill_phy_types(phy_mask, cap->dot11PhyTypes, nullptr);
  *capability = cap;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanQueryVirtualInterfaceType(
  const GUID *interface_guid,
  PDWORD virtual_type
) {
  if (!interface_guid || !virtual_type) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  *virtual_type = iface->virtual_type;
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

static DWORD get_available_networks_common(
  HANDLE client,
  const GUID *interface_guid,
  DWORD flags,
  PVOID reserved,
  PVOID *list
) {
  (void)flags;
  if (list) {
    *list = nullptr;
  }

  if (!interface_guid || reserved || !list) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  PDWORD empty = WlanAllocateMemory(640);
  if (!empty) {
    return ERROR_OUTOFMEMORY;
  }

  empty[0] = 0;
  empty[1] = 0;
  *list = empty;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetAvailableNetworkList(
  HANDLE client,
  const GUID *interface_guid,
  DWORD flags,
  PVOID reserved,
  PVOID *list
) {
  return get_available_networks_common(
    client, interface_guid, flags, reserved, list
  );
}

DWORD WINAPI WlanGetAvailableNetworkList2(
  HANDLE client,
  const GUID *interface_guid,
  DWORD flags,
  PVOID reserved,
  PVOID *list
) {
  return get_available_networks_common(
    client, interface_guid, flags, reserved, list
  );
}

DWORD WINAPI WlanGetNetworkBssList(
  HANDLE client,
  const GUID *interface_guid,
  PVOID ssid,
  DWORD bss_type,
  BOOL security,
  PVOID reserved,
  PVOID *list
) {
  (void)ssid;
  (void)bss_type;
  (void)security;
  if (list) {
    *list = nullptr;
  }

  if (!interface_guid || reserved || !list) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  PDWORD empty = WlanAllocateMemory(400);
  if (!empty) {
    return ERROR_OUTOFMEMORY;
  }

  empty[0] = 8;
  empty[1] = 0;
  *list = empty;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanScan(
  HANDLE client,
  const GUID *interface_guid,
  PVOID ssid,
  PVOID raw_data,
  PVOID reserved
) {
  (void)ssid;
  (void)raw_data;
  if (!interface_guid || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanConnect(
  HANDLE client,
  const GUID *interface_guid,
  PVOID parameters,
  PVOID reserved
) {
  if (!interface_guid || !parameters || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  iface->state = 4;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanConnectEx(
  HANDLE client,
  const GUID *interface_guid,
  PVOID parameters,
  PVOID reserved
) {
  return WlanConnect(client, interface_guid, parameters, reserved);
}

DWORD WINAPI WlanConnectWithInput(
  HANDLE client,
  const GUID *interface_guid,
  PVOID input
) {
  return WlanConnect(client, interface_guid, input, nullptr);
}

DWORD WINAPI WlanDisconnect(
  HANDLE client,
  const GUID *interface_guid,
  PVOID reserved
) {
  if (!interface_guid || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  iface->state = 4;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanRefreshConnections(const GUID *interface_guid)
{
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanGetRadioInformation(
  HANDLE client,
  const GUID *interface_guid,
  PVOID *radio_info
) {
  if (radio_info) {
    *radio_info = nullptr;
  }

  if (!interface_guid || !radio_info) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD sw = iface->radio_sw_state;
  ReleaseSRWLockShared(&g_wlan_lock);
  PDWORD out = WlanAllocateMemory(16);
  if (!out) {
    return ERROR_OUTOFMEMORY;
  }

  out[0] = 1;
  out[1] = 0;
  out[2] = sw;
  out[3] = 1;
  *radio_info = out;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetStoredRadioState(
  HANDLE client,
  const GUID *interface_guid,
  PVOID *radio_state
) {
  if (radio_state) {
    *radio_state = nullptr;
  }

  if (!interface_guid || !radio_state) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD stored = iface->stored_radio_state;
  ReleaseSRWLockShared(&g_wlan_lock);
  PDWORD out = WlanAllocateMemory(sizeof(DWORD));
  if (!out) {
    return ERROR_OUTOFMEMORY;
  }

  *out = stored;
  *radio_state = out;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanStoreRadioStateOnEnteringAirPlaneMode(
  HANDLE client,
  const GUID *interface_guid,
  BOOL airplane_mode
) {
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  if (airplane_mode) {
    iface->stored_radio_state = iface->radio_sw_state;
    iface->radio_sw_state = 2;
  }
  else {
    iface->radio_sw_state = iface->stored_radio_state;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetMFPNegotiated(
  const GUID *interface_guid,
  PBOOL negotiated
) {
  if (!interface_guid || !negotiated) {
    return ERROR_INVALID_PARAMETER;
  }

  *negotiated = FALSE;
  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  *negotiated = iface->mfp_negotiated;
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetSupportedDeviceServices(
  HANDLE client,
  const GUID *interface_guid,
  PVOID *guid_list
) {
  if (guid_list) {
    *guid_list = nullptr;
  }

  if (!interface_guid || !guid_list) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  if (!iface) {
    return ERROR_NOT_FOUND;
  }

  PDWORD out = WlanAllocateMemory(sizeof(DWORD) * 2 + sizeof(GUID));
  if (!out) {
    return ERROR_OUTOFMEMORY;
  }

  out[0] = 0;
  out[1] = 0;
  *guid_list = out;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanDeviceServiceCommand(
  HANDLE client,
  const GUID *interface_guid,
  const GUID *service_guid,
  DWORD opcode,
  DWORD in_size,
  PVOID in_buf,
  DWORD out_size,
  PVOID out_buf,
  PDWORD bytes_returned
) {
  (void)opcode;
  (void)in_size;
  (void)in_buf;
  (void)out_size;
  (void)out_buf;
  if (bytes_returned) {
    *bytes_returned = 0;
  }

  if (!interface_guid || !service_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_NOT_FOUND : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanIhvControl(
  HANDLE client,
  const GUID *interface_guid,
  DWORD type,
  DWORD in_size,
  PVOID in_buf,
  DWORD out_size,
  PVOID out_buf,
  PDWORD bytes_returned
) {
  (void)type;
  (void)in_size;
  (void)in_buf;
  (void)out_size;
  (void)out_buf;
  if (bytes_returned) {
    *bytes_returned = 0;
  }

  if (!interface_guid || !bytes_returned) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_INVALID_STATE : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanStartAP(
  HANDLE client,
  const GUID *interface_guid,
  const WLAN_DOT11_SSID *ssid,
  DWORD channel,
  PVOID security,
  PVOID reserved
) {
  (void)security;
  if (!interface_guid || !ssid || reserved || ssid->uSSIDLength > 32) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  iface->ap_active = TRUE;
  iface->ap_ssid = *ssid;
  if (channel) {
    iface->channel = channel;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanStopAP(
  HANDLE client,
  const GUID *interface_guid,
  PVOID reserved
) {
  if (!interface_guid || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  iface->ap_active = FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanStartMovementDetector(
  const GUID *interface_guid,
  DWORD flags
) {
  (void)flags;
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  iface->movement_detector_active = TRUE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanStopMovementDetector(const GUID *interface_guid)
{
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  iface->movement_detector_active = FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetProtectedScenario(
  HANDLE client,
  const GUID *interface_guid,
  DWORD scenario,
  PVOID reserved
) {
  if (!interface_guid || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  iface->protected_scenario = scenario;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanTryUpgradeCurrentConnectionAuthCipher(
  const GUID *interface_guid,
  DWORD auth_cipher
) {
  (void)auth_cipher;
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_INVALID_STATE : ERROR_NOT_FOUND;
}

static PCWSTR find_tag_ci(PCWSTR hay, PCWSTR needle)
{
  SIZE_T nlen = (SIZE_T)lstrlenW(needle);
  for (PCWSTR p = hay; *p; p++) {
    SIZE_T i = 0;
    while (i < nlen && p[i]) {
      WCHAR a = p[i];
      WCHAR b = needle[i];
      if (a >= L'A' && a <= L'Z') {
        a = (WCHAR)(a + (L'a' - L'A'));
      }

      if (b >= L'A' && b <= L'Z') {
        b = (WCHAR)(b + (L'a' - L'A'));
      }

      if (a != b) {
        break;
      }

      i++;
    }

    if (i == nlen) {
      return p;
    }
  }

  return nullptr;
}

static int hex_nibble(WCHAR c)
{
  if (c >= L'0' && c <= L'9') {
    return c - L'0';
  }

  if (c >= L'a' && c <= L'f') {
    return c - L'a' + 10;
  }

  if (c >= L'A' && c <= L'F') {
    return c - L'A' + 10;
  }

  return -1;
}

static BOOL parse_one_ssid(PCWSTR start, PCWSTR end, WLAN_DOT11_SSID *out)
{
  memset(out, 0, sizeof(*out));
  PCWSTR hex_open = find_tag_ci(start, L"<hex>");
  if (hex_open && hex_open < end) {
    hex_open += 5;
    PCWSTR hex_close = find_tag_ci(hex_open, L"</hex>");
    if (!hex_close || hex_close > end) {
      return FALSE;
    }

    SIZE_T chars = (SIZE_T)(hex_close - hex_open);
    if ((chars & 1) || chars / 2 > 32) {
      return FALSE;
    }

    for (SIZE_T i = 0; i < chars; i += 2) {
      int hi = hex_nibble(hex_open[i]);
      int lo = hex_nibble(hex_open[i + 1]);
      if (hi < 0 || lo < 0) {
        return FALSE;
      }

      out->ucSSID[i / 2] = (UCHAR)((hi << 4) | lo);
    }

    out->uSSIDLength = (ULONG)(chars / 2);
    return TRUE;
  }

  PCWSTR name_open = find_tag_ci(start, L"<name>");
  if (name_open && name_open < end) {
    name_open += 6;
    PCWSTR name_close = find_tag_ci(name_open, L"</name>");
    if (!name_close || name_close > end) {
      return FALSE;
    }

    int wlen = (int)(name_close - name_open);
    if (wlen == 0) {
      out->uSSIDLength = 0;
      return TRUE;
    }

    int bytes = WideCharToMultiByte(
      CP_UTF8, 0, name_open, wlen, (LPSTR)out->ucSSID, 32, nullptr, nullptr
    );
    if (bytes <= 0 || bytes > 32) {
      return FALSE;
    }

    out->uSSIDLength = (ULONG)bytes;
    return TRUE;
  }

  return FALSE;
}

static BOOL extract_xml_tag_wstr(
  PCWSTR xml,
  PCWSTR open_tag,
  PCWSTR close_tag,
  PWSTR out,
  DWORD out_cap
) {
  if (!xml || !out || !out_cap) {
    return FALSE;
  }

  PCWSTR open = find_tag_ci(xml, open_tag);
  if (!open) {
    return FALSE;
  }

  open += lstrlenW(open_tag);
  PCWSTR close = find_tag_ci(open, close_tag);
  if (!close || close <= open) {
    return FALSE;
  }

  DWORD len = (DWORD)(close - open);
  if (len >= out_cap) {
    len = out_cap - 1u;
  }

  memcpy(out, open, (SIZE_T)len * sizeof(WCHAR));
  out[len] = 0;
  return TRUE;
}

DWORD WINAPI WlanGetProfileSsidList(PCWSTR profile_xml, PVOID *ssid_list)
{
  if (!profile_xml || !ssid_list) {
    return ERROR_INVALID_PARAMETER;
  }

  *ssid_list = nullptr;

  WLAN_DOT11_SSID found[32];
  ULONG count = 0;
  PCWSTR p = profile_xml;
  while (count < 32) {
    PCWSTR open = find_tag_ci(p, L"<ssid>");
    if (!open) {
      break;
    }

    open += 6;
    PCWSTR close = find_tag_ci(open, L"</ssid>");
    if (!close) {
      return ERROR_INVALID_DATA;
    }

    if (parse_one_ssid(open, close, &found[count])) {
      count++;
    }

    p = close + 7;
  }

  if (!count) {
    return ERROR_INVALID_DATA;
  }

  DWORD bytes = 12u + count * (DWORD)sizeof(WLAN_DOT11_SSID);
  WLAN_SSID_LIST *list = WlanAllocateMemory(bytes);
  if (!list) {
    return ERROR_OUTOFMEMORY;
  }

  list->ulVersion = 1;
  list->ulTotalNumberOfEntries = count;
  list->ulNumberOfEntries = count;
  for (ULONG i = 0; i < count; i++) {
    list->Ssid[i] = found[i];
  }

  *ssid_list = list;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanUtf8SsidToDisplayName(
  const WLAN_DOT11_SSID *ssid,
  DWORD flags,
  PWSTR display_name,
  PDWORD display_name_len
) {
  (void)flags;
  if (!ssid || !display_name_len) {
    return ERROR_INVALID_PARAMETER;
  }

  if (!display_name && *display_name_len != 0) {
    return ERROR_INVALID_PARAMETER;
  }

  if (ssid->uSSIDLength > 32) {
    return ERROR_INVALID_PARAMETER;
  }

  if (ssid->uSSIDLength == 0) {
    DWORD need = 1;
    if (*display_name_len < need) {
      *display_name_len = need;
      return ERROR_INSUFFICIENT_BUFFER;
    }

    display_name[0] = 0;
    *display_name_len = need;
    return ERROR_SUCCESS;
  }

  UINT cp = CP_UTF8;
  DWORD mb_flags = MB_ERR_INVALID_CHARS;
  int chars = MultiByteToWideChar(
    cp, mb_flags, (LPCSTR)ssid->ucSSID, (int)ssid->uSSIDLength, nullptr, 0
  );
  if (chars <= 0) {
    cp = CP_ACP;
    mb_flags = 0;
    chars = MultiByteToWideChar(
      cp, mb_flags, (LPCSTR)ssid->ucSSID, (int)ssid->uSSIDLength, nullptr, 0
    );
    if (chars <= 0) {
      return ERROR_INVALID_PARAMETER;
    }
  }

  DWORD need = (DWORD)chars + 1;
  if (*display_name_len < need) {
    *display_name_len = need;
    return ERROR_INSUFFICIENT_BUFFER;
  }

  MultiByteToWideChar(
    cp, mb_flags, (LPCSTR)ssid->ucSSID, (int)ssid->uSSIDLength,
    display_name, chars
  );
  display_name[chars] = 0;
  *display_name_len = need;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetProfileList(
  HANDLE client,
  const GUID *interface_guid,
  PVOID reserved,
  PVOID *list
) {
  if (list) {
    *list = nullptr;
  }

  if (!interface_guid || reserved || !list) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD count = iface->profile_count;
  DWORD alloc_items = count ? count : 1u;
  DWORD bytes = (DWORD)(sizeof(WLAN_PROFILE_INFO_LIST_) +
                        (alloc_items - 1u) * sizeof(WLAN_PROFILE_INFO_));
  WLAN_PROFILE_INFO_LIST_ *out = WlanAllocateMemory(bytes);
  if (!out) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  out->dwNumberOfItems = count;
  out->dwIndex = 0;
  for (DWORD i = 0; i < count && i < WLAN_MAX_PROFILES; i++) {
    memcpy(
      out->ProfileInfo[i].strProfileName,
      iface->profiles[i].name,
      sizeof(iface->profiles[i].name)
    );
    out->ProfileInfo[i].dwFlags = iface->profiles[i].flags;
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  *list = out;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetProfile(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR name,
  PVOID reserved,
  PWSTR *xml,
  PDWORD flags,
  PDWORD access
) {
  if (xml) {
    *xml = nullptr;
  }

  if (!interface_guid || !name || reserved || !xml) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, name, nullptr);
  if (!prof) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  PWSTR dup = wlan_dup_wstr(prof->xml ? prof->xml : L"");
  if (!dup) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  if (flags) {
    *flags = prof->flags;
  }

  if (access) {
    *access = 0x70001u;
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  *xml = dup;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetProfile(
  HANDLE client,
  const GUID *interface_guid,
  DWORD flags,
  PCWSTR xml,
  PCWSTR security,
  BOOL overwrite,
  PVOID reserved,
  PDWORD reason
) {
  if (reason) {
    *reason = 0;
  }

  if (!interface_guid || !xml || reserved || !reason) {
    return ERROR_INVALID_PARAMETER;
  }

  WCHAR name_buf[256];
  if (!extract_xml_tag_wstr(xml, L"<name>", L"</name>", name_buf, 256)) {
    *reason = 0x80001u;
    return ERROR_BAD_PROFILE;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *existing = find_profile_locked(iface, name_buf, nullptr);
  if (existing && !overwrite) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_ALREADY_EXISTS;
  }

  WLAN_PROFILE_ENTRY *target = existing;
  if (!target) {
    if (iface->profile_count >= WLAN_MAX_PROFILES) {
      ReleaseSRWLockExclusive(&g_wlan_lock);
      return ERROR_NO_SYSTEM_RESOURCES;
    }

    target = &iface->profiles[iface->profile_count];
    memset(target, 0, sizeof(*target));
  }

  PWSTR dup_xml = wlan_dup_wstr(xml);
  PWSTR dup_sddl = security ? wlan_dup_wstr(security) : nullptr;
  if (!dup_xml || (security && !dup_sddl)) {
    WlanFreeMemory(dup_xml);
    WlanFreeMemory(dup_sddl);
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  WlanFreeMemory(target->xml);
  WlanFreeMemory(target->sddl);
  target->in_use = TRUE;
  target->temporary = FALSE;
  target->flags = flags;
  target->xml = dup_xml;
  target->sddl = dup_sddl;
  memcpy(target->name, name_buf, sizeof(name_buf));
  if (!existing) {
    iface->profile_count++;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanDeleteProfile(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR name,
  PVOID reserved
) {
  if (!interface_guid || !name || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD idx = 0;
  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, name, &idx);
  if (!prof) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  free_profile_entry(prof);
  for (DWORD i = idx; i + 1u < iface->profile_count; i++) {
    iface->profiles[i] = iface->profiles[i + 1u];
  }

  if (iface->profile_count > 0) {
    iface->profile_count--;
    memset(&iface->profiles[iface->profile_count], 0,
           sizeof(WLAN_PROFILE_ENTRY));
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanRenameProfile(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR old_name,
  PCWSTR new_name,
  PVOID reserved
) {
  if (!interface_guid || !old_name || !new_name || !*new_name || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  if (lstrlenW(new_name) >= 256) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, old_name, nullptr);
  if (!prof) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  if (find_profile_locked(iface, new_name, nullptr)) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_ALREADY_EXISTS;
  }

  DWORD len = (DWORD)lstrlenW(new_name);
  memset(prof->name, 0, sizeof(prof->name));
  memcpy(prof->name, new_name, (SIZE_T)(len + 1u) * sizeof(WCHAR));
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSaveTemporaryProfile(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  PCWSTR all_user_security,
  DWORD flags,
  BOOL overwrite,
  PVOID reserved
) {
  if (!interface_guid || !profile_name || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, profile_name, nullptr);
  if (!prof) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  if (!prof->temporary && !overwrite) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_ALREADY_EXISTS;
  }

  if (all_user_security) {
    PWSTR dup = wlan_dup_wstr(all_user_security);
    if (!dup) {
      ReleaseSRWLockExclusive(&g_wlan_lock);
      return ERROR_OUTOFMEMORY;
    }

    WlanFreeMemory(prof->sddl);
    prof->sddl = dup;
  }

  prof->temporary = FALSE;
  prof->flags = flags;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetProfileList(
  HANDLE client,
  const GUID *interface_guid,
  DWORD items,
  PCWSTR *profile_names,
  PVOID reserved
) {
  if (!interface_guid || !profile_names || !items || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD next_pos = 0;
  for (DWORD i = 0; i < items && next_pos < iface->profile_count; i++) {
    if (!profile_names[i]) {
      continue;
    }

    DWORD found = 0;
    if (find_profile_locked(iface, profile_names[i], &found) &&
        found >= next_pos) {
      if (found != next_pos) {
        WLAN_PROFILE_ENTRY tmp = iface->profiles[found];
        for (DWORD j = found; j > next_pos; j--) {
          iface->profiles[j] = iface->profiles[j - 1u];
        }

        iface->profiles[next_pos] = tmp;
      }

      next_pos++;
    }
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetProfileListForOffload(
  HANDLE client,
  const GUID *interface_guid,
  DWORD items,
  PCWSTR *profile_names
) {
  return WlanSetProfileList(
    client, interface_guid, items, profile_names, nullptr
  );
}

DWORD WINAPI WlanSetProfilePosition(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  DWORD position,
  PVOID reserved
) {
  if (!interface_guid || !profile_name || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD idx = 0;
  if (!find_profile_locked(iface, profile_name, &idx)) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  if (position >= iface->profile_count) {
    position = iface->profile_count - 1u;
  }

  if (idx != position) {
    WLAN_PROFILE_ENTRY moved = iface->profiles[idx];
    if (idx < position) {
      for (DWORD i = idx; i < position; i++) {
        iface->profiles[i] = iface->profiles[i + 1u];
      }
    }
    else {
      for (DWORD i = idx; i > position; i--) {
        iface->profiles[i] = iface->profiles[i - 1u];
      }
    }

    iface->profiles[position] = moved;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetProfileIndex(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name
) {
  if (!client || !interface_guid || !profile_name) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD idx = 0;
  if (!find_profile_locked(iface, profile_name, &idx)) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  return idx;
}

DWORD WINAPI WlanGetProfileCustomUserData(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  PVOID reserved,
  PDWORD data_size,
  PBYTE *data
) {
  if (data_size) {
    *data_size = 0;
  }

  if (data) {
    *data = nullptr;
  }

  if (!interface_guid || !profile_name || reserved || !data_size || !data) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, profile_name, nullptr);
  if (!prof || !prof->custom_data || !prof->custom_data_size) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  PBYTE copy = WlanAllocateMemory(prof->custom_data_size);
  if (!copy) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  memcpy(copy, prof->custom_data, prof->custom_data_size);
  *data_size = prof->custom_data_size;
  *data = copy;
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetProfileCustomUserData(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  DWORD data_size,
  const BYTE *data,
  PVOID reserved
) {
  if (!interface_guid || !profile_name || reserved || (data_size && !data)) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, profile_name, nullptr);
  if (!prof) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  PBYTE copy = nullptr;
  if (data_size) {
    copy = WlanAllocateMemory(data_size);
    if (!copy) {
      ReleaseSRWLockExclusive(&g_wlan_lock);
      return ERROR_OUTOFMEMORY;
    }

    memcpy(copy, data, data_size);
  }

  WlanFreeMemory(prof->custom_data);
  prof->custom_data = copy;
  prof->custom_data_size = data_size;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetProfileEapUserData(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  WLAN_EAP_METHOD_TYPE eap_type,
  DWORD flags,
  DWORD data_size,
  const BYTE *data,
  PVOID reserved
) {
  (void)flags;
  if (!interface_guid || !profile_name || reserved || (data_size && !data)) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, profile_name, nullptr);
  if (!prof) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  PBYTE copy = nullptr;
  if (data_size) {
    copy = WlanAllocateMemory(data_size);
    if (!copy) {
      ReleaseSRWLockExclusive(&g_wlan_lock);
      return ERROR_OUTOFMEMORY;
    }

    memcpy(copy, data, data_size);
  }

  WlanFreeMemory(prof->eap_data);
  prof->eap_type = eap_type;
  prof->eap_data = copy;
  prof->eap_data_size = data_size;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetProfileEapXmlUserData(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  DWORD flags,
  PCWSTR eap_xml,
  PVOID reserved
) {
  (void)flags;
  if (!interface_guid || !profile_name || !eap_xml || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, profile_name, nullptr);
  if (!prof) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  PWSTR dup = wlan_dup_wstr(eap_xml);
  if (!dup) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  WlanFreeMemory(prof->eap_xml);
  prof->eap_xml = dup;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetProfileEapUserDataInfo(
  const GUID *interface_guid,
  PCWSTR profile_name,
  DWORD flags,
  PBOOL has_eap_data
) {
  (void)flags;
  if (!interface_guid || !profile_name || !has_eap_data) {
    return ERROR_INVALID_PARAMETER;
  }

  *has_eap_data = FALSE;
  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, profile_name, nullptr);
  if (!prof) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  *has_eap_data = (prof->eap_data_size > 0 || prof->eap_xml != nullptr);
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetProfileKeyInfo(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  PVOID reserved,
  PDWORD key_type,
  PVOID *key_info
) {
  if (key_info) {
    *key_info = nullptr;
  }

  if (key_type) {
    *key_type = 0;
  }

  if (!interface_guid || !profile_name || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, profile_name, nullptr);
  ReleaseSRWLockShared(&g_wlan_lock);
  return prof ? ERROR_NOT_SUPPORTED : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanGetProfileMetadata(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  PVOID reserved,
  PDWORD data_size,
  PBYTE *data
) {
  if (data_size) {
    *data_size = 0;
  }

  if (data) {
    *data = nullptr;
  }

  if (!interface_guid || !profile_name || reserved || !data_size || !data) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, profile_name, nullptr);
  if (!prof || !prof->metadata || !prof->metadata_size) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  PBYTE copy = WlanAllocateMemory(prof->metadata_size);
  if (!copy) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  memcpy(copy, prof->metadata, prof->metadata_size);
  *data_size = prof->metadata_size;
  *data = copy;
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetProfileMetadataWithProfileGuid(
  HANDLE client,
  const GUID *interface_guid,
  const GUID *profile_guid,
  PVOID reserved,
  PDWORD data_size,
  PBYTE *data
) {
  if (data_size) {
    *data_size = 0;
  }

  if (data) {
    *data = nullptr;
  }

  if (!interface_guid || !profile_guid || reserved || !data_size || !data) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = nullptr;
  for (DWORD i = 0; i < iface->profile_count; i++) {
    if (iface->profiles[i].in_use &&
        guid_eq(&iface->profiles[i].profile_guid, profile_guid)) {
      prof = &iface->profiles[i];
      break;
    }
  }

  if (!prof || !prof->metadata || !prof->metadata_size) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  PBYTE copy = WlanAllocateMemory(prof->metadata_size);
  if (!copy) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  memcpy(copy, prof->metadata, prof->metadata_size);
  *data_size = prof->metadata_size;
  *data = copy;
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetProfileMetadata(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  DWORD data_size,
  const BYTE *data,
  PVOID reserved
) {
  if (!interface_guid || !profile_name || reserved || (data_size && !data)) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, profile_name, nullptr);
  if (!prof) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  PBYTE copy = nullptr;
  if (data_size) {
    copy = WlanAllocateMemory(data_size);
    if (!copy) {
      ReleaseSRWLockExclusive(&g_wlan_lock);
      return ERROR_OUTOFMEMORY;
    }

    memcpy(copy, data, data_size);
  }

  WlanFreeMemory(prof->metadata);
  prof->metadata = copy;
  prof->metadata_size = data_size;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

static void append_wstr(PWSTR dst, DWORD cap, DWORD *pos, PCWSTR src)
{
  if (!src) {
    return;
  }

  while (*src && *pos + 1u < cap) {
    dst[(*pos)++] = *src++;
  }

  dst[*pos] = 0;
}

static PCWSTR auth_enum_to_xml(DWORD auth)
{
  switch (auth) {
    case 1:
      return L"open";
    case 2:
      return L"shared";
    case 3:
      return L"WPA";
    case 4:
      return L"WPAPSK";
    case 6:
      return L"WPA2";
    case 7:
      return L"WPA2PSK";
    case 8:
      return L"WPA3";
    case 9:
      return L"WPA3SAE";
    case 10:
      return L"OWE";
    default:
      return L"open";
  }
}

static PCWSTR cipher_enum_to_xml(DWORD cipher)
{
  switch (cipher) {
    case 0:
      return L"none";
    case 1:
    case 5:
    case 0x101:
      return L"WEP";
    case 2:
      return L"TKIP";
    case 4:
      return L"AES";
    case 8:
    case 9:
      return L"GCMP256";
    default:
      return L"none";
  }
}

static DWORD xml_to_auth_enum(PCWSTR s)
{
  if (wstr_eq_ci(s, L"open")) {
    return 1;
  }

  if (wstr_eq_ci(s, L"shared")) {
    return 2;
  }

  if (wstr_eq_ci(s, L"WPA")) {
    return 3;
  }

  if (wstr_eq_ci(s, L"WPAPSK")) {
    return 4;
  }

  if (wstr_eq_ci(s, L"WPA2")) {
    return 6;
  }

  if (wstr_eq_ci(s, L"WPA2PSK")) {
    return 7;
  }

  if (wstr_eq_ci(s, L"WPA3")) {
    return 8;
  }

  if (wstr_eq_ci(s, L"WPA3SAE")) {
    return 9;
  }

  if (wstr_eq_ci(s, L"OWE")) {
    return 10;
  }

  return 1;
}

static DWORD xml_to_cipher_enum(PCWSTR s)
{
  if (wstr_eq_ci(s, L"none")) {
    return 0;
  }

  if (wstr_eq_ci(s, L"WEP")) {
    return 0x101;
  }

  if (wstr_eq_ci(s, L"TKIP")) {
    return 2;
  }

  if (wstr_eq_ci(s, L"AES")) {
    return 4;
  }

  if (wstr_eq_ci(s, L"GCMP256")) {
    return 9;
  }

  return 0;
}

DWORD WINAPI WlanGenerateProfileXmlBasicSettingsWithTransitionMode(
  const WLAN_DOT11_SSID *ssid,
  DWORD bss_type,
  DWORD auth_algo,
  DWORD cipher_algo,
  PCWSTR key_material,
  BOOL auto_connect,
  BOOL non_broadcast,
  BOOL transition_mode,
  DWORD flags,
  PWSTR *out_xml,
  PDWORD reason_code
) {
  (void)flags;
  if (out_xml) {
    *out_xml = nullptr;
  }

  if (reason_code) {
    *reason_code = 0;
  }

  if (!ssid || !out_xml || ssid->uSSIDLength == 0 || ssid->uSSIDLength > 32) {
    return ERROR_INVALID_PARAMETER;
  }

  WCHAR name_buf[64];
  DWORD name_len = 64;
  DWORD name_err = WlanUtf8SsidToDisplayName(ssid, 0, name_buf, &name_len);
  if (name_err != ERROR_SUCCESS) {
    return ERROR_INVALID_PARAMETER;
  }

  WCHAR hex_buf[65];
  static const WCHAR k_hex[] = L"0123456789ABCDEF";
  for (ULONG i = 0; i < ssid->uSSIDLength; i++) {
    hex_buf[i * 2] = k_hex[(ssid->ucSSID[i] >> 4) & 0xFu];
    hex_buf[i * 2 + 1] = k_hex[ssid->ucSSID[i] & 0xFu];
  }

  hex_buf[ssid->uSSIDLength * 2] = 0;

  WCHAR scratch[1024];
  DWORD pos = 0;
  scratch[0] = 0;
  append_wstr(scratch, 1024, &pos,
              L"<?xml version=\"1.0\"?><WLANProfile "
              L"xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\">"
              L"<name>");
  append_wstr(scratch, 1024, &pos, name_buf);
  append_wstr(scratch, 1024, &pos, L"</name><SSIDConfig><SSID><hex>");
  append_wstr(scratch, 1024, &pos, hex_buf);
  append_wstr(scratch, 1024, &pos, L"</hex><name>");
  append_wstr(scratch, 1024, &pos, name_buf);
  append_wstr(scratch, 1024, &pos, L"</name></SSID>");
  if (non_broadcast) {
    append_wstr(scratch, 1024, &pos, L"<nonBroadcast>true</nonBroadcast>");
  }

  append_wstr(scratch, 1024, &pos, L"</SSIDConfig><connectionType>");
  append_wstr(scratch, 1024, &pos, (bss_type == 2) ? L"IBSS" : L"ESS");
  append_wstr(scratch, 1024, &pos, L"</connectionType><connectionMode>");
  append_wstr(scratch, 1024, &pos, auto_connect ? L"auto" : L"manual");
  append_wstr(scratch, 1024, &pos,
              L"</connectionMode><MSM><security><authEncryption>"
              L"<authentication>");
  append_wstr(scratch, 1024, &pos, auth_enum_to_xml(auth_algo));
  append_wstr(scratch, 1024, &pos, L"</authentication><encryption>");
  append_wstr(scratch, 1024, &pos, cipher_enum_to_xml(cipher_algo));
  append_wstr(scratch, 1024, &pos, L"</encryption><useOneX>false</useOneX>");
  if (transition_mode) {
    append_wstr(scratch, 1024, &pos,
                L"<transitionMode>true</transitionMode>");
  }

  append_wstr(scratch, 1024, &pos, L"</authEncryption>");
  if (key_material && *key_material) {
    append_wstr(scratch, 1024, &pos,
                L"<sharedKey><keyType>passPhrase</keyType>"
                L"<protected>false</protected><keyMaterial>");
    append_wstr(scratch, 1024, &pos, key_material);
    append_wstr(scratch, 1024, &pos, L"</keyMaterial></sharedKey>");
  }

  append_wstr(scratch, 1024, &pos, L"</security></MSM></WLANProfile>");

  PWSTR result = wlan_dup_wstr(scratch);
  if (!result) {
    return ERROR_OUTOFMEMORY;
  }

  *out_xml = result;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGenerateProfileXmlBasicSettings(
  const WLAN_DOT11_SSID *ssid,
  DWORD bss_type,
  DWORD auth_algo,
  DWORD cipher_algo,
  PCWSTR key_material,
  BOOL auto_connect,
  BOOL non_broadcast,
  DWORD flags,
  PWSTR *out_xml,
  PDWORD reason_code
) {
  return WlanGenerateProfileXmlBasicSettingsWithTransitionMode(
    ssid, bss_type, auth_algo, cipher_algo, key_material,
    auto_connect, non_broadcast, FALSE, flags, out_xml, reason_code
  );
}

DWORD WINAPI WlanParseProfileXmlBasicSettings(
  PCWSTR profile_xml,
  WLAN_DOT11_SSID *out_ssid,
  PDWORD out_bss_type,
  PDWORD out_auth,
  PDWORD out_cipher,
  PWSTR *out_key,
  PBOOL out_auto_connect,
  PBOOL out_non_broadcast,
  PDWORD out_flags,
  PDWORD reason_code
) {
  if (out_key) {
    *out_key = nullptr;
  }

  if (reason_code) {
    *reason_code = 0;
  }

  if (!profile_xml) {
    return ERROR_INVALID_PARAMETER;
  }

  if (out_ssid) {
    PCWSTR s_open = find_tag_ci(profile_xml, L"<ssid>");
    PCWSTR s_close = s_open ? find_tag_ci(s_open + 6, L"</ssid>") : nullptr;
    if (!s_open || !s_close || !parse_one_ssid(s_open + 6, s_close, out_ssid)) {
      if (reason_code) {
        *reason_code = 0x80001u;
      }

      return ERROR_BAD_PROFILE;
    }
  }

  WCHAR tag_buf[128];
  if (out_bss_type) {
    if (extract_xml_tag_wstr(
          profile_xml, L"<connectionType>", L"</connectionType>", tag_buf, 128
        ) && wstr_eq_ci(tag_buf, L"IBSS")) {
      *out_bss_type = 2;
    }
    else {
      *out_bss_type = 1;
    }
  }

  if (out_auth) {
    if (extract_xml_tag_wstr(
          profile_xml, L"<authentication>", L"</authentication>", tag_buf, 128
        )) {
      *out_auth = xml_to_auth_enum(tag_buf);
    }
    else {
      *out_auth = 1;
    }
  }

  if (out_cipher) {
    if (extract_xml_tag_wstr(
          profile_xml, L"<encryption>", L"</encryption>", tag_buf, 128
        )) {
      *out_cipher = xml_to_cipher_enum(tag_buf);
    }
    else {
      *out_cipher = 0;
    }
  }

  if (out_key &&
      extract_xml_tag_wstr(
        profile_xml, L"<keyMaterial>", L"</keyMaterial>", tag_buf, 128
      )) {
    *out_key = wlan_dup_wstr(tag_buf);
  }

  if (out_auto_connect) {
    *out_auto_connect = (extract_xml_tag_wstr(
      profile_xml, L"<connectionMode>", L"</connectionMode>", tag_buf, 128
    ) && wstr_eq_ci(tag_buf, L"auto"));
  }

  if (out_non_broadcast) {
    *out_non_broadcast = (extract_xml_tag_wstr(
      profile_xml, L"<nonBroadcast>", L"</nonBroadcast>", tag_buf, 128
    ) && wstr_eq_ci(tag_buf, L"true"));
  }

  if (out_flags) {
    *out_flags = 0;
  }

  return ERROR_SUCCESS;
}

DWORD WINAPI WlanUpdateBasicProfileSecurity(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  DWORD auth_algo,
  DWORD cipher_algo,
  PVOID reserved
) {
  (void)auth_algo;
  (void)cipher_algo;
  if (!interface_guid || !profile_name || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, profile_name, nullptr);
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return prof ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanUpdateProfileWithAuthCipher(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  DWORD auth_algo,
  DWORD cipher_algo,
  DWORD flags,
  PVOID reserved
) {
  (void)flags;
  return WlanUpdateBasicProfileSecurity(
    client, interface_guid, profile_name, auth_algo, cipher_algo, reserved
  );
}

DWORD WINAPI WlanQueryCreateAllUserProfileRestricted(
  PBOOL restricted,
  PVOID reserved
) {
  if (!restricted || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  *restricted = g_all_user_profile_restricted;
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetAllUserProfileRestricted(BOOL restricted)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  g_all_user_profile_restricted = restricted ? TRUE : FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

typedef struct _WP_PROFILE_BLOB {
  DWORD version;
  DWORD flags;
  WCHAR name[256];
  WLAN_DOT11_SSID ssid;
  DWORD bss_type;
  DWORD auth_algo;
  DWORD cipher_algo;
  PWSTR xml;
} WP_PROFILE_BLOB;

DWORD WINAPI WpDuplicateProfile(
  const VOID *src_profile,
  PVOID *dst_profile
) {
  if (dst_profile) {
    *dst_profile = nullptr;
  }

  if (!src_profile || !dst_profile) {
    return ERROR_INVALID_PARAMETER;
  }

  const WP_PROFILE_BLOB *src = (const WP_PROFILE_BLOB *)src_profile;
  WP_PROFILE_BLOB *dst = WpAllocMemory(sizeof(WP_PROFILE_BLOB));
  if (!dst) {
    return ERROR_OUTOFMEMORY;
  }

  *dst = *src;
  if (src->xml) {
    dst->xml = wlan_dup_wstr(src->xml);
    if (!dst->xml) {
      WpFreeMemory(dst);
      return ERROR_OUTOFMEMORY;
    }
  }

  *dst_profile = dst;
  return ERROR_SUCCESS;
}

VOID WINAPI WpFreeProfile(PVOID profile)
{
  if (!profile) {
    return;
  }

  WP_PROFILE_BLOB *p = (WP_PROFILE_BLOB *)profile;
  WlanFreeMemory(p->xml);
  WpFreeMemory(p);
}

DWORD WINAPI WpGenerateProfileXml(const VOID *profile, PWSTR *out_xml)
{
  if (out_xml) {
    *out_xml = nullptr;
  }

  if (!profile || !out_xml) {
    return ERROR_INVALID_PARAMETER;
  }

  const WP_PROFILE_BLOB *p = (const WP_PROFILE_BLOB *)profile;
  if (p->xml) {
    *out_xml = wlan_dup_wstr(p->xml);
    return *out_xml ? ERROR_SUCCESS : ERROR_OUTOFMEMORY;
  }

  DWORD reason = 0;
  return WlanGenerateProfileXmlBasicSettings(
    &p->ssid, p->bss_type ? p->bss_type : 1u,
    p->auth_algo ? p->auth_algo : 1u, p->cipher_algo,
    nullptr, TRUE, FALSE, 0, out_xml, &reason
  );
}

DWORD WINAPI WpParseProfileXml(
  PCWSTR xml,
  PVOID *out_profile,
  PDWORD reason_code,
  DWORD flags
) {
  (void)flags;
  if (out_profile) {
    *out_profile = nullptr;
  }

  if (reason_code) {
    *reason_code = 0;
  }

  if (!xml || !out_profile) {
    return ERROR_INVALID_PARAMETER;
  }

  WP_PROFILE_BLOB *p = WpAllocMemory(sizeof(WP_PROFILE_BLOB));
  if (!p) {
    return ERROR_OUTOFMEMORY;
  }

  p->version = 1;
  extract_xml_tag_wstr(xml, L"<name>", L"</name>", p->name, 256);
  DWORD err = WlanParseProfileXmlBasicSettings(
    xml, &p->ssid, &p->bss_type, &p->auth_algo, &p->cipher_algo,
    nullptr, nullptr, nullptr, nullptr, reason_code
  );
  if (err != ERROR_SUCCESS) {
    WpFreeProfile(p);
    return err;
  }

  p->xml = wlan_dup_wstr(xml);
  if (!p->xml) {
    WpFreeProfile(p);
    return ERROR_OUTOFMEMORY;
  }

  *out_profile = p;
  return ERROR_SUCCESS;
}

DWORD WINAPI WpValidateProfile(const VOID *profile, PDWORD reason_code)
{
  if (reason_code) {
    *reason_code = 0;
  }

  if (!profile) {
    return ERROR_INVALID_PARAMETER;
  }

  const WP_PROFILE_BLOB *p = (const WP_PROFILE_BLOB *)profile;
  if (p->ssid.uSSIDLength == 0 || p->ssid.uSSIDLength > 32) {
    if (reason_code) {
      *reason_code = 0x80001u;
    }

    return ERROR_BAD_PROFILE;
  }

  return ERROR_SUCCESS;
}

DWORD WINAPI WpLoadProfile(
  PCWSTR file_path,
  PVOID *out_profile,
  PDWORD reason_code,
  DWORD flags,
  PVOID reserved
) {
  (void)flags;
  (void)reserved;
  if (out_profile) {
    *out_profile = nullptr;
  }

  if (reason_code) {
    *reason_code = 0;
  }

  if (!file_path || !out_profile) {
    return ERROR_INVALID_PARAMETER;
  }

  HANDLE fh = CreateFileW(
    file_path, GENERIC_READ, FILE_SHARE_READ, nullptr,
    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr
  );
  if (fh == INVALID_HANDLE_VALUE) {
    return GetLastError();
  }

  DWORD fsize = GetFileSize(fh, nullptr);
  if (fsize == INVALID_FILE_SIZE || fsize == 0 || fsize > 65536) {
    CloseHandle(fh);
    return ERROR_BAD_PROFILE;
  }

  PBYTE raw = WlanAllocateMemory(fsize + 4u);
  if (!raw) {
    CloseHandle(fh);
    return ERROR_OUTOFMEMORY;
  }

  DWORD got = 0;
  BOOL ok = ReadFile(fh, raw, fsize, &got, nullptr);
  CloseHandle(fh);
  if (!ok || got == 0) {
    WlanFreeMemory(raw);
    return ERROR_BAD_PROFILE;
  }

  PWSTR xml_w = nullptr;
  if (got >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
    xml_w = wlan_dup_wstr((PCWSTR)(raw + 2));
  }
  else {
    int wlen = MultiByteToWideChar(
      CP_UTF8, 0, (LPCSTR)raw, (int)got, nullptr, 0
    );
    if (wlen > 0) {
      xml_w = WlanAllocateMemory((DWORD)(wlen + 1) * (DWORD)sizeof(WCHAR));
      if (xml_w) {
        MultiByteToWideChar(CP_UTF8, 0, (LPCSTR)raw, (int)got, xml_w, wlen);
        xml_w[wlen] = 0;
      }
    }
  }

  WlanFreeMemory(raw);
  if (!xml_w) {
    return ERROR_BAD_PROFILE;
  }

  DWORD err = WpParseProfileXml(xml_w, out_profile, reason_code, 0);
  WlanFreeMemory(xml_w);
  return err;
}

DWORD WINAPI WpSaveProfile(PCWSTR file_path, const VOID *profile)
{
  if (!file_path || !profile) {
    return ERROR_INVALID_PARAMETER;
  }

  PWSTR xml = nullptr;
  DWORD err = WpGenerateProfileXml(profile, &xml);
  if (err != ERROR_SUCCESS) {
    return err;
  }

  int ulen = WideCharToMultiByte(
    CP_UTF8, 0, xml, -1, nullptr, 0, nullptr, nullptr
  );
  if (ulen <= 1) {
    WlanFreeMemory(xml);
    return ERROR_INVALID_DATA;
  }

  PBYTE utf8 = WlanAllocateMemory((DWORD)ulen);
  if (!utf8) {
    WlanFreeMemory(xml);
    return ERROR_OUTOFMEMORY;
  }

  WideCharToMultiByte(CP_UTF8, 0, xml, -1, (LPSTR)utf8, ulen, nullptr, nullptr);
  WlanFreeMemory(xml);

  HANDLE fh = CreateFileW(
    file_path, GENERIC_WRITE, 0, nullptr,
    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr
  );
  if (fh == INVALID_HANDLE_VALUE) {
    DWORD le = GetLastError();
    WlanFreeMemory(utf8);
    return le;
  }

  DWORD written = 0;
  BOOL ok = WriteFile(fh, utf8, (DWORD)(ulen - 1), &written, nullptr);
  DWORD le = ok ? ERROR_SUCCESS : GetLastError();
  CloseHandle(fh);
  WlanFreeMemory(utf8);
  return le;
}

static void hash_to_guid(const BYTE *a, DWORD alen, const BYTE *b, DWORD blen,
                         DWORD tag, GUID *out)
{
  ULONGLONG h1 = 0xCBF29CE484222325ULL ^ (ULONGLONG)tag;
  ULONGLONG h2 = 0x84222325CBF29CE4ULL ^ ((ULONGLONG)tag << 32);
  for (DWORD i = 0; i < alen; i++) {
    h1 ^= a[i];
    h1 *= 0x100000001B3ULL;
    h2 ^= (ULONGLONG)a[i] + (ULONGLONG)i;
    h2 *= 0x100000001B3ULL;
  }

  for (DWORD i = 0; i < blen; i++) {
    h1 ^= b[i];
    h1 *= 0x100000001B3ULL;
    h2 ^= (ULONGLONG)b[i] + (ULONGLONG)i * 131ULL;
    h2 *= 0x100000001B3ULL;
  }

  BYTE raw[16];
  memcpy(raw, &h1, 8);
  memcpy(raw + 8, &h2, 8);
  raw[6] = (BYTE)((raw[6] & 0x0Fu) | 0x50u);
  raw[8] = (BYTE)((raw[8] & 0x3Fu) | 0x80u);
  memcpy(out, raw, sizeof(GUID));
}

DWORD WINAPI AcmGenerateConnectionId(
  const GUID *interface_guid,
  const WLAN_DOT11_SSID *ssid,
  GUID *connection_id
) {
  if (!interface_guid || !ssid || !connection_id || ssid->uSSIDLength > 32) {
    return ERROR_INVALID_PARAMETER;
  }

  hash_to_guid(
    (const BYTE *)interface_guid, sizeof(GUID),
    ssid->ucSSID, ssid->uSSIDLength, 0x434F4E4Eu, connection_id
  );
  return ERROR_SUCCESS;
}

DWORD WINAPI AcmGenerateConnectionIdForNotification(
  const GUID *interface_guid,
  const WLAN_DOT11_SSID *ssid,
  GUID *connection_id
) {
  return AcmGenerateConnectionId(interface_guid, ssid, connection_id);
}

DWORD WINAPI AcmGenerateNetworkId(
  const WLAN_DOT11_SSID *ssid,
  const GUID *salt_or_guid,
  GUID *network_id
) {
  if (!ssid || !salt_or_guid || !network_id || ssid->uSSIDLength > 32) {
    return ERROR_INVALID_PARAMETER;
  }

  hash_to_guid(
    ssid->ucSSID, ssid->uSSIDLength,
    (const BYTE *)salt_or_guid, sizeof(GUID), 0x4E455457u, network_id
  );
  return ERROR_SUCCESS;
}

DWORD WINAPI ConvertFrequencyToBandChannel(
  ULONG freq_khz,
  PULONG out_band,
  PULONG out_channel
) {
  ULONG band = 0;
  ULONG ch = 0;
  if (freq_khz <= 200u) {
    band = 0;
    ch = freq_khz;
  }
  else if (freq_khz >= 2412000u && freq_khz <= 2472000u) {
    band = 1;
    ch = (freq_khz - 2412000u) / 5000u + 1u;
  }
  else if (freq_khz == 2484000u) {
    band = 1;
    ch = 14u;
  }
  else if (freq_khz >= 5000000u && freq_khz <= 5939999u) {
    band = 2;
    ch = (freq_khz - 5000000u) / 5000u;
  }
  else if (freq_khz >= 5955000u && freq_khz <= 7115000u) {
    band = 5;
    ch = (freq_khz - 5950000u) / 5000u;
  }
  else if (freq_khz >= 57240000u && freq_khz <= 66960000u) {
    band = 3;
    ch = (freq_khz - 57240000u) / 2160000u + 1u;
  }
  else {
    return ERROR_INVALID_DATA;
  }

  if (out_channel) {
    *out_channel = ch;
  }

  if (out_band) {
    *out_band = band;
  }

  return ERROR_SUCCESS;
}

DWORD WINAPI ConvertPassPhraseKeyStringToBuffer(
  PCWSTR key_str,
  DWORD cipher_algo,
  BOOL is_passphrase,
  DWORD flags,
  PBYTE out_buf,
  PDWORD out_len,
  PBOOL out_is_hex,
  PDWORD reason_code
) {
  (void)flags;
  if (reason_code) {
    *reason_code = 0;
  }

  if (out_is_hex) {
    *out_is_hex = FALSE;
  }

  if (!key_str || !out_len) {
    return ERROR_INVALID_PARAMETER;
  }

  DWORD wlen = (DWORD)lstrlenW(key_str);
  if (wlen == 0) {
    return ERROR_INVALID_PARAMETER;
  }

  BOOL hex_mode = FALSE;
  if (!is_passphrase && (wlen == 10 || wlen == 26 || wlen == 64)) {
    hex_mode = TRUE;
    for (DWORD i = 0; i < wlen; i++) {
      if (hex_nibble(key_str[i]) < 0) {
        hex_mode = FALSE;
        break;
      }
    }
  }

  if (hex_mode) {
    DWORD need = wlen / 2u;
    if (!out_buf || *out_len < need) {
      *out_len = need;
      return ERROR_INSUFFICIENT_BUFFER;
    }

    for (DWORD i = 0; i < need; i++) {
      int hi = hex_nibble(key_str[i * 2u]);
      int lo = hex_nibble(key_str[i * 2u + 1u]);
      out_buf[i] = (BYTE)((hi << 4) | lo);
    }

    *out_len = need;
    if (out_is_hex) {
      *out_is_hex = TRUE;
    }

    return ERROR_SUCCESS;
  }

  (void)cipher_algo;
  if (wlen > 63u) {
    return ERROR_INVALID_PARAMETER;
  }

  BYTE tmp[64];
  int bytes = WideCharToMultiByte(
    CP_UTF8, 0, key_str, (int)wlen, (LPSTR)tmp, 64, nullptr, nullptr
  );
  if (bytes <= 0 || bytes > 63) {
    return ERROR_INVALID_PARAMETER;
  }

  if (!out_buf || *out_len < (DWORD)bytes) {
    *out_len = (DWORD)bytes;
    return ERROR_INSUFFICIENT_BUFFER;
  }

  memcpy(out_buf, tmp, (SIZE_T)bytes);
  *out_len = (DWORD)bytes;
  return ERROR_SUCCESS;
}

VOID WINAPI FreeMSMSecConfig(PVOID config)
{
  WlanFreeMemory(config);
}

BOOL WINAPI MSMSecAuthCipherValidForSafeMode(DWORD auth_algo, DWORD cipher_algo)
{
  if (auth_algo < 6u || auth_algo > 11u) {
    return FALSE;
  }

  return (cipher_algo == 4u || cipher_algo == 9u) ? TRUE : FALSE;
}

DWORD WINAPI MSMSecCreateDefaultProfileStatic(
  DWORD auth_algo,
  DWORD cipher_algo,
  PVOID *out_config
) {
  if (out_config) {
    *out_config = nullptr;
  }

  if (!out_config) {
    return ERROR_INVALID_PARAMETER;
  }

  PDWORD cfg = WlanAllocateMemory(64);
  if (!cfg) {
    return ERROR_OUTOFMEMORY;
  }

  cfg[0] = 1;
  cfg[1] = auth_algo ? auth_algo : 7u;
  cfg[2] = cipher_algo ? cipher_algo : 4u;
  *out_config = cfg;
  return ERROR_SUCCESS;
}

DWORD WINAPI MSMSecGetCopyOfSupportedAuthCiphers(PVOID *out_list)
{
  if (out_list) {
    *out_list = nullptr;
  }

  if (!out_list) {
    return ERROR_INVALID_PARAMETER;
  }

  static const DWORD k_pairs[][2] = {
    {1, 0}, {1, 0x101}, {4, 2}, {4, 4},
    {6, 4}, {7, 4}, {8, 4}, {9, 4}, {10, 4}, {11, 9},
  };
  DWORD count = (DWORD)(sizeof(k_pairs) / sizeof(k_pairs[0]));
  PDWORD out = WlanAllocateMemory(sizeof(DWORD) * (2u + count * 2u));
  if (!out) {
    return ERROR_OUTOFMEMORY;
  }

  out[0] = count;
  out[1] = 0;
  for (DWORD i = 0; i < count; i++) {
    out[2u + i * 2u] = k_pairs[i][0];
    out[2u + i * 2u + 1u] = k_pairs[i][1];
  }

  *out_list = out;
  return ERROR_SUCCESS;
}

DWORD WINAPI MSMSecGetNetworkCapabilitiesFromBSSDescriptionList(
  PVOID bss_list,
  DWORD flags,
  PDWORD auth_algo,
  PDWORD cipher_algo,
  PBOOL security_enabled,
  PBOOL onex_enabled,
  PDWORD capabilities
) {
  (void)flags;
  if (!bss_list) {
    return ERROR_INVALID_PARAMETER;
  }

  if (auth_algo) {
    *auth_algo = 1;
  }

  if (cipher_algo) {
    *cipher_algo = 0;
  }

  if (security_enabled) {
    *security_enabled = FALSE;
  }

  if (onex_enabled) {
    *onex_enabled = FALSE;
  }

  if (capabilities) {
    *capabilities = 0;
  }

  return ERROR_SUCCESS;
}

BOOL WINAPI MSMSecProfileValidForSafeMode(
  PCWSTR profile_xml,
  PBOOL is_valid
) {
  if (is_valid) {
    *is_valid = FALSE;
  }

  if (!profile_xml) {
    return FALSE;
  }

  DWORD auth = 1;
  DWORD cipher = 0;
  if (WlanParseProfileXmlBasicSettings(
        profile_xml, nullptr, nullptr, &auth, &cipher,
        nullptr, nullptr, nullptr, nullptr, nullptr
      ) != ERROR_SUCCESS) {
    return FALSE;
  }

  BOOL ok = MSMSecAuthCipherValidForSafeMode(auth, cipher);
  if (is_valid) {
    *is_valid = ok;
  }

  return ok;
}

DWORD WINAPI MSMSecSanitizeAuthCipherList(PVOID auth_cipher_list)
{
  if (!auth_cipher_list) {
    return ERROR_INVALID_PARAMETER;
  }

  PDWORD hdr = (PDWORD)auth_cipher_list;
  DWORD count = hdr[0];
  DWORD dst = 0;
  for (DWORD i = 0; i < count && i < 64u; i++) {
    DWORD a = hdr[2u + i * 2u];
    DWORD c = hdr[2u + i * 2u + 1u];
    if (a != 0) {
      hdr[2u + dst * 2u] = a;
      hdr[2u + dst * 2u + 1u] = c;
      dst++;
    }
  }

  hdr[0] = dst;
  return ERROR_SUCCESS;
}

DWORD WINAPI MSMSecValidateL2UIRequest(
  const VOID *ui_request,
  DWORD request_size
) {
  if (!ui_request || request_size < 16u) {
    return ERROR_INVALID_PARAMETER;
  }

  return ERROR_SUCCESS;
}

DWORD WINAPI QueryNetconStatus(const GUID *interface_guid, PDWORD status)
{
  if (!interface_guid || !status) {
    return ERROR_INVALID_PARAMETER;
  }

  *status = 0;
  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  *status = (iface->state == 1u) ? 2u : 0u;
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI QueryNetconVirtualCharacteristic(
  const GUID *interface_guid,
  PDWORD characteristic
) {
  if (!interface_guid || !characteristic) {
    return ERROR_INVALID_PARAMETER;
  }

  *characteristic = 0;
  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  *characteristic = iface->virtual_type;
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

static volatile LONG g_wlan_use_string = 1;

BOOL WINAPI ShouldUseWlanString(void)
{
  AcquireSRWLockShared(&g_wlan_lock);
  BOOL use_str = g_wlan_use_string != 0;
  ReleaseSRWLockShared(&g_wlan_lock);
  return use_str;
}

DWORD WINAPI SsidToStringW(
  PWSTR buf,
  DWORD buf_chars,
  const WLAN_DOT11_SSID *ssid
) {
  if (!buf || !buf_chars || !ssid) {
    return ERROR_INVALID_PARAMETER;
  }

  DWORD len = buf_chars;
  return WlanUtf8SsidToDisplayName(ssid, 0, buf, &len);
}

DWORD WINAPI WlanSsidToDisplayName(
  const WLAN_DOT11_SSID *ssid,
  BOOL use_utf8,
  PWSTR display_name,
  PDWORD display_name_len
) {
  return WlanUtf8SsidToDisplayName(
    ssid, use_utf8 ? 1u : 0u, display_name, display_name_len
  );
}

DWORD WINAPI WlanStringToSsid(PCWSTR str, WLAN_DOT11_SSID *ssid)
{
  if (ssid) {
    memset(ssid, 0, sizeof(*ssid));
  }

  if (!str || !ssid || !*str) {
    return ERROR_INVALID_PARAMETER;
  }

  int wlen = lstrlenW(str);
  int bytes = WideCharToMultiByte(
    CP_ACP, 0, str, wlen, (LPSTR)ssid->ucSSID, 32, nullptr, nullptr
  );
  if (bytes <= 0 || bytes > 32) {
    return ERROR_INVALID_PARAMETER;
  }

  ssid->uSSIDLength = (ULONG)bytes;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanStringToUtf8Ssid(PCWSTR str, WLAN_DOT11_SSID *ssid)
{
  if (ssid) {
    memset(ssid, 0, sizeof(*ssid));
  }

  if (!str || !ssid || !*str) {
    return ERROR_INVALID_PARAMETER;
  }

  int wlen = lstrlenW(str);
  int bytes = WideCharToMultiByte(
    CP_UTF8, 0, str, wlen, (LPSTR)ssid->ucSSID, 32, nullptr, nullptr
  );
  if (bytes <= 0 || bytes > 32) {
    return ERROR_INVALID_PARAMETER;
  }

  ssid->uSSIDLength = (ULONG)bytes;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSignalValueToBar(DWORD signal_quality)
{
  if (signal_quality >= 100u) {
    return 4u;
  }

  if (signal_quality == 0u) {
    return 0u;
  }

  return ((signal_quality - 1u) * 4u) / 100u + 1u;
}

DWORD WINAPI WlanSignalValueToBarEx(DWORD signal_quality, DWORD max_bars)
{
  if (signal_quality >= 100u) {
    return max_bars;
  }

  if (signal_quality == 0u) {
    return 0u;
  }

  return ((signal_quality - 1u) * max_bars) / 100u + 1u;
}

BOOL WINAPI WlanIsActiveConsoleUser(void)
{
  DWORD session_id = 0;
  if (!ProcessIdToSessionId(GetCurrentProcessId(), &session_id)) {
    return FALSE;
  }

  return session_id == WTSGetActiveConsoleSessionId() ? TRUE : FALSE;
}

DWORD WINAPI WlanDoesBssMatchSecurity(
  const VOID *bss_entry,
  DWORD auth_algo,
  DWORD cipher_algo,
  PBOOL matches
) {
  if (matches) {
    *matches = FALSE;
  }

  if (!bss_entry || !matches) {
    return ERROR_INVALID_PARAMETER;
  }

  (void)auth_algo;
  (void)cipher_algo;
  *matches = FALSE;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanReasonCodeToString(
  DWORD reason_code,
  DWORD buffer_size,
  PWSTR string_buffer,
  PVOID reserved
) {
  if (reserved || !string_buffer || !buffer_size) {
    return ERROR_INVALID_PARAMETER;
  }

  PCWSTR msg = L"The operation failed with an unspecified wireless error.";
  switch (reason_code) {
    case 0:
      msg = L"The operation succeeded.";
      break;
    case 0x00010001u:
      msg = L"Unknown wireless reason code.";
      break;
    case 0x00020001u:
      msg = L"The network is not compatible with the system.";
      break;
    case 0x00020002u:
      msg = L"The profile is not compatible with the system.";
      break;
    case 0x00020003u:
      msg = L"The network is not compatible with the wireless interface.";
      break;
    case 0x00020004u:
      msg = L"The profile is not compatible with the wireless interface.";
      break;
    case 0x00020005u:
      msg = L"The wireless network is blocked by group policy.";
      break;
    case 0x00030001u:
      msg = L"Wireless AutoConfig is disabled on this interface.";
      break;
    case 0x00030002u:
      msg = L"The wireless network is not visible.";
      break;
    case 0x00030003u:
      msg = L"The wireless connection was cancelled by the user.";
      break;
    case 0x00030004u:
      msg = L"The wireless network was disconnected.";
      break;
    case 0x00040001u:
      msg = L"The wireless driver disconnected while associating.";
      break;
    case 0x00050001u:
      msg = L"The wireless security handshake failed.";
      break;
    case 0x00080001u:
      msg = L"The wireless profile XML is invalid.";
      break;
    case 0x00080002u:
      msg = L"The wireless profile is missing a required SSID.";
      break;
    default:
      break;
  }

  DWORD len = (DWORD)lstrlenW(msg);
  if (len + 1u > buffer_size) {
    len = buffer_size - 1u;
  }

  memcpy(string_buffer, msg, (SIZE_T)len * sizeof(WCHAR));
  string_buffer[len] = 0;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanAllocateProfileIpConfiguration(
  DWORD addr_count,
  DWORD gw_count,
  DWORD dns_count,
  PVOID *out_config,
  PDWORD out_size
) {
  if (out_config) {
    *out_config = nullptr;
  }

  if (out_size) {
    *out_size = 0;
  }

  if (!out_config || !out_size) {
    return ERROR_INVALID_PARAMETER;
  }

  if (addr_count > 64u || gw_count > 64u || dns_count > 64u) {
    return ERROR_INVALID_PARAMETER;
  }

  DWORD off = (DWORD)sizeof(WLAN_PROFILE_IP_CONFIG);
  DWORD addr_off = addr_count ? off : 0u;
  off += addr_count * 128u;
  DWORD gw_off = gw_count ? off : 0u;
  off += gw_count * 128u;
  DWORD dns_off = dns_count ? off : 0u;
  off += dns_count * 128u;
  off += dns_count * 64u;

  WLAN_PROFILE_IP_CONFIG *cfg = WlanAllocateMemory(off);
  if (!cfg) {
    return ERROR_OUTOFMEMORY;
  }

  cfg->dwVersion = 2;
  cfg->dwAddressCount = addr_count;
  cfg->dwAddressOffset = addr_off;
  cfg->dwGatewayCount = gw_count;
  cfg->dwGatewayOffset = gw_off;
  cfg->dwDnsServerCount = dns_count;
  cfg->dwDnsServerOffset = dns_off;
  *out_config = cfg;
  *out_size = off;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanProfileIpConfigurationGetAddressList(
  const WLAN_PROFILE_IP_CONFIG *cfg,
  PVOID *out_list
) {
  if (!cfg || !out_list || !cfg->dwAddressCount || !cfg->dwAddressOffset) {
    return ERROR_INVALID_PARAMETER;
  }

  *out_list = (PBYTE)cfg + cfg->dwAddressOffset;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanProfileIpConfigurationGetGatewayList(
  const WLAN_PROFILE_IP_CONFIG *cfg,
  PVOID *out_list
) {
  if (!cfg || !out_list || !cfg->dwGatewayCount || !cfg->dwGatewayOffset) {
    return ERROR_INVALID_PARAMETER;
  }

  *out_list = (PBYTE)cfg + cfg->dwGatewayOffset;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanProfileIpConfigurationGetDnsServerList(
  const WLAN_PROFILE_IP_CONFIG *cfg,
  PVOID *out_list
) {
  if (!cfg || !out_list || !cfg->dwDnsServerCount || !cfg->dwDnsServerOffset) {
    return ERROR_INVALID_PARAMETER;
  }

  *out_list = (PBYTE)cfg + cfg->dwDnsServerOffset;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanProfileIpConfigurationGetDnsServerConfigurationList(
  const WLAN_PROFILE_IP_CONFIG *cfg,
  PVOID *out_list
) {
  if (!cfg || !out_list || !cfg->dwVersion || !cfg->dwDnsServerCount ||
      !cfg->dwDnsServerOffset) {
    return ERROR_INVALID_PARAMETER;
  }

  *out_list = (PBYTE)cfg + cfg->dwDnsServerOffset +
              (SIZE_T)cfg->dwDnsServerCount * 128u;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanVerifyProfileIpConfiguration(
  DWORD size,
  const WLAN_PROFILE_IP_CONFIG *cfg
) {
  if (!cfg || size < sizeof(WLAN_PROFILE_IP_CONFIG)) {
    return ERROR_INVALID_PARAMETER;
  }

  if (cfg->dwAddressCount &&
      (cfg->dwAddressOffset < sizeof(WLAN_PROFILE_IP_CONFIG) ||
       cfg->dwAddressOffset + cfg->dwAddressCount * 128u > size)) {
    return ERROR_INVALID_PARAMETER;
  }

  if (cfg->dwGatewayCount &&
      (cfg->dwGatewayOffset < sizeof(WLAN_PROFILE_IP_CONFIG) ||
       cfg->dwGatewayOffset + cfg->dwGatewayCount * 128u > size)) {
    return ERROR_INVALID_PARAMETER;
  }

  if (cfg->dwDnsServerCount &&
      (cfg->dwDnsServerOffset < sizeof(WLAN_PROFILE_IP_CONFIG) ||
       cfg->dwDnsServerOffset + cfg->dwDnsServerCount * 128u > size)) {
    return ERROR_INVALID_PARAMETER;
  }

  return ERROR_SUCCESS;
}

DWORD WINAPI WlanQueryAutoConfigParameter(
  HANDLE client,
  DWORD op_code,
  PVOID reserved,
  PDWORD data_size,
  PVOID *data,
  PDWORD value_type
) {
  if (data_size) {
    *data_size = 0;
  }

  if (data) {
    *data = nullptr;
  }

  if (reserved || !data_size || !data) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  DWORD val = 0;
  BOOL valid = TRUE;
  switch (op_code) {
    case 1:
      val = g_autoconf_allow_explicit_creds ? 1u : 0u;
      break;
    case 2:
      val = g_autoconf_block_period;
      break;
    case 3:
      val = g_autoconf_virtual_station_ext ? 1u : 0u;
      break;
    case 4:
      val = g_autoconf_bg_scan ? 1u : 0u;
      break;
    case 5:
      val = g_autoconf_bss_type;
      break;
    case 6:
      val = g_autoconf_mfpc ? 1u : 0u;
      break;
    default:
      valid = FALSE;
      break;
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  if (!valid) {
    return ERROR_INVALID_PARAMETER;
  }

  PDWORD out = WlanAllocateMemory(sizeof(DWORD));
  if (!out) {
    return ERROR_OUTOFMEMORY;
  }

  *out = val;
  *data_size = sizeof(DWORD);
  *data = out;
  if (value_type) {
    *value_type = 2;
  }

  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetAutoConfigParameter(
  HANDLE client,
  DWORD op_code,
  DWORD data_size,
  const VOID *data,
  PVOID reserved
) {
  if (reserved || !data || data_size < sizeof(DWORD)) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  DWORD val = *(const DWORD *)data;
  switch (op_code) {
    case 1:
      g_autoconf_allow_explicit_creds = val ? TRUE : FALSE;
      break;
    case 2:
      g_autoconf_block_period = val;
      break;
    case 3:
      g_autoconf_virtual_station_ext = val ? TRUE : FALSE;
      break;
    case 4:
      g_autoconf_bg_scan = val ? TRUE : FALSE;
      break;
    case 5:
      g_autoconf_bss_type = val;
      break;
    case 6:
      g_autoconf_mfpc = val ? TRUE : FALSE;
      break;
    default:
      ReleaseSRWLockExclusive(&g_wlan_lock);
      return ERROR_INVALID_PARAMETER;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetFilterList(
  HANDLE client,
  DWORD list_type,
  PVOID reserved,
  PVOID *network_list
) {
  if (network_list) {
    *network_list = nullptr;
  }

  if (reserved || !network_list || list_type >= 4u) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_FILTER_STORE *st = &g_filters[list_type];
  if (st->count == 0) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_SUCCESS;
  }

  DWORD bytes = (DWORD)(sizeof(WLAN_DOT11_NETWORK_LIST) +
                        (st->count - 1u) * sizeof(WLAN_DOT11_NETWORK));
  WLAN_DOT11_NETWORK_LIST *out = WlanAllocateMemory(bytes);
  if (!out) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  out->dwNumberOfItems = st->count;
  out->dwIndex = 0;
  for (DWORD i = 0; i < st->count; i++) {
    out->Network[i] = st->items[i];
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  *network_list = out;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetFilterList(
  HANDLE client,
  DWORD list_type,
  const WLAN_DOT11_NETWORK_LIST *network_list,
  PVOID reserved
) {
  if (reserved || list_type >= 4u) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_FILTER_STORE *st = &g_filters[list_type];
  if (!network_list || network_list->dwNumberOfItems == 0) {
    st->count = 0;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_SUCCESS;
  }

  DWORD n = network_list->dwNumberOfItems;
  if (n > WLAN_MAX_FILTERS) {
    n = WLAN_MAX_FILTERS;
  }

  for (DWORD i = 0; i < n; i++) {
    st->items[i] = network_list->Network[i];
  }

  st->count = n;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetSecuritySettings(
  HANDLE client,
  DWORD securable_object,
  PDWORD value_type,
  PWSTR *out_sddl,
  PDWORD granted_access
) {
  if (out_sddl) {
    *out_sddl = nullptr;
  }

  if (securable_object >= WLAN_MAX_SECURABLE || !out_sddl) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  PCWSTR src = g_security_sddl[securable_object]
    ? g_security_sddl[securable_object]
    : k_default_sddl;
  PWSTR dup = wlan_dup_wstr(src);
  ReleaseSRWLockShared(&g_wlan_lock);
  if (!dup) {
    return ERROR_OUTOFMEMORY;
  }

  if (value_type) {
    *value_type = 2;
  }

  if (granted_access) {
    *granted_access = 0x70001u;
  }

  *out_sddl = dup;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetSecuritySettings(
  HANDLE client,
  DWORD securable_object,
  PCWSTR sddl
) {
  if (securable_object >= WLAN_MAX_SECURABLE || !sddl || !*sddl) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  PWSTR dup = wlan_dup_wstr(sddl);
  if (!dup) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  WlanFreeMemory(g_security_sddl[securable_object]);
  g_security_sddl[securable_object] = dup;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetPsdIEDataList(
  HANDLE client,
  PCWSTR format,
  const WLAN_RAW_DATA_LIST_ *psd_ie_list,
  PVOID reserved
) {
  if (!format || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  if (g_iface_count > 0 && g_ifaces[0].in_use) {
    if (!psd_ie_list) {
      g_ifaces[0].psd_ie_size = 0;
    }
    else {
      DWORD sz = psd_ie_list->dwTotalSize;
      if (sz > sizeof(g_ifaces[0].psd_ie_data)) {
        sz = sizeof(g_ifaces[0].psd_ie_data);
      }

      memcpy(g_ifaces[0].psd_ie_data, psd_ie_list, sz);
      g_ifaces[0].psd_ie_size = sz;
    }
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanExtractPsdIEDataList(
  HANDLE client,
  DWORD ie_data_size,
  const BYTE *raw_ie_data,
  PCWSTR format,
  PVOID reserved,
  PVOID *out_psd_list
) {
  if (out_psd_list) {
    *out_psd_list = nullptr;
  }

  if (!raw_ie_data || !ie_data_size || !format || reserved || !out_psd_list) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  ReleaseSRWLockShared(&g_wlan_lock);
  if (err != ERROR_SUCCESS) {
    return err;
  }

  DWORD items = 0;
  DWORD pos = 0;
  while (pos + 2u <= ie_data_size) {
    BYTE elem_id = raw_ie_data[pos];
    BYTE elem_len = raw_ie_data[pos + 1u];
    if (pos + 2u + elem_len > ie_data_size) {
      break;
    }

    if (elem_id == 0xDDu && elem_len >= 4u &&
        raw_ie_data[pos + 2u] == 0x00u &&
        raw_ie_data[pos + 3u] == 0x50u &&
        raw_ie_data[pos + 4u] == 0xF2u) {
      items++;
    }

    pos += 2u + elem_len;
  }

  if (!items) {
    return ERROR_NOT_FOUND;
  }

  DWORD header_sz = 8u + items * 8u;
  WLAN_RAW_DATA_LIST_ *out = WlanAllocateMemory(header_sz + ie_data_size);
  if (!out) {
    return ERROR_OUTOFMEMORY;
  }

  out->dwNumberOfItems = items;
  DWORD idx = 0;
  DWORD data_off = header_sz;
  pos = 0;
  while (pos + 2u <= ie_data_size && idx < items) {
    BYTE elem_id = raw_ie_data[pos];
    BYTE elem_len = raw_ie_data[pos + 1u];
    if (pos + 2u + elem_len > ie_data_size) {
      break;
    }

    if (elem_id == 0xDDu && elem_len >= 4u &&
        raw_ie_data[pos + 2u] == 0x00u &&
        raw_ie_data[pos + 3u] == 0x50u &&
        raw_ie_data[pos + 4u] == 0xF2u) {
      DWORD payload_len = elem_len - 4u;
      out->DataList[idx].dwDataOffset = data_off;
      out->DataList[idx].dwDataSize = payload_len;
      if (payload_len) {
        memcpy((PBYTE)out + data_off, raw_ie_data + pos + 6u, payload_len);
        data_off += payload_len;
      }

      idx++;
    }

    pos += 2u + elem_len;
  }

  out->dwTotalSize = data_off;
  *out_psd_list = out;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanGetExtensibilityInfo(PVOID *out_info, PDWORD out_size)
{
  if (out_info) {
    *out_info = nullptr;
  }

  if (out_size) {
    *out_size = 0;
  }

  if (!out_info || !out_size) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  if (!g_extensibility_len) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  PBYTE copy = WlanAllocateMemory(g_extensibility_len);
  if (!copy) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  memcpy(copy, g_extensibility_buf, g_extensibility_len);
  *out_size = g_extensibility_len;
  *out_info = copy;
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetExtensibilityInfo(const VOID *info, DWORD size)
{
  if (!info || !size || size > sizeof(g_extensibility_buf)) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  memcpy(g_extensibility_buf, info, size);
  g_extensibility_len = size;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanIsNetworkSuppressed(
  const GUID *interface_guid,
  PBOOL suppressed
) {
  if (!interface_guid || !suppressed) {
    return ERROR_INVALID_PARAMETER;
  }

  *suppressed = FALSE;
  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanIsUIRequestPending(
  const GUID *interface_guid,
  PVOID ui_request,
  PBOOL pending
) {
  (void)ui_request;
  if (!interface_guid || !pending) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  *pending = (g_ui_request_pending && g_ui_fwd_count > 0) ? TRUE : FALSE;
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSendUIResponse(
  const GUID *interface_guid,
  PVOID ui_response
) {
  if (!interface_guid || !ui_response) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  g_ui_request_pending = FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanSetUIForwardingNetworkList(
  HANDLE client,
  const WLAN_SSID_LIST *ssid_list,
  PVOID reserved
) {
  if (reserved || !ssid_list) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  DWORD n = ssid_list->ulNumberOfEntries;
  if (n > 16u) {
    n = 16u;
  }

  for (DWORD i = 0; i < n; i++) {
    g_ui_fwd_list[i] = ssid_list->Ssid[i];
  }

  g_ui_fwd_count = n;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanRemoveUIForwardingNetworkList(HANDLE client)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  g_ui_fwd_count = 0;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanQueryPreConnectInput(
  const GUID *interface_guid,
  PVOID *out_input,
  PDWORD out_size
) {
  if (out_input) {
    *out_input = nullptr;
  }

  if (out_size) {
    *out_size = 0;
  }

  if (!interface_guid || !out_input || !out_size) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_NOT_FOUND : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanInitPlapParams(PVOID params)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  g_plap_params = params;
  g_plap_init = TRUE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanDeinitPlapParams(void)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  g_plap_params = nullptr;
  g_plap_init = FALSE;
  g_plap_active = FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanDoPlap(
  const GUID *interface_guid,
  PCWSTR profile_name,
  DWORD num_creds,
  PVOID creds,
  DWORD flags,
  PVOID callback,
  PVOID context,
  DWORD timeout_ms,
  PDWORD reason_code,
  PVOID reserved1,
  PVOID reserved2
) {
  (void)profile_name;
  (void)num_creds;
  (void)creds;
  (void)flags;
  (void)callback;
  (void)context;
  (void)timeout_ms;
  (void)reserved1;
  (void)reserved2;
  if (reason_code) {
    *reason_code = 0;
  }

  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  g_plap_active = TRUE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanCancelPlap(const GUID *interface_guid)
{
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  BOOL was_active = g_plap_active;
  g_plap_active = FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return was_active ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanQueryPlapCredentials(
  PDWORD cred_count,
  PVOID *creds,
  PWSTR *profile_name,
  GUID *interface_guid,
  PDWORD reason_code,
  PDWORD flags,
  PVOID reserved1,
  PVOID reserved2
) {
  (void)reserved1;
  (void)reserved2;
  if (cred_count) {
    *cred_count = 0;
  }

  if (creds) {
    *creds = nullptr;
  }

  if (profile_name) {
    *profile_name = nullptr;
  }

  if (interface_guid) {
    memset(interface_guid, 0, sizeof(GUID));
  }

  if (reason_code) {
    *reason_code = 0;
  }

  if (flags) {
    *flags = 0;
  }

  if (!cred_count || !creds) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  BOOL ready = g_plap_init && (g_plap_active || g_plap_params != nullptr);
  ReleaseSRWLockShared(&g_wlan_lock);
  return ready ? ERROR_NOT_FOUND : ERROR_INVALID_STATE;
}

DWORD WINAPI WlanWcmDisconnect(const GUID *interface_guid)
{
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  iface->state = 4;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanWcmGetInterface(
  const GUID *interface_guid,
  DWORD op_code,
  PDWORD data_size,
  PVOID *data
) {
  if (data_size) {
    *data_size = 0;
  }

  if (data) {
    *data = nullptr;
  }

  if (!interface_guid || !data_size || !data) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD val = (op_code == 1) ? (iface->autoconf_enabled ? 1u : 0u)
                             : iface->state;
  ReleaseSRWLockShared(&g_wlan_lock);
  PDWORD out = WlanAllocateMemory(sizeof(DWORD));
  if (!out) {
    return ERROR_OUTOFMEMORY;
  }

  *out = val;
  *data_size = sizeof(DWORD);
  *data = out;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanWcmGetProfileList(
  const GUID *interface_guid,
  DWORD flags,
  PVOID *profile_list
) {
  (void)flags;
  if (profile_list) {
    *profile_list = nullptr;
  }

  if (!interface_guid || !profile_list) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD count = iface->profile_count;
  DWORD alloc_items = count ? count : 1u;
  DWORD bytes = (DWORD)(sizeof(WLAN_PROFILE_INFO_LIST_) +
                        (alloc_items - 1u) * sizeof(WLAN_PROFILE_INFO_));
  WLAN_PROFILE_INFO_LIST_ *out = WlanAllocateMemory(bytes);
  if (!out) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  out->dwNumberOfItems = count;
  out->dwIndex = 0;
  for (DWORD i = 0; i < count && i < WLAN_MAX_PROFILES; i++) {
    memcpy(
      out->ProfileInfo[i].strProfileName,
      iface->profiles[i].name,
      sizeof(iface->profiles[i].name)
    );
    out->ProfileInfo[i].dwFlags = iface->profiles[i].flags;
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  *profile_list = out;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanWcmSetInterface(
  const GUID *interface_guid,
  DWORD op_code,
  DWORD data_size,
  const VOID *data
) {
  if (!interface_guid || !data || data_size < sizeof(DWORD)) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  DWORD val = *(const DWORD *)data;
  if (op_code == 1) {
    iface->autoconf_enabled = val ? TRUE : FALSE;
  }
  else {
    iface->radio_sw_state = val;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanWcmSetProfile(
  const GUID *interface_guid,
  DWORD flags,
  PCWSTR xml,
  PCWSTR security,
  BOOL overwrite,
  PVOID reserved,
  PDWORD reason
) {
  if (reason) {
    *reason = 0;
  }

  if (!interface_guid || !xml || reserved || !reason) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  (void)flags;
  (void)security;
  (void)overwrite;
  return iface ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

static DWORD hosted_validate_client(HANDLE client, PVOID reserved)
{
  if (reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  ReleaseSRWLockShared(&g_wlan_lock);
  return err;
}

DWORD WINAPI WlanHostedNetworkInitSettings(
  HANDLE client,
  PDWORD fail_reason,
  PVOID reserved
) {
  if (fail_reason) {
    *fail_reason = 0;
  }

  if (reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  g_hosted.initialized = TRUE;
  if (g_hosted.max_peers == 0) {
    g_hosted.max_peers = 100;
  }

  if (g_hosted.ssid.uSSIDLength == 0) {
    static const char k_default_ap[] = "DIRECT-NET";
    g_hosted.ssid.uSSIDLength = 10;
    memcpy(g_hosted.ssid.ucSSID, k_default_ap, 10);
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanHostedNetworkForceStart(
  HANDLE client,
  PDWORD fail_reason,
  PVOID reserved
) {
  if (fail_reason) {
    *fail_reason = 0;
  }

  if (reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  if (!g_hosted.enabled) {
    if (fail_reason) {
      *fail_reason = 3;
    }

    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_INVALID_STATE;
  }

  g_hosted.ever_used = TRUE;
  g_hosted.state = 2;
  g_hosted.start_refs++;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanHostedNetworkForceStop(
  HANDLE client,
  PDWORD fail_reason,
  PVOID reserved
) {
  if (fail_reason) {
    *fail_reason = 0;
  }

  if (reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  g_hosted.start_refs = 0;
  g_hosted.state = g_hosted.enabled ? 1u : 0u;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanHostedNetworkStartUsing(
  HANDLE client,
  PDWORD fail_reason,
  PVOID reserved
) {
  return WlanHostedNetworkForceStart(client, fail_reason, reserved);
}

DWORD WINAPI WlanHostedNetworkStopUsing(
  HANDLE client,
  PDWORD fail_reason,
  PVOID reserved
) {
  if (fail_reason) {
    *fail_reason = 0;
  }

  if (reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  if (g_hosted.start_refs > 0) {
    g_hosted.start_refs--;
  }

  if (g_hosted.start_refs == 0) {
    g_hosted.state = g_hosted.enabled ? 1u : 0u;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanHostedNetworkRefreshSecuritySettings(
  HANDLE client,
  PDWORD fail_reason,
  PVOID reserved
) {
  if (fail_reason) {
    *fail_reason = 0;
  }

  DWORD err = hosted_validate_client(client, reserved);
  if (err != ERROR_SUCCESS) {
    return err;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  g_hosted.initialized = TRUE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanHostedNetworkQueryProperty(
  HANDLE client,
  DWORD op_code,
  PDWORD data_size,
  PVOID *data,
  PDWORD value_type,
  PVOID reserved
) {
  if (data_size) {
    *data_size = 0;
  }

  if (data) {
    *data = nullptr;
  }

  if (reserved || !data_size || !data) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  if (op_code == 0) {
    WLAN_HOSTED_NETWORK_CONNECTION_SETTINGS_ *cfg =
      WlanAllocateMemory(sizeof(*cfg));
    if (!cfg) {
      ReleaseSRWLockShared(&g_wlan_lock);
      return ERROR_OUTOFMEMORY;
    }

    cfg->hostedNetworkSSID = g_hosted.ssid;
    cfg->dwMaxNumberOfPeers = g_hosted.max_peers;
    *data_size = sizeof(*cfg);
    *data = cfg;
  }
  else if (op_code == 2 || op_code == 3) {
    PBOOL flag = WlanAllocateMemory(sizeof(BOOL));
    if (!flag) {
      ReleaseSRWLockShared(&g_wlan_lock);
      return ERROR_OUTOFMEMORY;
    }

    *flag = (op_code == 3) ? g_hosted.enabled : TRUE;
    *data_size = sizeof(BOOL);
    *data = flag;
  }
  else {
    PDWORD sec = WlanAllocateMemory(sizeof(DWORD) * 2u);
    if (!sec) {
      ReleaseSRWLockShared(&g_wlan_lock);
      return ERROR_OUTOFMEMORY;
    }

    sec[0] = 7;
    sec[1] = 4;
    *data_size = sizeof(DWORD) * 2u;
    *data = sec;
  }

  if (value_type) {
    *value_type = 2;
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanHostedNetworkSetProperty(
  HANDLE client,
  DWORD op_code,
  DWORD data_size,
  PVOID data,
  PDWORD fail_reason,
  PVOID reserved
) {
  if (fail_reason) {
    *fail_reason = 0;
  }

  if (reserved || !data || !data_size) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  if (op_code == 0) {
    if (data_size < sizeof(WLAN_HOSTED_NETWORK_CONNECTION_SETTINGS_)) {
      ReleaseSRWLockExclusive(&g_wlan_lock);
      return ERROR_INVALID_PARAMETER;
    }

    const WLAN_HOSTED_NETWORK_CONNECTION_SETTINGS_ *cfg =
      (const WLAN_HOSTED_NETWORK_CONNECTION_SETTINGS_ *)data;
    if (cfg->hostedNetworkSSID.uSSIDLength == 0 ||
        cfg->hostedNetworkSSID.uSSIDLength > 32) {
      ReleaseSRWLockExclusive(&g_wlan_lock);
      return ERROR_INVALID_PARAMETER;
    }

    g_hosted.ssid = cfg->hostedNetworkSSID;
    g_hosted.max_peers = cfg->dwMaxNumberOfPeers;
  }
  else if (op_code == 3) {
    if (data_size < sizeof(BOOL)) {
      ReleaseSRWLockExclusive(&g_wlan_lock);
      return ERROR_INVALID_PARAMETER;
    }

    g_hosted.enabled = (*(const BOOL *)data) ? TRUE : FALSE;
    g_hosted.state = g_hosted.enabled ? 1u : 0u;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanHostedNetworkQuerySecondaryKey(
  HANDLE client,
  PDWORD key_len,
  PBYTE *key_data,
  PBOOL is_passphrase,
  PBOOL persistent,
  PDWORD fail_reason,
  PVOID reserved
) {
  if (key_len) {
    *key_len = 0;
  }

  if (key_data) {
    *key_data = nullptr;
  }

  if (is_passphrase) {
    *is_passphrase = FALSE;
  }

  if (persistent) {
    *persistent = FALSE;
  }

  if (fail_reason) {
    *fail_reason = 0;
  }

  if (reserved || !key_len || !key_data || !is_passphrase || !persistent) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  if (!g_hosted.secondary_key_len) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_SUCCESS;
  }

  PBYTE copy = WlanAllocateMemory(g_hosted.secondary_key_len);
  if (!copy) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  memcpy(copy, g_hosted.secondary_key, g_hosted.secondary_key_len);
  *key_len = g_hosted.secondary_key_len;
  *key_data = copy;
  *is_passphrase = g_hosted.secondary_key_is_passphrase;
  *persistent = g_hosted.secondary_key_persistent;
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanHostedNetworkSetSecondaryKey(
  HANDLE client,
  DWORD key_len,
  PBYTE key_data,
  BOOL is_passphrase,
  BOOL persistent,
  PDWORD fail_reason,
  PVOID reserved
) {
  if (fail_reason) {
    *fail_reason = 0;
  }

  if (reserved || !key_data || !key_len ||
      key_len > sizeof(g_hosted.secondary_key)) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  memcpy(g_hosted.secondary_key, key_data, key_len);
  g_hosted.secondary_key_len = key_len;
  g_hosted.secondary_key_is_passphrase = is_passphrase ? TRUE : FALSE;
  g_hosted.secondary_key_persistent = persistent ? TRUE : FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanHostedNetworkQueryStatus(
  HANDLE client,
  PVOID *status_out,
  PVOID reserved
) {
  if (status_out) {
    *status_out = nullptr;
  }

  if (reserved || !status_out) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_HOSTED_NETWORK_STATUS_ *st = WlanAllocateMemory(sizeof(*st));
  if (!st) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  st->HostedNetworkState = g_hosted.state;
  st->IPDeviceID = g_hosted.ip_device_id;
  memcpy(st->wlanHostedNetworkBSSID, g_hosted.bssid, 6);
  DWORD phy_mask = 0;
  if (g_iface_count > 0 && g_ifaces[0].in_use) {
    phy_mask = g_ifaces[0].wifi_phy_mask;
  }
  DWORD phys[64];
  DWORD highest_phy = 7u;
  wlan_fill_phy_types(phy_mask, phys, &highest_phy);
  st->dot11PhyType = highest_phy;
  st->ulChannelFrequency = 2437000;
  st->dwNumberOfPeers = 0;
  ReleaseSRWLockShared(&g_wlan_lock);
  *status_out = st;
  return ERROR_SUCCESS;
}

BOOL WINAPI WlanHostedNetworkHlpQueryEverUsed(void)
{
  AcquireSRWLockShared(&g_wlan_lock);
  BOOL used = g_hosted.ever_used;
  ReleaseSRWLockShared(&g_wlan_lock);
  return used;
}

VOID WINAPI WlanHostedNetworkFreeWCNSettings(PVOID settings)
{
  WlanFreeMemory(settings);
}

DWORD WINAPI WlanHostedNetworkQueryWCNSettings(PVOID *settings)
{
  if (settings) {
    *settings = nullptr;
  }

  if (!settings) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD len = g_hosted.wcn_len ? g_hosted.wcn_len : 16u;
  PBYTE out = WlanAllocateMemory(len);
  if (!out) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  if (g_hosted.wcn_len) {
    memcpy(out, g_hosted.wcn_data, g_hosted.wcn_len);
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  *settings = out;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanHostedNetworkSetWCNSettings(const VOID *settings)
{
  if (!settings) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  memcpy(g_hosted.wcn_data, settings, 16u);
  g_hosted.wcn_len = 16u;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanInternalScan(const GUID *interface_guid, PVOID scan_params)
{
  (void)scan_params;
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanInternalNonDisruptiveScan(
  const GUID *interface_guid,
  PVOID scan_params
) {
  return WlanInternalScan(interface_guid, scan_params);
}

DWORD WINAPI WlanInternalNonDisruptiveScanEx(
  HANDLE client,
  const GUID *interface_guid,
  PVOID scan_params
) {
  (void)scan_params;
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanInternalRequestFTM(
  HANDLE client,
  const GUID *interface_guid,
  PVOID request_params,
  DWORD request_size,
  PVOID callback,
  PVOID context,
  PDWORD request_id
) {
  (void)callback;
  (void)context;
  if (request_id) {
    *request_id = 0;
  }

  if (!interface_guid || !request_params || !request_size) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  if (request_id) {
    *request_id = g_ftm_next_id++;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanInternalCancelFTMRequest(const GUID *interface_guid)
{
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanInternalGetNetworkBssListWithFTMData(
  HANDLE client,
  const GUID *interface_guid,
  PVOID *bss_list
) {
  return WlanGetNetworkBssList(
    client, interface_guid, nullptr, 3, FALSE, nullptr, bss_list
  );
}

DWORD WINAPI WlanNotifyVsIeProviderInt(
  GUID interface_guid,
  DWORD notify_type,
  PVOID data
) {
  (void)interface_guid;
  (void)notify_type;
  (void)data;
  AcquireSRWLockExclusive(&g_wlan_lock);
  g_vs_ie_notify_seq++;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanNotifyVsIeProviderExInt(
  HANDLE client,
  GUID interface_guid,
  DWORD notify_type,
  PVOID data
) {
  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  (void)interface_guid;
  (void)notify_type;
  (void)data;
  g_vs_ie_notify_seq++;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanLowPrivNotifyVsIeProviderInt(
  HANDLE client,
  GUID interface_guid,
  DWORD notify_type,
  PVOID data
) {
  return WlanNotifyVsIeProviderExInt(client, interface_guid, notify_type, data);
}

DWORD WINAPI WlanPrivateCanDeleteProfile(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  PBOOL can_delete
) {
  if (can_delete) {
    *can_delete = FALSE;
  }

  if (!interface_guid || !profile_name || !can_delete) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  WLAN_PROFILE_ENTRY *prof = find_profile_locked(iface, profile_name, nullptr);
  *can_delete = prof ? TRUE : FALSE;
  ReleaseSRWLockShared(&g_wlan_lock);
  return prof ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanPrivateDeleteProfile(
  HANDLE client,
  const GUID *interface_guid,
  PCWSTR profile_name,
  DWORD flags,
  PVOID reserved
) {
  (void)flags;
  return WlanDeleteProfile(client, interface_guid, profile_name, reserved);
}

DWORD WINAPI WlanPrivateClearAnqpCache(void)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  memset(g_anqp_cache, 0, sizeof(g_anqp_cache));
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanPrivateGetAnqpCacheResponse(
  const GUID *interface_guid,
  const BYTE *bssid,
  PDWORD out_size,
  PBYTE *out_data
) {
  if (out_size) {
    *out_size = 0;
  }

  if (out_data) {
    *out_data = nullptr;
  }

  if (!interface_guid || !bssid || !out_size || !out_data) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  for (DWORD i = 0; i < WLAN_MAX_ANQP_ENTRIES; i++) {
    if (g_anqp_cache[i].in_use &&
        guid_eq(&g_anqp_cache[i].iface_guid, interface_guid) &&
        memcmp(g_anqp_cache[i].bssid, bssid, 6) == 0) {
      PBYTE copy = WlanAllocateMemory(g_anqp_cache[i].data_len);
      if (!copy) {
        ReleaseSRWLockShared(&g_wlan_lock);
        return ERROR_OUTOFMEMORY;
      }

      memcpy(copy, g_anqp_cache[i].data, g_anqp_cache[i].data_len);
      *out_size = g_anqp_cache[i].data_len;
      *out_data = copy;
      ReleaseSRWLockShared(&g_wlan_lock);
      return ERROR_SUCCESS;
    }
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_NOT_FOUND;
}

DWORD WINAPI WlanPrivateGetAnqpVenueUrl(
  HANDLE client,
  const GUID *interface_guid,
  const BYTE *bssid,
  PWSTR *out_url
) {
  (void)bssid;
  if (out_url) {
    *out_url = nullptr;
  }

  if (!interface_guid || !out_url) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_NOT_FOUND : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanPrivateGetAvailableNetworkList(
  const GUID *interface_guid,
  DWORD flags,
  PVOID reserved,
  PVOID *list
) {
  (void)flags;
  if (list) {
    *list = nullptr;
  }

  if (!interface_guid || reserved || !list) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  if (!iface) {
    return ERROR_NOT_FOUND;
  }

  PDWORD empty = WlanAllocateMemory(640);
  if (!empty) {
    return ERROR_OUTOFMEMORY;
  }

  empty[0] = 0;
  empty[1] = 0;
  *list = empty;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanPrivateGetBssInfo(
  HANDLE client,
  const GUID *interface_guid,
  const BYTE *bssid,
  PDWORD out_size,
  PVOID *out_info
) {
  (void)bssid;
  if (out_size) {
    *out_size = 0;
  }

  if (out_info) {
    *out_info = nullptr;
  }

  if (!interface_guid || !out_size || !out_info) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_NOT_FOUND : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanPrivateParseAnqpRawData(
  const BYTE *raw_data,
  DWORD raw_size,
  PDWORD out_size,
  PVOID *out_parsed
) {
  if (out_size) {
    *out_size = 0;
  }

  if (out_parsed) {
    *out_parsed = nullptr;
  }

  if (!raw_data || raw_size < 4u || !out_size || !out_parsed) {
    return ERROR_INVALID_PARAMETER;
  }

  PBYTE copy = WlanAllocateMemory(raw_size);
  if (!copy) {
    return ERROR_OUTOFMEMORY;
  }

  memcpy(copy, raw_data, raw_size);
  *out_size = raw_size;
  *out_parsed = copy;
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanPrivateQuery11adPairedConfig(
  HANDLE client,
  const GUID *interface_guid,
  PVOID *out_config
) {
  if (out_config) {
    *out_config = nullptr;
  }

  if (!interface_guid || !out_config) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_NOT_FOUND : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanPrivateQueryInterface(
  HANDLE client,
  const GUID *interface_guid,
  DWORD op_code,
  PDWORD size,
  PVOID *data
) {
  return query_interface_common(
    client, interface_guid, op_code, size, data, nullptr
  );
}

DWORD WINAPI WlanPrivateSetInterface(
  HANDLE client,
  const GUID *interface_guid,
  DWORD op_code,
  DWORD size,
  const VOID *data
) {
  return set_interface_common(client, interface_guid, op_code, size, data);
}

DWORD WINAPI WlanPrivateQuerySignalStrength(
  HANDLE client,
  const GUID *interface_guid,
  PDWORD signal_quality,
  PVOID reserved
) {
  if (signal_quality) {
    *signal_quality = 0;
  }

  if (!interface_guid || !signal_quality || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  *signal_quality = iface->signal_quality;
  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanPrivateRefreshAnqpCache(
  const GUID *interface_guid,
  DWORD flags,
  PVOID reserved
) {
  (void)flags;
  if (!interface_guid || reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  ReleaseSRWLockShared(&g_wlan_lock);
  return iface ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

DWORD WINAPI WlanPrivateSetLocationPrivacyFlags(
  const GUID *interface_guid,
  DWORD flags
) {
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  iface->location_privacy_flags = flags;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanPrivateSetProfile(
  HANDLE client,
  const GUID *interface_guid,
  DWORD flags,
  PCWSTR xml,
  PCWSTR security,
  BOOL overwrite,
  PVOID extra,
  PVOID reserved,
  PDWORD reason
) {
  (void)extra;
  return WlanSetProfile(
    client, interface_guid, flags, xml, security, overwrite, reserved, reason
  );
}

DWORD WINAPI WlanVMgrQueryCurrentScenariosInt(
  HANDLE client,
  PDWORD scenarios
) {
  if (scenarios) {
    *scenarios = 0;
  }

  if (!scenarios) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  if (err == ERROR_SUCCESS) {
    DWORD mask = 0;
    if (g_vs_ie_notify_seq) {
      mask |= 1u;
    }

    if (g_wfd_sink_state) {
      mask |= 2u;
    }

    if (g_wfd_go_wcn_len) {
      mask |= 4u;
    }

    *scenarios = mask;
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  return err;
}

DWORD WINAPI WlanWfdGOSetWCNSettings(
  const GUID *interface_guid,
  const VOID *wcn_settings
) {
  if (!interface_guid || !wcn_settings) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  memcpy(g_wfd_go_wcn, wcn_settings, 16u);
  g_wfd_go_wcn_len = 16u;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanWfdGetPeerInfo(
  HANDLE client,
  const GUID *interface_guid,
  const BYTE *peer_mac,
  PDWORD out_size,
  PVOID *out_info
) {
  (void)peer_mac;
  if (out_size) {
    *out_size = 0;
  }

  if (out_info) {
    *out_info = nullptr;
  }

  if (!interface_guid || !out_size || !out_info) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_client_locked(client);
  ReleaseSRWLockShared(&g_wlan_lock);
  return err == ERROR_SUCCESS ? ERROR_NOT_FOUND : err;
}

DWORD WINAPI WlanWfdStartGO(const GUID *interface_guid)
{
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  g_wfd_go_active = TRUE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WlanWfdStopGO(const GUID *interface_guid)
{
  if (!interface_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(interface_guid);
  if (!iface) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  g_wfd_go_active = FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

static WFD_CLIENT_SLOT *lookup_wfd_client_locked(HANDLE h, DWORD *out_slot)
{
  ULONG_PTR v = (ULONG_PTR)h;
  if (!v || (v & 0xFFFF0000u) != WFD_CLIENT_MAGIC) {
    return nullptr;
  }

  DWORD slot = (DWORD)(v & 0xFFu);
  USHORT gen = (USHORT)((v >> 8) & 0xFFu);
  if (slot >= WLAN_MAX_WFD_CLIENTS) {
    return nullptr;
  }

  WFD_CLIENT_SLOT *c = &g_wfd_clients[slot];
  if (!c->in_use || (c->gen & 0xFFu) != gen) {
    return nullptr;
  }

  if (out_slot) {
    *out_slot = slot;
  }

  return c;
}

static DWORD validate_wfd_client_locked(HANDLE h)
{
  if (!h) {
    return ERROR_INVALID_PARAMETER;
  }

  return lookup_wfd_client_locked(h, nullptr)
    ? ERROR_SUCCESS
    : ERROR_INVALID_HANDLE;
}

static WFD_SESSION_SLOT *lookup_wfd_session_locked(HANDLE h)
{
  ULONG_PTR v = (ULONG_PTR)h;
  if (!v || (v & 0xFFFF0000u) != WFD_SESSION_MAGIC) {
    return nullptr;
  }

  DWORD slot = (DWORD)(v & 0xFFu);
  USHORT gen = (USHORT)((v >> 8) & 0xFFu);
  if (slot >= WLAN_MAX_WFD_SESSIONS) {
    return nullptr;
  }

  WFD_SESSION_SLOT *s = &g_wfd_sessions[slot];
  if (!s->in_use || (s->gen & 0xFFu) != gen) {
    return nullptr;
  }

  return s;
}

static WFD_OOB_SLOT *lookup_wfd_oob_locked(HANDLE h)
{
  ULONG_PTR v = (ULONG_PTR)h;
  if (!v || (v & 0xFFFF0000u) != WFD_OOB_MAGIC) {
    return nullptr;
  }

  DWORD slot = (DWORD)(v & 0xFFu);
  USHORT gen = (USHORT)((v >> 8) & 0xFFu);
  if (slot >= WLAN_MAX_WFD_OOB) {
    return nullptr;
  }

  WFD_OOB_SLOT *o = &g_wfd_oob[slot];
  if (!o->in_use || (o->gen & 0xFFu) != gen) {
    return nullptr;
  }

  return o;
}

static DWORD wfd_open_handle_common(
  DWORD client_version,
  PDWORD negotiated_version,
  PHANDLE client_handle,
  BOOL low_priv
) {
  if (!negotiated_version || !client_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  *negotiated_version = 0;
  *client_handle = nullptr;
  if (client_version == 0 || client_version > 2) {
    return ERROR_NOT_SUPPORTED;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD slot = WLAN_MAX_WFD_CLIENTS;
  for (DWORD i = 0; i < WLAN_MAX_WFD_CLIENTS; i++) {
    if (!g_wfd_clients[i].in_use) {
      slot = i;
      break;
    }
  }

  if (slot >= WLAN_MAX_WFD_CLIENTS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NO_SYSTEM_RESOURCES;
  }

  USHORT gen = ++g_handle_gen;
  if ((gen & 0xFFu) == 0) {
    gen = ++g_handle_gen;
  }

  WFD_CLIENT_SLOT *c = &g_wfd_clients[slot];
  memset(c, 0, sizeof(*c));
  c->in_use = TRUE;
  c->low_priv = low_priv;
  c->gen = gen;
  c->version = client_version;
  *negotiated_version = client_version;
  *client_handle = make_handle(WFD_CLIENT_MAGIC, gen, slot);
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

static DWORD wfd_close_handle_common(HANDLE client_handle)
{
  if (!client_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD slot = 0;
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, &slot);
  if (!c) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_INVALID_HANDLE;
  }

  for (DWORD i = 0; i < WLAN_MAX_WFD_SESSIONS; i++) {
    if (g_wfd_sessions[i].in_use && g_wfd_sessions[i].client_slot == slot) {
      memset(&g_wfd_sessions[i], 0, sizeof(g_wfd_sessions[i]));
    }
  }

  memset(c, 0, sizeof(*c));
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

static DWORD wfd_alloc_session_locked(
  DWORD client_slot,
  const BYTE *peer_mac,
  BOOL legacy,
  BOOL svc_session,
  PHANDLE out_session
) {
  DWORD slot = WLAN_MAX_WFD_SESSIONS;
  for (DWORD i = 0; i < WLAN_MAX_WFD_SESSIONS; i++) {
    if (!g_wfd_sessions[i].in_use) {
      slot = i;
      break;
    }
  }

  if (slot >= WLAN_MAX_WFD_SESSIONS) {
    return ERROR_NO_SYSTEM_RESOURCES;
  }

  USHORT gen = ++g_handle_gen;
  if ((gen & 0xFFu) == 0) {
    gen = ++g_handle_gen;
  }

  WFD_SESSION_SLOT *s = &g_wfd_sessions[slot];
  memset(s, 0, sizeof(*s));
  s->in_use = TRUE;
  s->gen = gen;
  s->client_slot = client_slot;
  s->legacy = legacy;
  s->svc_session = svc_session;
  s->state = 1;
  if (peer_mac) {
    memcpy(s->peer_mac, peer_mac, 6);
  }

  *out_session = make_handle(WFD_SESSION_MAGIC, gen, slot);
  return ERROR_SUCCESS;
}

static DWORD wfd_close_session_common(HANDLE session_handle)
{
  if (!session_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_SESSION_SLOT *s = lookup_wfd_session_locked(session_handle);
  if (!s) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_INVALID_HANDLE;
  }

  memset(s, 0, sizeof(*s));
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

static DWORD wfd_cancel_session_common(HANDLE session_handle)
{
  if (!session_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_SESSION_SLOT *s = lookup_wfd_session_locked(session_handle);
  if (!s) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_INVALID_HANDLE;
  }

  s->cancelled = TRUE;
  s->state = 0;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDOpenHandle(
  DWORD client_version,
  PDWORD negotiated_version,
  PHANDLE client_handle
) {
  return wfd_open_handle_common(
    client_version, negotiated_version, client_handle, FALSE
  );
}

DWORD WINAPI WFDOpenHandleInt(
  DWORD client_version,
  PDWORD negotiated_version,
  PHANDLE client_handle
) {
  return wfd_open_handle_common(
    client_version, negotiated_version, client_handle, FALSE
  );
}

DWORD WINAPI WFDLowPrivOpenHandleInt(
  DWORD client_version,
  PDWORD negotiated_version,
  PHANDLE client_handle
) {
  return wfd_open_handle_common(
    client_version, negotiated_version, client_handle, TRUE
  );
}

DWORD WINAPI WFDCloseHandle(HANDLE client_handle)
{
  return wfd_close_handle_common(client_handle);
}

DWORD WINAPI WFDCloseHandleInt(HANDLE client_handle)
{
  return wfd_close_handle_common(client_handle);
}

DWORD WINAPI WFDLowPrivCloseHandleInt(HANDLE client_handle)
{
  return wfd_close_handle_common(client_handle);
}

DWORD WINAPI WFDStartOpenSession(
  HANDLE client_handle,
  const BYTE *peer_mac,
  PVOID context,
  PVOID callback,
  PHANDLE session_handle
) {
  (void)context;
  if (session_handle) {
    *session_handle = nullptr;
  }

  if (!peer_mac || !callback || !session_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD cslot = 0;
  if (!lookup_wfd_client_locked(client_handle, &cslot)) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  DWORD err = wfd_alloc_session_locked(
    cslot, peer_mac, FALSE, FALSE, session_handle
  );
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDStartOpenSessionInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  PVOID params,
  DWORD flags,
  PVOID context,
  PVOID callback,
  PHANDLE session_handle
) {
  (void)params;
  (void)flags;
  return WFDStartOpenSession(
    client_handle, peer_mac, context, callback, session_handle
  );
}

DWORD WINAPI WFDCancelOpenSession(HANDLE session_handle)
{
  return wfd_cancel_session_common(session_handle);
}

DWORD WINAPI WFDCancelOpenSessionInt(HANDLE session_handle)
{
  return wfd_cancel_session_common(session_handle);
}

DWORD WINAPI WFDLowPrivCancelOpenSessionInt(HANDLE session_handle)
{
  return wfd_cancel_session_common(session_handle);
}

DWORD WINAPI WFDAbortSessionInt(HANDLE session_handle)
{
  return wfd_cancel_session_common(session_handle);
}

DWORD WINAPI WFDCloseSession(HANDLE session_handle)
{
  return wfd_close_session_common(session_handle);
}

DWORD WINAPI WFDCloseSessionInt(HANDLE session_handle)
{
  return wfd_close_session_common(session_handle);
}

DWORD WINAPI WFDLowPrivCloseSessionInt(HANDLE session_handle)
{
  return wfd_close_session_common(session_handle);
}

DWORD WINAPI WFDOpenLegacySession(
  HANDLE client_handle,
  const BYTE *peer_mac,
  PHANDLE session_handle,
  GUID *interface_guid
) {
  if (session_handle) {
    *session_handle = nullptr;
  }

  if (interface_guid) {
    memset(interface_guid, 0, sizeof(GUID));
  }

  if (!peer_mac || !session_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD cslot = 0;
  if (!lookup_wfd_client_locked(client_handle, &cslot)) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  DWORD err = wfd_alloc_session_locked(
    cslot, peer_mac, TRUE, FALSE, session_handle
  );
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDOpenLegacySessionInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  PHANDLE session_handle
) {
  return WFDOpenLegacySession(client_handle, peer_mac, session_handle, nullptr);
}

DWORD WINAPI WFDLowPrivOpenLegacySessionInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  PHANDLE session_handle
) {
  return WFDOpenLegacySession(client_handle, peer_mac, session_handle, nullptr);
}

DWORD WINAPI WFDCloseLegacySessionInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  HANDLE session_handle
) {
  (void)peer_mac;
  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  WFD_SESSION_SLOT *s = lookup_wfd_session_locked(session_handle);
  if (!s) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return session_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
  }

  memset(s, 0, sizeof(*s));
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDLowPrivCloseLegacySessionInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  HANDLE session_handle
) {
  return WFDCloseLegacySessionInt(client_handle, peer_mac, session_handle);
}

DWORD WINAPI WFDConfigureFirewallForSessionInt(
  HANDLE session_handle,
  BOOL enable
) {
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_SESSION_SLOT *s = lookup_wfd_session_locked(session_handle);
  if (!s) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return session_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
  }

  s->firewall_configured = enable ? TRUE : FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDLowPrivConfigureFirewallForSessionInt(
  HANDLE session_handle,
  BOOL enable
) {
  return WFDConfigureFirewallForSessionInt(session_handle, enable);
}

DWORD WINAPI WFDGetSessionEndpointPairsInt(
  HANDLE session_handle,
  PVOID *local_addr,
  PVOID *remote_addr
) {
  if (local_addr) {
    *local_addr = nullptr;
  }

  if (remote_addr) {
    *remote_addr = nullptr;
  }

  if (!local_addr || !remote_addr) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WFD_SESSION_SLOT *s = lookup_wfd_session_locked(session_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  if (!s) {
    return session_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
  }

  return ERROR_INVALID_STATE;
}

DWORD WINAPI WFDLowPrivGetSessionEndpointPairsInt(
  HANDLE session_handle,
  PVOID *local_addr,
  PVOID *remote_addr
) {
  return WFDGetSessionEndpointPairsInt(session_handle, local_addr, remote_addr);
}

DWORD WINAPI WFDQueryPropertyInt(
  HANDLE client_handle,
  DWORD prop_id,
  PDWORD out_size,
  PVOID *out_data
) {
  if (out_size) {
    *out_size = 0;
  }

  if (out_data) {
    *out_data = nullptr;
  }

  if (!out_size || !out_data || prop_id >= 16u) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  DWORD val = c->props[prop_id];
  ReleaseSRWLockShared(&g_wlan_lock);
  PDWORD buf = WlanAllocateMemory(sizeof(DWORD));
  if (!buf) {
    return ERROR_OUTOFMEMORY;
  }

  *buf = val;
  *out_size = sizeof(DWORD);
  *out_data = buf;
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDLowPrivQueryPropertyInt(
  HANDLE client_handle,
  DWORD prop_id,
  PDWORD out_size,
  PVOID *out_data
) {
  return WFDQueryPropertyInt(client_handle, prop_id, out_size, out_data);
}

DWORD WINAPI WFDSetPropertyInt(
  HANDLE client_handle,
  DWORD prop_id,
  DWORD data_size,
  const VOID *data
) {
  if (!data || data_size < sizeof(DWORD) || prop_id >= 16u) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->props[prop_id] = *(const DWORD *)data;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDLowPrivSetPropertyInt(
  HANDLE client_handle,
  DWORD prop_id,
  DWORD data_size,
  const VOID *data
) {
  return WFDSetPropertyInt(client_handle, prop_id, data_size, data);
}

DWORD WINAPI WFDRegisterNotificationInt(
  HANDLE client_handle,
  DWORD sources,
  BOOL ignore_dup,
  PVOID callback,
  PVOID context,
  PDWORD prev_sources
) {
  (void)ignore_dup;
  if (sources && !callback) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  if (prev_sources) {
    *prev_sources = c->notif_cb ? 1u : 0u;
  }

  c->notif_cb = sources ? callback : nullptr;
  c->notif_ctx = sources ? context : nullptr;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDLowPrivRegisterNotificationInt(
  HANDLE client_handle,
  DWORD sources,
  BOOL ignore_dup,
  PVOID callback,
  PVOID context,
  PDWORD prev_sources
) {
  return WFDRegisterNotificationInt(
    client_handle, sources, ignore_dup, callback, context, prev_sources
  );
}

DWORD WINAPI WFDRegisterVMgrCallerInt(
  HANDLE client_handle,
  DWORD caller_type,
  PVOID reserved
) {
  (void)caller_type;
  if (reserved) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->vmgr_registered = TRUE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDLowPrivRegisterVMgrCallerInt(
  HANDLE client_handle,
  DWORD caller_type,
  PVOID reserved
) {
  return WFDRegisterVMgrCallerInt(client_handle, caller_type, reserved);
}

DWORD WINAPI WFDUnregisterVMgrCallerInt(HANDLE client_handle)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->vmgr_registered = FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDLowPrivUnregisterVMgrCallerInt(HANDLE client_handle)
{
  return WFDUnregisterVMgrCallerInt(client_handle);
}

DWORD WINAPI WFDIsInterfaceWiFiDirect(
  GUID interface_guid,
  PBOOL is_wfd,
  PDWORD wfd_role
) {
  if (is_wfd) {
    *is_wfd = FALSE;
  }

  if (wfd_role) {
    *wfd_role = 0;
  }

  if (!is_wfd) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(&interface_guid);
  if (iface && iface->virtual_type >= 2u) {
    *is_wfd = TRUE;
    if (wfd_role) {
      *wfd_role = iface->virtual_type;
    }
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDIsWiFiDirectRunningOnWiFiAdapter(
  GUID interface_guid,
  PBOOL is_running
) {
  if (!is_running) {
    return ERROR_INVALID_PARAMETER;
  }

  *is_running = FALSE;
  AcquireSRWLockShared(&g_wlan_lock);
  WLAN_INTERFACE_ENTRY *iface = find_iface_locked(&interface_guid);
  if (iface && g_wfd_go_active) {
    *is_running = TRUE;
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDLowPrivIsWfdSupportedInt(PBOOL is_supported)
{
  if (!is_supported) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  wlan_sync_ifaces_locked(FALSE);
  *is_supported = g_iface_count > 0 ? TRUE : FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDUpdateDeviceVisibility(BOOL visible)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  for (DWORD i = 0; i < WLAN_MAX_WFD_CLIENTS; i++) {
    if (g_wfd_clients[i].in_use) {
      g_wfd_clients[i].device_visible = visible ? TRUE : FALSE;
    }
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDResetSelectedWfdMgrInt(HANDLE client_handle)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  memset(&c->selected_mgr, 0, sizeof(GUID));
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDSetSelectedWfdMgrInt(
  HANDLE client_handle,
  const GUID *mgr_guid
) {
  if (!mgr_guid) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->selected_mgr = *mgr_guid;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDSetAdditionalIEsInt(
  HANDLE client_handle,
  const WLAN_RAW_DATA_ *ies
) {
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  if (!ies || !ies->dwDataSize) {
    c->additional_ies_len = 0;
  }
  else {
    DWORD n = ies->dwDataSize;
    if (n > sizeof(c->additional_ies)) {
      n = sizeof(c->additional_ies);
    }

    memcpy(c->additional_ies, ies->DataBlob, n);
    c->additional_ies_len = n;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDSetSecondaryDeviceTypeListInt(
  HANDLE client_handle,
  const WLAN_RAW_DATA_ *type_list
) {
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  if (!type_list || !type_list->dwDataSize) {
    c->sec_dev_types_len = 0;
  }
  else {
    DWORD n = type_list->dwDataSize;
    if (n > sizeof(c->sec_dev_types)) {
      n = sizeof(c->sec_dev_types);
    }

    memcpy(c->sec_dev_types, type_list->DataBlob, n);
    c->sec_dev_types_len = n;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDDiscoverDevicesInt(
  HANDLE client_handle,
  DWORD timeout_ms,
  PVOID params
) {
  (void)timeout_ms;
  (void)params;
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->discovering = TRUE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDDiscoverDevicesExInt(
  HANDLE client_handle,
  DWORD timeout_ms,
  PVOID params,
  DWORD flags
) {
  (void)flags;
  return WFDDiscoverDevicesInt(client_handle, timeout_ms, params);
}

DWORD WINAPI WFDStopDiscoverDevicesInt(HANDLE client_handle)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->discovering = FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDStopDiscoverDevicesExInt(HANDLE client_handle, DWORD flags)
{
  (void)flags;
  return WFDStopDiscoverDevicesInt(client_handle);
}

DWORD WINAPI WFDStartBackgroundDiscoveryInt(
  HANDLE client_handle,
  PVOID params
) {
  (void)params;
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->bg_discovering = TRUE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDStopBackgroundDiscoveryInt(HANDLE client_handle)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->bg_discovering = FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDStartOffloadedDiscoveryInt(
  HANDLE client_handle,
  PVOID params
) {
  (void)params;
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->offloaded_discovering = TRUE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDStopOffloadedDiscoveryInt(HANDLE client_handle)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->offloaded_discovering = FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDFlushVisibleDeviceListInt(HANDLE client_handle)
{
  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDGetVisibleDevicesInt(HANDLE client_handle, PVOID *device_list)
{
  if (device_list) {
    *device_list = nullptr;
  }

  if (!device_list) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  if (err != ERROR_SUCCESS) {
    return err;
  }

  PDWORD out = WlanAllocateMemory(16);
  if (!out) {
    return ERROR_OUTOFMEMORY;
  }

  out[0] = 0;
  *device_list = out;
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDGetVisibleDevicesExInt(
  HANDLE client_handle,
  DWORD flags,
  PVOID *device_list
) {
  (void)flags;
  return WFDGetVisibleDevicesInt(client_handle, device_list);
}

DWORD WINAPI WFDDiscoverDeviceServiceInformationInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  DWORD query_len,
  const BYTE *query_buf,
  PVOID callback,
  PVOID context
) {
  (void)callback;
  (void)context;
  if (!peer_mac || (query_len && !query_buf)) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDAcceptConnectRequestAndOpenSessionInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  PVOID params,
  PVOID callback,
  PVOID context,
  PHANDLE session_handle
) {
  (void)params;
  (void)callback;
  (void)context;
  if (session_handle) {
    *session_handle = nullptr;
  }

  if (!peer_mac || !session_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD cslot = 0;
  if (!lookup_wfd_client_locked(client_handle, &cslot)) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  DWORD err = wfd_alloc_session_locked(
    cslot, peer_mac, FALSE, FALSE, session_handle
  );
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDAcceptGroupRequestAndOpenSessionInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  PVOID group_params,
  DWORD flags,
  PVOID wps_info,
  PVOID key_info,
  PVOID extra1,
  PVOID extra2,
  PVOID callback,
  PVOID context,
  PHANDLE session_handle
) {
  (void)group_params;
  (void)flags;
  (void)wps_info;
  (void)key_info;
  (void)extra1;
  (void)extra2;
  return WFDAcceptConnectRequestAndOpenSessionInt(
    client_handle, peer_mac, nullptr, callback, context, session_handle
  );
}

DWORD WINAPI WFDDeclineConnectRequestInt(
  HANDLE client_handle,
  const BYTE *peer_mac
) {
  if (!peer_mac) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDDeclineGroupRequestInt(
  HANDLE client_handle,
  const BYTE *peer_mac
) {
  return WFDDeclineConnectRequestInt(client_handle, peer_mac);
}

DWORD WINAPI WFDLowPrivDeclineDeviceApiConnectionRequestInt(
  HANDLE client_handle,
  const BYTE *peer_mac
) {
  return WFDDeclineConnectRequestInt(client_handle, peer_mac);
}

DWORD WINAPI WFDForceDisconnectInt(HANDLE client_handle, const BYTE *peer_mac)
{
  if (!peer_mac) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  for (DWORD i = 0; i < WLAN_MAX_WFD_SESSIONS; i++) {
    if (g_wfd_sessions[i].in_use &&
        memcmp(g_wfd_sessions[i].peer_mac, peer_mac, 6) == 0) {
      g_wfd_sessions[i].state = 0;
    }
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDForceDisconnectLegacyPeerInt(
  HANDLE client_handle,
  const GUID *interface_guid,
  const BYTE *peer_mac
) {
  (void)interface_guid;
  return WFDForceDisconnectInt(client_handle, peer_mac);
}

DWORD WINAPI WFDGetDefaultGroupProfileInt(
  HANDLE client_handle,
  PWSTR *out_xml
) {
  if (out_xml) {
    *out_xml = nullptr;
  }

  if (!out_xml) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  if (err != ERROR_SUCCESS) {
    return err;
  }

  WLAN_DOT11_SSID ssid;
  memset(&ssid, 0, sizeof(ssid));
  memcpy(ssid.ucSSID, "DIRECT-WFD", 10);
  ssid.uSSIDLength = 10;
  DWORD reason = 0;
  return WlanGenerateProfileXmlBasicSettings(
    &ssid, 1, 7, 4, L"12345678", FALSE, FALSE, 0, out_xml, &reason
  );
}

DWORD WINAPI WFDGetDeviceDescriptorForPendingRequestInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  PDWORD out_size,
  PVOID *out_desc
) {
  if (out_size) {
    *out_size = 0;
  }

  if (out_desc) {
    *out_desc = nullptr;
  }

  if (!peer_mac || !out_size || !out_desc) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  return err == ERROR_SUCCESS ? ERROR_NOT_FOUND : err;
}

DWORD WINAPI WFDLowPrivGetPendingGroupRequestDetailsInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  PVOID *out_details
) {
  if (out_details) {
    *out_details = nullptr;
  }

  if (!peer_mac || !out_details) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  return err == ERROR_SUCCESS ? ERROR_NOT_FOUND : err;
}

DWORD WINAPI WFDGetPrimaryAdapterStateInt(
  HANDLE client_handle,
  PDWORD adapter_state
) {
  if (adapter_state) {
    *adapter_state = 0;
  }

  if (!adapter_state) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  wlan_sync_ifaces_locked(FALSE);
  DWORD err = validate_wfd_client_locked(client_handle);
  if (err == ERROR_SUCCESS) {
    *adapter_state = g_iface_count > 0 ? 1u : 0u;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDGetProfileKeyInfoInt(
  HANDLE client_handle,
  PCWSTR profile_name,
  PDWORD key_type,
  PDWORD key_len,
  PBYTE *key_data
) {
  if (key_type) {
    *key_type = 0;
  }

  if (key_len) {
    *key_len = 0;
  }

  if (key_data) {
    *key_data = nullptr;
  }

  if (!profile_name || !key_len || !key_data) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  return err == ERROR_SUCCESS ? ERROR_NOT_FOUND : err;
}

DWORD WINAPI WFDCreateDHPrivatePublicKeyPairInt(
  PBYTE priv_key,
  PDWORD priv_len,
  PBYTE pub_key,
  PDWORD pub_len
) {
  if (!priv_len || !pub_len) {
    return ERROR_INVALID_PARAMETER;
  }

  DWORD need = 192u;
  if (!priv_key || !pub_key || *priv_len < need || *pub_len < need) {
    *priv_len = need;
    *pub_len = need;
    return ERROR_INSUFFICIENT_BUFFER;
  }

  ULONGLONG seed = GetTickCount64() ^ 0x9E3779B97F4A7C15ULL;
  for (DWORD i = 0; i < need; i++) {
    seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
    priv_key[i] = (BYTE)(seed >> 56);
    pub_key[i] = (BYTE)((seed >> 48) ^ (i * 0x5Du));
  }

  *priv_len = need;
  *pub_len = need;
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDGetNFCCarrierConfigBlobInt(
  HANDLE client_handle,
  DWORD config_type,
  DWORD flags,
  PVOID params,
  PDWORD out_len,
  PBYTE *out_blob
) {
  (void)config_type;
  (void)flags;
  (void)params;
  if (out_len) {
    *out_len = 0;
  }

  if (out_blob) {
    *out_blob = nullptr;
  }

  if (!out_len || !out_blob) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  if (err != ERROR_SUCCESS) {
    return err;
  }

  PBYTE blob = WlanAllocateMemory(16);
  if (!blob) {
    return ERROR_OUTOFMEMORY;
  }

  blob[0] = 0x10;
  blob[1] = 0x4A;
  blob[2] = 0x00;
  blob[3] = 0x01;
  blob[4] = 0x10;
  *out_len = 16;
  *out_blob = blob;
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDGetOOBBlob(
  HANDLE oob_handle,
  DWORD blob_type,
  DWORD flags,
  PVOID params,
  PDWORD out_len,
  PBYTE *out_blob
) {
  (void)blob_type;
  (void)flags;
  (void)params;
  if (out_len) {
    *out_len = 0;
  }

  if (out_blob) {
    *out_blob = nullptr;
  }

  if (!out_len || !out_blob) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WFD_OOB_SLOT *o = lookup_wfd_oob_locked(oob_handle);
  if (!o) {
    DWORD err = oob_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockShared(&g_wlan_lock);
    return err;
  }

  DWORD len = o->blob_len ? o->blob_len : 16u;
  PBYTE copy = WlanAllocateMemory(len);
  if (!copy) {
    ReleaseSRWLockShared(&g_wlan_lock);
    return ERROR_OUTOFMEMORY;
  }

  if (o->blob_len) {
    memcpy(copy, o->blob, o->blob_len);
  }

  ReleaseSRWLockShared(&g_wlan_lock);
  *out_len = len;
  *out_blob = copy;
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDParseOOBBlob(
  const BYTE *blob,
  DWORD blob_len,
  PVOID *out_parsed
) {
  if (out_parsed) {
    *out_parsed = nullptr;
  }

  if (!blob || blob_len < 4u || !out_parsed) {
    return ERROR_INVALID_PARAMETER;
  }

  PBYTE copy = WlanAllocateMemory(blob_len);
  if (!copy) {
    return ERROR_OUTOFMEMORY;
  }

  memcpy(copy, blob, blob_len);
  *out_parsed = copy;
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDParseOOBBlobTypeAndGetPayloadInt(
  const BYTE *blob,
  DWORD blob_len,
  PDWORD out_type,
  PDWORD out_payload_len,
  PBYTE *out_payload
) {
  if (out_type) {
    *out_type = 0;
  }

  if (out_payload_len) {
    *out_payload_len = 0;
  }

  if (out_payload) {
    *out_payload = nullptr;
  }

  if (!blob || blob_len < 4u || !out_type || !out_payload_len || !out_payload) {
    return ERROR_INVALID_PARAMETER;
  }

  PBYTE copy = WlanAllocateMemory(blob_len);
  if (!copy) {
    return ERROR_OUTOFMEMORY;
  }

  memcpy(copy, blob, blob_len);
  *out_type = (DWORD)blob[0];
  *out_payload_len = blob_len;
  *out_payload = copy;
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDParseProfileXmlInt(
  PCWSTR profile_xml,
  PVOID *out_profile,
  PDWORD reason_code
) {
  return WpParseProfileXml(profile_xml, out_profile, reason_code, 0);
}

DWORD WINAPI WFDParseWfaNfcCarrierConfigBlobInt(
  const BYTE *blob,
  DWORD blob_len,
  PVOID *out_config
) {
  return WFDParseOOBBlob(blob, blob_len, out_config);
}

static DWORD wfd_start_oob_common(
  BOOL is_listener,
  const BYTE *blob,
  DWORD blob_len,
  PHANDLE out_handle
) {
  if (out_handle) {
    *out_handle = nullptr;
  }

  if (!out_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD slot = WLAN_MAX_WFD_OOB;
  for (DWORD i = 0; i < WLAN_MAX_WFD_OOB; i++) {
    if (!g_wfd_oob[i].in_use) {
      slot = i;
      break;
    }
  }

  if (slot >= WLAN_MAX_WFD_OOB) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NO_SYSTEM_RESOURCES;
  }

  USHORT gen = ++g_handle_gen;
  if ((gen & 0xFFu) == 0) {
    gen = ++g_handle_gen;
  }

  WFD_OOB_SLOT *o = &g_wfd_oob[slot];
  memset(o, 0, sizeof(*o));
  o->in_use = TRUE;
  o->gen = gen;
  o->is_listener = is_listener;
  if (blob && blob_len) {
    DWORD n = blob_len > sizeof(o->blob) ? sizeof(o->blob) : blob_len;
    memcpy(o->blob, blob, n);
    o->blob_len = n;
  }

  *out_handle = make_handle(WFD_OOB_MAGIC, gen, slot);
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDStartConnectorPairWithOOB(
  const BYTE *blob,
  DWORD blob_len,
  PVOID callback,
  PVOID context,
  PHANDLE oob_handle
) {
  (void)callback;
  (void)context;
  if (!blob || !blob_len) {
    return ERROR_INVALID_PARAMETER;
  }

  return wfd_start_oob_common(FALSE, blob, blob_len, oob_handle);
}

DWORD WINAPI WFDStartListenerPairWithOOB(
  DWORD flags,
  const BYTE *blob,
  DWORD blob_len,
  PVOID params,
  PVOID callback,
  PVOID context,
  PHANDLE oob_handle
) {
  (void)flags;
  (void)params;
  (void)callback;
  (void)context;
  return wfd_start_oob_common(TRUE, blob, blob_len, oob_handle);
}

DWORD WINAPI WFDCancelConnectorPairWithOOB(HANDLE oob_handle)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_OOB_SLOT *o = lookup_wfd_oob_locked(oob_handle);
  if (!o) {
    DWORD err = oob_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  o->cancelled = TRUE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDCancelListenerPairWithOOB(HANDLE oob_handle)
{
  return WFDCancelConnectorPairWithOOB(oob_handle);
}

DWORD WINAPI WFDCloseOOBPairingSession(HANDLE oob_handle)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_OOB_SLOT *o = lookup_wfd_oob_locked(oob_handle);
  if (!o) {
    DWORD err = oob_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  memset(o, 0, sizeof(*o));
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDPairCancelInt(HANDLE session_handle)
{
  return wfd_cancel_session_common(session_handle);
}

DWORD WINAPI WFDPairCancelByDeviceAddressInt(
  HANDLE client_handle,
  const BYTE *peer_mac
) {
  return WFDForceDisconnectInt(client_handle, peer_mac);
}

DWORD WINAPI WFDPairContinuePairWithDeviceInt(
  HANDLE session_handle,
  PVOID auth_data,
  DWORD flags
) {
  (void)auth_data;
  (void)flags;
  AcquireSRWLockShared(&g_wlan_lock);
  WFD_SESSION_SLOT *s = lookup_wfd_session_locked(session_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  if (!s) {
    return session_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
  }

  return ERROR_SUCCESS;
}

DWORD WINAPI WFDPairEnumerateCeremoniesInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  DWORD flags,
  PVOID params,
  PVOID callback,
  PVOID context,
  PHANDLE session_handle
) {
  (void)flags;
  (void)params;
  (void)callback;
  (void)context;
  if (session_handle) {
    *session_handle = nullptr;
  }

  if (!peer_mac || !session_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD cslot = 0;
  if (!lookup_wfd_client_locked(client_handle, &cslot)) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  DWORD err = wfd_alloc_session_locked(
    cslot, peer_mac, FALSE, FALSE, session_handle
  );
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDPairSelectCeremonyInt(
  HANDLE session_handle,
  DWORD ceremony,
  PVOID auth_data
) {
  (void)ceremony;
  (void)auth_data;
  AcquireSRWLockShared(&g_wlan_lock);
  WFD_SESSION_SLOT *s = lookup_wfd_session_locked(session_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  if (!s) {
    return session_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
  }

  return ERROR_SUCCESS;
}

DWORD WINAPI WFDPairWithDeviceAndOpenSessionInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  DWORD ceremony,
  PVOID params,
  PVOID callback,
  PVOID context,
  PHANDLE session_handle
) {
  (void)ceremony;
  return WFDStartOpenSessionInt(
    client_handle, peer_mac, params, 0, context, callback, session_handle
  );
}

DWORD WINAPI WFDPairWithDeviceAndOpenSessionExInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  DWORD ceremony,
  DWORD flags,
  PVOID params,
  PVOID callback,
  PVOID context,
  PHANDLE session_handle
) {
  (void)ceremony;
  return WFDStartOpenSessionInt(
    client_handle, peer_mac, params, flags, context, callback, session_handle
  );
}

DWORD WINAPI WFDStartUsingGroupInt(
  HANDLE client_handle,
  PVOID group_params,
  PHANDLE group_handle
) {
  (void)group_params;
  if (group_handle) {
    *group_handle = nullptr;
  }

  if (!group_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD cslot = 0;
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, &cslot);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->group_active = TRUE;
  DWORD err = wfd_alloc_session_locked(
    cslot, nullptr, FALSE, FALSE, group_handle
  );
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDStartUsingGroupExInt(
  HANDLE client_handle,
  PVOID group_params,
  DWORD flags,
  PHANDLE group_handle
) {
  (void)flags;
  return WFDStartUsingGroupInt(client_handle, group_params, group_handle);
}

DWORD WINAPI WFDLowPrivStartUsingGroupInt(
  HANDLE client_handle,
  PVOID group_params,
  DWORD flags,
  PHANDLE group_handle
) {
  (void)flags;
  return WFDStartUsingGroupInt(client_handle, group_params, group_handle);
}

DWORD WINAPI WFDStopUsingGroupInt(HANDLE client_handle, HANDLE group_handle)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->group_active = FALSE;
  if (group_handle) {
    WFD_SESSION_SLOT *s = lookup_wfd_session_locked(group_handle);
    if (s) {
      memset(s, 0, sizeof(*s));
    }
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDLowPrivStopUsingGroupInt(
  HANDLE client_handle,
  HANDLE group_handle
) {
  return WFDStopUsingGroupInt(client_handle, group_handle);
}

DWORD WINAPI WFDLowPrivOpenSessionByDafObjectIdInt(
  HANDLE client_handle,
  PCWSTR daf_object_id,
  PVOID params,
  DWORD flags,
  DWORD ceremony,
  DWORD timeout_ms,
  PVOID extra1,
  PVOID extra2,
  PVOID callback,
  PVOID context,
  PHANDLE session_handle
) {
  (void)params;
  (void)flags;
  (void)ceremony;
  (void)timeout_ms;
  (void)extra1;
  (void)extra2;
  (void)callback;
  (void)context;
  if (session_handle) {
    *session_handle = nullptr;
  }

  if (!daf_object_id || !*daf_object_id || !session_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD cslot = 0;
  if (!lookup_wfd_client_locked(client_handle, &cslot)) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  DWORD err = wfd_alloc_session_locked(
    cslot, nullptr, FALSE, FALSE, session_handle
  );
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDLowPrivStartDeviceApiConnectionRequestListenerInt(
  HANDLE client_handle
) {
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->listener_active = TRUE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDLowPrivStopDeviceApiConnectionRequestListenerInt(
  HANDLE client_handle
) {
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_CLIENT_SLOT *c = lookup_wfd_client_locked(client_handle, nullptr);
  if (!c) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  c->listener_active = FALSE;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDSvcLowPrivOpenAdvertiserSessionInt(
  HANDLE client_handle,
  PVOID params,
  PVOID callback,
  PVOID context,
  PHANDLE session_handle
) {
  (void)params;
  (void)callback;
  (void)context;
  if (session_handle) {
    *session_handle = nullptr;
  }

  if (!session_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD cslot = 0;
  if (!lookup_wfd_client_locked(client_handle, &cslot)) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  DWORD err = wfd_alloc_session_locked(
    cslot, nullptr, FALSE, TRUE, session_handle
  );
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDSvcLowPrivOpenSeekerSessionInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  PVOID svc_info,
  DWORD flags,
  PVOID callback,
  PVOID context,
  PHANDLE session_handle
) {
  (void)svc_info;
  (void)flags;
  (void)callback;
  (void)context;
  if (session_handle) {
    *session_handle = nullptr;
  }

  if (!peer_mac || !session_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD cslot = 0;
  if (!lookup_wfd_client_locked(client_handle, &cslot)) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  DWORD err = wfd_alloc_session_locked(
    cslot, peer_mac, FALSE, TRUE, session_handle
  );
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDSvcLowPrivAcceptSessionInt(
  HANDLE session_handle,
  PVOID params,
  DWORD flags
) {
  (void)params;
  (void)flags;
  AcquireSRWLockExclusive(&g_wlan_lock);
  WFD_SESSION_SLOT *s = lookup_wfd_session_locked(session_handle);
  if (!s) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return session_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
  }

  s->state = 2;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDSvcLowPrivCancelSessionInt(HANDLE session_handle)
{
  return wfd_cancel_session_common(session_handle);
}

DWORD WINAPI WFDSvcLowPrivCloseSessionInt(HANDLE session_handle)
{
  return wfd_close_session_common(session_handle);
}

DWORD WINAPI WFDSvcLowPrivConfigureSessionInt(
  HANDLE session_handle,
  DWORD config_type,
  DWORD data_size,
  const VOID *data
) {
  (void)config_type;
  if (data_size && !data) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_wlan_lock);
  WFD_SESSION_SLOT *s = lookup_wfd_session_locked(session_handle);
  ReleaseSRWLockShared(&g_wlan_lock);
  if (!s) {
    return session_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
  }

  return ERROR_SUCCESS;
}

DWORD WINAPI WFDSvcLowPrivConnectSessionInt(
  HANDLE session_handle,
  PVOID params,
  DWORD flags
) {
  return WFDSvcLowPrivAcceptSessionInt(session_handle, params, flags);
}

DWORD WINAPI WFDSvcLowPrivGetProvisioningInfoInt(
  HANDLE client_handle,
  const BYTE *peer_mac,
  PCWSTR service_name,
  DWORD flags,
  PVOID params,
  PVOID callback,
  PVOID context,
  PHANDLE session_handle
) {
  (void)service_name;
  (void)flags;
  (void)params;
  (void)callback;
  (void)context;
  if (session_handle) {
    *session_handle = nullptr;
  }

  if (!peer_mac || !session_handle) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD cslot = 0;
  if (!lookup_wfd_client_locked(client_handle, &cslot)) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  DWORD err = wfd_alloc_session_locked(
    cslot, peer_mac, FALSE, TRUE, session_handle
  );
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return err;
}

DWORD WINAPI WFDSvcLowPrivGetSessionEndpointPairsInt(
  HANDLE session_handle,
  PVOID *local_addr,
  PVOID *remote_addr
) {
  return WFDGetSessionEndpointPairsInt(session_handle, local_addr, remote_addr);
}

DWORD WINAPI WFDSvcLowPrivPublishServiceInt(
  HANDLE client_handle,
  PCWSTR service_name,
  DWORD info_len,
  const BYTE *info,
  PDWORD service_id
) {
  if (service_id) {
    *service_id = 0;
  }

  if (!service_name || !*service_name || (info_len && !info)) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD cslot = 0;
  if (!lookup_wfd_client_locked(client_handle, &cslot)) {
    DWORD err = client_handle ? ERROR_INVALID_HANDLE : ERROR_INVALID_PARAMETER;
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  DWORD slot = WLAN_MAX_WFD_SERVICES;
  for (DWORD i = 0; i < WLAN_MAX_WFD_SERVICES; i++) {
    if (!g_wfd_services[i].in_use) {
      slot = i;
      break;
    }
  }

  if (slot >= WLAN_MAX_WFD_SERVICES) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NO_SYSTEM_RESOURCES;
  }

  WFD_SVC_ENTRY *e = &g_wfd_services[slot];
  memset(e, 0, sizeof(*e));
  e->in_use = TRUE;
  e->client_slot = cslot;
  DWORD nlen = (DWORD)lstrlenW(service_name);
  if (nlen >= 64u) {
    nlen = 63u;
  }

  memcpy(e->name, service_name, (SIZE_T)nlen * sizeof(WCHAR));
  e->name[nlen] = 0;
  if (info_len) {
    DWORD cpy = info_len > sizeof(e->info) ? sizeof(e->info) : info_len;
    memcpy(e->info, info, cpy);
    e->info_len = cpy;
  }

  if (service_id) {
    *service_id = slot + 1u;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WFDSvcLowPrivUnpublishServiceInt(
  HANDLE client_handle,
  DWORD service_id
) {
  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  if (service_id == 0 || service_id > WLAN_MAX_WFD_SERVICES ||
      !g_wfd_services[service_id - 1u].in_use) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return ERROR_NOT_FOUND;
  }

  memset(&g_wfd_services[service_id - 1u], 0, sizeof(WFD_SVC_ENTRY));
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WiFiDisplayResetSinkStateInt(HANDLE client_handle)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  DWORD err = validate_wfd_client_locked(client_handle);
  if (err != ERROR_SUCCESS) {
    ReleaseSRWLockExclusive(&g_wlan_lock);
    return err;
  }

  if (!g_wfd_sink_client || g_wfd_sink_client == client_handle) {
    g_wfd_sink_state = 0;
  }

  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WiFiDisplaySetSinkClientHandleInt(HANDLE client_handle)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  if (client_handle) {
    DWORD err = validate_wfd_client_locked(client_handle);
    if (err != ERROR_SUCCESS) {
      ReleaseSRWLockExclusive(&g_wlan_lock);
      return err;
    }
  }

  g_wfd_sink_client = client_handle;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}

DWORD WINAPI WiFiDisplaySetSinkStateInt(DWORD state)
{
  AcquireSRWLockExclusive(&g_wlan_lock);
  g_wfd_sink_state = state;
  ReleaseSRWLockExclusive(&g_wlan_lock);
  return ERROR_SUCCESS;
}
