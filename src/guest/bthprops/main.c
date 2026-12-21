#define BLUETOOTHAPI
#include <mime/win32/bluetoothapis.h>
#include <mime/ntapi.h>

#define ERROR_REVISION_MISMATCH 1306L
#define BTH_PARAMS_PATH \
  L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Services\\BTHPORT\\Parameters"
#define BTH_DEVICES_PATH \
  L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Services\\BTHPORT\\Parameters\\Devices"

#define BTH_RADIO_FIND_MAGIC 0x42545246u
#define BTH_DEV_FIND_MAGIC 0x42544446u
#define BTH_MAX_OPEN_RADIOS 32
#define BTH_MAX_DEVS 32

typedef struct BTH_RADIO_STATE {
  BOOL present;
  DWORD flags;
  ULONGLONG address;
  ULONG cod;
  USHORT manufacturer;
  USHORT lmp_subversion;
  UCHAR lmp_version;
  UCHAR bt_major;
  UCHAR bt_minor;
  WCHAR name[BLUETOOTH_MAX_NAME_SIZE];
} BTH_RADIO_STATE;

typedef struct BTH_RADIO_FIND {
  DWORD magic;
  BOOL done;
} BTH_RADIO_FIND;

typedef struct BTH_DEV_FIND {
  DWORD magic;
  DWORD index;
  DWORD count;
  BLUETOOTH_DEVICE_INFO items[BTH_MAX_DEVS];
} BTH_DEV_FIND;

static SRWLOCK g_bth_lock = SRWLOCK_INIT;
static HANDLE g_radio_handles[BTH_MAX_OPEN_RADIOS];
static BOOL g_discovery_override_set;
static BOOL g_discovery_override;
static BOOL g_connectable_override_set;
static BOOL g_connectable_override;

DWORD service_error(void);

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
  return TRUE;
}

static HANDLE nt_open_key(PCWSTR path, ACCESS_MASK access)
{
  UNICODE_STRING u;
  u.Buffer = (PWSTR)path;
  u.Length = (USHORT)(lstrlenW(path) * sizeof(WCHAR));
  u.MaximumLength = (USHORT)(u.Length + sizeof(WCHAR));
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
  HANDLE key = nullptr;
  if (!NT_SUCCESS(NtOpenKey(&key, access, &oa))) {
    return nullptr;
  }
  return key;
}

static BOOL nt_query_val(
  HANDLE key, PCWSTR name, ULONG *type_out, void *buf, ULONG cap,
  ULONG *len_out)
{
  UNICODE_STRING u;
  u.Buffer = (PWSTR)name;
  u.Length = (USHORT)(lstrlenW(name) * sizeof(WCHAR));
  u.MaximumLength = (USHORT)(u.Length + sizeof(WCHAR));
  BYTE raw[600];
  ULONG ret = 0;
  if (!NT_SUCCESS(NtQueryValueKey(key, &u, 2 /* Partial */, raw, sizeof(raw),
                                  &ret)) ||
      ret < 12) {
    return FALSE;
  }
  ULONG type = 0;
  ULONG data_len = 0;
  memcpy(&type, raw + 4, 4);
  memcpy(&data_len, raw + 8, 4);
  if (12 + data_len > ret) {
    data_len = ret - 12;
  }
  if (type_out) {
    *type_out = type;
  }
  if (len_out) {
    *len_out = data_len;
  }
  ULONG copy = data_len < cap ? data_len : cap;
  if (buf && copy) {
    memcpy(buf, raw + 12, copy);
  }
  return TRUE;
}

static BOOL nt_query_dword(HANDLE key, PCWSTR name, DWORD *out)
{
  ULONG type = 0, len = 0;
  DWORD v = 0;
  if (!nt_query_val(key, name, &type, &v, sizeof(v), &len) || len < 4) {
    return FALSE;
  }
  *out = v;
  return TRUE;
}

static BOOL nt_query_qword(HANDLE key, PCWSTR name, ULONGLONG *out)
{
  ULONG type = 0, len = 0;
  ULONGLONG v = 0;
  if (!nt_query_val(key, name, &type, &v, sizeof(v), &len) || len < 8) {
    return FALSE;
  }
  *out = v;
  return TRUE;
}

static BOOL nt_query_wstr(HANDLE key, PCWSTR name, WCHAR *out, ULONG cap)
{
  ULONG type = 0, len = 0;
  BYTE buf[512] = {};
  if (!nt_query_val(key, name, &type, buf, sizeof(buf) - 2, &len) || !len) {
    return FALSE;
  }
  if (type == 1 /* REG_SZ */ || type == 2 /* REG_EXPAND_SZ */) {
    ULONG chars = len / sizeof(WCHAR);
    if (chars >= cap) {
      chars = cap - 1;
    }
    memcpy(out, buf, chars * sizeof(WCHAR));
    out[chars] = 0;
    return out[0] != 0;
  }
  if (type == 3 /* REG_BINARY */) {
    ULONG n = 0;
    for (; n < len && n + 1 < cap && buf[n]; n++) {
      out[n] = (WCHAR)buf[n];
    }
    out[n] = 0;
    return n > 0;
  }
  return FALSE;
}

static void lmp_to_bt_version(UCHAR lmp, UCHAR *major, UCHAR *minor)
{
  static const UCHAR map[][2] = {
    {1, 0}, {1, 1}, {1, 2}, {2, 0}, {2, 1}, {3, 0}, {4, 0},
    {4, 1}, {4, 2}, {5, 0}, {5, 1}, {5, 2}, {5, 3}, {5, 4}, {6, 0},
  };
  if (lmp < sizeof(map) / sizeof(map[0])) {
    *major = map[lmp][0];
    *minor = map[lmp][1];
    return;
  }
  *major = 5;
  *minor = 0;
}

static BOOL bth_load_radio(BTH_RADIO_STATE *r)
{
  memset(r, 0, sizeof(*r));
  HANDLE key = nt_open_key(BTH_PARAMS_PATH, 0x00020019u /* KEY_READ */);
  if (!key) {
    return FALSE;
  }
  DWORD present = 0;
  if (!nt_query_dword(key, L"LocalRadioPresent", &present) || !present) {
    NtClose(key);
    return FALSE;
  }
  r->present = TRUE;
  DWORD v = 0;
  if (nt_query_dword(key, L"LocalRadioFlags", &v)) {
    r->flags = v;
  }
  nt_query_qword(key, L"LocalRadioAddress", &r->address);
  if (nt_query_dword(key, L"LocalRadioClassOfDevice", &v)) {
    r->cod = v;
  }
  if (nt_query_dword(key, L"LocalRadioManufacturer", &v)) {
    r->manufacturer = (USHORT)v;
  }
  if (nt_query_dword(key, L"LocalRadioLmpVersion", &v)) {
    r->lmp_version = (UCHAR)v;
  }
  if (nt_query_dword(key, L"LocalRadioLmpSubversion", &v)) {
    r->lmp_subversion = (USHORT)v;
  }
  if (nt_query_dword(key, L"LocalRadioBtMajor", &v)) {
    r->bt_major = (UCHAR)v;
  }
  if (nt_query_dword(key, L"LocalRadioBtMinor", &v)) {
    r->bt_minor = (UCHAR)v;
  }
  if (!r->bt_major) {
    lmp_to_bt_version(r->lmp_version, &r->bt_major, &r->bt_minor);
  }
  if (!nt_query_wstr(key, L"LocalRadioName", r->name, BLUETOOTH_MAX_NAME_SIZE)) {
    lstrcpynW(r->name, L"Bluetooth Radio", BLUETOOTH_MAX_NAME_SIZE);
  }
  NtClose(key);
  return TRUE;
}

static HANDLE bth_open_radio_handle(void)
{
  HANDLE h = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!h) {
    return nullptr;
  }
  AcquireSRWLockExclusive(&g_bth_lock);
  for (DWORD i = 0; i < BTH_MAX_OPEN_RADIOS; i++) {
    DWORD flags = 0;
    if (!g_radio_handles[i] ||
        !GetHandleInformation(g_radio_handles[i], &flags)) {
      g_radio_handles[i] = h;
      ReleaseSRWLockExclusive(&g_bth_lock);
      return h;
    }
  }
  g_radio_handles[0] = h;
  ReleaseSRWLockExclusive(&g_bth_lock);
  return h;
}

static BOOL bth_is_valid_radio_handle(HANDLE radio)
{
  if (!radio || radio == INVALID_HANDLE_VALUE) {
    return FALSE;
  }
  DWORD hflags = 0;
  if (!GetHandleInformation(radio, &hflags)) {
    return FALSE;
  }
  AcquireSRWLockShared(&g_bth_lock);
  BOOL found = FALSE;
  for (DWORD i = 0; i < BTH_MAX_OPEN_RADIOS; i++) {
    if (g_radio_handles[i] == radio) {
      found = TRUE;
      break;
    }
  }
  ReleaseSRWLockShared(&g_bth_lock);
  return found;
}

static ULONGLONG parse_hex12(const WCHAR *s, ULONG chars)
{
  ULONGLONG v = 0;
  for (ULONG i = 0; i < chars; i++) {
    WCHAR c = s[i];
    ULONG d = 0;
    if (c >= L'0' && c <= L'9') {
      d = (ULONG)(c - L'0');
    }
    else if (c >= L'a' && c <= L'f') {
      d = (ULONG)(c - L'a' + 10);
    }
    else if (c >= L'A' && c <= L'F') {
      d = (ULONG)(c - L'A' + 10);
    }
    else {
      return 0;
    }
    v = (v << 4) | d;
  }
  return v;
}

static DWORD bth_load_devices(BLUETOOTH_DEVICE_INFO *out, DWORD cap)
{
  HANDLE root = nt_open_key(BTH_DEVICES_PATH, 0x00020019u /* KEY_READ */);
  if (!root) {
    return 0;
  }
  DWORD count = 0;
  for (ULONG idx = 0; count < cap; idx++) {
    BYTE raw[256] = {};
    ULONG ret = 0;
    if (!NT_SUCCESS(NtEnumerateKey(root, idx, 0 /* Basic */, raw,
                                   sizeof(raw) - 2, &ret)) ||
        ret < 16) {
      break;
    }
    ULONG name_bytes = 0;
    memcpy(&name_bytes, raw + 12, 4);
    ULONG chars = name_bytes / sizeof(WCHAR);
    if (!chars || 16 + chars * sizeof(WCHAR) > ret || chars > 48) {
      continue;
    }
    WCHAR sub[64] = {};
    memcpy(sub, raw + 16, chars * sizeof(WCHAR));
    sub[chars] = 0;

    WCHAR full[220] = {};
    lstrcpynW(full, BTH_DEVICES_PATH L"\\", 220);
    ULONG base_len = (ULONG)lstrlenW(full);
    if (base_len + chars + 1 >= 220) {
      continue;
    }
    memcpy(full + base_len, sub, (chars + 1) * sizeof(WCHAR));
    HANDLE dk = nt_open_key(full, 0x00020019u);
    if (!dk) {
      continue;
    }
    BLUETOOTH_DEVICE_INFO *d = &out[count];
    memset(d, 0, sizeof(*d));
    d->dwSize = sizeof(*d);
    ULONGLONG addr = 0;
    if (!nt_query_qword(dk, L"Address", &addr)) {
      addr = parse_hex12(sub, chars);
    }
    d->Address.ullLong = addr & 0x0000FFFFFFFFFFFFull;
    DWORD v = 0;
    if (nt_query_dword(dk, L"COD", &v)) {
      d->ulClassofDevice = v;
    }
    if (nt_query_dword(dk, L"Connected", &v)) {
      d->fConnected = v != 0;
    }
    if (nt_query_dword(dk, L"Remembered", &v)) {
      d->fRemembered = v != 0;
    }
    else {
      d->fRemembered = TRUE;
    }
    if (nt_query_dword(dk, L"Authenticated", &v)) {
      d->fAuthenticated = v != 0;
    }
    if (!nt_query_wstr(dk, L"FriendlyName", d->szName,
                       BLUETOOTH_MAX_NAME_SIZE)) {
      nt_query_wstr(dk, L"Name", d->szName, BLUETOOTH_MAX_NAME_SIZE);
    }
    NtClose(dk);
    if (d->Address.ullLong) {
      count++;
    }
  }
  NtClose(root);
  return count;
}

static BOOL device_matches_filter(
  const BLUETOOTH_DEVICE_SEARCH_PARAMS *p, const BLUETOOTH_DEVICE_INFO *d)
{
  if (p->fReturnConnected && d->fConnected) {
    return TRUE;
  }
  if (p->fReturnAuthenticated && d->fAuthenticated) {
    return TRUE;
  }
  if (p->fReturnRemembered && d->fRemembered) {
    return TRUE;
  }
  if (p->fReturnUnknown && !d->fRemembered && !d->fAuthenticated) {
    return TRUE;
  }
  return FALSE;
}

HBLUETOOTH_RADIO_FIND WINAPI BluetoothFindFirstRadio(
  const BLUETOOTH_FIND_RADIO_PARAMS *params, HANDLE *radio)
{
  if (!params || !radio) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return nullptr;
  }
  *radio = nullptr;
  if (params->dwSize != sizeof(*params)) {
    SetLastError(ERROR_REVISION_MISMATCH);
    return nullptr;
  }
  BTH_RADIO_STATE st;
  if (!bth_load_radio(&st)) {
    SetLastError(ERROR_NO_MORE_ITEMS);
    return nullptr;
  }
  BTH_RADIO_FIND *find = HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*find));
  if (!find) {
    SetLastError(ERROR_OUTOFMEMORY);
    return nullptr;
  }
  HANDLE h = bth_open_radio_handle();
  if (!h) {
    HeapFree(GetProcessHeap(), 0, find);
    SetLastError(ERROR_OUTOFMEMORY);
    return nullptr;
  }
  find->magic = BTH_RADIO_FIND_MAGIC;
  find->done = TRUE;
  *radio = h;
  return (HBLUETOOTH_RADIO_FIND)find;
}

BOOL WINAPI BluetoothFindNextRadio(HBLUETOOTH_RADIO_FIND find, HANDLE *radio)
{
  if (radio) {
    *radio = nullptr;
  }
  BTH_RADIO_FIND *f = (BTH_RADIO_FIND *)find;
  if (!f || f->magic != BTH_RADIO_FIND_MAGIC) {
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }
  SetLastError(ERROR_NO_MORE_ITEMS);
  return FALSE;
}

BOOL WINAPI BluetoothFindRadioClose(HBLUETOOTH_RADIO_FIND find)
{
  BTH_RADIO_FIND *f = (BTH_RADIO_FIND *)find;
  if (!f || f->magic != BTH_RADIO_FIND_MAGIC) {
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }
  f->magic = 0;
  HeapFree(GetProcessHeap(), 0, f);
  return TRUE;
}

DWORD WINAPI BluetoothGetRadioInfo(HANDLE radio, PBLUETOOTH_RADIO_INFO info)
{
  if (!radio || !info) {
    return ERROR_INVALID_PARAMETER;
  }
  if (info->dwSize != sizeof(*info)) {
    return ERROR_REVISION_MISMATCH;
  }
  if (!bth_is_valid_radio_handle(radio)) {
    return ERROR_INVALID_HANDLE;
  }
  BTH_RADIO_STATE st;
  if (!bth_load_radio(&st)) {
    return ERROR_INVALID_HANDLE;
  }
  memset(info, 0, sizeof(*info));
  info->dwSize = sizeof(*info);
  info->address.ullLong = st.address;
  lstrcpynW(info->szName, st.name, BLUETOOTH_MAX_NAME_SIZE);
  info->ulClassofDevice = st.cod;
  info->lmpSubversion = st.lmp_subversion;
  info->manufacturer = st.manufacturer;
  return ERROR_SUCCESS;
}

HBLUETOOTH_DEVICE_FIND WINAPI BluetoothFindFirstDevice(
  const BLUETOOTH_DEVICE_SEARCH_PARAMS *params, BLUETOOTH_DEVICE_INFO *info)
{
  if (!params || !info) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return nullptr;
  }
  if (params->dwSize != sizeof(*params) || info->dwSize != sizeof(*info)) {
    SetLastError(ERROR_REVISION_MISMATCH);
    return nullptr;
  }
  if (params->hRadio && !bth_is_valid_radio_handle(params->hRadio)) {
    SetLastError(ERROR_INVALID_HANDLE);
    return nullptr;
  }
  BTH_RADIO_STATE st;
  if (!bth_load_radio(&st)) {
    SetLastError(ERROR_NO_MORE_ITEMS);
    return nullptr;
  }
  BTH_DEV_FIND *find = HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*find));
  if (!find) {
    SetLastError(ERROR_OUTOFMEMORY);
    return nullptr;
  }
  BLUETOOTH_DEVICE_INFO all[BTH_MAX_DEVS];
  DWORD total = bth_load_devices(all, BTH_MAX_DEVS);
  for (DWORD i = 0; i < total && find->count < BTH_MAX_DEVS; i++) {
    if (device_matches_filter(params, &all[i])) {
      find->items[find->count++] = all[i];
    }
  }
  if (!find->count) {
    HeapFree(GetProcessHeap(), 0, find);
    SetLastError(ERROR_NO_MORE_ITEMS);
    return nullptr;
  }
  find->magic = BTH_DEV_FIND_MAGIC;
  find->index = 1;
  *info = find->items[0];
  return (HBLUETOOTH_DEVICE_FIND)find;
}

BOOL WINAPI BluetoothFindNextDevice(
  HBLUETOOTH_DEVICE_FIND find, BLUETOOTH_DEVICE_INFO *info)
{
  BTH_DEV_FIND *f = (BTH_DEV_FIND *)find;
  if (!f || f->magic != BTH_DEV_FIND_MAGIC) {
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }
  if (!info || info->dwSize != sizeof(*info)) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  if (f->index >= f->count) {
    SetLastError(ERROR_NO_MORE_ITEMS);
    return FALSE;
  }
  *info = f->items[f->index++];
  return TRUE;
}

BOOL WINAPI BluetoothFindDeviceClose(HBLUETOOTH_DEVICE_FIND find)
{
  BTH_DEV_FIND *f = (BTH_DEV_FIND *)find;
  if (!f || f->magic != BTH_DEV_FIND_MAGIC) {
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }
  f->magic = 0;
  HeapFree(GetProcessHeap(), 0, f);
  return TRUE;
}

DWORD WINAPI BluetoothGetDeviceInfo(HANDLE radio, BLUETOOTH_DEVICE_INFO *info)
{
  if (!info) {
    return ERROR_INVALID_PARAMETER;
  }
  if (info->dwSize != sizeof(*info)) {
    return ERROR_REVISION_MISMATCH;
  }
  if (radio && !bth_is_valid_radio_handle(radio)) {
    return ERROR_INVALID_HANDLE;
  }
  BTH_RADIO_STATE st;
  if (!bth_load_radio(&st)) {
    return ERROR_NOT_FOUND;
  }
  BLUETOOTH_DEVICE_INFO all[BTH_MAX_DEVS];
  DWORD total = bth_load_devices(all, BTH_MAX_DEVS);
  ULONGLONG want = info->Address.ullLong & 0x0000FFFFFFFFFFFFull;
  for (DWORD i = 0; i < total; i++) {
    if (all[i].Address.ullLong == want) {
      *info = all[i];
      return ERROR_SUCCESS;
    }
  }
  return ERROR_NOT_FOUND;
}

BOOL WINAPI BluetoothEnableDiscovery(HANDLE radio, BOOL enabled)
{
  if (radio && !bth_is_valid_radio_handle(radio)) {
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }
  BTH_RADIO_STATE st;
  if (!bth_load_radio(&st)) {
    SetLastError(service_error());
    return FALSE;
  }
  BOOL prev = g_discovery_override_set
    ? g_discovery_override
    : ((st.flags & (1u << 3)) != 0);
  g_discovery_override = enabled != 0;
  g_discovery_override_set = TRUE;
  return prev;
}

BOOL WINAPI BluetoothEnableIncomingConnections(HANDLE radio, BOOL enabled)
{
  if (radio && !bth_is_valid_radio_handle(radio)) {
    SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }
  BTH_RADIO_STATE st;
  if (!bth_load_radio(&st)) {
    SetLastError(service_error());
    return FALSE;
  }
  BOOL prev = g_connectable_override_set
    ? g_connectable_override
    : ((st.flags & (1u << 2)) != 0);
  g_connectable_override = enabled != 0;
  g_connectable_override_set = TRUE;
  return prev;
}

BOOL WINAPI BluetoothIsConnectable(HANDLE radio)
{
  if (radio && !bth_is_valid_radio_handle(radio)) {
    return FALSE;
  }
  BTH_RADIO_STATE st;
  if (!bth_load_radio(&st)) {
    return FALSE;
  }
  if (g_connectable_override_set) {
    return g_connectable_override;
  }
  return (st.flags & ((1u << 1) | (1u << 2))) != 0;
}

BOOL WINAPI BluetoothIsDiscoverable(HANDLE radio)
{
  if (radio && !bth_is_valid_radio_handle(radio)) {
    return FALSE;
  }
  BTH_RADIO_STATE st;
  if (!bth_load_radio(&st)) {
    return FALSE;
  }
  if (g_discovery_override_set) {
    return g_discovery_override;
  }
  return (st.flags & (1u << 3)) != 0;
}

BOOL WINAPI BluetoothIsVersionAvailable(UCHAR major, UCHAR minor)
{
  BTH_RADIO_STATE st;
  if (bth_load_radio(&st)) {
    return major < st.bt_major ||
           (major == st.bt_major && minor <= st.bt_minor);
  }
  return major < 2 || (major == 2 && minor <= 1);
}

/* the control panel applet refuses to start without a radio. */
LONG WINAPI CPlApplet(HWND hwnd, UINT message, LPARAM param1, LPARAM param2)
{
    return 0;
}

HRESULT WINAPI DllCanUnloadNow(void)
{
    return S_OK;
}

/* ------------------------------------------------------------------ sdp records */

/* decodes a data element header: its size and where its value starts. */
static BOOL element_header(const BYTE *stream, ULONG length, BYTE *type, BYTE *index, ULONG *size, ULONG *header)
{
    static const ULONG sizes[] = {1, 2, 4, 8, 16};
    if (!length)
        return FALSE;
    *type = stream[0] >> 3;
    *index = stream[0] & 7;
    *header = 1;
    if (*index < 5) {
        *size = *type == SDP_TYPE_NIL ? 0 : sizes[*index];
    } else {
        ULONG bytes = 1u << (*index - 5);
        if (length < 1 + bytes)
            return FALSE;
        *size = 0;
        for (ULONG i = 0; i < bytes; i++)
            *size = *size << 8 | stream[1 + i];
        *header += bytes;
    }
    return *size <= length - *header;
}

static ULONGLONG big_endian(const BYTE *p, ULONG size)
{
    ULONGLONG value = 0;
    for (ULONG i = 0; i < size; i++)
        value = value << 8 | p[i];
    return value;
}

DWORD WINAPI BluetoothSdpGetElementData(LPBYTE stream, ULONG length, PSDP_ELEMENT_DATA data)
{
    if (!stream || !length || !data)
        return ERROR_INVALID_PARAMETER;
    BYTE type, index;
    ULONG size, header;
    if (!element_header(stream, length, &type, &index, &size, &header))
        return ERROR_INVALID_PARAMETER;
    const BYTE *value = stream + header;
    memset(data, 0, sizeof(*data));
    data->type = (SDP_TYPE)type;
    switch (type) {
    case SDP_TYPE_NIL:
        if (index)
            return ERROR_INVALID_PARAMETER;
        return ERROR_SUCCESS;
    case SDP_TYPE_UINT:
    case SDP_TYPE_INT:
        if (index > 4)
            return ERROR_INVALID_PARAMETER;
        data->specificType = (SDP_SPECIFICTYPE)((index << 8) | (type == SDP_TYPE_UINT ? 0x10 : 0x20));
        if (index == 4) {
            data->data.uint128.HighPart = (LONGLONG)big_endian(value, 8);
            data->data.uint128.LowPart = big_endian(value + 8, 8);
        } else {
            ULONGLONG bits = big_endian(value, size);
            switch (index) {
            case 0: data->data.uint8 = (UCHAR)bits; break;
            case 1: data->data.uint16 = (USHORT)bits; break;
            case 2: data->data.uint32 = (ULONG)bits; break;
            default: data->data.uint64 = bits; break;
            }
        }
        return ERROR_SUCCESS;
    case SDP_TYPE_UUID:
        if (index == 1) {
            data->specificType = SDP_ST_UUID16;
            data->data.uuid16 = (USHORT)big_endian(value, 2);
        } else if (index == 2) {
            data->specificType = SDP_ST_UUID32;
            data->data.uuid32 = (ULONG)big_endian(value, 4);
        } else if (index == 4) {
            data->specificType = SDP_ST_UUID128;
            data->data.uuid128.Data1 = (ULONG)big_endian(value, 4);
            data->data.uuid128.Data2 = (USHORT)big_endian(value + 4, 2);
            data->data.uuid128.Data3 = (USHORT)big_endian(value + 6, 2);
            memcpy(data->data.uuid128.Data4, value + 8, 8);
        } else {
            return ERROR_INVALID_PARAMETER;
        }
        return ERROR_SUCCESS;
    case SDP_TYPE_BOOLEAN:
        if (index)
            return ERROR_INVALID_PARAMETER;
        data->data.booleanVal = value[0];
        return ERROR_SUCCESS;
    case SDP_TYPE_STRING:
    case SDP_TYPE_URL:
    case SDP_TYPE_SEQUENCE:
    case SDP_TYPE_ALTERNATIVE:
        if (index < 5)
            return ERROR_INVALID_PARAMETER;
        data->data.string.value = (LPBYTE)value;
        data->data.string.length = size;
        return ERROR_SUCCESS;
    }
    return ERROR_INVALID_PARAMETER;
}

/* the element after current in a sequence or alternative, or the first for a null current. */
static BYTE *next_element(BYTE *stream, ULONG length, BYTE *current, ULONG *left)
{
    BYTE type, index;
    ULONG size, header;
    if (!element_header(stream, length, &type, &index, &size, &header))
        return nullptr;
    BYTE *start = stream + header, *end = start + size;
    BYTE *at = current ? current : start;
    if (current) {
        if (current < start || current >= end || !element_header(current, (ULONG)(end - current), &type, &index,
                                                                  &size, &header))
            return nullptr;
        at = current + header + size;
    }
    if (at >= end)
        return nullptr;
    *left = (ULONG)(end - at);
    return at;
}

DWORD WINAPI BluetoothSdpGetContainerElementData(LPBYTE stream, ULONG length, HBLUETOOTH_CONTAINER_ELEMENT *element,
                                                 PSDP_ELEMENT_DATA data)
{
    if (!stream || !length || !data || !element)
        return ERROR_INVALID_PARAMETER;
    SDP_ELEMENT_DATA container;
    DWORD error = BluetoothSdpGetElementData(stream, length, &container);
    if (error)
        return error;
    if (container.type != SDP_TYPE_SEQUENCE && container.type != SDP_TYPE_ALTERNATIVE)
        return ERROR_INVALID_PARAMETER;
    ULONG left;
    BYTE *next = next_element(stream, length, *element, &left);
    *element = next;
    if (!next)
        return ERROR_NO_MORE_ITEMS;
    return BluetoothSdpGetElementData(next, left, data);
}

/* a record is a sequence of attribute id and value pairs. */
DWORD WINAPI BluetoothSdpGetAttributeValue(LPBYTE record, ULONG length, USHORT id, PSDP_ELEMENT_DATA data)
{
    if (!record || !length || !data)
        return ERROR_INVALID_PARAMETER;
    SDP_ELEMENT_DATA element;
    DWORD error = BluetoothSdpGetElementData(record, length, &element);
    if (error)
        return error;
    if (element.type != SDP_TYPE_SEQUENCE)
        return ERROR_INVALID_PARAMETER;
    BYTE *at = nullptr;
    for (;;) {
        ULONG left;
        at = next_element(record, length, at, &left);
        if (!at)
            return ERROR_FILE_NOT_FOUND;
        if (BluetoothSdpGetElementData(at, left, &element) || element.type != SDP_TYPE_UINT ||
            element.specificType != SDP_ST_UINT16)
            return ERROR_INVALID_PARAMETER;
        USHORT attribute = element.data.uint16;
        at = next_element(record, length, at, &left);
        if (!at || BluetoothSdpGetElementData(at, left, &element))
            return ERROR_INVALID_PARAMETER;
        if (attribute == id) {
            *data = element;
            return ERROR_SUCCESS;
        }
    }
}

typedef BOOL(CALLBACK *ATTRIBUTE_CALLBACK)(ULONG id, LPBYTE value, ULONG size, LPVOID param);

BOOL WINAPI BluetoothSdpEnumAttributes(LPBYTE stream, ULONG length, ATTRIBUTE_CALLBACK callback, LPVOID param)
{
    SDP_ELEMENT_DATA element;
    if (!stream || !length || !callback || BluetoothSdpGetElementData(stream, length, &element) ||
        element.type != SDP_TYPE_SEQUENCE) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    BYTE *at = nullptr;
    for (;;) {
        ULONG left;
        at = next_element(stream, length, at, &left);
        if (!at)
            return TRUE;
        if (BluetoothSdpGetElementData(at, left, &element) || element.specificType != SDP_ST_UINT16) {
            SetLastError(ERROR_INVALID_DATA);
            return FALSE;
        }
        USHORT id = element.data.uint16;
        at = next_element(stream, length, at, &left);
        BYTE type, index;
        ULONG size, header;
        if (!at || !element_header(at, left, &type, &index, &size, &header)) {
            SetLastError(ERROR_INVALID_DATA);
            return FALSE;
        }
        if (!callback(id, at, header + size, param))
            return TRUE;
    }
}
