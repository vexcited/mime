#define TBSAPI
#include <mime/win32/tbs.h>

#define TBS_E_IOERROR 0x80284006u
#define TBS_E_PPI_NOT_SUPPORTED 0x80284008u
#define TBS_E_OWNERAUTH_NOT_FOUND 0x80284015u

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
  (void)module;
  (void)reason;
  (void)reserved;
  return TRUE;
}

typedef struct TBS_CONTEXT_STATE {
  ULONG Magic;
  ULONG Locality;
} TBS_CONTEXT_STATE, *PTBS_CONTEXT_STATE;

#define CONTEXT_MAGIC 0x54504d43

BOOL tbs_context_valid(TBS_HCONTEXT context)
{
  MEMORY_BASIC_INFORMATION info;
  if (!context || !VirtualQuery(context, &info, sizeof(info)) ||
      info.State != MEM_COMMIT ||
      (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !info.Protect)
    return FALSE;
  return ((const TBS_CONTEXT_STATE *)context)->Magic == CONTEXT_MAGIC;
}

#define IOCTL_TPM_GET_DEVICEINFO     0x0022C01Cu
#define IOCTL_TPM_SUBMIT_RAW         0x0022C0C0u
#define IOCTL_TPM_GET_STATUS         0x0022C0C4u
#define IOCTL_TPM_CREATE_WINDOWS_KEY 0x0022C19Cu

static HANDLE host_tpm_handle(void);

TBS_RESULT WINAPI Tbsi_GetDeviceInfo(UINT32 size, PVOID info)
{
  if (!info || size < sizeof(TPM_DEVICE_INFO)) {
    return TBS_E_BAD_PARAMETER;
  }
  HANDLE hw = host_tpm_handle();
  if (hw == INVALID_HANDLE_VALUE) {
    return TBS_E_TPM_NOT_FOUND;
  }
  TPM_DEVICE_INFO *device = info;
  DWORD got = 0;
  if (DeviceIoControl(
        hw, IOCTL_TPM_GET_DEVICEINFO, nullptr, 0, device, sizeof(*device), &got,
        nullptr
      ) &&
      got >= sizeof(*device) && device->tpmVersion) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || \
    defined(_M_IX86)
    device->tpmInterfaceType = 1;
#endif
    return TBS_SUCCESS;
  }
  device->structVersion = 1;
  device->tpmVersion = 2;
  device->tpmInterfaceType = 1;
  device->tpmImpRevision = 0;
  return TBS_SUCCESS;
}

BOOL WINAPI Tbsi_Is_Tpm_Present(void)
{
    return host_tpm_handle() != INVALID_HANDLE_VALUE;
}

/* the context asks for the kind of tpm there is: version one is for a 1.2 chip and version two names the families. */
static TBS_RESULT context_create(PCTBS_CONTEXT_PARAMS params, PTBS_HCONTEXT context)
{
    if (!params)
        return TBS_E_BAD_PARAMETER;
    if (!context)
        return TBS_E_INVALID_OUTPUT_POINTER;
    TPM_DEVICE_INFO info;
    TBS_RESULT result = Tbsi_GetDeviceInfo(sizeof(info), &info);
    if (result)
        return result;
    if (params->version == TBS_CONTEXT_VERSION_ONE) {
        if (info.tpmVersion != 1)
            return TBS_E_TPM_NOT_FOUND;
    } else if (params->version == TBS_CONTEXT_VERSION_TWO) {
        ULONG flags = ((const ULONG *)params)[1];
        if (!((info.tpmVersion != 1 || (flags & 2)) && (info.tpmVersion != 2 || (flags & 4))))
            return TBS_E_TPM_NOT_FOUND;
    } else {
        return TBS_E_INVALID_CONTEXT_PARAM;
    }
    PTBS_CONTEXT_STATE state = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*state));
    if (!state)
        return TBS_E_INTERNAL_ERROR;
    state->Magic = CONTEXT_MAGIC;
    *context = state;
    return TBS_SUCCESS;
}

TBS_RESULT WINAPI Tbsi_Context_Create(PCTBS_CONTEXT_PARAMS params, PTBS_HCONTEXT context)
{
    return context_create(params, context);
}

/* the vendor maintenance context is made the same way. */
TBS_RESULT WINAPI Tbsi_Tpm_Vendor_Maintenance_Mode(PCTBS_CONTEXT_PARAMS params, PTBS_HCONTEXT context)
{
    return context_create(params, context);
}

TBS_RESULT WINAPI Tbsip_Context_Close(TBS_HCONTEXT context)
{
    PTBS_CONTEXT_STATE state = context;
    if (!tbs_context_valid(context))
        return TBS_E_INVALID_CONTEXT;
    state->Magic = 0;
    HeapFree(GetProcessHeap(), 0, state);
    return TBS_SUCCESS;
}

TBS_RESULT WINAPI Tbsip_Cancel_Commands(TBS_HCONTEXT context)
{
    return tbs_context_valid(context) ? TBS_SUCCESS : TBS_E_INVALID_CONTEXT;
}

static HANDLE host_tpm_handle(void)
{
  static volatile LONG state = 0;
  static HANDLE handle = INVALID_HANDLE_VALUE;

  LONG cur = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
  if (cur == 3)
    return handle;
  if (cur == 2)
    return INVALID_HANDLE_VALUE;

  LONG expected = 0;
  if (__atomic_compare_exchange_n(&state, &expected, 1, 0, __ATOMIC_ACQ_REL,
                                  __ATOMIC_ACQUIRE)) {
    HANDLE h = CreateFileW(L"\\\\.\\TPM", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    DWORD present = 0;
    DWORD got = 0;
    if (h != INVALID_HANDLE_VALUE &&
        DeviceIoControl(h, IOCTL_TPM_GET_STATUS, nullptr, 0, &present,
                        sizeof(present), &got, nullptr) &&
        present) {
      handle = h;
      __atomic_store_n(&state, 3, __ATOMIC_RELEASE);
      return h;
    }
    if (h != INVALID_HANDLE_VALUE)
      CloseHandle(h);
    __atomic_store_n(&state, 2, __ATOMIC_RELEASE);
    return INVALID_HANDLE_VALUE;
  }

  while ((cur = __atomic_load_n(&state, __ATOMIC_ACQUIRE)) == 1)
    Sleep(0);
  return cur == 3 ? handle : INVALID_HANDLE_VALUE;
}

static TBS_RESULT submit(TBS_HCONTEXT context, TBS_COMMAND_LOCALITY locality,
                         TBS_COMMAND_PRIORITY priority, const BYTE *command,
                         UINT32 size, PBYTE result, PUINT32 result_size)
{
  if (locality || priority > 0x80000000u)
    return TBS_E_BAD_PARAMETER;
  if (!result || !result_size)
    return TBS_E_INVALID_OUTPUT_POINTER;
  if (*result_size < 10)
    return TBS_E_INSUFFICIENT_BUFFER;
  if (!command || !size)
    return TBS_E_BAD_PARAMETER;
  if (!tbs_context_valid(context))
    return TBS_E_INVALID_CONTEXT;
  if (size > 4096)
    return TBS_E_BUFFER_TOO_LARGE;

  HANDLE hw = host_tpm_handle();
  if (hw == INVALID_HANDLE_VALUE)
    return TBS_E_TPM_NOT_FOUND;

  DWORD out_cap = *result_size > 4096 ? 4096 : *result_size;
  DWORD got = 0;
  if (DeviceIoControl(hw, IOCTL_TPM_SUBMIT_RAW, (LPVOID)command, size, result,
                      out_cap, &got, nullptr) &&
      got >= 10) {
    *result_size = got;
    return TBS_SUCCESS;
  }
  DWORD err = GetLastError();
  if (err == ERROR_INSUFFICIENT_BUFFER) {
    *result_size = got ? got : 4096;
    return TBS_E_INSUFFICIENT_BUFFER;
  }
  return TBS_E_IOERROR;
}

TBS_RESULT WINAPI Tbsip_Submit_Command(TBS_HCONTEXT context, TBS_COMMAND_LOCALITY locality,
                                       TBS_COMMAND_PRIORITY priority, const BYTE *command, UINT32 size, PBYTE result,
                                       PUINT32 result_size)
{
    return submit(context, locality, priority, command, size, result, result_size);
}

TBS_RESULT WINAPI Tbsip_Submit_Command_NonBlocking(TBS_HCONTEXT context, TBS_COMMAND_LOCALITY locality,
                                                   TBS_COMMAND_PRIORITY priority, const BYTE *command, UINT32 size,
                                                   PBYTE result, PUINT32 result_size)
{
    return submit(context, locality, priority, command, size, result, result_size);
}

TBS_RESULT WINAPI Tbsi_Physical_Presence_Command(TBS_HCONTEXT context,
                                                 const BYTE *input,
                                                 UINT32 input_size,
                                                 PBYTE output,
                                                 PUINT32 output_size)
{
  if (!input)
    return TBS_E_BAD_PARAMETER;
  if (!output || !output_size)
    return TBS_E_INVALID_OUTPUT_POINTER;
  if (input_size > 0x40000 || *output_size > 0x40000)
    return TBS_E_BUFFER_TOO_LARGE;
  if (!tbs_context_valid(context))
    return TBS_E_INVALID_CONTEXT;
  *output_size = 0;
  return TBS_E_PPI_NOT_SUPPORTED;
}

static TBS_RESULT read_tcg_log_value(PCWSTR value_name, PBYTE log,
                                     PUINT32 size) {
  UINT32 capacity = *size;
  *size = 0;
  HKEY key;
  LONG error = RegOpenKeyExW(
      HKEY_LOCAL_MACHINE,
      L"System\\CurrentControlSet\\Control\\IntegrityServices", 0,
      KEY_QUERY_VALUE, &key);
  if (error)
    return error == ERROR_FILE_NOT_FOUND
               ? TBS_E_NO_EVENT_LOG
               : HRESULT_FROM_WIN32((ULONG)error);

  DWORD type = 0, primary_bytes = 0;
  error = RegQueryValueExW(key, value_name, nullptr, &type, nullptr,
                           &primary_bytes);
  if (error || type != REG_BINARY) {
    RegCloseKey(key);
    return error == ERROR_FILE_NOT_FOUND || type != REG_BINARY
               ? TBS_E_NO_EVENT_LOG
               : HRESULT_FROM_WIN32((ULONG)error);
  }

  DWORD tp_type = 0, tp_bytes = 0;
  BOOL has_tp = RegQueryValueExW(key, L"WBCLTrustPoint", nullptr, &tp_type,
                                 nullptr, &tp_bytes) == ERROR_SUCCESS &&
                tp_type == REG_BINARY && tp_bytes > 0;
  UINT32 total = primary_bytes + (has_tp ? tp_bytes : 0);

  if (!log || capacity == 0) {
    RegCloseKey(key);
    *size = total;
    return TBS_SUCCESS;
  }

  BYTE *primary = HeapAlloc(GetProcessHeap(), 0, primary_bytes ? primary_bytes : 1);
  if (!primary) {
    RegCloseKey(key);
    return 0x8007000Eu;
  }
  DWORD got = primary_bytes;
  error = RegQueryValueExW(key, value_name, nullptr, nullptr, primary, &got);
  if (error) {
    HeapFree(GetProcessHeap(), 0, primary);
    RegCloseKey(key);
    return HRESULT_FROM_WIN32((ULONG)error);
  }

  BYTE *tp = nullptr;
  if (has_tp) {
    tp = HeapAlloc(GetProcessHeap(), 0, tp_bytes);
    if (!tp) {
      HeapFree(GetProcessHeap(), 0, primary);
      RegCloseKey(key);
      return 0x8007000Eu;
    }
    DWORD tp_got = tp_bytes;
    if (RegQueryValueExW(key, L"WBCLTrustPoint", nullptr, nullptr, tp,
                         &tp_got) != ERROR_SUCCESS) {
      HeapFree(GetProcessHeap(), 0, tp);
      tp = nullptr;
      has_tp = FALSE;
      tp_bytes = 0;
      total = primary_bytes;
    }
  }
  RegCloseKey(key);

  if (capacity < total) {
    HeapFree(GetProcessHeap(), 0, primary);
    if (tp)
      HeapFree(GetProcessHeap(), 0, tp);
    *size = total;
    return TBS_E_INSUFFICIENT_BUFFER;
  }

  memcpy(log, primary, primary_bytes);
  if (tp && tp_bytes)
    memcpy(log + primary_bytes, tp, tp_bytes);
  HeapFree(GetProcessHeap(), 0, primary);
  if (tp)
    HeapFree(GetProcessHeap(), 0, tp);
  *size = total;
  return TBS_SUCCESS;
}

static BOOL drtm_boot_active(void) {
  UCHAR boot_info[32] = {};
  NTSTATUS status = NtQuerySystemInformation(90, boot_info, sizeof(boot_info),
                                             nullptr);
  if (status < 0)
    return FALSE;
  return (boot_info[24] & 8u) != 0;
}

static BOOL os_resumed_from_hibernate(void) {
  HKEY key;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                    L"System\\CurrentControlSet\\Control\\IntegrityServices", 0,
                    KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
    return FALSE;
  DWORD resume_count = 0, bytes = sizeof(resume_count);
  LONG err = RegQueryValueExW(key, L"OsResumeCount", nullptr, nullptr,
                              (LPBYTE)&resume_count, &bytes);
  RegCloseKey(key);
  return err == ERROR_SUCCESS && resume_count != 0;
}

TBS_RESULT WINAPI Tbsi_Get_TCG_Log(TBS_HCONTEXT context, PBYTE log,
                                   PUINT32 size) {
  (void)context;
  if (!size)
    return TBS_E_INVALID_OUTPUT_POINTER;
  return read_tcg_log_value(L"WBCL", log, size);
}

TBS_RESULT WINAPI Tbsi_Get_TCG_Log_Ex(UINT32 type, PBYTE log, PUINT32 size) {
  if (!size)
    return TBS_E_BAD_PARAMETER;
  if (!Tbsi_Is_Tpm_Present())
    return TBS_E_TPM_NOT_FOUND;

  switch (type) {
  case 0:
    return read_tcg_log_value(L"WBCL", log, size);
  case 1:
    if (!drtm_boot_active())
      return TBS_E_NO_EVENT_LOG;
    return read_tcg_log_value(L"WBCLDrtm", log, size);
  case 2:
    return read_tcg_log_value(L"WBCLColdboot", log, size);
  case 3:
    if (!os_resumed_from_hibernate())
      return TBS_E_NO_EVENT_LOG;
    return read_tcg_log_value(L"WBCL", log, size);
  case 4:
    return read_tcg_log_value(L"WBCLDrtmColdboot", log, size);
  case 5:
    if (!os_resumed_from_hibernate() || !drtm_boot_active())
      return TBS_E_NO_EVENT_LOG;
    return read_tcg_log_value(L"WBCLDrtm", log, size);
  default:
    return TBS_E_BAD_PARAMETER;
  }
}

TBS_RESULT WINAPI Tbsi_Revoke_Attestation(void)
{
    return TBS_SUCCESS;
}

TBS_RESULT WINAPI Tbsi_Create_Windows_Key(UINT32 key)
{
  if (key != 0x81000001u && key != 0x81010001u)
    return TBS_E_BAD_PARAMETER;

  HANDLE hw = host_tpm_handle();
  if (hw == INVALID_HANDLE_VALUE)
    return TBS_E_TPM_NOT_FOUND;

  DWORD got = 0;
  if (DeviceIoControl(hw, IOCTL_TPM_CREATE_WINDOWS_KEY, &key, sizeof(key),
                      nullptr, 0, &got, nullptr))
    return TBS_SUCCESS;

  DWORD err = GetLastError();
  if (err == ERROR_INVALID_PARAMETER)
    return TBS_E_BAD_PARAMETER;
  return TBS_E_IOERROR;
}
