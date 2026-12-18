#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define CF_MAX_SYNC_ROOTS 32u
#define CF_MAX_PIN_ENTRIES 128u
#define CF_MAX_PROP_ENTRIES 64u
#define CF_PATH_MAX 520u
#define CF_NAME_MAX 128u
#define CF_IDENTITY_MAX 256u
#define CF_PROP_DATA_MAX 512u

#define IO_REPARSE_TAG_CLOUD_BASE 0x9000001Au
#define IO_REPARSE_TAG_CLOUD_MASK 0x0000F000u

#define FILE_ATTRIBUTE_REPARSE_POINT_VAL 0x00000400u
#define FILE_ATTRIBUTE_OFFLINE_VAL 0x00001000u
#define FILE_ATTRIBUTE_RECALL_ON_OPEN_VAL 0x00040000u
#define FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS_VAL 0x00400000u

#define CF_PLACEHOLDER_STATE_NO_STATES 0x00000000u
#define CF_PLACEHOLDER_STATE_PLACEHOLDER 0x00000001u
#define CF_PLACEHOLDER_STATE_SYNC_ROOT 0x00000002u
#define CF_PLACEHOLDER_STATE_ESSENTIAL_PROP_PRESENT 0x00000004u
#define CF_PLACEHOLDER_STATE_IN_SYNC 0x00000008u
#define CF_PLACEHOLDER_STATE_PARTIAL 0x00000010u
#define CF_PLACEHOLDER_STATE_PARTIALLY_ON_DISK 0x00000020u
#define CF_PLACEHOLDER_STATE_INVALID 0xFFFFFFFFu

#define CF_SYNC_ROOT_INFO_BASIC 0u
#define CF_SYNC_ROOT_INFO_STANDARD 1u
#define CF_SYNC_ROOT_INFO_PROVIDER 2u

#define HRESULT_CLOUD_NOT_UNDER_SYNC_ROOT ((HRESULT)0x80070178L)

typedef struct CF_SYNC_REGISTRATION {
  ULONG StructSize;
  PCWSTR ProviderName;
  PCWSTR ProviderVersion;
  const void *SyncRootIdentity;
  DWORD SyncRootIdentityLength;
  const void *FileIdentity;
  DWORD FileIdentityLength;
  GUID ProviderId;
} CF_SYNC_REGISTRATION;

typedef struct CF_SYNC_POLICIES {
  ULONG StructSize;
  ULONG Hydration;
  ULONG Population;
  ULONG InSync;
  ULONG HardLink;
  ULONG PlaceholderManagement;
} CF_SYNC_POLICIES;

typedef struct CF_SYNC_ROOT_BASIC_INFO {
  LARGE_INTEGER SyncRootFileId;
} CF_SYNC_ROOT_BASIC_INFO;

typedef struct CF_SYNC_ROOT_STANDARD_INFO {
  LARGE_INTEGER SyncRootFileId;
  ULONG HydrationPolicy;
  ULONG PopulationPolicy;
  ULONG InSyncPolicy;
  ULONG HardLinkPolicy;
  ULONG ProviderStatus;
  WCHAR ProviderName[256];
  WCHAR ProviderVersion[256];
  ULONG SyncRootIdentityLength;
  BYTE SyncRootIdentity[1];
} CF_SYNC_ROOT_STANDARD_INFO;

typedef struct CF_SYNC_ROOT_PROVIDER_INFO {
  ULONG ProviderStatus;
  WCHAR ProviderName[256];
  WCHAR ProviderVersion[256];
} CF_SYNC_ROOT_PROVIDER_INFO;

typedef struct CF_SYNC_ROOT_ENTRY {
  BOOLEAN Active;
  WCHAR Path[CF_PATH_MAX];
  ULONG PathLen;
  WCHAR ProviderName[CF_NAME_MAX];
  WCHAR ProviderVersion[CF_NAME_MAX];
  GUID ProviderId;
  LARGE_INTEGER FileId;
  BYTE Identity[CF_IDENTITY_MAX];
  DWORD IdentityLen;
  CF_SYNC_POLICIES Policies;
} CF_SYNC_ROOT_ENTRY;

typedef struct CF_PIN_ENTRY {
  BOOLEAN Active;
  UINT64 FileKey;
  DWORD PinState;
} CF_PIN_ENTRY;

typedef struct CF_PROP_ENTRY {
  BOOLEAN Active;
  UINT64 FileKey;
  BOOLEAN Locked;
  BYTE Data[CF_PROP_DATA_MAX];
  DWORD DataLen;
} CF_PROP_ENTRY;

static SRWLOCK g_cf_lock = SRWLOCK_INIT;
static CF_SYNC_ROOT_ENTRY g_roots[CF_MAX_SYNC_ROOTS];
static CF_PIN_ENTRY g_pins[CF_MAX_PIN_ENTRIES];
static CF_PROP_ENTRY g_props[CF_MAX_PROP_ENTRIES];
static LONG64 g_next_file_id = 1;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static WCHAR to_lower_w(WCHAR c)
{
  if (c >= L'A' && c <= L'Z') {
    return (WCHAR)(c + 32);
  }

  return c;
}

static ULONG normalize_path(PCWSTR in, PWSTR out, ULONG cap)
{
  if (!in || !cap) {
    if (cap) {
      out[0] = 0;
    }

    return 0;
  }

  if (in[0] == L'\\' && in[1] == L'\\' &&
      (in[2] == L'?' || in[2] == L'.') && in[3] == L'\\') {
    in += 4;
  }

  ULONG n = 0;
  while (in[n] && n + 1 < cap) {
    WCHAR ch = in[n];
    out[n] = (ch == L'/') ? L'\\' : ch;
    n++;
  }

  while (n > 3 && out[n - 1] == L'\\') {
    n--;
  }

  out[n] = 0;
  return n;
}

static BOOLEAN path_is_prefix(
  PCWSTR root, ULONG root_len, PCWSTR path, ULONG path_len
) {
  if (root_len == 0 || path_len < root_len) {
    return FALSE;
  }

  for (ULONG i = 0; i < root_len; i++) {
    if (to_lower_w(root[i]) != to_lower_w(path[i])) {
      return FALSE;
    }
  }

  if (path_len == root_len) {
    return TRUE;
  }

  if (root[root_len - 1] == L'\\') {
    return TRUE;
  }

  return path[root_len] == L'\\';
}

static void copy_wstr(PWSTR dst, ULONG cap, PCWSTR src)
{
  if (!cap) {
    return;
  }

  ULONG i = 0;
  while (src && i + 1 < cap && src[i]) {
    dst[i] = src[i];
    i++;
  }

  dst[i] = 0;
}

static UINT64 file_key_from_handle(HANDLE h)
{
  BY_HANDLE_FILE_INFORMATION info = {0};
  if (GetFileInformationByHandle(h, &info)) {
    return ((UINT64)info.dwVolumeSerialNumber << 32) ^
           ((UINT64)info.nFileIndexHigh << 16) ^
           (UINT64)info.nFileIndexLow;
  }

  return (UINT64)(ULONG_PTR)h;
}

DECLSPEC_EXPORT DWORD WINAPI CfGetPlaceholderStateFromAttributeTag(
  DWORD file_attributes,
  DWORD reparse_tag
) {
  if (file_attributes == INVALID_FILE_ATTRIBUTES) {
    return CF_PLACEHOLDER_STATE_INVALID;
  }

  if ((file_attributes & FILE_ATTRIBUTE_REPARSE_POINT_VAL) == 0) {
    return CF_PLACEHOLDER_STATE_NO_STATES;
  }

  if ((reparse_tag & ~IO_REPARSE_TAG_CLOUD_MASK) != IO_REPARSE_TAG_CLOUD_BASE) {
    return CF_PLACEHOLDER_STATE_NO_STATES;
  }

  DWORD state = CF_PLACEHOLDER_STATE_PLACEHOLDER;
  if ((file_attributes & FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS_VAL) != 0) {
    state |= CF_PLACEHOLDER_STATE_PARTIAL;
  }

  if ((file_attributes & FILE_ATTRIBUTE_RECALL_ON_OPEN_VAL) != 0) {
    state |= CF_PLACEHOLDER_STATE_PARTIALLY_ON_DISK;
  }

  if ((file_attributes &
       (FILE_ATTRIBUTE_OFFLINE_VAL |
        FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS_VAL)) == 0) {
    state |= CF_PLACEHOLDER_STATE_IN_SYNC;
  }

  return state;
}

DECLSPEC_EXPORT DWORD WINAPI CfGetPlaceholderStateFromFindData(
  const WIN32_FIND_DATAW *find_data
) {
  if (!find_data) {
    return CF_PLACEHOLDER_STATE_INVALID;
  }

  return CfGetPlaceholderStateFromAttributeTag(
    find_data->dwFileAttributes, find_data->dwReserved0
  );
}

DECLSPEC_EXPORT HRESULT WINAPI CfRegisterSyncRoot(
  PCWSTR sync_root_path,
  const CF_SYNC_REGISTRATION *registration,
  const CF_SYNC_POLICIES *policies,
  DWORD register_flags
) {
  (void)register_flags;
  if (!sync_root_path || !*sync_root_path || !registration) {
    return E_INVALIDARG;
  }

  WCHAR norm[CF_PATH_MAX];
  ULONG norm_len = normalize_path(sync_root_path, norm, RTL_NUMBER_OF(norm));
  if (norm_len == 0) {
    return E_INVALIDARG;
  }

  AcquireSRWLockExclusive(&g_cf_lock);
  ULONG slot = CF_MAX_SYNC_ROOTS;
  for (ULONG i = 0; i < CF_MAX_SYNC_ROOTS; i++) {
    if (g_roots[i].Active &&
        g_roots[i].PathLen == norm_len &&
        path_is_prefix(g_roots[i].Path, g_roots[i].PathLen, norm, norm_len)) {
      slot = i;
      break;
    }

    if (!g_roots[i].Active && slot == CF_MAX_SYNC_ROOTS) {
      slot = i;
    }
  }

  if (slot == CF_MAX_SYNC_ROOTS) {
    ReleaseSRWLockExclusive(&g_cf_lock);
    return E_OUTOFMEMORY;
  }

  CF_SYNC_ROOT_ENTRY *e = &g_roots[slot];
  memset(e, 0, sizeof(*e));
  e->Active = TRUE;
  memcpy(e->Path, norm, (norm_len + 1u) * sizeof(WCHAR));
  e->PathLen = norm_len;
  copy_wstr(
    e->ProviderName, RTL_NUMBER_OF(e->ProviderName),
    registration->ProviderName ? registration->ProviderName : L""
  );
  copy_wstr(
    e->ProviderVersion, RTL_NUMBER_OF(e->ProviderVersion),
    registration->ProviderVersion ? registration->ProviderVersion : L"1.0"
  );
  e->ProviderId = registration->ProviderId;
  e->FileId.QuadPart = g_next_file_id++;

  if (registration->SyncRootIdentity && registration->SyncRootIdentityLength) {
    DWORD len = registration->SyncRootIdentityLength;
    if (len > CF_IDENTITY_MAX) {
      len = CF_IDENTITY_MAX;
    }

    memcpy(e->Identity, registration->SyncRootIdentity, len);
    e->IdentityLen = len;
  }

  if (policies) {
    e->Policies = *policies;
  }

  ReleaseSRWLockExclusive(&g_cf_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CfUnregisterSyncRoot(PCWSTR sync_root_path)
{
  if (!sync_root_path || !*sync_root_path) {
    return E_INVALIDARG;
  }

  WCHAR norm[CF_PATH_MAX];
  ULONG norm_len = normalize_path(sync_root_path, norm, RTL_NUMBER_OF(norm));

  AcquireSRWLockExclusive(&g_cf_lock);
  for (ULONG i = 0; i < CF_MAX_SYNC_ROOTS; i++) {
    if (g_roots[i].Active &&
        g_roots[i].PathLen == norm_len &&
        path_is_prefix(g_roots[i].Path, g_roots[i].PathLen, norm, norm_len)) {
      g_roots[i].Active = FALSE;
      ReleaseSRWLockExclusive(&g_cf_lock);
      return S_OK;
    }
  }

  ReleaseSRWLockExclusive(&g_cf_lock);
  return HRESULT_CLOUD_NOT_UNDER_SYNC_ROOT;
}

DECLSPEC_EXPORT HRESULT WINAPI CfGetSyncRootInfoByPath(
  PCWSTR file_path,
  DWORD info_class,
  PVOID info_buf,
  DWORD info_buf_len,
  DWORD *returned_len
) {
  if (!file_path || !*file_path) {
    return E_INVALIDARG;
  }

  WCHAR norm[CF_PATH_MAX];
  ULONG norm_len = normalize_path(file_path, norm, RTL_NUMBER_OF(norm));

  AcquireSRWLockShared(&g_cf_lock);
  const CF_SYNC_ROOT_ENTRY *best = nullptr;
  for (ULONG i = 0; i < CF_MAX_SYNC_ROOTS; i++) {
    if (!g_roots[i].Active) {
      continue;
    }

    if (path_is_prefix(g_roots[i].Path, g_roots[i].PathLen, norm, norm_len)) {
      if (!best || g_roots[i].PathLen > best->PathLen) {
        best = &g_roots[i];
      }
    }
  }

  if (!best) {
    ReleaseSRWLockShared(&g_cf_lock);
    return HRESULT_CLOUD_NOT_UNDER_SYNC_ROOT;
  }

  HRESULT hr = S_OK;
  if (info_class == CF_SYNC_ROOT_INFO_BASIC) {
    DWORD need = sizeof(CF_SYNC_ROOT_BASIC_INFO);
    if (returned_len) {
      *returned_len = need;
    }

    if (!info_buf || info_buf_len < need) {
      hr = HRESULT_FROM_WIN32(ERROR_MORE_DATA);
    }
    else {
      CF_SYNC_ROOT_BASIC_INFO *out = (CF_SYNC_ROOT_BASIC_INFO *)info_buf;
      out->SyncRootFileId = best->FileId;
    }
  }
  else if (info_class == CF_SYNC_ROOT_INFO_PROVIDER) {
    DWORD need = sizeof(CF_SYNC_ROOT_PROVIDER_INFO);
    if (returned_len) {
      *returned_len = need;
    }

    if (!info_buf || info_buf_len < need) {
      hr = HRESULT_FROM_WIN32(ERROR_MORE_DATA);
    }
    else {
      CF_SYNC_ROOT_PROVIDER_INFO *out = (CF_SYNC_ROOT_PROVIDER_INFO *)info_buf;
      memset(out, 0, sizeof(*out));
      out->ProviderStatus = 1u;
      copy_wstr(out->ProviderName, 256, best->ProviderName);
      copy_wstr(out->ProviderVersion, 256, best->ProviderVersion);
    }
  }
  else if (info_class == CF_SYNC_ROOT_INFO_STANDARD) {
    DWORD need = (DWORD)(
      offsetof(CF_SYNC_ROOT_STANDARD_INFO, SyncRootIdentity) +
      best->IdentityLen
    );
    if (returned_len) {
      *returned_len = need;
    }

    if (!info_buf || info_buf_len < need) {
      hr = HRESULT_FROM_WIN32(ERROR_MORE_DATA);
    }
    else {
      CF_SYNC_ROOT_STANDARD_INFO *out = (CF_SYNC_ROOT_STANDARD_INFO *)info_buf;
      memset(out, 0, need);
      out->SyncRootFileId = best->FileId;
      out->HydrationPolicy = best->Policies.Hydration;
      out->PopulationPolicy = best->Policies.Population;
      out->InSyncPolicy = best->Policies.InSync;
      out->HardLinkPolicy = best->Policies.HardLink;
      out->ProviderStatus = 1u;
      copy_wstr(out->ProviderName, 256, best->ProviderName);
      copy_wstr(out->ProviderVersion, 256, best->ProviderVersion);
      out->SyncRootIdentityLength = best->IdentityLen;
      if (best->IdentityLen) {
        memcpy(out->SyncRootIdentity, best->Identity, best->IdentityLen);
      }
    }
  }
  else {
    hr = E_INVALIDARG;
  }

  ReleaseSRWLockShared(&g_cf_lock);
  return hr;
}

DECLSPEC_EXPORT HRESULT WINAPI CfGetSyncRootInfoByHandle(
  HANDLE file_handle,
  DWORD info_class,
  PVOID info_buf,
  DWORD info_buf_len,
  DWORD *returned_len
) {
  if (!file_handle || file_handle == INVALID_HANDLE_VALUE) {
    return E_INVALIDARG;
  }

  WCHAR path[CF_PATH_MAX];
  DWORD len = GetFinalPathNameByHandleW(
    file_handle, path, RTL_NUMBER_OF(path), 0
  );
  if (len == 0 || len >= RTL_NUMBER_OF(path)) {
    return HRESULT_CLOUD_NOT_UNDER_SYNC_ROOT;
  }

  return CfGetSyncRootInfoByPath(
    path, info_class, info_buf, info_buf_len, returned_len
  );
}

DECLSPEC_EXPORT HRESULT WINAPI CfHydratePlaceholder(
  HANDLE file_handle,
  LARGE_INTEGER starting_offset,
  LARGE_INTEGER length,
  DWORD hydrate_flags,
  LPOVERLAPPED overlapped
) {
  (void)starting_offset;
  (void)length;
  (void)hydrate_flags;
  if (!file_handle || file_handle == INVALID_HANDLE_VALUE) {
    return E_INVALIDARG;
  }

  if (overlapped && overlapped->hEvent) {
    SetEvent(overlapped->hEvent);
  }

  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CfSetPinState(
  HANDLE file_handle,
  DWORD pin_state,
  DWORD pin_flags,
  LPOVERLAPPED overlapped
) {
  (void)pin_flags;
  if (!file_handle || file_handle == INVALID_HANDLE_VALUE) {
    return E_INVALIDARG;
  }

  UINT64 key = file_key_from_handle(file_handle);
  AcquireSRWLockExclusive(&g_cf_lock);
  ULONG slot = CF_MAX_PIN_ENTRIES;
  for (ULONG i = 0; i < CF_MAX_PIN_ENTRIES; i++) {
    if (g_pins[i].Active && g_pins[i].FileKey == key) {
      slot = i;
      break;
    }

    if (!g_pins[i].Active && slot == CF_MAX_PIN_ENTRIES) {
      slot = i;
    }
  }

  if (slot < CF_MAX_PIN_ENTRIES) {
    g_pins[slot].Active = TRUE;
    g_pins[slot].FileKey = key;
    g_pins[slot].PinState = pin_state;
  }
  ReleaseSRWLockExclusive(&g_cf_lock);

  if (overlapped && overlapped->hEvent) {
    SetEvent(overlapped->hEvent);
  }

  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CfOpenProgressEvent(HANDLE *event_out)
{
  if (!event_out) {
    return E_INVALIDARG;
  }

  HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!ev) {
    return HRESULT_FROM_WIN32(GetLastError());
  }

  *event_out = ev;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CfQueryProgress(
  DWORD version,
  PVOID buffer,
  DWORD *buffer_len
) {
  (void)version;
  if (!buffer_len) {
    return E_INVALIDARG;
  }

  if (buffer && *buffer_len >= sizeof(DWORD)) {
    memset(buffer, 0, *buffer_len);
  }

  *buffer_len = 0;
  return S_OK;
}

static volatile UINT64 g_cf_last_aborted_op;
static volatile DWORD g_cf_last_aborted_pid;

DECLSPEC_EXPORT HRESULT WINAPI CfAbortOperation(
  DWORD process_id,
  UINT64 op_id,
  DWORD flags
) {
  (void)flags;

  if (process_id == 0 || op_id == 0) {
    return E_INVALIDARG;
  }

  AcquireSRWLockExclusive(&g_cf_lock);
  g_cf_last_aborted_pid = process_id;
  g_cf_last_aborted_op = op_id;
  ReleaseSRWLockExclusive(&g_cf_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CfGetLastSyncStatus(
  HANDLE file_handle,
  PVOID status_buf,
  DWORD buf_len,
  DWORD *returned_len
) {
  (void)status_buf;
  (void)buf_len;
  if (!file_handle || file_handle == INVALID_HANDLE_VALUE) {
    return E_INVALIDARG;
  }

  if (returned_len) {
    *returned_len = 0;
  }

  return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

static CF_PROP_ENTRY *find_or_alloc_prop_locked(UINT64 key, BOOLEAN create)
{
  ULONG free_idx = CF_MAX_PROP_ENTRIES;
  for (ULONG i = 0; i < CF_MAX_PROP_ENTRIES; i++) {
    if (g_props[i].Active && g_props[i].FileKey == key) {
      return &g_props[i];
    }

    if (!g_props[i].Active && free_idx == CF_MAX_PROP_ENTRIES) {
      free_idx = i;
    }
  }

  if (!create || free_idx == CF_MAX_PROP_ENTRIES) {
    return nullptr;
  }

  memset(&g_props[free_idx], 0, sizeof(g_props[free_idx]));
  g_props[free_idx].Active = TRUE;
  g_props[free_idx].FileKey = key;
  return &g_props[free_idx];
}

DECLSPEC_EXPORT HRESULT WINAPI CfLockProperties(
  HANDLE file_handle,
  PVOID prop_keys,
  DWORD key_count,
  DWORD flags,
  DWORD timeout_ms
) {
  (void)prop_keys;
  (void)key_count;
  (void)flags;
  (void)timeout_ms;
  if (!file_handle || file_handle == INVALID_HANDLE_VALUE) {
    return E_INVALIDARG;
  }

  UINT64 key = file_key_from_handle(file_handle);
  AcquireSRWLockExclusive(&g_cf_lock);
  CF_PROP_ENTRY *e = find_or_alloc_prop_locked(key, TRUE);
  if (!e) {
    ReleaseSRWLockExclusive(&g_cf_lock);
    return E_OUTOFMEMORY;
  }

  e->Locked = TRUE;
  ReleaseSRWLockExclusive(&g_cf_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CfUnlockProperties(
  HANDLE file_handle,
  PVOID prop_keys,
  DWORD key_count
) {
  (void)prop_keys;
  (void)key_count;
  if (!file_handle || file_handle == INVALID_HANDLE_VALUE) {
    return E_INVALIDARG;
  }

  UINT64 key = file_key_from_handle(file_handle);
  AcquireSRWLockExclusive(&g_cf_lock);
  CF_PROP_ENTRY *e = find_or_alloc_prop_locked(key, FALSE);
  if (e) {
    e->Locked = FALSE;
  }
  ReleaseSRWLockExclusive(&g_cf_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CfStoreProperties(
  HANDLE file_handle,
  const void *prop_data,
  DWORD prop_len,
  DWORD flags
) {
  (void)flags;
  if (!file_handle || file_handle == INVALID_HANDLE_VALUE) {
    return E_INVALIDARG;
  }

  UINT64 key = file_key_from_handle(file_handle);
  AcquireSRWLockExclusive(&g_cf_lock);
  CF_PROP_ENTRY *e = find_or_alloc_prop_locked(key, TRUE);
  if (!e) {
    ReleaseSRWLockExclusive(&g_cf_lock);
    return E_OUTOFMEMORY;
  }

  DWORD copy_len = prop_len;
  if (copy_len > CF_PROP_DATA_MAX) {
    copy_len = CF_PROP_DATA_MAX;
  }

  if (prop_data && copy_len) {
    memcpy(e->Data, prop_data, copy_len);
  }

  e->DataLen = copy_len;
  ReleaseSRWLockExclusive(&g_cf_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CfRetrieveProperties(
  HANDLE file_handle,
  PVOID prop_buf,
  DWORD buf_len,
  DWORD *returned_len
) {
  if (!file_handle || file_handle == INVALID_HANDLE_VALUE) {
    return E_INVALIDARG;
  }

  UINT64 key = file_key_from_handle(file_handle);
  AcquireSRWLockShared(&g_cf_lock);
  CF_PROP_ENTRY *e = find_or_alloc_prop_locked(key, FALSE);
  if (!e || e->DataLen == 0) {
    ReleaseSRWLockShared(&g_cf_lock);
    if (returned_len) {
      *returned_len = 0;
    }

    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
  }

  if (returned_len) {
    *returned_len = e->DataLen;
  }

  HRESULT hr = S_OK;
  if (!prop_buf || buf_len < e->DataLen) {
    hr = HRESULT_FROM_WIN32(ERROR_MORE_DATA);
  }
  else {
    memcpy(prop_buf, e->Data, e->DataLen);
  }

  ReleaseSRWLockShared(&g_cf_lock);
  return hr;
}
