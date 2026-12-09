#include "../ntos.h"

#define STATUS_OBJECT_NAME_COLLISION_ ((NTSTATUS)0xC0000035L)
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define EX_EXTENSION_REGISTRATION_VERSION 0x10001

typedef struct _EX_RUNDOWN_REF {
    ULONG_PTR Count;
} EX_RUNDOWN_REF, *PEX_RUNDOWN_REF;
void NTAPI ExInitializeRundownProtection(PEX_RUNDOWN_REF ref);
void NTAPI ExReInitializeRundownProtection(PEX_RUNDOWN_REF ref);
BOOLEAN FASTCALL ExAcquireRundownProtection(PEX_RUNDOWN_REF ref);
void FASTCALL ExReleaseRundownProtection(PEX_RUNDOWN_REF ref);
void FASTCALL ExWaitForRundownProtectionRelease(PEX_RUNDOWN_REF ref);

/*
 * the extension hosts of the executive: a part of the kernel offers a host under an id with the interfaces it gives,
 * and one driver registers the extension, its table of functions, which the kernel then calls through. the ids,
 * checks and order of the notifications are those of ExRegisterHost, ExRegisterExtension and ExUnregisterExtension
 * of ntoskrnl 26300. a host this kernel does not offer is not found, as on windows without the part behind it.
 */
typedef struct EX_HOST_INTERFACE {
    USHORT Version;
    USHORT MinorVersion;
    ULONG Reserved;
    PVOID Table;
} EX_HOST_INTERFACE;

typedef NTSTATUS(NTAPI *PEX_HOST_NOTIFICATION)(ULONG event, PVOID context);

typedef struct EX_HOST_PARAMETERS {
    USHORT ExtensionId;
    USHORT InterfaceCount;
    ULONG PoolType;
    const EX_HOST_INTERFACE *Interfaces;
    PEX_HOST_NOTIFICATION Notification;
    PVOID NotificationContext;
} EX_HOST_PARAMETERS;

typedef struct EX_EXTENSION_REGISTRATION {
    USHORT ExtensionId;
    USHORT ExtensionVersion;
    USHORT MinimumHostVersion;
    USHORT FunctionCount;
    PVOID FunctionTable;
    PVOID *HostInterface;
    PVOID DriverObject;
} EX_EXTENSION_REGISTRATION;

typedef struct EX_HOST {
    LIST_ENTRY Links;
    USHORT ExtensionId;
    volatile LONG64 References;
    EX_PUSH_LOCK Lock;
    EX_HOST_INTERFACE *Interfaces;
    USHORT InterfaceCount;
    const EX_HOST_INTERFACE *Interface; /* the one the extension took. */
    PEX_HOST_NOTIFICATION Notification;
    PVOID NotificationContext;
    ULONG ExtensionVersion;
    EX_RUNDOWN_REF Rundown;
    PVOID FunctionTable;
    USHORT FunctionCount;
    EX_HOST_INTERFACE InterfaceStorage[];
} EX_HOST;

enum { EX_HOST_REGISTERING, EX_HOST_REGISTERED, EX_HOST_UNREGISTERING, EX_HOST_UNREGISTERED };

static LIST_ENTRY ExpHostList = {&ExpHostList, &ExpHostList};
static EX_PUSH_LOCK ExpHostListLock;
static void *const ExpBadPointer = (void *)(ULONG_PTR)0xFFFFFFFFFFFFFFF0ull;

static EX_HOST *find_host(USHORT id)
{
    for (PLIST_ENTRY e = ExpHostList.Flink; e != &ExpHostList; e = e->Flink) {
        EX_HOST *host = CONTAINING_RECORD(e, EX_HOST, Links);
        if (host->ExtensionId == id) {
            __atomic_add_fetch(&host->References, 1, __ATOMIC_RELAXED);
            return host;
        }
    }
    return nullptr;
}

static void dereference_host(EX_HOST *host)
{
    if (__atomic_sub_fetch(&host->References, 1, __ATOMIC_ACQ_REL) == 0)
        ExFreePool(host);
}

/* a host's notification may not fail but for the registration it is asked about first. */
static void notify(EX_HOST *host, ULONG event)
{
    NTSTATUS status = host->Notification(event, host->NotificationContext);
    if (!NT_SUCCESS(status))
        KeBugCheckEx(0x1E5, event, (ULONG_PTR)status, 0, 0); /* EXTENSION_HOST_CALLBACK_FAILURE. */
}

NTSTATUS ExRegisterHost(PVOID *handle, const EX_HOST_PARAMETERS *parameters)
{
    EX_HOST *host = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(EX_HOST) +
                                                             parameters->InterfaceCount * sizeof(EX_HOST_INTERFACE),
                                    KI_TAG('E', 'x', 'E', 'H'));
    if (!host)
        return STATUS_INSUFFICIENT_RESOURCES;
    host->ExtensionId = parameters->ExtensionId;
    host->References = 1;
    ExInitializeRundownProtection(&host->Rundown);
    ExWaitForRundownProtectionRelease(&host->Rundown);
    host->Interfaces = host->InterfaceStorage;
    memmove(host->Interfaces, parameters->Interfaces, parameters->InterfaceCount * sizeof(EX_HOST_INTERFACE));
    host->InterfaceCount = parameters->InterfaceCount;
    host->Notification = parameters->Notification;
    host->NotificationContext = parameters->NotificationContext;
    NTSTATUS status = STATUS_SUCCESS;
    KeEnterCriticalRegion();
    ExfAcquirePushLockExclusive(&ExpHostListLock);
    EX_HOST *existing = find_host(parameters->ExtensionId);
    if (existing) {
        status = STATUS_OBJECT_NAME_COLLISION_;
        dereference_host(host);
        dereference_host(existing);
    } else {
        InsertTailList(&ExpHostList, &host->Links);
        *handle = host;
    }
    ExfReleasePushLockExclusive(&ExpHostListLock);
    KeLeaveCriticalRegion();
    return status;
}

/* the functions of the extension, with the rundown that keeps them from being unregistered meanwhile. */
PVOID ExGetExtensionTable(PVOID handle)
{
    EX_HOST *host = handle;
    return ExAcquireRundownProtection(&host->Rundown) ? host->FunctionTable : nullptr;
}

void ExReleaseExtensionTable(PVOID handle)
{
    ExReleaseRundownProtection(&((EX_HOST *)handle)->Rundown);
}

NTSTATUS NTAPI ExRegisterExtension(PVOID *extension, ULONG version, EX_EXTENSION_REGISTRATION *registration)
{
    if (version != EX_EXTENSION_REGISTRATION_VERSION ||
        (!registration->FunctionTable && registration->FunctionCount))
        return STATUS_INVALID_PARAMETER;
    const EX_HOST_INTERFACE *chosen = nullptr;
    KeEnterCriticalRegion();
    ExfAcquirePushLockShared(&ExpHostListLock);
    EX_HOST *host = find_host(registration->ExtensionId);
    if (host) {
        for (USHORT i = 0; i < host->InterfaceCount && !chosen; i++)
            if (host->Interfaces[i].Version == registration->ExtensionVersion &&
                host->Interfaces[i].MinorVersion >= registration->MinimumHostVersion)
                chosen = &host->Interfaces[i];
        if (!chosen) {
            dereference_host(host);
            host = nullptr;
        }
    }
    ExfReleasePushLockShared(&ExpHostListLock);
    KeLeaveCriticalRegion();
    if (!host)
        return STATUS_NOT_FOUND_;

    NTSTATUS status = STATUS_SUCCESS;
    KeEnterCriticalRegion();
    ExfAcquirePushLockExclusive(&host->Lock);
    if (host->FunctionTable) {
        status = STATUS_OBJECT_NAME_COLLISION_;
    } else if (host->Notification) {
        status = host->Notification(EX_HOST_REGISTERING, host->NotificationContext);
    }
    if (NT_SUCCESS(status)) {
        host->ExtensionVersion = (ULONG)registration->ExtensionVersion | (ULONG)registration->MinimumHostVersion << 16;
        host->FunctionTable = registration->FunctionTable ? registration->FunctionTable : ExpBadPointer;
        host->FunctionCount = registration->FunctionCount;
        host->Interface = chosen;
        ExReInitializeRundownProtection(&host->Rundown);
        if (host->Notification)
            notify(host, EX_HOST_REGISTERED);
    }
    ExfReleasePushLockExclusive(&host->Lock);
    KeLeaveCriticalRegion();
    if (!NT_SUCCESS(status)) {
        dereference_host(host);
        return status;
    }
    if (registration->HostInterface)
        *registration->HostInterface = chosen->Table;
    *extension = host;
    return STATUS_SUCCESS;
}

/* the kernel's calls into the extension are waited for, then its table is forgotten. */
void NTAPI ExUnregisterExtension(PVOID extension)
{
    EX_HOST *host = extension;
    KeEnterCriticalRegion();
    ExfAcquirePushLockExclusive(&host->Lock);
    if (host->Notification)
        notify(host, EX_HOST_UNREGISTERING);
    ExWaitForRundownProtectionRelease(&host->Rundown);
    host->FunctionTable = nullptr;
    host->Interface = nullptr;
    if (host->Notification)
        notify(host, EX_HOST_UNREGISTERED);
    ExfReleasePushLockExclusive(&host->Lock);
    KeLeaveCriticalRegion();
    dereference_host(host);
}
