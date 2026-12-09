#include <mime/ddk.h>
#include "rtl.h"

#define STATUS_SHARING_VIOLATION_ ((NTSTATUS)0xC0000043L)
#define STATUS_PROCEDURE_NOT_FOUND_ ((NTSTATUS)0xC000007AL)
#define SE_LOAD_DRIVER_PRIVILEGE_ 10
#define MICROCODE_TAG 0x646F4375 /* "uCod" */

typedef void(NTAPI *WORKER_ROUTINE)(PVOID parameter);

typedef struct WORK_ITEM {
    LIST_ENTRY List;
    WORKER_ROUTINE Routine;
    PVOID Parameter;
} WORK_ITEM;

typedef void(NTAPI *CALLBACK_ROUTINE)(PVOID context, PVOID argument1, PVOID argument2);

/* the start of KLDR_DATA_TABLE_ENTRY, up to the name the module list is searched by. */
typedef struct MODULE_ENTRY {
    LIST_ENTRY InLoadOrderLinks;
    PVOID ExceptionTable;
    ULONG ExceptionTableSize;
    PVOID GpValue;
    PVOID NonPagedDebugInfo;
    PVOID DllBase;
    PVOID EntryPoint;
    ULONG SizeOfImage;
    UNICODE_STRING FullDllName;
    UNICODE_STRING BaseDllName;
} MODULE_ENTRY;

/* the three microcode routines of HAL_PRIVATE_DISPATCH, counted in pointers from its version. */
enum { HAL_LOAD_MICROCODE = 24, HAL_UNLOAD_MICROCODE = 25, HAL_POST_MICROCODE_UPDATE = 26 };

typedef NTSTATUS(NTAPI *HAL_LOAD_MICROCODE_ROUTINE)(PVOID image);
typedef NTSTATUS(NTAPI *HAL_UNLOAD_MICROCODE_ROUTINE)(void);
typedef void(NTAPI *HAL_POST_MICROCODE_ROUTINE)(void);
typedef NTSTATUS(NTAPI *UNLOAD_IMAGE_ROUTINE)(PVOID image);

extern NTKERNELAPI PVOID HalPrivateDispatchTable[];
extern NTKERNELAPI LIST_ENTRY PsLoadedModuleList;
extern NTKERNELAPI ERESOURCE PsLoadedModuleResource;
NTKERNELAPI void NTAPI ExQueueWorkItem(WORK_ITEM *item, ULONG queue);
NTKERNELAPI NTSTATUS NTAPI ExCreateCallback(PVOID *callback, POBJECT_ATTRIBUTES attributes, BOOLEAN create,
                                            BOOLEAN multiple);
NTKERNELAPI PVOID NTAPI ExRegisterCallback(PVOID callback, CALLBACK_ROUTINE routine, PVOID context);
NTKERNELAPI void NTAPI ExUnregisterCallback(PVOID registration);
/* the loader of mime takes the path and gives the module entry. */
NTKERNELAPI NTSTATUS MmLoadSystemImage(PCUNICODE_STRING path, PVOID *module);

static KGUARDED_MUTEX g_update_lock;
static LONG g_update_owners;
static KEVENT g_update_event;
static PVOID g_image;
static PVOID g_power_registration;
static LONG g_user_callers;

static void cpuid(ULONG leaf, ULONG regs[4])
{
#if defined(__x86_64__)
    __asm__ volatile("cpuid" : "=a"(regs[0]), "=b"(regs[1]), "=c"(regs[2]), "=d"(regs[3]) : "a"(leaf), "c"(0));
#else
    (void)leaf;
    memset(regs, 0, 4 * sizeof(ULONG));
#endif
}

/* HviIsHypervisorMicrosoftCompatible: a hypervisor that is not the xbox one and speaks the Hv#1 interface. */
static BOOLEAN hypervisor_is_microsoft_compatible(void)
{
    ULONG regs[4];
    cpuid(1, regs);
    if (!(regs[2] >> 31))
        return FALSE;
    cpuid(0x40000001, regs);
    return regs[0] == 0x31237648;
}

/*
 * the update lock is a count and an event: the first taker goes on, each later one waits for the event, which a
 * release sets while takers remain. a power transition holds it from the sleep to the wake.
 */
static void acquire_update_lock(void)
{
    KeAcquireGuardedMutex(&g_update_lock);
    LONG owners = g_update_owners++;
    KeReleaseGuardedMutex(&g_update_lock);
    if (owners)
        KeWaitForSingleObject(&g_update_event, WrExecutive, KernelMode, FALSE, nullptr);
}

static void release_update_lock(void)
{
    KeAcquireGuardedMutex(&g_update_lock);
    if (--g_update_owners)
        KeSetEvent(&g_update_event, 0, FALSE);
    KeReleaseGuardedMutex(&g_update_lock);
}

static void post_microcode_update(void)
{
    ((HAL_POST_MICROCODE_ROUTINE)HalPrivateDispatchTable[HAL_POST_MICROCODE_UPDATE])();
}

/* \SystemRoot\System32\mcupdate_ followed by the vendor string of the processor and .dll. */
static NTSTATUS microcode_image_name(PUNICODE_STRING name)
{
    ULONG regs[4];
    CHAR vendor[13];
    cpuid(0, regs);
    memcpy(vendor, &regs[1], 4);
    memcpy(vendor + 4, &regs[3], 4);
    memcpy(vendor + 8, &regs[2], 4);
    vendor[12] = 0;
    ANSI_STRING ansi;
    UNICODE_STRING wide = {0};
    RtlInitAnsiString(&ansi, vendor);
    NTSTATUS status = RtlAnsiStringToUnicodeString(&wide, &ansi, TRUE);
    if (!NT_SUCCESS(status))
        return status;
    USHORT size = (USHORT)(wide.Length + 70);
    UNICODE_STRING path = {0, size, ExAllocatePool2(POOL_FLAG_PAGED, size, MICROCODE_TAG)};
    if (!path.Buffer) {
        RtlFreeUnicodeString(&wide);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = RtlAppendUnicodeToString(&path, L"\\SystemRoot\\System32\\mcupdate_");
    if (NT_SUCCESS(status))
        status = RtlAppendUnicodeStringToString(&path, &wide);
    if (NT_SUCCESS(status))
        status = RtlAppendUnicodeToString(&path, L".dll");
    RtlFreeUnicodeString(&wide);
    if (!NT_SUCCESS(status)) {
        ExFreePoolWithTag(path.Buffer, MICROCODE_TAG);
        return status;
    }
    *name = path;
    return STATUS_SUCCESS;
}

static NTSTATUS unload_image(PVOID image)
{
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, L"MmUnloadSystemImage");
    UNLOAD_IMAGE_ROUTINE unload = (UNLOAD_IMAGE_ROUTINE)MmGetSystemRoutineAddress(&name);
    return unload ? unload(image) : STATUS_PROCEDURE_NOT_FOUND_;
}

/* ExpLoadMicrocodeImage of ntosext 26300. an image that is not on the disk is no error. */
static NTSTATUS load_microcode_image(void)
{
    if (g_image)
        return STATUS_ACCESS_DENIED;
    UNICODE_STRING path;
    NTSTATUS status = microcode_image_name(&path);
    if (!NT_SUCCESS(status))
        return status;
    PVOID image = nullptr;
    status = MmLoadSystemImage(&path, &image);
    ExFreePoolWithTag(path.Buffer, MICROCODE_TAG);
    if (!NT_SUCCESS(status))
        return status == STATUS_OBJECT_NAME_NOT_FOUND ? STATUS_SUCCESS : status;
    status = ((HAL_LOAD_MICROCODE_ROUTINE)HalPrivateDispatchTable[HAL_LOAD_MICROCODE])(image);
    if (NT_SUCCESS(status)) {
        g_image = image;
        post_microcode_update();
    }
    /* the reference of this load is given back either way: the hal holds its own on an image it took. */
    if (image)
        unload_image(image);
    return status;
}

static NTSTATUS unload_microcode_image(void)
{
    if (!g_image)
        return STATUS_SUCCESS;
    NTSTATUS status = ((HAL_UNLOAD_MICROCODE_ROUTINE)HalPrivateDispatchTable[HAL_UNLOAD_MICROCODE])();
    if (NT_SUCCESS(status)) {
        status = unload_image(g_image);
        if (NT_SUCCESS(status))
            g_image = nullptr;
    }
    return status;
}

typedef struct MICROCODE_WORK {
    NTSTATUS (*Operation)(void);
    KEVENT Done;
    NTSTATUS Status;
} MICROCODE_WORK;

static void NTAPI microcode_worker(PVOID parameter)
{
    MICROCODE_WORK *work = parameter;
    acquire_update_lock();
    work->Status = work->Operation();
    release_update_lock();
    KeSetEvent(&work->Done, 0, FALSE);
}

/*
 * the load and the unload run on a worker thread of the system process. a user mode caller needs the privilege to
 * load drivers, and only one of them is let in at a time.
 */
static NTSTATUS run_microcode_work(NTSTATUS (*operation)(void))
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    if (mode != KernelMode) {
        if (!MimeCurrentHasPrivilege(SE_LOAD_DRIVER_PRIVILEGE_))
            return STATUS_PRIVILEGE_NOT_HELD;
        if (_InterlockedIncrement(&g_user_callers) != 1) {
            _InterlockedDecrement(&g_user_callers);
            return STATUS_SHARING_VIOLATION_;
        }
    }
    MICROCODE_WORK work = {.Operation = operation};
    WORK_ITEM item = {.Routine = microcode_worker, .Parameter = &work};
    KeInitializeEvent(&work.Done, NotificationEvent, FALSE);
    ExQueueWorkItem(&item, 1 /* DelayedWorkQueue */);
    KeWaitForSingleObject(&work.Done, UserRequest, KernelMode, FALSE, nullptr);
    if (mode != KernelMode)
        _InterlockedDecrement(&g_user_callers);
    return work.Status;
}

NTSTATUS NTAPI ExpMicrocodeInformationLoad(void)
{
    return run_microcode_work(load_microcode_image);
}

NTSTATUS NTAPI ExpMicrocodeInformationUnload(void)
{
    return run_microcode_work(unload_microcode_image);
}

/* the system power state callback: argument one 3 is PO_CB_SYSTEM_STATE_LOCK, argument two 0 the sleep, 1 the wake. */
static void NTAPI power_state_callback(PVOID context, PVOID argument1, PVOID argument2)
{
    (void)context;
    if ((ULONG)(ULONG_PTR)argument1 != 3)
        return;
    if ((ULONG)(ULONG_PTR)argument2 == 0) {
        acquire_update_lock();
    } else if ((ULONG)(ULONG_PTR)argument2 == 1) {
        release_update_lock();
        post_microcode_update();
    }
}

/*
 * phase 1 hooks the power state callback and adopts the mcupdate.dll the boot loader loaded, when there is one.
 * phase 2 drops the image under a hypervisor that says it updates the microcode itself, bit 12 of ebx of the
 * features leaf, then lets the hal finish.
 */
NTSTATUS NTAPI ExpMicrocodeInitialization(ULONG phase)
{
    if (phase == 1) {
        UNICODE_STRING image, name;
        RtlInitUnicodeString(&image, L"mcupdate.dll");
        KeInitializeGuardedMutex(&g_update_lock);
        g_update_owners = 0;
        KeInitializeEvent(&g_update_event, SynchronizationEvent, FALSE);
        RtlInitUnicodeString(&name, L"\\Callback\\PowerState");
        OBJECT_ATTRIBUTES attributes;
        InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | 0x10 /* OBJ_PERMANENT */, nullptr,
                                   nullptr);
        PVOID callback = nullptr;
        NTSTATUS status = ExCreateCallback(&callback, &attributes, FALSE, TRUE);
        if (!NT_SUCCESS(status))
            return status;
        g_power_registration = ExRegisterCallback(callback, power_state_callback, nullptr);
        if (!g_image) {
            KeEnterCriticalRegion();
            ExAcquireResourceSharedLite(&PsLoadedModuleResource, TRUE);
            for (PLIST_ENTRY link = PsLoadedModuleList.Flink; link != &PsLoadedModuleList; link = link->Flink) {
                MODULE_ENTRY *entry = CONTAINING_RECORD(link, MODULE_ENTRY, InLoadOrderLinks);
                if (RtlEqualUnicodeString(&image, &entry->BaseDllName, TRUE)) {
                    g_image = entry;
                    break;
                }
            }
            ExReleaseResourceLite(&PsLoadedModuleResource);
            KeLeaveCriticalRegion();
        }
    } else if (phase == 2) {
        ULONG features[4] = {0};
        if (hypervisor_is_microsoft_compatible())
            cpuid(0x40000003, features);
        if (features[1] & 0x1000) {
            ExpMicrocodeInformationUnload();
            if (g_power_registration)
                ExUnregisterCallback(g_power_registration);
        }
        post_microcode_update();
    }
    return STATUS_SUCCESS;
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

/* the genuine one fails too: the module is only ever loaded for its exports. */
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)driver;
    (void)registry;
    return STATUS_UNSUCCESSFUL;
}
