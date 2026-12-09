#include "windows_system_diagnostics_private.h"

#define SYSTEM_PROCESS_INFORMATION_ 5
#define STATUS_INFO_LENGTH_MISMATCH_ ((LONG)0xC0000004L)

BYTE *ProcessSnapshot(void)
{
    ULONG size = 0x40000;
    for (int tries = 0; tries < 8; tries++) {
        BYTE *buffer = HeapAlloc(GetProcessHeap(), 0, size);
        if (!buffer)
            return nullptr;
        ULONG returned = 0;
        LONG status = NtQuerySystemInformation((SYSTEM_INFORMATION_CLASS)SYSTEM_PROCESS_INFORMATION_, buffer, size, &returned);
        if (status >= 0)
            return buffer;
        HeapFree(GetProcessHeap(), 0, buffer);
        if (status != STATUS_INFO_LENGTH_MISMATCH_)
            return nullptr;
        size = returned > size ? returned + 0x10000 : size * 2;
    }
    return nullptr;
}

static const PROCESS_ENTRY *next_entry(const BYTE *buffer, const PROCESS_ENTRY *e)
{
    if (!e)
        return (const PROCESS_ENTRY *)buffer;
    return e->NextEntryOffset ? (const PROCESS_ENTRY *)((const BYTE *)e + e->NextEntryOffset) : nullptr;
}

static const PROCESS_ENTRY *find_entry(const BYTE *buffer, UINT32 pid)
{
    for (const PROCESS_ENTRY *e = next_entry(buffer, nullptr); e; e = next_entry(buffer, e))
        if ((UINT32)(ULONG_PTR)e->UniqueProcessId == pid)
            return e;
    return nullptr;
}

/* ------------------------------------------------------------------ reports */

typedef enum USAGE_KIND { USAGE_CPU, USAGE_DISK, USAGE_MEMORY } USAGE_KIND;

typedef struct REPORT {
    WRT_AGILE Object;
    UINT64 Values[12];
    UINT32 PageFaults;
} REPORT;

static REPORT *report_of(void *iface)
{
    return (REPORT *)((WRT_IFACE *)iface)->Owner;
}

#define REPORT_GETTER(name, index)                                                                                     \
    static HRESULT STDMETHODCALLTYPE name(void *This, UINT64 *value)                                                   \
    {                                                                                                                  \
        if (!value)                                                                                                    \
            return E_POINTER;                                                                                          \
        *value = report_of(This)->Values[index];                                                                       \
        return S_OK;                                                                                                   \
    }

REPORT_GETTER(report_0, 0)
REPORT_GETTER(report_1, 1)
REPORT_GETTER(report_2, 2)
REPORT_GETTER(report_3, 3)
REPORT_GETTER(report_4, 4)
REPORT_GETTER(report_5, 5)
REPORT_GETTER(report_6, 6)
REPORT_GETTER(report_7, 7)
REPORT_GETTER(report_8, 8)
REPORT_GETTER(report_9, 9)
REPORT_GETTER(report_10, 10)

static HRESULT STDMETHODCALLTYPE report_page_faults(void *This, UINT32 *value)
{
    if (!value)
        return E_POINTER;
    *value = report_of(This)->PageFaults;
    return S_OK;
}

static const void *const g_cpu_report_vtbl[] = {WRT_SLOTS_INSPECTABLE, report_0, report_1};
static const void *const g_disk_report_vtbl[] = {WRT_SLOTS_INSPECTABLE, report_0, report_1, report_2,
                                                 report_3,              report_4, report_5};
/* the page fault count is the second property, the others are the sizes in their order. */
static const void *const g_memory_report_vtbl[] = {WRT_SLOTS_INSPECTABLE, report_0,  report_page_faults,
                                                   report_1,              report_2,  report_3,
                                                   report_4,              report_5,  report_6,
                                                   report_7,              report_8,  report_9,
                                                   report_10};

static void object_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_report_classes[] = {
    [USAGE_CPU] = {L"Windows.System.Diagnostics.ProcessCpuUsageReport", 2,
                   {&IID_IProcessCpuUsageReport, &IID_IWeakReferenceSource}, 1 << 1, object_destroy},
    [USAGE_DISK] = {L"Windows.System.Diagnostics.ProcessDiskUsageReport", 2,
                    {&IID_IProcessDiskUsageReport, &IID_IWeakReferenceSource}, 1 << 1, object_destroy},
    [USAGE_MEMORY] = {L"Windows.System.Diagnostics.ProcessMemoryUsageReport", 2,
                      {&IID_IProcessMemoryUsageReport, &IID_IWeakReferenceSource}, 1 << 1, object_destroy},
};

static const void *const *const g_report_vtbls[] = {
    [USAGE_CPU] = g_cpu_report_vtbl, [USAGE_DISK] = g_disk_report_vtbl, [USAGE_MEMORY] = g_memory_report_vtbl};

static HRESULT report_new(USAGE_KIND kind, const PROCESS_ENTRY *e, IInspectable **out)
{
    REPORT *r = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*r));
    if (!r)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_report_vtbls[kind], &WrtWeakSourceVtbl};
    WrtAgileInit(&r->Object, &g_report_classes[kind], vtables);
    if (kind == USAGE_CPU) {
        r->Values[0] = (UINT64)e->KernelTime.QuadPart;
        r->Values[1] = (UINT64)e->UserTime.QuadPart;
    } else if (kind == USAGE_DISK) {
        r->Values[0] = (UINT64)e->ReadOperationCount.QuadPart;
        r->Values[1] = (UINT64)e->WriteOperationCount.QuadPart;
        r->Values[2] = (UINT64)e->OtherOperationCount.QuadPart;
        r->Values[3] = (UINT64)e->ReadTransferCount.QuadPart;
        r->Values[4] = (UINT64)e->WriteTransferCount.QuadPart;
        r->Values[5] = (UINT64)e->OtherTransferCount.QuadPart;
    } else {
        r->Values[0] = e->QuotaNonPagedPoolUsage;
        r->PageFaults = e->PageFaultCount;
        r->Values[1] = e->PagefileUsage;
        r->Values[2] = e->QuotaPagedPoolUsage;
        r->Values[3] = e->QuotaPeakNonPagedPoolUsage;
        r->Values[4] = e->PeakPagefileUsage;
        r->Values[5] = e->QuotaPeakPagedPoolUsage;
        r->Values[6] = e->PeakVirtualSize;
        r->Values[7] = e->PeakWorkingSetSize;
        r->Values[8] = e->PrivatePageCount;
        r->Values[9] = e->VirtualSize;
        r->Values[10] = e->WorkingSetSize;
    }
    *out = WrtAgileIface(&r->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ usage */

typedef struct USAGE {
    WRT_AGILE Object;
    USAGE_KIND Kind;
    UINT32 Pid;
    INT64 CreateTime;
} USAGE;

/* the counters of the process as they are now; a process that is gone has none. */
static HRESULT STDMETHODCALLTYPE usage_get_report(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    USAGE *u = (USAGE *)((WRT_IFACE *)This)->Owner;
    BYTE *buffer = ProcessSnapshot();
    if (!buffer)
        return E_OUTOFMEMORY;
    const PROCESS_ENTRY *e = find_entry(buffer, u->Pid);
    HRESULT hr = e && e->CreateTime.QuadPart == u->CreateTime ? report_new(u->Kind, e, out)
                                                              : HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
    HeapFree(GetProcessHeap(), 0, buffer);
    return hr;
}

static const void *const g_usage_vtbl[] = {WRT_SLOTS_INSPECTABLE, usage_get_report};

static const WRT_CLASS g_usage_classes[] = {
    [USAGE_CPU] = {L"Windows.System.Diagnostics.ProcessCpuUsage", 2,
                   {&IID_IProcessCpuUsage, &IID_IWeakReferenceSource}, 1 << 1, object_destroy},
    [USAGE_DISK] = {L"Windows.System.Diagnostics.ProcessDiskUsage", 2,
                    {&IID_IProcessDiskUsage, &IID_IWeakReferenceSource}, 1 << 1, object_destroy},
    [USAGE_MEMORY] = {L"Windows.System.Diagnostics.ProcessMemoryUsage", 2,
                      {&IID_IProcessMemoryUsage, &IID_IWeakReferenceSource}, 1 << 1, object_destroy},
};

static HRESULT usage_new(USAGE_KIND kind, UINT32 pid, INT64 create_time, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    USAGE *u = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*u));
    if (!u)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_usage_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(&u->Object, &g_usage_classes[kind], vtables);
    u->Kind = kind;
    u->Pid = pid;
    u->CreateTime = create_time;
    *out = WrtAgileIface(&u->Object);
    return S_OK;
}

/* ------------------------------------------------------------------ ProcessDiagnosticInfo */

typedef struct INFO {
    WRT_AGILE Object;
    UINT32 Pid, ParentPid;
    INT64 CreateTime;
    HSTRING Name;
} INFO;

static INFO *info_of(void *iface)
{
    return (INFO *)((WRT_IFACE *)iface)->Owner;
}

static HRESULT info_new(const PROCESS_ENTRY *e, IInspectable **out);

static HRESULT STDMETHODCALLTYPE info_get_process_id(void *This, UINT32 *value)
{
    if (!value)
        return E_POINTER;
    *value = info_of(This)->Pid;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE info_get_executable_file_name(void *This, HSTRING *value)
{
    if (!value)
        return E_POINTER;
    return WindowsDuplicateString(info_of(This)->Name, value);
}

/* the process that started it, while that one runs: a later process of the same id started after it. */
static HRESULT STDMETHODCALLTYPE info_get_parent(void *This, IInspectable **value)
{
    if (!value)
        return E_POINTER;
    *value = nullptr;
    INFO *info = info_of(This);
    if (!info->ParentPid)
        return S_OK;
    BYTE *buffer = ProcessSnapshot();
    if (!buffer)
        return E_OUTOFMEMORY;
    const PROCESS_ENTRY *e = find_entry(buffer, info->ParentPid);
    HRESULT hr = e && e->CreateTime.QuadPart <= info->CreateTime ? info_new(e, value) : S_OK;
    HeapFree(GetProcessHeap(), 0, buffer);
    return hr;
}

static HRESULT STDMETHODCALLTYPE info_get_process_start_time(void *This, INT64 *value)
{
    if (!value)
        return E_POINTER;
    *value = info_of(This)->CreateTime;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE info_get_disk_usage(void *This, IInspectable **value)
{
    return usage_new(USAGE_DISK, info_of(This)->Pid, info_of(This)->CreateTime, value);
}

static HRESULT STDMETHODCALLTYPE info_get_memory_usage(void *This, IInspectable **value)
{
    return usage_new(USAGE_MEMORY, info_of(This)->Pid, info_of(This)->CreateTime, value);
}

static HRESULT STDMETHODCALLTYPE info_get_cpu_usage(void *This, IInspectable **value)
{
    return usage_new(USAGE_CPU, info_of(This)->Pid, info_of(This)->CreateTime, value);
}

static BOOL packaged(UINT32 pid)
{
    HANDLE process = pid == GetCurrentProcessId() ? GetCurrentProcess()
                                                  : OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return FALSE;
    UINT32 length = 0;
    LONG error = GetPackageFullName(process, &length, nullptr);
    if (process != GetCurrentProcess())
        CloseHandle(process);
    return error == ERROR_INSUFFICIENT_BUFFER || error == ERROR_SUCCESS;
}

/* the apps of a packaged process; a process outside a package has none and gets no list. */
static HRESULT STDMETHODCALLTYPE info_get_app_diagnostic_infos(void *This, IInspectable **value)
{
    if (!value)
        return E_POINTER;
    *value = nullptr;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE info_get_is_packaged(void *This, BOOLEAN *value)
{
    if (!value)
        return E_POINTER;
    *value = packaged(info_of(This)->Pid);
    return S_OK;
}

static const void *const g_info_vtbl[] = {WRT_SLOTS_INSPECTABLE,
                                          info_get_process_id,
                                          info_get_executable_file_name,
                                          info_get_parent,
                                          info_get_process_start_time,
                                          info_get_disk_usage,
                                          info_get_memory_usage,
                                          info_get_cpu_usage};
static const void *const g_info2_vtbl[] = {WRT_SLOTS_INSPECTABLE, info_get_app_diagnostic_infos, info_get_is_packaged};

static void info_destroy(WRT_OBJECT *object)
{
    WindowsDeleteString(((INFO *)object)->Name);
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_info_class = {
    L"Windows.System.Diagnostics.ProcessDiagnosticInfo",
    3,
    {&IID_IProcessDiagnosticInfo, &IID_IProcessDiagnosticInfo2, &IID_IWeakReferenceSource},
    1 << 2,
    info_destroy};

static HRESULT info_new(const PROCESS_ENTRY *e, IInspectable **out)
{
    INFO *info = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*info));
    if (!info)
        return E_OUTOFMEMORY;
    HRESULT hr = WindowsCreateString(e->NameBuffer, e->NameLength / sizeof(WCHAR), &info->Name);
    if (FAILED(hr)) {
        HeapFree(GetProcessHeap(), 0, info);
        return hr;
    }
    const void *vtables[] = {g_info_vtbl, g_info2_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(&info->Object, &g_info_class, vtables);
    info->Pid = (UINT32)(ULONG_PTR)e->UniqueProcessId;
    info->ParentPid = (UINT32)(ULONG_PTR)e->InheritedFromUniqueProcessId;
    info->CreateTime = e->CreateTime.QuadPart;
    *out = WrtAgileIface(&info->Object);
    return S_OK;
}

/* the process of the id as it is now, none for the idle process or an id no process has. */
static HRESULT info_for(UINT32 pid, IInspectable **out)
{
    *out = nullptr;
    if (!pid)
        return S_OK;
    BYTE *buffer = ProcessSnapshot();
    if (!buffer)
        return E_OUTOFMEMORY;
    const PROCESS_ENTRY *e = find_entry(buffer, pid);
    HRESULT hr = e ? info_new(e, out) : S_OK;
    HeapFree(GetProcessHeap(), 0, buffer);
    return hr;
}

/* ------------------------------------------------------------------ statics */

static HRESULT STDMETHODCALLTYPE factory_activate_instance(void *This, IInspectable **instance)
{
    if (instance)
        *instance = nullptr;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE statics_get_for_processes(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    BYTE *buffer = ProcessSnapshot();
    if (!buffer)
        return E_OUTOFMEMORY;
    UINT32 count = 0;
    for (const PROCESS_ENTRY *e = next_entry(buffer, nullptr); e; e = next_entry(buffer, e))
        count++;
    IInspectable **items = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (count + 1) * sizeof(*items));
    HRESULT hr = items ? S_OK : E_OUTOFMEMORY;
    UINT32 n = 0;
    for (const PROCESS_ENTRY *e = next_entry(buffer, nullptr); e && SUCCEEDED(hr); e = next_entry(buffer, e))
        if (e->UniqueProcessId && SUCCEEDED(hr = info_new(e, &items[n])))
            n++;
    HeapFree(GetProcessHeap(), 0, buffer);
    if (SUCCEEDED(hr))
        return ProcessVectorNew(items, n, out);
    for (UINT32 i = 0; i < n; i++)
        items[i]->lpVtbl->Release(items[i]);
    HeapFree(GetProcessHeap(), 0, items);
    return hr;
}

static HRESULT STDMETHODCALLTYPE statics_get_for_current_process(void *This, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    return info_for(GetCurrentProcessId(), out);
}

static HRESULT STDMETHODCALLTYPE statics_try_get_for_process_id(void *This, UINT32 pid, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    return info_for(pid, out);
}

static const void *const g_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, factory_activate_instance};
static const void *const g_statics_vtbl[] = {WRT_SLOTS_INSPECTABLE, statics_get_for_processes,
                                             statics_get_for_current_process};
static const void *const g_statics2_vtbl[] = {WRT_SLOTS_INSPECTABLE, statics_try_get_for_process_id};

static const WRT_CLASS g_factory_class = {L"Windows.System.Diagnostics.ProcessDiagnosticInfo",
                                          4,
                                          {&IID_IActivationFactory, &IID_IProcessDiagnosticInfoStatics,
                                           &IID_IProcessDiagnosticInfoStatics2, &IID_IWeakReferenceSource},
                                          1 << 3,
                                          object_destroy};

HRESULT ProcessFactory(IActivationFactory **out)
{
    WRT_AGILE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_factory_vtbl, g_statics_vtbl, g_statics2_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(f, &g_factory_class, vtables);
    *out = (IActivationFactory *)WrtAgileIface(f);
    return S_OK;
}
