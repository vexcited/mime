#include "../ntos.h"

/* the small i/o manager routines drivers call about their thread, their stack and the request they serve. */
#define IRP_DEFER_IO_COMPLETION_PROCESS 0x2000
#define STATUS_EAS_NOT_SUPPORTED ((NTSTATUS)0xC000004FL)

PVOID NTAPI IoGetInitialStack(void)
{
    return KiCurrentThread()->InitialStack;
}

void NTAPI IoGetStackLimits(PULONG_PTR low, PULONG_PTR high)
{
    PKTHREAD thread = KiCurrentThread();
    *low = (ULONG_PTR)thread->StackLimit;
    *high = (ULONG_PTR)thread->StackBase;
}

LOGICAL NTAPI IoWithinStackLimits(ULONG_PTR start, SIZE_T size)
{
    PKTHREAD thread = KiCurrentThread();
    ULONG_PTR end = start + size;
    return start >= (ULONG_PTR)thread->StackLimit && end <= (ULONG_PTR)thread->StackBase && end >= start;
}

BOOLEAN NTAPI IoIsSystemThread(PETHREAD thread)
{
    return thread->SystemThread;
}

/* the process the request was made in, which an irp completed in another one names itself. */
PEPROCESS NTAPI IoGetRequestorProcess(PIRP irp)
{
    if (irp->Flags & IRP_DEFER_IO_COMPLETION_PROCESS)
        return (PEPROCESS)(irp->Overlay.AllocationSize.QuadPart & ~(LONGLONG)6);
    PETHREAD thread = irp->Tail.Overlay.Thread;
    if (!thread)
        return nullptr;
    if (irp->ApcEnvironment == 0)
        return (PEPROCESS)thread->Tcb.Process;
    if (irp->ApcEnvironment == 1)
        return (PEPROCESS)thread->Tcb.ApcStateProcess;
    return nullptr;
}

ULONG NTAPI IoGetRequestorProcessId(PIRP irp)
{
    PEPROCESS process = IoGetRequestorProcess(irp);
    return process ? (ULONG)(ULONG_PTR)process->UniqueProcessId : 0;
}

NTSTATUS NTAPI IoGetRequestorSessionId(PIRP irp, PULONG session)
{
    PEPROCESS process = IoGetRequestorProcess(irp);
    if (!process)
        return STATUS_UNSUCCESSFUL;
    *session = process->SessionId;
    return STATUS_SUCCESS;
}

BOOLEAN NTAPI IoIs32bitProcess(PIRP irp)
{
    if (!irp) {
        PKTHREAD thread = KiCurrentThread();
        return thread->PreviousMode == UserMode && PspIsWow64Process((PEPROCESS)thread->ApcStateProcess);
    }
    if (irp->RequestorMode != UserMode)
        return FALSE;
    PEPROCESS process = IoGetRequestorProcess(irp);
    return process && PspIsWow64Process(process);
}

PDEVICE_OBJECT NTAPI IoGetAttachedDeviceReference(PDEVICE_OBJECT device)
{
    PDEVICE_OBJECT top = IoGetAttachedDevice(device);
    ObReferenceObject(top);
    return top;
}

/* windows 11 answers for wdm 6.0 and every version before it. */
BOOLEAN NTAPI IoIsWdmVersionAvailable(UCHAR major, UCHAR minor)
{
    return major < 6 || (major == 6 && minor == 0);
}

void NTAPI IoAcquireCancelSpinLock(PKIRQL irql)
{
    *irql = KeAcquireQueuedSpinLock(LockQueueIoCancelLock);
}

void NTAPI IoReleaseCancelSpinLock(KIRQL irql)
{
    KeReleaseQueuedSpinLock(LockQueueIoCancelLock, irql);
}

void NTAPI IoAcquireVpbSpinLock(PKIRQL irql)
{
    *irql = KeAcquireQueuedSpinLock(LockQueueIoVpbLock);
}

void NTAPI IoReleaseVpbSpinLock(KIRQL irql)
{
    KeReleaseQueuedSpinLock(LockQueueIoVpbLock, irql);
}

/* a named event drivers share with programs, created or opened in the namespace and kept by its kernel handle. */
static PKEVENT named_event(PUNICODE_STRING name, PHANDLE handle, EVENT_TYPE type)
{
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, name, OBJ_OPENIF | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE h;
    if (!NT_SUCCESS(ZwCreateEvent(&h, EVENT_ALL_ACCESS, &oa, type, TRUE)))
        return nullptr;
    PVOID event;
    if (!NT_SUCCESS(ObReferenceObjectByHandle(h, 0, ExEventType, KernelMode, &event, nullptr))) {
        *handle = h;
        return nullptr;
    }
    ObDereferenceObject(event);
    *handle = h;
    return event;
}

PKEVENT NTAPI IoCreateNotificationEvent(PUNICODE_STRING name, PHANDLE handle)
{
    return named_event(name, handle, NotificationEvent);
}

PKEVENT NTAPI IoCreateSynchronizationEvent(PUNICODE_STRING name, PHANDLE handle)
{
    return named_event(name, handle, SynchronizationEvent);
}

NTSTATUS NTAPI IoAttachDeviceToDeviceStackSafe(PDEVICE_OBJECT source, PDEVICE_OBJECT target, PDEVICE_OBJECT *attached)
{
    PDEVICE_OBJECT below = IoAttachDeviceToDeviceStack(source, target);
    *attached = below;
    return below ? STATUS_SUCCESS : STATUS_NO_SUCH_DEVICE;
}

NTSTATUS NTAPI IoEnumerateDeviceObjectList(PDRIVER_OBJECT driver,
                                           PDEVICE_OBJECT *list, ULONG size,
                                           PULONG count)
{
  KIRQL irql;
  KeAcquireSpinLock(&IopDatabaseLock, &irql);
  ULONG n = 0;
  for (PDEVICE_OBJECT d = driver->DeviceObject; d; d = d->NextDevice)
    n++;
  *count = n;
  ULONG slots = size / sizeof(PDEVICE_OBJECT);
  NTSTATUS status = slots < n ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
  PDEVICE_OBJECT d = driver->DeviceObject;
  for (ULONG i = 0; i < slots && d; i++, d = d->NextDevice) {
    ObReferenceObject(d);
    list[i] = d;
  }
  KeReleaseSpinLock(&IopDatabaseLock, irql);
  return status;
}

NTSTATUS NTAPI IoGetDeviceProperty(PDEVICE_OBJECT device, ULONG property,
                                   ULONG length, PVOID buffer, PULONG result)
{
  return IopPnpGetDeviceProperty(device, property, length, buffer, result);
}

void NTAPI PoStartNextPowerIrp(PIRP irp)
{
    (void)irp;
}

/* the extended attributes of a file: the host's directories keep none, as a fat volume. */
NTSTATUS NTAPI FsRtlQueryKernelEaFile(PFILE_OBJECT file, PVOID buffer, ULONG length, BOOLEAN single, PVOID list,
                                      ULONG list_length, PULONG index, BOOLEAN restart, PULONG returned)
{
    (void)file, (void)buffer, (void)length, (void)single, (void)list, (void)list_length, (void)index, (void)restart;
    if (returned)
        *returned = 0;
    return STATUS_EAS_NOT_SUPPORTED;
}

NTSTATUS NTAPI FsRtlSetKernelEaFile(PFILE_OBJECT file, PVOID buffer, ULONG length)
{
    (void)file, (void)buffer, (void)length;
    return STATUS_EAS_NOT_SUPPORTED;
}
