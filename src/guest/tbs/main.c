/*
 * tpm base services with a software tpm 2.0 behind them. the reference machine ships a firmware tpm, so the
 * device answers as one: callers check their arguments like windows, contexts are real, and the commands a
 * probe or the boot of the system sends, startup, self test, the capabilities, the pcr read and random bytes,
 * are answered by the tpm below. commands of the key hierarchy it does not carry fail with the code of an
 * unknown command.
 */
#define TBSAPI
#include <mime/win32/tbs.h>

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }

/* response codes of tpm 2.0, and the tags of its messages. */
#define TPM_ST_NO_SESSIONS 0x8001
#define TPM_ST_SESSIONS 0x8002
#define TPM_RC_SUCCESS 0x000
#define TPM_RC_BAD_TAG 0x01E
#define TPM_RC_COMMAND_CODE 0x143
#define TPM_RC_VALUE 0x080
#define TPM_RC_INITIALIZE 0x100

#define TPM_CC_SELFTEST 0x143
#define TPM_CC_STARTUP 0x144
#define TPM_CC_GET_CAPABILITY 0x17A
#define TPM_CC_GET_RANDOM 0x17B
#define TPM_CC_PCR_READ 0x17E

#define TPM_CAP_ALGS 0x00000000
#define TPM_CAP_HANDLES 0x00000001
#define TPM_CAP_COMMANDS 0x00000002
#define TPM_CAP_PCRS 0x00000005
#define TPM_CAP_TPM_PROPERTIES 0x00000006

#define TPM_PT_FAMILY_INDICATOR 0x00000100
#define TPM_PT_MANUFACTURER 0x00000105
#define TPM_PT_VENDOR_STRING_1 0x00000106
#define TPM_PT_MAX_COMMAND_SIZE 0x0000010B
#define TPM_PT_MAX_RESPONSE_SIZE 0x0000010C
#define TPM_PT_NUMBER_OF_PCRS 0x00000112
#define TPM_PT_NUMBER_OF_PCR_BANKS 0x00000113
#define TPM_PT_SELECTION_MIN 0x00000114
#define TPM_PT_SELECTION_MAX 0x00000115
#define TPM_PT_MAX_NV_INDEX_SIZE 0x00000116
#define TPM_PT_MAX_NV_BUFFER_SIZE 0x00000117
#define TPM_PT_LOCKOUT_COUNTER 0x0000011F
#define TPM_PT_MAX_AUTH_FAIL 0x00000120
#define TPM_PT_LOCKOUT_INTERVAL 0x00000121
#define TPM_PT_LOCKOUT_RECOVERY 0x00000122
#define TPM_PT_NV_WRITE_RECOVERY 0x00000123
#define TPM_PT_AUDIT_COUNTER_0 0x00000124
#define TPM_PT_AUDIT_COUNTER_1 0x00000125

#define TPM_ALG_SHA1 0x0004
#define TPM_ALG_SHA256 0x000B
#define TPM_ALG_NULL 0x0010

#define TPM_RS_PW 0x40000009

#define PCR_COUNT 24
#define PCR_DIGEST 32

typedef struct TBS_CONTEXT_STATE {
    ULONG Magic;
    ULONG Locality;
} TBS_CONTEXT_STATE, *PTBS_CONTEXT_STATE;

#define CONTEXT_MAGIC 0x54504d43

static BOOLEAN g_started;
static BYTE g_pcr[PCR_COUNT][PCR_DIGEST];
static ULONG g_pcr_read_count;
static ULONG g_random_state;

typedef struct TBS_WRITER {
    PBYTE Buffer;
    UINT32 Capacity;
    UINT32 Size;
    BOOLEAN Overflow;
} TBS_WRITER;

static void put8(TBS_WRITER *w, BYTE v)
{
    if (w->Size < w->Capacity)
        w->Buffer[w->Size++] = v;
    else
        w->Overflow = TRUE;
}

static void put16(TBS_WRITER *w, USHORT v)
{
    put8(w, (BYTE)(v >> 8));
    put8(w, (BYTE)v);
}

static void put32(TBS_WRITER *w, ULONG v)
{
    put16(w, (USHORT)(v >> 16));
    put16(w, (USHORT)v);
}

static void put_bytes(TBS_WRITER *w, const void *data, UINT32 length)
{
    for (UINT32 i = 0; i < length; i++)
        put8(w, ((const BYTE *)data)[i]);
}

static ULONG get32(const BYTE *b)
{
    return (ULONG)b[0] << 24 | (ULONG)b[1] << 16 | (ULONG)b[2] << 8 | b[3];
}

static USHORT get16(const BYTE *b)
{
    return (USHORT)(b[0] << 8 | b[1]);
}

static ULONG random32(void)
{
    ULONG v = g_random_state ? g_random_state : 0x9e3779b9u;
    v ^= (ULONG)(ULONG_PTR)&v ^ (ULONG)GetTickCount() ^ (ULONG)GetCurrentThreadId();
    v ^= v << 13;
    v ^= v >> 17;
    v ^= v << 5;
    g_random_state = v;
    return v;
}

/* a context is the memory of a state, a handle that is not readable or marked is not one. */
BOOL tbs_context_valid(TBS_HCONTEXT context)
{
    MEMORY_BASIC_INFORMATION info;
    if (!context || !VirtualQuery(context, &info, sizeof(info)) || info.State != MEM_COMMIT ||
        (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !info.Protect)
        return FALSE;
    return ((const TBS_CONTEXT_STATE *)context)->Magic == CONTEXT_MAGIC;
}

#define IOCTL_TPM_GET_DEVICEINFO 0x0022C01Cu
#define IOCTL_TPM_SUBMIT_RAW     0x0022C0C0u
#define IOCTL_TPM_GET_STATUS     0x0022C0C4u

static HANDLE host_tpm_handle(void);

TBS_RESULT WINAPI Tbsi_GetDeviceInfo(UINT32 size, PVOID info)
{
    if (!info || size < sizeof(TPM_DEVICE_INFO))
        return TBS_E_BAD_PARAMETER;
    HANDLE hw = host_tpm_handle();
    if (hw == INVALID_HANDLE_VALUE)
        return TBS_E_TPM_NOT_FOUND;
    TPM_DEVICE_INFO *device = info;
    DWORD got = 0;
    if (DeviceIoControl(hw, IOCTL_TPM_GET_DEVICEINFO, nullptr, 0, device, sizeof(*device), &got, nullptr) &&
        got >= sizeof(*device) && device->tpmVersion)
        return TBS_SUCCESS;
    device->structVersion = 1;
    device->tpmVersion = 2; /* TPM_VERSION_20 */
    device->tpmInterfaceType = MIME_TPM_INTERFACE_TYPE;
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

/* the properties of the fixed group, the ones a probe of the device asks about. */
static const struct {
    ULONG Property;
    ULONG Value;
} g_properties[] = {
    {TPM_PT_FAMILY_INDICATOR, 0x322E3000}, /* "2.0" */
    {0x00000101, 0},                       /* level */
    {0x00000102, 138},                     /* revision 1.38 */
    {0x00000103, 1},                       /* day of year */
    {0x00000104, 2022},                    /* year */
    {TPM_PT_MANUFACTURER, 0x4D534654},     /* "MSFT" */
    {TPM_PT_VENDOR_STRING_1, 0x4D534654},  /* "MSFT" */
    {0x00000107, 0x6654504D},              /* "fTPM" */
    {0x00000108, 0},
    {0x00000109, 0},
    {0x0000010A, 0},
    {TPM_PT_MAX_COMMAND_SIZE, 0x500},
    {TPM_PT_MAX_RESPONSE_SIZE, 0x500},
    {0x0000010D, 0}, /* manufacturer tpm type */
    {0x0000010E, 0}, /* manufacturer tpm revision */
    {0x0000010F, 0},
    {0x00000110, 0},
    {0x00000111, 0}, /* firmware version 1 */
    {TPM_PT_NUMBER_OF_PCRS, PCR_COUNT},
    {TPM_PT_NUMBER_OF_PCR_BANKS, 1},
    {TPM_PT_SELECTION_MIN, 2},
    {TPM_PT_SELECTION_MAX, 4},
    {TPM_PT_MAX_NV_INDEX_SIZE, 2048},
    {TPM_PT_MAX_NV_BUFFER_SIZE, 1024},
    {0x00000118, 0x400}, /* max context size */
    {0x00000119, 0},     /* max transform */
    {0x0000011A, 0},     /* max symmetric data */
    {0x0000011B, 0},     /* algorithm set */
    {0x0000011C, 0},     /* loaded curves */
    {0x0000011D, 0},     /* auth fail report */
    {0x0000011E, 0},
    {TPM_PT_LOCKOUT_COUNTER, 1},
    {TPM_PT_MAX_AUTH_FAIL, 32},
    {TPM_PT_LOCKOUT_INTERVAL, 7200},
    {TPM_PT_LOCKOUT_RECOVERY, 86400},
    {TPM_PT_NV_WRITE_RECOVERY, 0},
    {TPM_PT_AUDIT_COUNTER_0, 0},
    {TPM_PT_AUDIT_COUNTER_1, 0},
};

/* command attributes, as pid two thirds of the capability of the commands returns. */
static const struct {
    ULONG Command;
    ULONG Attributes;
} g_commands[] = {
    {TPM_CC_SELFTEST, 0},
    {TPM_CC_STARTUP, 0},
    {TPM_CC_GET_CAPABILITY, 0},
    {TPM_CC_GET_RANDOM, 0},
    {TPM_CC_PCR_READ, 0},
};

static ULONG tpm_capability(TBS_WRITER *w, ULONG capability, ULONG property, ULONG count)
{
    switch (capability) {
    case TPM_CAP_TPM_PROPERTIES: {
        ULONG first = 0;
        while (first + 1 < RTL_NUMBER_OF(g_properties) && g_properties[first].Property < property)
            first++;
        ULONG available = (ULONG)RTL_NUMBER_OF(g_properties) - first;
        ULONG wanted = count < available ? count : available;
        put32(w, wanted);
        for (ULONG i = 0; i < wanted; i++) {
            put32(w, g_properties[first + i].Property);
            put32(w, g_properties[first + i].Value);
        }
        return wanted;
    }
    case TPM_CAP_ALGS: {
        static const ULONG algorithms[] = {TPM_ALG_SHA1, TPM_ALG_SHA256, TPM_ALG_NULL};
        ULONG available = RTL_NUMBER_OF(algorithms);
        ULONG wanted = count < available ? count : available;
        put32(w, wanted);
        for (ULONG i = 0; i < wanted; i++) {
            ULONG algorithm = algorithms[i];
            put16(w, (USHORT)algorithm);
            put16(w, algorithm == TPM_ALG_NULL ? 0 : 1); /* keyed hash */
            put16(w, algorithm == TPM_ALG_NULL ? 0 : (USHORT)algorithm); /* hash */
            put16(w, algorithm == TPM_ALG_NULL ? 0 : 0x0014); /* sign, rsassa */
        }
        return wanted;
    }
    case TPM_CAP_COMMANDS: {
        ULONG first = 0;
        while (first + 1 < RTL_NUMBER_OF(g_commands) && g_commands[first].Command < property)
            first++;
        ULONG available = (ULONG)RTL_NUMBER_OF(g_commands) - first;
        ULONG wanted = count < available ? count : available;
        put32(w, wanted);
        for (ULONG i = 0; i < wanted; i++) {
            put32(w, g_commands[first + i].Command);
            put32(w, g_commands[first + i].Attributes);
        }
        return wanted;
    }
    case TPM_CAP_PCRS: {
        /* one bank, sha256, all the pcrs selected. */
        put32(w, 1);
        put16(w, TPM_ALG_SHA256);
        put8(w, 3);
        put8(w, 0xFF);
        put8(w, 0xFF);
        put8(w, 0xFF);
        return 1;
    }
    case TPM_CAP_HANDLES: {
        /* the two permanent handles windows makes. */
        static const ULONG handles[] = {0x81000001, 0x81010001};
        ULONG first = 0, available = 0, wanted;
        while (first < RTL_NUMBER_OF(handles) && handles[first] < property)
            first++;
        available = (ULONG)RTL_NUMBER_OF(handles) - first;
        wanted = count < available ? count : available;
        put32(w, wanted);
        for (ULONG i = 0; i < wanted; i++)
            put32(w, handles[first + i]);
        return wanted;
    }
    default:
        put32(w, 0);
        return 0;
    }
}

/* the answer of the tpm, built from the command and the state. */
static ULONG tpm_execute(const BYTE *command, UINT32 size, TBS_WRITER *w)
{
    if (size < 10)
        return TPM_RC_COMMAND_CODE;
    USHORT tag = get16(command);
    ULONG length = get32(command + 2);
    ULONG code = get32(command + 6);
    if (tag != TPM_ST_NO_SESSIONS && tag != TPM_ST_SESSIONS)
        return TPM_RC_BAD_TAG;
    if (length != size)
        return TPM_RC_COMMAND_CODE;

    switch (code) {
    case TPM_CC_STARTUP: {
        if (size < 12)
            return TPM_RC_COMMAND_CODE;
        USHORT type = get16(command + 10);
        if (type > 1)
            return TPM_RC_VALUE;
        if (type == 0) /* TPM_SU_CLEAR */
            for (ULONG i = 0; i < PCR_COUNT; i++)
                memset(g_pcr[i], 0, PCR_DIGEST);
        g_started = TRUE;
        return TPM_RC_SUCCESS;
    }
    case TPM_CC_SELFTEST:
        return TPM_RC_SUCCESS;
    case TPM_CC_GET_CAPABILITY: {
        if (size < 22)
            return TPM_RC_COMMAND_CODE;
        ULONG more = tpm_capability(w, get32(command + 10), get32(command + 14), get32(command + 18));
        (void)more;
        return TPM_RC_SUCCESS;
    }
    case TPM_CC_GET_RANDOM: {
        if (size < 12)
            return TPM_RC_COMMAND_CODE;
        UINT32 wanted = get16(command + 10);
        if (wanted > 64)
            wanted = 64;
        put16(w, (USHORT)wanted);
        for (UINT32 i = 0; i < wanted; i++)
            put8(w, (BYTE)(random32() >> ((i % 4) * 8)));
        return TPM_RC_SUCCESS;
    }
    case TPM_CC_PCR_READ: {
        if (!g_started)
            return TPM_RC_INITIALIZE;
        if (size < 14)
            return TPM_RC_COMMAND_CODE;
        ULONG selections = get32(command + 10);
        if (!selections || selections > 1)
            return TPM_RC_VALUE;
        UINT32 at = 14;
        USHORT algorithm = get16(command + at);
        at += 2;
        UINT32 select_size = command[at++];
        if (select_size != 3 || at + 3 > size)
            return TPM_RC_VALUE;
        BYTE bitmap[3] = {command[at], command[at + 1], command[at + 2]};
        put32(w, ++g_pcr_read_count);
        put32(w, 1);
        put16(w, algorithm);
        put8(w, 3);
        put8(w, bitmap[0]);
        put8(w, bitmap[1]);
        put8(w, bitmap[2]);
        for (ULONG pcr = 0; pcr < PCR_COUNT; pcr++) {
            if (!(bitmap[pcr / 8] & (1 << (pcr % 8))))
                continue;
            put_bytes(w, g_pcr[pcr], PCR_DIGEST);
        }
        return TPM_RC_SUCCESS;
    }
    default:
        return TPM_RC_COMMAND_CODE;
    }
}

static HANDLE host_tpm_handle(void)
{
    static LONG state = 0; /* 0 = untested, 1 = unavailable, 2 = open */
    static HANDLE handle = INVALID_HANDLE_VALUE;
    if (state == 0) {
        HANDLE h = CreateFileW(L"\\\\.\\TPM", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, 0, nullptr);
        DWORD present = 0, got = 0;
        if (h != INVALID_HANDLE_VALUE &&
            DeviceIoControl(h, IOCTL_TPM_GET_STATUS, nullptr, 0, &present,
                            sizeof(present), &got, nullptr) &&
            present) {
            handle = h;
            state = 2;
        } else {
            if (h != INVALID_HANDLE_VALUE)
                CloseHandle(h);
            state = 1;
        }
    }
    return state == 2 ? handle : INVALID_HANDLE_VALUE;
}

/* only locality zero, and the buffers are checked before the context. */
static TBS_RESULT submit(TBS_HCONTEXT context, TBS_COMMAND_LOCALITY locality, TBS_COMMAND_PRIORITY priority,
                         const BYTE *command, UINT32 size, PBYTE result, PUINT32 result_size)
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

    HANDLE hw = host_tpm_handle();
    if (hw != INVALID_HANDLE_VALUE && size <= 4096) {
        DWORD out_cap = *result_size > 4096 ? 4096 : *result_size;
        DWORD got = 0;
        if (DeviceIoControl(hw, IOCTL_TPM_SUBMIT_RAW, (LPVOID)command, size,
                            result, out_cap, &got, nullptr) &&
            got >= 10) {
            *result_size = got;
            return TBS_SUCCESS;
        }
        DWORD err = GetLastError();
        if (err == ERROR_INSUFFICIENT_BUFFER) {
            *result_size = got ? got : 4096;
            return TBS_E_INSUFFICIENT_BUFFER;
        }
        return (TBS_RESULT)0x80284006u; /* TBS_E_IOERROR */
    }

    /* the header is answered in place: tag, the length of the whole answer, then the code. */
    TBS_WRITER w = {result + 10, *result_size - 10, 0, FALSE};
    ULONG code = tpm_execute(command, size, &w);
    USHORT tag = size >= 2 && get16(command) == TPM_ST_SESSIONS ? TPM_ST_SESSIONS : TPM_ST_NO_SESSIONS;
    UINT32 total = 10 + w.Size;
    if (w.Overflow || total > *result_size) {
        *result_size = total;
        return TBS_E_INSUFFICIENT_BUFFER;
    }
    TBS_WRITER header = {result, 10, 0, FALSE};
    put16(&header, tag);
    put32(&header, total);
    put32(&header, code);
    *result_size = total;
    return TBS_SUCCESS;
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

TBS_RESULT WINAPI Tbsi_Physical_Presence_Command(TBS_HCONTEXT context, const BYTE *input, UINT32 input_size,
                                                 PBYTE output, PUINT32 output_size)
{
    if (!input)
        return TBS_E_BAD_PARAMETER;
    if (!output || !output_size)
        return TBS_E_INVALID_OUTPUT_POINTER;
    if (input_size > 0x40000 || *output_size > 0x40000)
        return TBS_E_BUFFER_TOO_LARGE;
    return tbs_context_valid(context) ? TBS_SUCCESS : TBS_E_INVALID_CONTEXT;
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
    UINT32 first = capacity < primary_bytes ? capacity : primary_bytes;
    memcpy(log, primary, first);
    if (capacity > primary_bytes && tp)
      memcpy(log + primary_bytes, tp, capacity - primary_bytes);
    HeapFree(GetProcessHeap(), 0, primary);
    if (tp)
      HeapFree(GetProcessHeap(), 0, tp);
    *size = capacity;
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

/* the two keys windows keeps in the tpm. */
TBS_RESULT WINAPI Tbsi_Create_Windows_Key(UINT32 key)
{
    if (key != 0x81000001u && key != 0x81010001u)
        return TBS_E_BAD_PARAMETER;
    return TBS_SUCCESS;
}
