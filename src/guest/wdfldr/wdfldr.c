#include <mime/ddk.h>
#include "rtl.h"

#define WDF_TAG 'dfWM'

typedef void (*WDF_FUNC)(void);

typedef struct _WDF_VERSION {
    ULONG Major;
    ULONG Minor;
    ULONG Build;
} WDF_VERSION;

typedef struct _WDF_BIND_INFO {
    ULONG Size;
    PWCHAR Component;
    WDF_VERSION Version;
    ULONG FuncCount;
    WDF_FUNC *FuncTable;
    PVOID Module;
} WDF_BIND_INFO, *PWDF_BIND_INFO;

typedef struct _WDF_DRIVER_GLOBALS {
    PVOID Driver;
    ULONG DriverFlags;
    ULONG DriverTag;
    CHAR DriverName[32];
    BOOLEAN DisplaceDriverUnload;
} WDF_DRIVER_GLOBALS, *PWDF_DRIVER_GLOBALS;

static NTSTATUS NTAPI wdf_stub(void)
{
    return STATUS_NOT_IMPLEMENTED;
}

static WDF_FUNC g_stub_table[512];
static BOOLEAN g_stub_ready;

static void init_stubs(void)
{
    if (g_stub_ready)
        return;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_stub_table); i++)
        g_stub_table[i] = (WDF_FUNC)wdf_stub;
    g_stub_ready = TRUE;
}

NTSTATUS NTAPI WdfVersionBind(PDRIVER_OBJECT driver_object, PUNICODE_STRING registry_path, PWDF_BIND_INFO info,
                              PWDF_DRIVER_GLOBALS *globals)
{
    if (!info || !globals || !info->FuncTable)
        return STATUS_INVALID_PARAMETER;
    init_stubs();
    PWDF_DRIVER_GLOBALS g = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*g), WDF_TAG);
    if (!g)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(g, 0, sizeof(*g));
    g->Driver = driver_object;
    g->DriverTag = WDF_TAG;
    if (info->Version.Major == 1 && info->Version.Minor < 15) {
        for (ULONG i = 0; i < info->FuncCount; i++)
            info->FuncTable[i] = (WDF_FUNC)wdf_stub;
    } else {
        *(WDF_FUNC **)info->FuncTable = g_stub_table;
    }
    *globals = g;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI WdfVersionUnbind(PUNICODE_STRING registry_path, PWDF_BIND_INFO info, PWDF_DRIVER_GLOBALS globals)
{
    if (globals)
        ExFreePool(globals);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI WdfVersionBindClass(PWDF_BIND_INFO info, PWDF_DRIVER_GLOBALS *globals, PVOID class_info)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI WdfVersionUnbindClass(PWDF_BIND_INFO info, PWDF_DRIVER_GLOBALS *globals, PVOID class_info)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    init_stubs();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    return STATUS_SUCCESS;
}
