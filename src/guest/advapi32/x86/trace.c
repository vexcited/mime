#include "../advapi32_private.h"

/* where sechost is microsoft's the trace functions are its own; these are the ones windows' advapi32 keeps. */
typedef ULONGLONG TRACEHANDLE_;

typedef struct ENABLE_PARAMETERS {
    ULONG Version, EnableProperty, ControlFlags;
    GUID SourceId;
    PVOID EnableFilterDesc;
    ULONG FilterDescCount;
} ENABLE_PARAMETERS;

typedef struct LOGFILE_NAMES {
    PVOID LogFileName, LoggerName;
} LOGFILE_NAMES;

DECLSPEC_IMPORT ULONG WINAPI ControlTraceW(TRACEHANDLE_ handle, PCWSTR name, PVOID properties, ULONG code);
DECLSPEC_IMPORT ULONG WINAPI ControlTraceA(TRACEHANDLE_ handle, PCSTR name, PVOID properties, ULONG code);
DECLSPEC_IMPORT ULONG WINAPI EnableTraceEx2(TRACEHANDLE_ handle, const GUID *provider, ULONG control, UCHAR level,
                                            ULONGLONG any, ULONGLONG all, ULONG timeout, ENABLE_PARAMETERS *parameters);
DECLSPEC_IMPORT TRACEHANDLE_ WINAPI OpenTraceW(PVOID logfile);
NTSYSAPI NTSTATUS NTAPI NtTraceControl(ULONG code, PVOID in, ULONG in_length, PVOID out, ULONG out_length,
                                       PULONG returned);

ADVAPI ULONG WINAPI StopTraceA(TRACEHANDLE_ handle, PCSTR name, PVOID properties)
{
    return ControlTraceA(handle, name, properties, 1);
}

ADVAPI ULONG WINAPI QueryTraceW(TRACEHANDLE_ handle, PCWSTR name, PVOID properties)
{
    return ControlTraceW(handle, name, properties, 0);
}

ADVAPI ULONG WINAPI QueryTraceA(TRACEHANDLE_ handle, PCSTR name, PVOID properties)
{
    return ControlTraceA(handle, name, properties, 0);
}

ADVAPI ULONG WINAPI UpdateTraceW(TRACEHANDLE_ handle, PCWSTR name, PVOID properties)
{
    return ControlTraceW(handle, name, properties, 2);
}

ADVAPI ULONG WINAPI UpdateTraceA(TRACEHANDLE_ handle, PCSTR name, PVOID properties)
{
    return ControlTraceA(handle, name, properties, 2);
}

ADVAPI ULONG WINAPI FlushTraceW(TRACEHANDLE_ handle, PCWSTR name, PVOID properties)
{
    return ControlTraceW(handle, name, properties, 3);
}

ADVAPI ULONG WINAPI FlushTraceA(TRACEHANDLE_ handle, PCSTR name, PVOID properties)
{
    return ControlTraceA(handle, name, properties, 3);
}

ADVAPI ULONG WINAPI EnableTrace(ULONG enable, ULONG flags, ULONG level, const GUID *provider, TRACEHANDLE_ handle)
{
    ENABLE_PARAMETERS parameters = {2};
    return EnableTraceEx2(handle, provider, enable, (UCHAR)level, flags, 0, 0, &parameters);
}

ADVAPI ULONG WINAPI EnableTraceEx(const GUID *provider, const GUID *source, TRACEHANDLE_ handle, ULONG enable,
                                  UCHAR level, ULONGLONG any, ULONGLONG all, ULONG property, PVOID filter)
{
    ENABLE_PARAMETERS parameters = {2, property, 0, {}, filter, filter != nullptr};
    if (source)
        parameters.SourceId = *source;
    return EnableTraceEx2(handle, provider, enable, level, any, all, 0, &parameters);
}

/* TRACE_GUID_PROPERTIES, the 36 bytes of each provider the kernel lists for class 23. */
typedef struct GUID_PROPERTIES {
    GUID Guid;
    ULONG GuidType, LoggerId, EnableLevel, EnableFlags;
    BOOLEAN IsEnable;
} GUID_PROPERTIES;

ADVAPI ULONG WINAPI EnumerateTraceGuids(GUID_PROPERTIES **properties, ULONG count, PULONG returned)
{
    if (!properties || !*properties) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return ERROR_INVALID_PARAMETER;
    }
    for (ULONG i = 0; i < count; i++) {
        if (!properties[i]) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return ERROR_INVALID_PARAMETER;
        }
    }
    if (36ull * count > 0xFFFFFFFFull) {
        SetLastError(ERROR_ARITHMETIC_OVERFLOW);
        return ERROR_ARITHMETIC_OVERFLOW;
    }
    BYTE *list = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 36 * count ? 36 * count : 1);
    if (!list)
        return GetLastError();
    ULONG size = 0;
    NTSTATUS status = NtTraceControl(23, nullptr, 0, list, 36 * count, &size);
    ULONG error = status == STATUS_BUFFER_OVERFLOW || status == (NTSTATUS)0xC0000023L ? ERROR_MORE_DATA
                                                                                      : RtlNtStatusToDosError(status);
    if (!error || error == ERROR_MORE_DATA) {
        ULONG n = size / 36;
        *returned = n;
        for (ULONG i = 0; n <= count && i < n; i++)
            memcpy(properties[i], list + 36 * i, 36);
    }
    HeapFree(GetProcessHeap(), 0, list);
    if (error)
        SetLastError(error);
    return error;
}

static ULONG to_wide(PVOID *field)
{
    PCSTR text = *field;
    *field = nullptr;
    if (!text)
        return ERROR_SUCCESS;
    int n = MultiByteToWideChar(CP_ACP, 0, text, -1, nullptr, 0);
    WCHAR *wide = n > 0 ? HeapAlloc(GetProcessHeap(), 0, n * sizeof(WCHAR)) : nullptr;
    if (!wide)
        return ERROR_NOT_ENOUGH_MEMORY;
    MultiByteToWideChar(CP_ACP, 0, text, -1, wide, n);
    *field = wide;
    return ERROR_SUCCESS;
}

/* the names are made wide for OpenTraceW and put back as they were. */
ADVAPI TRACEHANDLE_ WINAPI OpenTraceA(LOGFILE_NAMES *logfile)
{
    if (!logfile) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return (TRACEHANDLE_)-1;
    }
    PVOID file = logfile->LogFileName, logger = logfile->LoggerName;
    ULONG error = to_wide(&logfile->LogFileName);
    if (!error)
        error = to_wide(&logfile->LoggerName);
    else
        logfile->LoggerName = nullptr;
    TRACEHANDLE_ handle = error ? (TRACEHANDLE_)-1 : OpenTraceW(logfile);
    HeapFree(GetProcessHeap(), 0, logfile->LogFileName);
    HeapFree(GetProcessHeap(), 0, logfile->LoggerName);
    logfile->LogFileName = file;
    logfile->LoggerName = logger;
    if (error)
        SetLastError(error);
    return handle;
}
