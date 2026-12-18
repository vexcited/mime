#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define SR_CACHE_ROOT \
  L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\" \
  L"AppModel\\StateRepository\\Cache"

#define SR_MAX_CACHE_ENTRIES 64u
#define SR_KEY_PATH_MAX 260u

typedef struct SR_CACHE_ENTRY {
  BOOLEAN Used;
  WCHAR KeyPath[SR_KEY_PATH_MAX];
  HKEY Key;
} SR_CACHE_ENTRY;

typedef struct SR_MANAGER {
  ULONG Magic;
  HKEY RootKey;
  SRWLOCK CacheLock;
  SR_CACHE_ENTRY Cache[SR_MAX_CACHE_ENTRIES];
  ULONG NextEvict;
} SR_MANAGER;

typedef struct SR_CONTEXT {
  ULONG Magic;
  HKEY Key;
  SR_MANAGER *Manager;
} SR_CONTEXT;

#define SR_MGR_MAGIC 0x53524D47u
#define SR_CTX_MAGIC 0x53524358u

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static BOOLEAN wcs_ieq(PCWSTR a, PCWSTR b)
{
  if (!a || !b) {
    return FALSE;
  }

  while (*a && *b) {
    WCHAR ca = *a++;
    WCHAR cb = *b++;
    if (ca >= L'A' && ca <= L'Z') {
      ca = (WCHAR)(ca + 32);
    }

    if (cb >= L'A' && cb <= L'Z') {
      cb = (WCHAR)(cb + 32);
    }

    if (ca != cb) {
      return FALSE;
    }
  }

  return *a == 0 && *b == 0;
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

static BOOLEAN parse_hex_i64(PCWSTR s, INT64 *out)
{
  if (!s || !*s) {
    return FALSE;
  }

  UINT64 val = 0;
  for (PCWSTR p = s; *p; p++) {
    WCHAR ch = *p;
    UINT64 digit = 0;
    if (ch >= L'0' && ch <= L'9') {
      digit = (UINT64)(ch - L'0');
    }
    else if (ch >= L'a' && ch <= L'f') {
      digit = (UINT64)(10 + (ch - L'a'));
    }
    else if (ch >= L'A' && ch <= L'F') {
      digit = (UINT64)(10 + (ch - L'A'));
    }
    else {
      return FALSE;
    }

    val = (val << 4) | digit;
  }

  *out = (INT64)val;
  return TRUE;
}

static HKEY dup_hkey(HKEY src)
{
  if (!src) {
    return nullptr;
  }

  HANDLE out = nullptr;
  if (!DuplicateHandle(
        GetCurrentProcess(), (HANDLE)src,
        GetCurrentProcess(), &out,
        0, FALSE, DUPLICATE_SAME_ACCESS
      )) {
    return nullptr;
  }

  return (HKEY)out;
}

DECLSPEC_EXPORT PWSTR WINAPI SRCache_AllocStringBuffer(UINT32 cch)
{
  if (cch == 0) {
    return nullptr;
  }

  SIZE_T bytes = (SIZE_T)cch * sizeof(WCHAR);
  return (PWSTR)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
}

DECLSPEC_EXPORT void WINAPI SRCache_Free(PVOID ptr)
{
  if (ptr) {
    HeapFree(GetProcessHeap(), 0, ptr);
  }
}

DECLSPEC_EXPORT HRESULT WINAPI SRCacheManager_Open(
  UINT32 flags,
  HANDLE *mgr_out
) {
  (void)flags;
  if (!mgr_out) {
    return E_INVALIDARG;
  }

  *mgr_out = nullptr;
  SR_MANAGER *mgr = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*mgr));
  if (!mgr) {
    return E_OUTOFMEMORY;
  }

  mgr->Magic = SR_MGR_MAGIC;
  InitializeSRWLock(&mgr->CacheLock);

  HKEY root = nullptr;
  LSTATUS st = RegOpenKeyExW(
    HKEY_LOCAL_MACHINE, SR_CACHE_ROOT, 0,
    KEY_READ | KEY_WOW64_64KEY, &root
  );
  if (st == ERROR_SUCCESS) {
    mgr->RootKey = root;
  }

  *mgr_out = (HANDLE)mgr;
  return S_OK;
}

DECLSPEC_EXPORT void WINAPI SRCacheManager_Close(HANDLE handle)
{
  SR_MANAGER *mgr = (SR_MANAGER *)handle;
  if (!mgr || mgr->Magic != SR_MGR_MAGIC) {
    return;
  }

  AcquireSRWLockExclusive(&mgr->CacheLock);
  for (ULONG i = 0; i < SR_MAX_CACHE_ENTRIES; i++) {
    if (mgr->Cache[i].Used && mgr->Cache[i].Key) {
      RegCloseKey(mgr->Cache[i].Key);
      mgr->Cache[i].Key = nullptr;
      mgr->Cache[i].Used = FALSE;
    }
  }
  ReleaseSRWLockExclusive(&mgr->CacheLock);

  if (mgr->RootKey) {
    RegCloseKey(mgr->RootKey);
    mgr->RootKey = nullptr;
  }

  mgr->Magic = 0;
  HeapFree(GetProcessHeap(), 0, mgr);
}

static HRESULT open_context_from_hkey(
  SR_MANAGER *mgr,
  HKEY parent,
  PCWSTR subkey,
  HANDLE *ctx_out
) {
  *ctx_out = nullptr;
  if (!parent) {
    return S_OK;
  }

  HKEY opened = nullptr;
  LSTATUS st = RegOpenKeyExW(
    parent, subkey, 0, KEY_READ | KEY_WOW64_64KEY, &opened
  );
  if (st == ERROR_FILE_NOT_FOUND || st == ERROR_PATH_NOT_FOUND) {
    return S_OK;
  }

  if (st != ERROR_SUCCESS) {
    return HRESULT_FROM_WIN32((DWORD)st);
  }

  SR_CONTEXT *ctx = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*ctx));
  if (!ctx) {
    RegCloseKey(opened);
    return E_OUTOFMEMORY;
  }

  ctx->Magic = SR_CTX_MAGIC;
  ctx->Key = opened;
  ctx->Manager = mgr;
  *ctx_out = (HANDLE)ctx;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI SRCacheContext_Open(
  HANDLE mgr_handle,
  PCWSTR key_path,
  UINT32 flags,
  HANDLE *ctx_out
) {
  (void)flags;
  SR_MANAGER *mgr = (SR_MANAGER *)mgr_handle;
  if (!mgr || mgr->Magic != SR_MGR_MAGIC || !key_path || !ctx_out) {
    return E_INVALIDARG;
  }

  *ctx_out = nullptr;

  AcquireSRWLockShared(&mgr->CacheLock);
  for (ULONG i = 0; i < SR_MAX_CACHE_ENTRIES; i++) {
    if (mgr->Cache[i].Used && wcs_ieq(mgr->Cache[i].KeyPath, key_path)) {
      HKEY dup = dup_hkey(mgr->Cache[i].Key);
      ReleaseSRWLockShared(&mgr->CacheLock);
      if (dup) {
        SR_CONTEXT *ctx = HeapAlloc(
          GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*ctx)
        );
        if (!ctx) {
          RegCloseKey(dup);
          return E_OUTOFMEMORY;
        }

        ctx->Magic = SR_CTX_MAGIC;
        ctx->Key = dup;
        ctx->Manager = mgr;
        *ctx_out = (HANDLE)ctx;
        return S_OK;
      }

      break;
    }
  }
  ReleaseSRWLockShared(&mgr->CacheLock);

  return open_context_from_hkey(mgr, mgr->RootKey, key_path, ctx_out);
}

DECLSPEC_EXPORT HRESULT WINAPI SRCacheContext_OpenSubContext(
  HANDLE ctx_handle,
  PCWSTR subkey,
  UINT32 flags,
  HANDLE *ctx_out
) {
  (void)flags;
  SR_CONTEXT *ctx = (SR_CONTEXT *)ctx_handle;
  if (!ctx || ctx->Magic != SR_CTX_MAGIC || !subkey || !ctx_out) {
    return E_INVALIDARG;
  }

  return open_context_from_hkey(ctx->Manager, ctx->Key, subkey, ctx_out);
}

DECLSPEC_EXPORT void WINAPI SRCacheContext_Close(HANDLE ctx_handle)
{
  SR_CONTEXT *ctx = (SR_CONTEXT *)ctx_handle;
  if (!ctx || ctx->Magic != SR_CTX_MAGIC) {
    return;
  }

  if (ctx->Key) {
    RegCloseKey(ctx->Key);
    ctx->Key = nullptr;
  }

  ctx->Magic = 0;
  HeapFree(GetProcessHeap(), 0, ctx);
}

DECLSPEC_EXPORT HRESULT WINAPI SRCacheContext_AddToCache(
  HANDLE ctx_handle,
  PCWSTR key_path
) {
  SR_CONTEXT *ctx = (SR_CONTEXT *)ctx_handle;
  if (!ctx) {
    return S_OK;
  }

  if (ctx->Magic != SR_CTX_MAGIC || !key_path || !*key_path) {
    return E_INVALIDARG;
  }

  SR_MANAGER *mgr = ctx->Manager;
  if (!mgr || mgr->Magic != SR_MGR_MAGIC || !ctx->Key) {
    return S_OK;
  }

  HKEY dup = dup_hkey(ctx->Key);
  if (!dup) {
    return S_OK;
  }

  AcquireSRWLockExclusive(&mgr->CacheLock);
  ULONG slot = SR_MAX_CACHE_ENTRIES;
  for (ULONG i = 0; i < SR_MAX_CACHE_ENTRIES; i++) {
    if (mgr->Cache[i].Used && wcs_ieq(mgr->Cache[i].KeyPath, key_path)) {
      slot = i;
      break;
    }

    if (!mgr->Cache[i].Used && slot == SR_MAX_CACHE_ENTRIES) {
      slot = i;
    }
  }

  if (slot == SR_MAX_CACHE_ENTRIES) {
    slot = mgr->NextEvict++ % SR_MAX_CACHE_ENTRIES;
  }

  if (mgr->Cache[slot].Used && mgr->Cache[slot].Key) {
    RegCloseKey(mgr->Cache[slot].Key);
  }

  mgr->Cache[slot].Used = TRUE;
  mgr->Cache[slot].Key = dup;
  copy_wstr(mgr->Cache[slot].KeyPath, SR_KEY_PATH_MAX, key_path);
  ReleaseSRWLockExclusive(&mgr->CacheLock);
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI SRCacheContext_IsEmpty(
  HANDLE ctx_handle,
  BOOL *is_empty_out
) {
  SR_CONTEXT *ctx = (SR_CONTEXT *)ctx_handle;
  if (!ctx || ctx->Magic != SR_CTX_MAGIC || !is_empty_out) {
    return E_INVALIDARG;
  }

  DWORD subkeys = 0;
  DWORD values = 0;
  LSTATUS st = RegQueryInfoKeyW(
    ctx->Key, nullptr, nullptr, nullptr,
    &subkeys, nullptr, nullptr, &values,
    nullptr, nullptr, nullptr, nullptr
  );
  if (st != ERROR_SUCCESS) {
    return HRESULT_FROM_WIN32((DWORD)st);
  }

  *is_empty_out = (subkeys == 0 && values == 0) ? TRUE : FALSE;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI SRCacheContext_EnumerateData(
  HANDLE ctx_handle,
  INT32 index,
  INT64 *data_out
) {
  SR_CONTEXT *ctx = (SR_CONTEXT *)ctx_handle;
  if (!ctx || ctx->Magic != SR_CTX_MAGIC || !data_out || index < 0) {
    return E_INVALIDARG;
  }

  *data_out = 0;
  WCHAR name_buf[32];
  DWORD cch = RTL_NUMBER_OF(name_buf);
  LSTATUS st = RegEnumKeyExW(
    ctx->Key, (DWORD)index, name_buf, &cch,
    nullptr, nullptr, nullptr, nullptr
  );
  if (st == ERROR_NO_MORE_ITEMS) {
    return S_OK;
  }

  if (st != ERROR_SUCCESS) {
    return HRESULT_FROM_WIN32((DWORD)st);
  }

  INT64 parsed = 0;
  if (!parse_hex_i64(name_buf, &parsed)) {
    return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
  }

  *data_out = parsed;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI SRCacheContext_GetField_String(
  HANDLE ctx_handle,
  PCWSTR field_name,
  PWSTR *value_out
) {
  SR_CONTEXT *ctx = (SR_CONTEXT *)ctx_handle;
  if (!ctx || ctx->Magic != SR_CTX_MAGIC || !field_name || !value_out) {
    return E_INVALIDARG;
  }

  *value_out = nullptr;
  WCHAR stack_buf[260];
  DWORD type = 0;
  DWORD cb = sizeof(stack_buf);

  LSTATUS st = RegQueryValueExW(
    ctx->Key, field_name, nullptr, &type, (BYTE *)stack_buf, &cb
  );
  if (st == ERROR_FILE_NOT_FOUND) {
    return S_OK;
  }

  if (st == ERROR_SUCCESS) {
    if (type != REG_SZ && type != REG_EXPAND_SZ) {
      return HRESULT_FROM_WIN32(ERROR_INVALID_DATATYPE);
    }

    UINT32 cch = (cb / sizeof(WCHAR)) + 1u;
    PWSTR out = SRCache_AllocStringBuffer(cch);
    if (!out) {
      return E_OUTOFMEMORY;
    }

    memcpy(out, stack_buf, cb);
    out[cch - 1] = 0;
    *value_out = out;
    return S_OK;
  }

  if (st != ERROR_MORE_DATA) {
    return HRESULT_FROM_WIN32((DWORD)st);
  }

  UINT32 cch = (cb / sizeof(WCHAR)) + 1u;
  PWSTR out = SRCache_AllocStringBuffer(cch);
  if (!out) {
    return E_OUTOFMEMORY;
  }

  st = RegQueryValueExW(
    ctx->Key, field_name, nullptr, &type, (BYTE *)out, &cb
  );
  if (st != ERROR_SUCCESS) {
    SRCache_Free(out);
    return HRESULT_FROM_WIN32((DWORD)st);
  }

  out[cch - 1] = 0;
  *value_out = out;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI SRCacheContext_GetField_UInt32(
  HANDLE ctx_handle,
  PCWSTR field_name,
  UINT32 *value_out
) {
  SR_CONTEXT *ctx = (SR_CONTEXT *)ctx_handle;
  if (!ctx || ctx->Magic != SR_CTX_MAGIC || !field_name || !value_out) {
    return E_INVALIDARG;
  }

  *value_out = 0;
  DWORD type = 0;
  UINT32 val = 0;
  DWORD cb = sizeof(val);
  LSTATUS st = RegQueryValueExW(
    ctx->Key, field_name, nullptr, &type, (BYTE *)&val, &cb
  );
  if (st == ERROR_FILE_NOT_FOUND) {
    return S_OK;
  }

  if (st != ERROR_SUCCESS) {
    return HRESULT_FROM_WIN32((DWORD)st);
  }

  if (type != REG_DWORD) {
    return HRESULT_FROM_WIN32(ERROR_INVALID_DATATYPE);
  }

  *value_out = val;
  return S_OK;
}

DECLSPEC_EXPORT HRESULT WINAPI SRCacheContext_GetField_UInt64(
  HANDLE ctx_handle,
  PCWSTR field_name,
  UINT64 *value_out
) {
  SR_CONTEXT *ctx = (SR_CONTEXT *)ctx_handle;
  if (!ctx || ctx->Magic != SR_CTX_MAGIC || !field_name || !value_out) {
    return E_INVALIDARG;
  }

  *value_out = 0;
  DWORD type = 0;
  UINT64 val = 0;
  DWORD cb = sizeof(val);
  LSTATUS st = RegQueryValueExW(
    ctx->Key, field_name, nullptr, &type, (BYTE *)&val, &cb
  );
  if (st == ERROR_FILE_NOT_FOUND) {
    return S_OK;
  }

  if (st != ERROR_SUCCESS) {
    return HRESULT_FROM_WIN32((DWORD)st);
  }

  if (type == REG_DWORD && cb == sizeof(UINT32)) {
    *value_out = *(const UINT32 *)&val;
    return S_OK;
  }

  if (type != REG_QWORD) {
    return HRESULT_FROM_WIN32(ERROR_INVALID_DATATYPE);
  }

  *value_out = val;
  return S_OK;
}
