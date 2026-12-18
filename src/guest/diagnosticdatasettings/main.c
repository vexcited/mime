#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define TEL_KV_PARTIAL_INFO 2u

typedef struct TEL_KV_PARTIAL {
  ULONG TitleIndex;
  ULONG Type;
  ULONG DataLength;
  BYTE Data[1];
} TEL_KV_PARTIAL;

static const WCHAR g_tel_reg_path[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\DataCollection";

static const WCHAR g_tel_nt_path[] =
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows\\"
    L"CurrentVersion\\Policies\\DataCollection";

static const WCHAR g_tel_regional_nt_path[] =
    L"\\Registry\\Machine\\Software\\Microsoft\\Windows\\"
    L"CurrentVersion\\Diagnostics\\DiagTrack\\RegionalSettings";

static BOOL tel_query_dword_key(const WCHAR *nt_path, const WCHAR *val_name,
                                DWORD *out_val) {
  UNICODE_STRING key_us;
  RtlInitUnicodeString(&key_us, nt_path);

  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &key_us, OBJ_CASE_INSENSITIVE, NULL, NULL);

  HANDLE key = NULL;
  NTSTATUS st = NtOpenKey(&key, KEY_QUERY_VALUE, &oa);
  if (!NT_SUCCESS(st)) {
    return FALSE;
  }

  UNICODE_STRING val_us;
  RtlInitUnicodeString(&val_us, val_name);

  BYTE buf[64];
  ULONG result_len = 0;
  st = NtQueryValueKey(key, &val_us, TEL_KV_PARTIAL_INFO,
                       buf, sizeof(buf), &result_len);
  NtClose(key);
  if (!NT_SUCCESS(st)) {
    return FALSE;
  }

  TEL_KV_PARTIAL *info = (TEL_KV_PARTIAL *)buf;
  if (info->Type != REG_DWORD || info->DataLength < sizeof(DWORD)) {
    return FALSE;
  }

  memcpy(out_val, info->Data, sizeof(DWORD));
  return TRUE;
}

__declspec(dllexport) PCWSTR WINAPI TelGetLocalAllowTelemetryRegPath(void) {
  return g_tel_reg_path;
}

__declspec(dllexport) HRESULT WINAPI TelGetRegionalSettingsValue(
    PCWSTR value_name, PVOID buffer, DWORD *cb_buffer) {
  if (!value_name || !cb_buffer) {
    return (HRESULT)0x80070057u;
  }

  UNICODE_STRING key_us;
  RtlInitUnicodeString(&key_us, g_tel_regional_nt_path);

  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &key_us, OBJ_CASE_INSENSITIVE, NULL, NULL);

  HANDLE key = NULL;
  NTSTATUS st = NtOpenKey(&key, KEY_QUERY_VALUE, &oa);
  if (!NT_SUCCESS(st)) {
    *cb_buffer = 0;
    return (HRESULT)0x80070002u;
  }

  UNICODE_STRING val_us;
  RtlInitUnicodeString(&val_us, value_name);

  BYTE scratch[280];
  ULONG needed = 0;
  st = NtQueryValueKey(key, &val_us, TEL_KV_PARTIAL_INFO,
                       scratch, sizeof(scratch), &needed);
  if (st == STATUS_OBJECT_NAME_NOT_FOUND) {
    NtClose(key);
    *cb_buffer = 0;
    return (HRESULT)0x80070002u;
  }

  BYTE *heap_buf = NULL;
  TEL_KV_PARTIAL *info = (TEL_KV_PARTIAL *)scratch;

  if (st == STATUS_BUFFER_OVERFLOW || st == STATUS_BUFFER_TOO_SMALL) {
    heap_buf = (BYTE *)HeapAlloc(GetProcessHeap(), 0, needed);
    if (!heap_buf) {
      NtClose(key);
      return (HRESULT)0x8007000Eu;
    }
    st = NtQueryValueKey(key, &val_us, TEL_KV_PARTIAL_INFO,
                         heap_buf, needed, &needed);
    info = (TEL_KV_PARTIAL *)heap_buf;
  }

  NtClose(key);
  if (!NT_SUCCESS(st)) {
    if (heap_buf) {
      HeapFree(GetProcessHeap(), 0, heap_buf);
    }
    return (HRESULT)0x80070002u;
  }

  DWORD data_len = info->DataLength;
  if (!buffer || *cb_buffer < data_len) {
    *cb_buffer = data_len;
    if (heap_buf) {
      HeapFree(GetProcessHeap(), 0, heap_buf);
    }
    return (HRESULT)0x800700EAu;
  }

  memcpy(buffer, info->Data, data_len);
  *cb_buffer = data_len;
  if (heap_buf) {
    HeapFree(GetProcessHeap(), 0, heap_buf);
  }
  return S_OK;
}

static DWORD tel_eval_wer_mode(void) {
  DWORD allow = 1u;
  if (tel_query_dword_key(g_tel_nt_path, L"AllowTelemetry", &allow)) {
    if (allow == 0) {
      return 0;
    }
    if (allow == 1u) {
      return 1u;
    }
  }

  DWORD limit_dump = 0;
  if (tel_query_dword_key(g_tel_nt_path, L"LimitDumpCollection", &limit_dump) &&
      limit_dump != 0) {
    return 1u;
  }
  return allow > 3u ? 1u : allow;
}

__declspec(dllexport) DWORD WINAPI TelGetWerTelemetryMode(void) {
  return tel_eval_wer_mode();
}

__declspec(dllexport) DWORD WINAPI TelGetWerTelemetryModeWinRE(void) {
  return tel_eval_wer_mode();
}

__declspec(dllexport) BOOL WINAPI TelIsProcessorModeAllowed(void) {
  DWORD val = 0;
  if (tel_query_dword_key(g_tel_nt_path, L"AllowProcessorMode", &val)) {
    return val == 1u;
  }
  return FALSE;
}

__declspec(dllexport) HRESULT WINAPI TelIsOsInProcessorMode(BOOL *out_mode) {
  if (!out_mode) {
    return (HRESULT)0x80070057u;
  }

  *out_mode = FALSE;
  if (!TelIsProcessorModeAllowed()) {
    return S_OK;
  }

  DWORD enabled = 0;
  if (tel_query_dword_key(g_tel_nt_path, L"ProcessorModeEnabled", &enabled) &&
      enabled != 0) {
    *out_mode = TRUE;
  }
  return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
