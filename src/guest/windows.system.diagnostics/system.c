#include "windows_system_diagnostics_private.h"

typedef struct PERFORMANCE_INFORMATION_ {
    DWORD cb;
    SIZE_T CommitTotal, CommitLimit, CommitPeak, PhysicalTotal, PhysicalAvailable, SystemCache, KernelTotal,
        KernelPaged, KernelNonpaged, PageSize;
    DWORD HandleCount, ProcessCount, ThreadCount;
} PERFORMANCE_INFORMATION_;

WINBASEAPI BOOL WINAPI K32GetPerformanceInfo(PERFORMANCE_INFORMATION_ *info, DWORD size);
typedef HRESULT(WINAPI *GUEST_SUPPORTED)(USHORT machine, BOOL *supported);

typedef struct SYSTEM_REPORT {
    WRT_AGILE Object;
    UINT64 Values[3];
} SYSTEM_REPORT;

#define SYSTEM_REPORT_GETTER(name, index)                                                                              \
    static HRESULT STDMETHODCALLTYPE name(void *This, UINT64 *value)                                                   \
    {                                                                                                                  \
        if (!value)                                                                                                    \
            return E_POINTER;                                                                                          \
        *value = ((SYSTEM_REPORT *)((WRT_IFACE *)This)->Owner)->Values[index];                                         \
        return S_OK;                                                                                                   \
    }

SYSTEM_REPORT_GETTER(report_0, 0)
SYSTEM_REPORT_GETTER(report_1, 1)
SYSTEM_REPORT_GETTER(report_2, 2)

static const void *const g_report_vtbl[] = {WRT_SLOTS_INSPECTABLE, report_0, report_1, report_2};

static void object_destroy(WRT_OBJECT *object)
{
    HeapFree(GetProcessHeap(), 0, object);
}

static const WRT_CLASS g_memory_report_class = {L"Windows.System.Diagnostics.SystemMemoryUsageReport",
                                                2,
                                                {&IID_ISystemMemoryUsageReport, &IID_IWeakReferenceSource},
                                                1 << 1,
                                                object_destroy};
static const WRT_CLASS g_cpu_report_class = {L"Windows.System.Diagnostics.SystemCpuUsageReport",
                                             2,
                                             {&IID_ISystemCpuUsageReport, &IID_IWeakReferenceSource},
                                             1 << 1,
                                             object_destroy};

static HRESULT report_new(const WRT_CLASS *class, const UINT64 *values, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    SYSTEM_REPORT *r = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*r));
    if (!r)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_report_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(&r->Object, class, vtables);
    memcpy(r->Values, values, sizeof(r->Values));
    *out = WrtAgileIface(&r->Object);
    return S_OK;
}

/* the physical memory, what of it is free, and the commit charge of the machine, now. */
static HRESULT STDMETHODCALLTYPE memory_get_report(void *This, IInspectable **out)
{
    MEMORYSTATUSEX status = {sizeof(status)};
    PERFORMANCE_INFORMATION_ performance = {sizeof(performance)};
    if (!GlobalMemoryStatusEx(&status) || !K32GetPerformanceInfo(&performance, sizeof(performance)))
        return HRESULT_FROM_WIN32(GetLastError());
    UINT64 values[3] = {status.ullTotalPhys, status.ullAvailPhys,
                        (UINT64)performance.CommitTotal * performance.PageSize};
    return report_new(&g_memory_report_class, values, out);
}

static UINT64 filetime(const FILETIME *f)
{
    return (UINT64)f->dwHighDateTime << 32 | f->dwLowDateTime;
}

/* the kernel time, which holds the idle time, the user time and the idle time of all the processors. */
static HRESULT STDMETHODCALLTYPE cpu_get_report(void *This, IInspectable **out)
{
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user))
        return HRESULT_FROM_WIN32(GetLastError());
    UINT64 values[3] = {filetime(&kernel), filetime(&user), filetime(&idle)};
    return report_new(&g_cpu_report_class, values, out);
}

static const void *const g_memory_vtbl[] = {WRT_SLOTS_INSPECTABLE, memory_get_report};
static const void *const g_cpu_vtbl[] = {WRT_SLOTS_INSPECTABLE, cpu_get_report};

static const WRT_CLASS g_memory_class = {L"Windows.System.Diagnostics.SystemMemoryUsage",
                                         2,
                                         {&IID_ISystemMemoryUsage, &IID_IWeakReferenceSource},
                                         1 << 1,
                                         object_destroy};
static const WRT_CLASS g_cpu_class = {
    L"Windows.System.Diagnostics.SystemCpuUsage", 2, {&IID_ISystemCpuUsage, &IID_IWeakReferenceSource}, 1 << 1,
    object_destroy};

static HRESULT usage_new(const WRT_CLASS *class, const void *vtbl, IInspectable **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    WRT_AGILE *u = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*u));
    if (!u)
        return E_OUTOFMEMORY;
    const void *vtables[] = {vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(u, class, vtables);
    *out = WrtAgileIface(u);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE info_get_memory_usage(void *This, IInspectable **out)
{
    return usage_new(&g_memory_class, g_memory_vtbl, out);
}

static HRESULT STDMETHODCALLTYPE info_get_cpu_usage(void *This, IInspectable **out)
{
    return usage_new(&g_cpu_class, g_cpu_vtbl, out);
}

static const void *const g_info_vtbl[] = {WRT_SLOTS_INSPECTABLE, info_get_memory_usage, info_get_cpu_usage};

static const WRT_CLASS g_info_class = {L"Windows.System.Diagnostics.SystemDiagnosticInfo",
                                       2,
                                       {&IID_ISystemDiagnosticInfo, &IID_IWeakReferenceSource},
                                       1 << 1,
                                       object_destroy};

/* ------------------------------------------------------------------ statics */

static HRESULT STDMETHODCALLTYPE factory_activate_instance(void *This, IInspectable **instance)
{
    if (instance)
        *instance = nullptr;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE statics_get_for_current_system(void *This, IInspectable **out)
{
    return usage_new(&g_info_class, g_info_vtbl, out);
}

/* ProcessorArchitecture is the wProcessorArchitecture of SYSTEM_INFO; the machine of each for the guests wow64 runs. */
static USHORT machine_of(INT32 architecture)
{
    switch (architecture) {
    case 0:
        return 0x014C;
    case 5:
        return 0x01C4;
    case 6:
        return 0x0200;
    case 9:
        return 0x8664;
    case 12:
        return 0xAA64;
    default:
        return 0;
    }
}

static HRESULT STDMETHODCALLTYPE statics_is_architecture_supported(void *This, INT32 architecture, BOOLEAN *out)
{
    if (!out)
        return E_POINTER;
    SYSTEM_INFO native;
    GetNativeSystemInfo(&native);
    BOOL supported = architecture == native.wProcessorArchitecture;
    USHORT machine = machine_of(architecture);
    /* kernelbase tells the guests, which no import library of the build carries. */
    GUEST_SUPPORTED guest = (GUEST_SUPPORTED)(void *)GetProcAddress(GetModuleHandleW(L"kernelbase.dll"),
                                                                    "IsWow64GuestMachineSupported");
    if (!supported && machine && (!guest || FAILED(guest(machine, &supported))))
        supported = FALSE;
    *out = supported != FALSE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE statics_get_preferred_architecture(void *This, INT32 *out)
{
    if (!out)
        return E_POINTER;
    SYSTEM_INFO native;
    GetNativeSystemInfo(&native);
    *out = native.wProcessorArchitecture;
    return S_OK;
}

static const void *const g_factory_vtbl[] = {WRT_SLOTS_INSPECTABLE, factory_activate_instance};
static const void *const g_statics_vtbl[] = {WRT_SLOTS_INSPECTABLE, statics_get_for_current_system};
static const void *const g_statics2_vtbl[] = {WRT_SLOTS_INSPECTABLE, statics_is_architecture_supported,
                                              statics_get_preferred_architecture};

static const WRT_CLASS g_factory_class = {L"Windows.System.Diagnostics.SystemDiagnosticInfo",
                                          4,
                                          {&IID_IActivationFactory, &IID_ISystemDiagnosticInfoStatics,
                                           &IID_ISystemDiagnosticInfoStatics2, &IID_IWeakReferenceSource},
                                          1 << 3,
                                          object_destroy};

HRESULT SystemFactory(IActivationFactory **out)
{
    WRT_AGILE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*f));
    if (!f)
        return E_OUTOFMEMORY;
    const void *vtables[] = {g_factory_vtbl, g_statics_vtbl, g_statics2_vtbl, &WrtWeakSourceVtbl};
    WrtAgileInit(f, &g_factory_class, vtables);
    *out = (IActivationFactory *)WrtAgileIface(f);
    return S_OK;
}
