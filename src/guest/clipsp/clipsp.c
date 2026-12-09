#include <mime/ddk.h>
#include "rtl.h"

#define STATUS_INTERNAL_ERROR_ ((NTSTATUS)0xC00000E5L)

/*
 * the table the kernel of 26300 hands over, g_kernelCallbacks. the kernel fills four entries before the call, and
 * the licensing engine writes its own routines into the others. the kernel tests each of those for null before it
 * calls it: NtQueryLicenseValue and ExUpdateLicenseData fall back on the routines of the kernel itself, the
 * others answer STATUS_NOT_SUPPORTED.
 */
typedef struct CLIP_KERNEL_CALLBACKS {
    PVOID Reserved0[29];
    PVOID EngineE8;
    PVOID Reserved1[4];
    PVOID Engine110;
    PVOID Reserved2;
    PVOID ExUpdateLicenseData;
    PVOID KernelRoutine;
    PVOID ExUpdateOsPfnInRegistry;
    PVOID SeExports;
    PVOID Reserved3[4];
    PVOID TimeRefreshed;
    PVOID WatchProductType;
    PVOID QueryLicenseValue;
    PVOID UpdateOsPfn;
    PVOID Reserved4;
    PVOID TamperStateChanged;
    PVOID UpdateLicenseData;
} CLIP_KERNEL_CALLBACKS;

static LONG g_initialized;
CLIP_KERNEL_CALLBACKS *ClipKernelCallbacks;

/*
 * ClipSpInitialize of ClipSp 26300 brings up the licensing engine once and has it register with the kernel. the
 * engine is not written here, so no entry of the table is filled, the kernel keeps its own routines, and the
 * answer is the STATUS_INTERNAL_ERROR the genuine routine gives when its engine does not come up.
 */
NTSTATUS NTAPI ClipSpInitialize(ULONG flags, PVOID kernel_callbacks)
{
    (void)flags;
    if (!_InterlockedExchange(&g_initialized, 1))
        ClipKernelCallbacks = kernel_callbacks;
    return STATUS_INTERNAL_ERROR_;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    (void)registry;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)driver;
    (void)registry;
    return STATUS_SUCCESS;
}
