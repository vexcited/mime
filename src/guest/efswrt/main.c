#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define EFSWRT_MAX_FILES 128
#define EFSWRT_MAX_PATH_CHARS 260
#define EFSWRT_MAX_ID_CHARS 128

typedef struct EFS_IDENTITY_PROTECTOR {
  DWORD Flags;
  DWORD Type;
  PWSTR Identity;
} EFS_IDENTITY_PROTECTOR;

typedef struct EFS_IDENTITY_PROTECTOR_LIST {
  ULONG Count;
  EFS_IDENTITY_PROTECTOR **Protectors;
} EFS_IDENTITY_PROTECTOR_LIST;

typedef struct EFS_PROTECTED_FILE {
  BOOLEAN InUse;
  WCHAR Path[EFSWRT_MAX_PATH_CHARS];
  WCHAR Identity[EFSWRT_MAX_ID_CHARS];
  WCHAR Level[64];
  DWORD Status;
} EFS_PROTECTED_FILE;

static SRWLOCK g_efswrt_lock = SRWLOCK_INIT;
static EFS_PROTECTED_FILE g_efswrt_files[EFSWRT_MAX_FILES];

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static LONG find_file_locked(PCWSTR path)
{
  for (LONG i = 0; i < EFSWRT_MAX_FILES; i++) {
    if (g_efswrt_files[i].InUse &&
        _wcsicmp(g_efswrt_files[i].Path, path) == 0) {
      return i;
    }
  }
  return -1;
}

static HRESULT track_file(
  PCWSTR path,
  PCWSTR identity,
  PCWSTR level,
  DWORD status
) {
  if (!path || !*path) {
    return E_INVALIDARG;
  }

  AcquireSRWLockExclusive(&g_efswrt_lock);
  LONG idx = find_file_locked(path);
  if (idx < 0) {
    for (LONG i = 0; i < EFSWRT_MAX_FILES; i++) {
      if (!g_efswrt_files[i].InUse) {
        idx = i;
        break;
      }
    }
  }

  if (idx < 0) {
    ReleaseSRWLockExclusive(&g_efswrt_lock);
    return E_OUTOFMEMORY;
  }

  EFS_PROTECTED_FILE *f = &g_efswrt_files[idx];
  f->InUse = TRUE;

  size_t plen = wcsnlen(path, EFSWRT_MAX_PATH_CHARS - 1);
  memcpy(f->Path, path, plen * sizeof(WCHAR));
  f->Path[plen] = 0;

  if (identity && *identity) {
    size_t ilen = wcsnlen(identity, EFSWRT_MAX_ID_CHARS - 1);
    memcpy(f->Identity, identity, ilen * sizeof(WCHAR));
    f->Identity[ilen] = 0;
  }
  else {
    f->Identity[0] = 0;
  }

  if (level && *level) {
    size_t llen = wcsnlen(level, RTL_NUMBER_OF(f->Level) - 1);
    memcpy(f->Level, level, llen * sizeof(WCHAR));
    f->Level[llen] = 0;
  }
  else {
    f->Level[0] = 0;
  }

  f->Status = status;
  ReleaseSRWLockExclusive(&g_efswrt_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI CdplProtectFileToLevelWithResult(
  PCWSTR path,
  PCWSTR level,
  DWORD *result
) {
  if (!path || !*path) {
    return E_INVALIDARG;
  }

  HRESULT hr = track_file(path, nullptr, level, 1u);
  if (result) {
    *result = SUCCEEDED(hr) ? 1u : 0u;
  }
  return hr;
}

DECLSPEC_EXPORT HRESULT WINAPI EnterpriseDataGetStatus(
  PCWSTR path,
  DWORD *status
) {
  if (!path || !*path || !status) {
    return E_INVALIDARG;
  }

  AcquireSRWLockShared(&g_efswrt_lock);
  LONG idx = find_file_locked(path);
  *status = (idx >= 0) ? g_efswrt_files[idx].Status : 0u;
  ReleaseSRWLockShared(&g_efswrt_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI EnterpriseDataProtect(
  PCWSTR path,
  PCWSTR identity,
  DWORD *result
) {
  if (!path || !*path) {
    return E_INVALIDARG;
  }

  DWORD status = (identity && *identity) ? 1u : 0u;
  HRESULT hr = track_file(path, identity, nullptr, status);
  if (result) {
    *result = SUCCEEDED(hr) ? status : 0u;
  }
  return hr;
}

DECLSPEC_EXPORT void WINAPI FreeIdentityProtectorList(
  EFS_IDENTITY_PROTECTOR_LIST *list
) {
  if (!list) {
    return;
  }

  HANDLE heap = GetProcessHeap();
  if (list->Protectors) {
    for (ULONG i = 0; i < list->Count; i++) {
      if (list->Protectors[i]) {
        if (list->Protectors[i]->Identity) {
          HeapFree(heap, 0, list->Protectors[i]->Identity);
        }
        HeapFree(heap, 0, list->Protectors[i]);
      }
    }
    HeapFree(heap, 0, list->Protectors);
  }
  HeapFree(heap, 0, list);
}

DECLSPEC_EXPORT HRESULT WINAPI GetEnterpriseActionForCopy(
  PCWSTR src_path,
  PCWSTR dst_path,
  PCWSTR src_identity,
  PCWSTR dst_identity,
  DWORD flags,
  DWORD src_is_dir,
  DWORD dst_is_dir,
  DWORD *action,
  PWSTR *out_identity
) {
  (void)src_path;
  (void)dst_path;
  (void)src_identity;
  (void)dst_identity;
  (void)flags;
  (void)src_is_dir;
  (void)dst_is_dir;

  if (action) {
    *action = 0;
  }
  if (out_identity) {
    *out_identity = nullptr;
  }
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI GetEnterpriseIdForNetworkPath(
  PCWSTR path,
  PWSTR *enterprise_id,
  BOOLEAN *is_enterprise
) {
  if (!path || !*path) {
    return E_INVALIDARG;
  }

  if (enterprise_id) {
    *enterprise_id = nullptr;
  }
  if (is_enterprise) {
    *is_enterprise = FALSE;
  }

  AcquireSRWLockShared(&g_efswrt_lock);
  LONG idx = find_file_locked(path);
  if (idx >= 0 && g_efswrt_files[idx].Identity[0]) {
    size_t chars = wcslen(g_efswrt_files[idx].Identity) + 1;
    PWSTR copy = nullptr;
    if (enterprise_id) {
      copy = (PWSTR)HeapAlloc(GetProcessHeap(), 0, chars * sizeof(WCHAR));
      if (!copy) {
        ReleaseSRWLockShared(&g_efswrt_lock);
        return E_OUTOFMEMORY;
      }
      memcpy(copy, g_efswrt_files[idx].Identity, chars * sizeof(WCHAR));
      *enterprise_id = copy;
    }
    if (is_enterprise) {
      *is_enterprise = TRUE;
    }
  }
  ReleaseSRWLockShared(&g_efswrt_lock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI ProtectFileToIdentity(
  PCWSTR path,
  PCWSTR identity,
  DWORD flags
) {
  (void)flags;

  if (!path || !*path) {
    return E_INVALIDARG;
  }

  DWORD status = (identity && *identity) ? 1u : 0u;
  return track_file(path, identity, nullptr, status);
}

DECLSPEC_EXPORT HRESULT WINAPI QueryIdentityProtectors(
  PCWSTR path,
  EFS_IDENTITY_PROTECTOR_LIST **protector_list
) {
  if (!path || !*path || !protector_list) {
    return E_INVALIDARG;
  }

  *protector_list = nullptr;
  HANDLE heap = GetProcessHeap();

  EFS_IDENTITY_PROTECTOR_LIST *list = (EFS_IDENTITY_PROTECTOR_LIST *)HeapAlloc(
    heap, HEAP_ZERO_MEMORY, sizeof(*list)
  );
  if (!list) {
    return E_OUTOFMEMORY;
  }

  WCHAR id_copy[EFSWRT_MAX_ID_CHARS];
  id_copy[0] = 0;

  AcquireSRWLockShared(&g_efswrt_lock);
  LONG idx = find_file_locked(path);
  if (idx >= 0 && g_efswrt_files[idx].Identity[0]) {
    wcscpy(id_copy, g_efswrt_files[idx].Identity);
  }
  ReleaseSRWLockShared(&g_efswrt_lock);

  if (id_copy[0]) {
    EFS_IDENTITY_PROTECTOR **arr = (EFS_IDENTITY_PROTECTOR **)HeapAlloc(
      heap, HEAP_ZERO_MEMORY, sizeof(*arr)
    );
    EFS_IDENTITY_PROTECTOR *item = (EFS_IDENTITY_PROTECTOR *)HeapAlloc(
      heap, HEAP_ZERO_MEMORY, sizeof(*item)
    );
    size_t chars = wcslen(id_copy) + 1;
    PWSTR str = (PWSTR)HeapAlloc(heap, 0, chars * sizeof(WCHAR));
    if (!arr || !item || !str) {
      if (str) {
        HeapFree(heap, 0, str);
      }
      if (item) {
        HeapFree(heap, 0, item);
      }
      if (arr) {
        HeapFree(heap, 0, arr);
      }
      HeapFree(heap, 0, list);
      return E_OUTOFMEMORY;
    }

    memcpy(str, id_copy, chars * sizeof(WCHAR));
    item->Flags = 0;
    item->Type = 1;
    item->Identity = str;
    arr[0] = item;
    list->Count = 1;
    list->Protectors = arr;
  }

  *protector_list = list;
  return S_OK;
}
