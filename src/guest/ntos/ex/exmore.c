#include "../ntos.h"

/* boot devices, shims, the verifier, boot video and licensing as drivers meet them in mime. */
#define STATUS_DIF_DISABLED_ ((NTSTATUS)0xC0000C74L)
#define BOOT_DEVICE_MAGIC 0x504E4442u /* "BDNP" */

void HalEndOfInterrupt(ULONG vector);

/* the verifier's dispatch tables exist only while it verifies a driver, which mime never has it do. */
PVOID NTAPI VfQueryDispatchTable(ULONG type, ULONG version)
{
    return nullptr;
}

/* the class plugins of the driver isolation framework belong to the verifier as well. */
NTSTATUS NTAPI DifRegisterClassDriverPlugin(ULONG klass, PVOID plugin, ULONG count, PVOID thunks)
{
    return STATUS_DIF_DISABLED_;
}

/* the hypervisor's end of an interrupt is the local apic's here, there being no synthetic interrupt controller. */
void NTAPI HvlPerformEndOfInterrupt(ULONG vector)
{
    HalEndOfInterrupt(vector);
}

/* the license data of the software licensing driver; mime's licensing values are its own and are not replaced. */
NTSTATUS NTAPI ExUpdateLicenseData(ULONG size, PVOID data)
{
    return STATUS_NOT_SUPPORTED;
}

typedef struct {
    ULONG Magic;
    volatile LONG Removed;
    PVOID Device;
} BOOT_DEVICE;

/*
 * a device the system boots from, whose removal windows waits out with the system stopped. mime keeps no system on a
 * removable boot device, so a removal is only counted.
 */
NTSTATUS NTAPI ExRegisterBootDevice(PULONG registration, PVOID *handle)
{
    if (registration[0] != 1 || !*(PVOID *)(registration + 2) || registration[1] || !*(PVOID *)(registration + 6))
        return STATUS_INVALID_PARAMETER;
    BOOT_DEVICE *b = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*b), BOOT_DEVICE_MAGIC);
    if (!b)
        return STATUS_INSUFFICIENT_RESOURCES;
    b->Magic = BOOT_DEVICE_MAGIC;
    b->Device = *(PVOID *)(registration + 2);
    ObReferenceObject(b->Device);
    *handle = b;
    return STATUS_SUCCESS;
}

BOOLEAN NTAPI ExNotifyBootDeviceRemoval(PVOID handle)
{
    BOOT_DEVICE *b = handle;
    if (b->Magic != BOOT_DEVICE_MAGIC)
        return FALSE;
    __atomic_add_fetch(&b->Removed, 1, __ATOMIC_ACQ_REL);
    return TRUE;
}

/* the boot video owns no display in mime, so a display driver never has to wait for it. */
BOOLEAN NTAPI InbvCheckDisplayOwnership(void)
{
    return FALSE;
}

void NTAPI InbvEnableBootDriver(BOOLEAN enable)
{
}

typedef struct SHIM_REGISTRATION {
    struct SHIM_REGISTRATION *Next;
    PVOID Shim;
} SHIM_REGISTRATION;

static SHIM_REGISTRATION *g_shims;
static KSPIN_LOCK g_shim_lock;

/*
 * a shim a provider registers with the kernel shim engine. the engine applies shims to the drivers its database
 * names, and mime's has none, so a shim is kept until it goes and never applied.
 */
NTSTATUS NTAPI KseRegisterShimEx(PVOID shim, PVOID reserved, ULONG flags, PVOID object)
{
    if (!shim)
        return STATUS_INVALID_PARAMETER;
    SHIM_REGISTRATION *r = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*r), KI_TAG('K', 's', 'e', 'S'));
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    r->Shim = shim;
    KIRQL irql;
    KeAcquireSpinLock(&g_shim_lock, &irql);
    r->Next = g_shims;
    g_shims = r;
    KeReleaseSpinLock(&g_shim_lock, irql);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI KseUnregisterShim(PVOID shim)
{
    if (!shim)
        return STATUS_INVALID_PARAMETER;
    SHIM_REGISTRATION *found = nullptr;
    KIRQL irql;
    KeAcquireSpinLock(&g_shim_lock, &irql);
    for (SHIM_REGISTRATION **at = &g_shims; *at; at = &(*at)->Next)
        if ((*at)->Shim == shim) {
            found = *at;
            *at = found->Next;
            break;
        }
    KeReleaseSpinLock(&g_shim_lock, irql);
    if (!found)
        return STATUS_UNSUCCESSFUL;
    ExFreePool(found);
    return STATUS_SUCCESS;
}

/* a hint to the cache; the copy is read either way. */
void NTAPI RtlPrefetchMemoryNonTemporal(PVOID source, SIZE_T length)
{
}

void NTAPI RtlCopyString(PSTRING destination, const STRING *source)
{
    if (!source) {
        destination->Length = 0;
        return;
    }
    USHORT n = source->Length < destination->MaximumLength ? source->Length : destination->MaximumLength;
    memmove(destination->Buffer, source->Buffer, n);
    destination->Length = n;
}

/*
 * the debugger transport's power handlers, called around power transitions of the debug device. mime's debugger has
 * no device to power, so the list is kept and never walked.
 */
typedef struct {
    LIST_ENTRY Links;
    PVOID Routine;
    PVOID Context;
} KD_POWER_HANDLER;

static LIST_ENTRY g_kd_power = {&g_kd_power, &g_kd_power};
static KSPIN_LOCK g_kd_power_lock;

NTSTATUS NTAPI KdRegisterPowerHandler(PVOID routine, PVOID context, PVOID *handle)
{
    KD_POWER_HANDLER *h = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*h), KI_TAG('K', 'd', 'I', 'o'));
    if (!h)
        return STATUS_INSUFFICIENT_RESOURCES;
    h->Routine = routine;
    h->Context = context;
    KIRQL irql;
    KeAcquireSpinLock(&g_kd_power_lock, &irql);
    InsertTailList(&g_kd_power, &h->Links);
    KeReleaseSpinLock(&g_kd_power_lock, irql);
    *handle = h;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI KdDeregisterPowerHandler(PVOID handle)
{
    KIRQL irql;
    BOOLEAN found = FALSE;
    KeAcquireSpinLock(&g_kd_power_lock, &irql);
    for (PLIST_ENTRY e = g_kd_power.Flink; e != &g_kd_power; e = e->Flink)
        if (e == handle) {
            RemoveEntryList(e);
            found = TRUE;
            break;
        }
    KeReleaseSpinLock(&g_kd_power_lock, irql);
    if (!found)
        return (NTSTATUS)0xC0000225L; /* STATUS_NOT_FOUND. */
    ExFreePool(handle);
    return STATUS_SUCCESS;
}

/* a read of one byte the address sanitizer does not check. */
UCHAR NTAPI ExAccessByte(const UCHAR *address)
{
    return *address;
}

NTSTATUS NTAPI KseRegisterShim(PVOID shim, PVOID reserved, ULONG flags)
{
    return KseRegisterShimEx(shim, reserved, flags, nullptr);
}

/* waiters on a push lock blocked on its wait block are woken; mime's push locks never block that way. */
void NTAPI ExUnblockPushLockEx(PEX_PUSH_LOCK lock, ULONG flags)
{
    if (flags & ~7u)
        KeBugCheckEx(0x152, flags, (ULONG_PTR)lock, 0, 0);
}

void NTAPI ExEnterCriticalRegionAndAcquireFastMutexUnsafe(PFAST_MUTEX mutex)
{
    KeEnterCriticalRegion();
    ExAcquireFastMutexUnsafe(mutex);
}

void NTAPI ExReleaseFastMutexUnsafeAndLeaveCriticalRegion(PFAST_MUTEX mutex)
{
    ExReleaseFastMutexUnsafe(mutex);
    KeLeaveCriticalRegion();
}

/* the debugger's lock, which the transport of a kernel debugger shares; mime's debugger is the host's. */
static KSPIN_LOCK g_debugger_lock;

void NTAPI KdAcquireDebuggerLock(PKIRQL irql)
{
    KeAcquireSpinLock(&g_debugger_lock, irql);
}

void NTAPI KdReleaseDebuggerLock(KIRQL irql)
{
    KeReleaseSpinLock(&g_debugger_lock, irql);
}

/* the power of the debug transport follows the machine's; no kernel debugger is enabled to power. */
NTSTATUS NTAPI KdPowerTransitionEx(ULONG state, BOOLEAN lock)
{
    return STATUS_SUCCESS;
}

/* the driver verifier never verifies in mime, so nothing it checks fails. */
BOOLEAN NTAPI VfIsVerificationEnabled(ULONG type, PDRIVER_OBJECT driver)
{
    return FALSE;
}

void NTAPI VfFailDeviceNode(PDEVICE_OBJECT device, ULONG code, ULONG_PTR p1, ULONG_PTR p2, ULONG_PTR p3,
                            PVOID message, PVOID format)
{
}

BOOLEAN NTAPI VfFailSystemBIOS(ULONG code, ULONG_PTR p1, ULONG_PTR p2, ULONG_PTR p3, ULONG_PTR p4, PVOID message,
                               PVOID format)
{
    return FALSE;
}

/*
 * the emergency management services console of a headless machine, which mime has none of: its queries answer
 * zeros, the two that start a session fail.
 */
NTSTATUS NTAPI HeadlessDispatch(ULONG command, PVOID in, SIZE_T in_size, PVOID out, PSIZE_T out_size)
{
    if (command == 1 || command == 21)
        return STATUS_UNSUCCESSFUL;
    if (command > 16 || !((0x13804u >> command) & 1))
        return STATUS_SUCCESS;
    if (!out || !out_size)
        return STATUS_INVALID_PARAMETER;
    memset(out, 0, *out_size);
    return STATUS_SUCCESS;
}

/* boot video belongs to no one once the session's display runs, so there is no callback to tell or a buffer to set. */
NTSTATUS NTAPI InbvNotifyDisplayOwnershipChange(PVOID parameters, ULONG flags)
{
    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI InbvSetVirtualFrameBuffer(PVOID buffer, ULONG flags)
{
    return STATUS_NOT_IMPLEMENTED;
}

/* the console of the boot graphics, gone before any driver that would write to it loads. */
NTSTATUS NTAPI BgkGetConsoleState(PULONG state)
{
    return STATUS_UNSUCCESSFUL;
}

NTSTATUS NTAPI BgkDisplayCharacter(USHORT character, ULONG flags)
{
    return STATUS_UNSUCCESSFUL;
}

NTSTATUS NTAPI BgkSetCursor(ULONG x, ULONG y)
{
    return STATUS_UNSUCCESSFUL;
}

/* the square root of the c runtime, nan for a negative number. */
double __cdecl sqrt(double x)
{
    double r;
    __asm__("sqrtsd %1, %0" : "=x"(r) : "x"(x));
    return r;
}

/*
 * the file system's notifications to the prefetcher of the files and volumes it sees. mime runs no prefetcher, so
 * nothing traces them: the version is checked, a stream id is handed out, one client may listen, and a name that
 * would be logged has no partition to go to.
 */
#define PF_FILE_INFO_VERSION 15
#define STATUS_DISK_FULL_ ((NTSTATUS)0xC000007FL)

static volatile LONG g_pf_stream_ids, g_pf_client;

NTSTATUS NTAPI PfFileInfoNotify(PULONG info)
{
    if (info[0] != PF_FILE_INFO_VERSION)
        return STATUS_INVALID_PARAMETER;
    ULONG type = info[1], flags = info[2];
    if (flags & 8) {
        switch (type) {
        case 7:
            info[4] = (ULONG)__atomic_add_fetch(&g_pf_stream_ids, 1, __ATOMIC_RELAXED);
            return STATUS_SUCCESS;
        case 10: /* a client of the conflict notifications starts, one at a time. */
            return __atomic_exchange_n(&g_pf_client, 1, __ATOMIC_ACQ_REL) ? (NTSTATUS)0xC0000021L : STATUS_SUCCESS;
        case 11:
            return __atomic_exchange_n(&g_pf_client, 0, __ATOMIC_ACQ_REL) ? STATUS_SUCCESS : STATUS_NOT_FOUND;
        case 12:
            return STATUS_SUCCESS;
        default:
            return STATUS_NOT_SUPPORTED;
        }
    }
    if (!(flags & 1))
        return STATUS_SUCCESS;
    return type - 2 <= 2 ? STATUS_SUCCESS : STATUS_DISK_FULL_;
}
