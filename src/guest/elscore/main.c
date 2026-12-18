#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

typedef struct ELS_GUID {
  DWORD Data1;
  WORD Data2;
  WORD Data3;
  BYTE Data4[8];
} ELS_GUID;

typedef struct MAPPING_ENUM_OPTIONS {
  SIZE_T Size;
  LPWSTR pszCategory;
  LPWSTR pszInputLanguage;
  LPWSTR pszOutputLanguage;
  LPWSTR pszInputScript;
  LPWSTR pszOutputScript;
  LPWSTR pszInputContentType;
  LPWSTR pszOutputContentType;
  ELS_GUID *pGuid;
  DWORD dwFlags;
} MAPPING_ENUM_OPTIONS;

typedef struct MAPPING_SERVICE_INFO {
  SIZE_T Size;
  LPWSTR pszCopyright;
  WORD wMajorVersion;
  WORD wMinorVersion;
  WORD wBuildVersion;
  WORD wStepVersion;
  DWORD dwInputContentTypesCount;
  LPWSTR *prgInputContentTypes;
  DWORD dwOutputContentTypesCount;
  LPWSTR *prgOutputContentTypes;
  DWORD dwInputLanguagesCount;
  LPWSTR *prgInputLanguages;
  DWORD dwOutputLanguagesCount;
  LPWSTR *prgOutputLanguages;
  DWORD dwInputScriptsCount;
  LPWSTR *prgInputScripts;
  DWORD dwOutputScriptsCount;
  LPWSTR *prgOutputScripts;
  ELS_GUID guid;
  LPWSTR pszCategory;
  LPWSTR pszDescription;
  DWORD dwPrivateDataSize;
  LPVOID pPrivateData;
  LPVOID pContext;
  DWORD dwFlags;
} MAPPING_SERVICE_INFO;

typedef struct MAPPING_OPTIONS {
  SIZE_T Size;
  LPWSTR pszInputLanguage;
  LPWSTR pszOutputLanguage;
  LPWSTR pszInputScript;
  LPWSTR pszOutputScript;
  LPWSTR pszInputContentType;
  LPWSTR pszOutputContentType;
  LPWSTR pszUILanguage;
  PVOID pfnRecognizeCallback;
  LPVOID pRecognizeCallerData;
  DWORD dwRecognizeCallerDataSize;
  PVOID pfnActionCallback;
  LPVOID pActionCallerData;
  DWORD dwActionCallerDataSize;
  DWORD dwServiceFlag;
  DWORD dwFlags;
} MAPPING_OPTIONS;

typedef struct MAPPING_DATA_RANGE {
  DWORD dwStartIndex;
  DWORD dwEndIndex;
  LPWSTR pszDescription;
  DWORD dwDescriptionLength;
  LPVOID pData;
  DWORD dwDataSize;
  LPWSTR pszContentType;
  LPWSTR *prgActionIds;
  DWORD dwActionsCount;
  LPWSTR *prgActionDisplayNames;
} MAPPING_DATA_RANGE;

typedef struct MAPPING_PROPERTY_BAG {
  SIZE_T Size;
  MAPPING_DATA_RANGE *prgResultRanges;
  DWORD dwRangesCount;
  LPVOID pServiceData;
  DWORD dwServiceDataSize;
  LPVOID pCallerData;
  DWORD dwCallerDataSize;
  LPVOID pContext;
} MAPPING_PROPERTY_BAG;

static const ELS_GUID g_guid_script_detect = {
  0x2D64B439u, 0x6CAFu, 0x4F6Bu,
  { 0xB6u, 0x88u, 0xE5u, 0xD0u, 0xF4u, 0xFAu, 0xA7u, 0xD7u }
};

typedef struct ELS_BUILTIN_DESC {
  ELS_GUID Guid;
  const WCHAR *Category;
  const WCHAR *Description;
  const WCHAR *ContentType;
  DWORD ServiceKind;
} ELS_BUILTIN_DESC;

static const ELS_BUILTIN_DESC g_els_builtins[2] = {
  {
    { 0xCF7E00B1u, 0x909Bu, 0x4D95u,
      { 0xA8u, 0xF4u, 0x61u, 0x1Fu, 0x7Cu, 0x37u, 0x77u, 0x02u } },
    L"Language Detection",
    L"Microsoft Language Detection",
    L"text/plain",
    1u
  },
  {
    { 0x2D64B439u, 0x6CAFu, 0x4F6Bu,
      { 0xB6u, 0x88u, 0xE5u, 0xD0u, 0xF4u, 0xFAu, 0xA7u, 0xD7u } },
    L"Script Detection",
    L"Microsoft Script Detection",
    L"text/plain",
    2u
  }
};

static BOOL els_guid_eq(const ELS_GUID *a, const ELS_GUID *b) {
  return memcmp(a, b, sizeof(ELS_GUID)) == 0;
}

static BOOL els_wcsicmp(const WCHAR *a, const WCHAR *b) {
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
  return *a == *b;
}

static const WCHAR *els_script_for_char(WCHAR ch) {
  if (ch >= 0x0041u && ch <= 0x024Fu) {
    return L"Latn";
  }
  if (ch >= 0x0370u && ch <= 0x03FFu) {
    return L"Grek";
  }
  if (ch >= 0x0400u && ch <= 0x052Fu) {
    return L"Cyrl";
  }
  if (ch >= 0x0590u && ch <= 0x05FFu) {
    return L"Hebr";
  }
  if (ch >= 0x0600u && ch <= 0x06FFu) {
    return L"Arab";
  }
  if (ch >= 0x0900u && ch <= 0x097Fu) {
    return L"Deva";
  }
  if (ch >= 0x3040u && ch <= 0x309Fu) {
    return L"Hira";
  }
  if (ch >= 0x30A0u && ch <= 0x30FFu) {
    return L"Kana";
  }
  if (ch >= 0xAC00u && ch <= 0xD7AFu) {
    return L"Hang";
  }
  if (ch >= 0x4E00u && ch <= 0x9FFFu) {
    return L"Hani";
  }
  return L"Zyyy";
}

static const WCHAR *els_lang_for_script(const WCHAR *script) {
  if (els_wcsicmp(script, L"Cyrl")) {
    return L"ru";
  }
  if (els_wcsicmp(script, L"Grek")) {
    return L"el";
  }
  if (els_wcsicmp(script, L"Hebr")) {
    return L"he";
  }
  if (els_wcsicmp(script, L"Arab")) {
    return L"ar";
  }
  if (els_wcsicmp(script, L"Deva")) {
    return L"hi";
  }
  if (els_wcsicmp(script, L"Hira") || els_wcsicmp(script, L"Kana")) {
    return L"ja";
  }
  if (els_wcsicmp(script, L"Hang")) {
    return L"ko";
  }
  if (els_wcsicmp(script, L"Hani")) {
    return L"zh-Hans";
  }
  return L"en";
}

static SIZE_T els_wlen(const WCHAR *s) {
  SIZE_T n = 0;
  while (s[n]) {
    n++;
  }
  return n;
}

__declspec(dllexport) HRESULT WINAPI MappingGetServices(
    MAPPING_ENUM_OPTIONS *options, MAPPING_SERVICE_INFO **services,
    DWORD *services_count) {
  if (!services || !services_count) {
    return (HRESULT)0x80070057u;
  }

  *services = NULL;
  *services_count = 0;

  if (options && options->Size != sizeof(MAPPING_ENUM_OPTIONS)) {
    return (HRESULT)0x80070057u;
  }

  DWORD matched[2];
  DWORD count = 0;
  for (DWORD i = 0; i < 2u; i++) {
    const ELS_BUILTIN_DESC *desc = &g_els_builtins[i];
    if (options) {
      if (options->pGuid && !els_guid_eq(options->pGuid, &desc->Guid)) {
        continue;
      }
      if (options->pszCategory &&
          !els_wcsicmp(options->pszCategory, desc->Category)) {
        continue;
      }
      if (options->pszInputContentType &&
          !els_wcsicmp(options->pszInputContentType, desc->ContentType)) {
        continue;
      }
    }
    matched[count++] = i;
  }

  if (count == 0) {
    return (HRESULT)0x80070490u;
  }

  HANDLE heap = GetProcessHeap();
  SIZE_T total = count * sizeof(MAPPING_SERVICE_INFO) +
                 count * sizeof(LPWSTR) * 2u;
  const WCHAR *copy_str = L"Copyright (C) Microsoft Corporation";
  SIZE_T copy_bytes = (els_wlen(copy_str) + 1u) * sizeof(WCHAR);
  for (DWORD i = 0; i < count; i++) {
    const ELS_BUILTIN_DESC *d = &g_els_builtins[matched[i]];
    total += copy_bytes;
    total += (els_wlen(d->Category) + 1u) * sizeof(WCHAR);
    total += (els_wlen(d->Description) + 1u) * sizeof(WCHAR);
    total += (els_wlen(d->ContentType) + 1u) * sizeof(WCHAR);
  }

  BYTE *blk = (BYTE *)HeapAlloc(heap, HEAP_ZERO_MEMORY, total);
  if (!blk) {
    return (HRESULT)0x8007000Eu;
  }

  MAPPING_SERVICE_INFO *arr = (MAPPING_SERVICE_INFO *)blk;
  LPWSTR *ptrs = (LPWSTR *)(blk + count * sizeof(MAPPING_SERVICE_INFO));
  BYTE *cur = (BYTE *)(ptrs + count * 2u);

  for (DWORD i = 0; i < count; i++) {
    const ELS_BUILTIN_DESC *d = &g_els_builtins[matched[i]];
    MAPPING_SERVICE_INFO *si = &arr[i];
    SIZE_T cat_sz = (els_wlen(d->Category) + 1u) * sizeof(WCHAR);
    SIZE_T desc_sz = (els_wlen(d->Description) + 1u) * sizeof(WCHAR);
    SIZE_T ct_sz = (els_wlen(d->ContentType) + 1u) * sizeof(WCHAR);

    si->Size = sizeof(MAPPING_SERVICE_INFO);
    si->wMajorVersion = 10u;
    si->wMinorVersion = 0u;
    si->guid = d->Guid;
    si->pContext = (LPVOID)(ULONG_PTR)d->ServiceKind;

    memcpy(cur, copy_str, copy_bytes);
    si->pszCopyright = (LPWSTR)cur;
    cur += copy_bytes;

    memcpy(cur, d->Category, cat_sz);
    si->pszCategory = (LPWSTR)cur;
    cur += cat_sz;

    memcpy(cur, d->Description, desc_sz);
    si->pszDescription = (LPWSTR)cur;
    cur += desc_sz;

    memcpy(cur, d->ContentType, ct_sz);
    ptrs[i * 2u] = (LPWSTR)cur;
    ptrs[i * 2u + 1u] = (LPWSTR)cur;
    cur += ct_sz;

    si->dwInputContentTypesCount = 1u;
    si->prgInputContentTypes = &ptrs[i * 2u];
    si->dwOutputContentTypesCount = 1u;
    si->prgOutputContentTypes = &ptrs[i * 2u + 1u];
  }

  *services = arr;
  *services_count = count;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MappingFreeServices(
    MAPPING_SERVICE_INFO *service_info) {
  if (!service_info) {
    return (HRESULT)0x80070057u;
  }
  HeapFree(GetProcessHeap(), 0, service_info);
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MappingRecognizeText(
    MAPPING_SERVICE_INFO *service_info, LPCWSTR text, DWORD length,
    DWORD index, MAPPING_OPTIONS *options, MAPPING_PROPERTY_BAG *bag) {
  if (!service_info || !text || !bag ||
      bag->Size != sizeof(MAPPING_PROPERTY_BAG) ||
      length == 0 || index >= length) {
    return (HRESULT)0x80070057u;
  }

  if (options && options->Size != sizeof(MAPPING_OPTIONS)) {
    return (HRESULT)0x80070057u;
  }

  BOOL is_script = els_guid_eq(&service_info->guid, &g_guid_script_detect);
  const WCHAR *dominant = L"Latn";
  for (DWORD i = index; i < length; i++) {
    const WCHAR *sc = els_script_for_char(text[i]);
    if (!els_wcsicmp(sc, L"Zyyy")) {
      dominant = sc;
      break;
    }
  }

  const WCHAR *tag = is_script ? dominant : els_lang_for_script(dominant);
  SIZE_T tag_len = els_wlen(tag);
  SIZE_T data_bytes = (tag_len + 2u) * sizeof(WCHAR);
  const WCHAR *ct = L"text/plain";
  SIZE_T ct_bytes = (els_wlen(ct) + 1u) * sizeof(WCHAR);

  HANDLE heap = GetProcessHeap();
  SIZE_T total = sizeof(MAPPING_DATA_RANGE) + data_bytes + ct_bytes;
  BYTE *blk = (BYTE *)HeapAlloc(heap, HEAP_ZERO_MEMORY, total);
  if (!blk) {
    return (HRESULT)0x8007000Eu;
  }

  MAPPING_DATA_RANGE *range = (MAPPING_DATA_RANGE *)blk;
  WCHAR *data_buf = (WCHAR *)(blk + sizeof(MAPPING_DATA_RANGE));
  WCHAR *ct_buf = (WCHAR *)((BYTE *)data_buf + data_bytes);

  memcpy(data_buf, tag, tag_len * sizeof(WCHAR));
  data_buf[tag_len] = 0;
  data_buf[tag_len + 1u] = 0;
  memcpy(ct_buf, ct, ct_bytes);

  range->dwStartIndex = index;
  range->dwEndIndex = length - 1u;
  range->pData = data_buf;
  range->dwDataSize = (DWORD)data_bytes;
  range->pszContentType = ct_buf;

  bag->prgResultRanges = range;
  bag->dwRangesCount = 1u;
  bag->pServiceData = NULL;
  bag->dwServiceDataSize = 0;
  bag->pContext = service_info->pContext;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MappingFreePropertyBag(
    MAPPING_PROPERTY_BAG *bag) {
  if (!bag || bag->Size != sizeof(MAPPING_PROPERTY_BAG)) {
    return (HRESULT)0x80070057u;
  }

  if (bag->prgResultRanges) {
    HeapFree(GetProcessHeap(), 0, bag->prgResultRanges);
    bag->prgResultRanges = NULL;
  }
  bag->dwRangesCount = 0;
  bag->pServiceData = NULL;
  bag->dwServiceDataSize = 0;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MappingDoAction(
    MAPPING_PROPERTY_BAG *bag, DWORD range_index, LPCWSTR action_id) {
  if (!bag || bag->Size != sizeof(MAPPING_PROPERTY_BAG) || !action_id) {
    return (HRESULT)0x80070057u;
  }
  if (range_index >= bag->dwRangesCount) {
    return (HRESULT)0x80070057u;
  }
  return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
