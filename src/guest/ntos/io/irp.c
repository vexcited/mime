#include "../ntos.h"
#include <mime/ntrtlsec.h>

/*
 * the irps drivers build and the routines around them. an irp of IoBuildSynchronousFsdRequest and its kin is the i/o
 * manager's to finish, as IopCompleteRequest does: when it completes past the last completion routine its buffers are
 * copied back and freed, its pages unlocked, its status block and event set, and the irp freed.
 */
#define IRP_DEALLOCATE_BUFFER_ 0x00000020
#define IRP_PRIORITY_SHIFT 17
#define IRP_PRIORITY_MASK 0x000E0000u
#define IO_PRIORITY_NORMAL 2
#define IO_PRIORITY_TYPES 5
#define IRP_TAG KI_TAG('I', 'o', 'B', 'S')
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define STATUS_ALREADY_REGISTERED_ ((NTSTATUS)0xC0000221L)
#define STATUS_FT_READ_FROM_COPY_ 0x40000035
#define STATUS_VERIFY_REQUIRED_ ((NTSTATUS)0x80000016L)

/* IOP_IRP_EXTENSION, as the kernel keeps it behind Tail.Overlay.IrpExtension. */
typedef struct _IRP_EXTENSION {
    USHORT Flags;
    USHORT TypesAllocated;
    UCHAR GenericExtension[4];
    PVOID VerifierContext;
    ULONG64 DiskIoAttributionHandle;
    GUID ActivityId;
    union {
        ULONG ZeroingOffset;
        struct {
            PVOID TrackOffsetEcp;
            LONGLONG TrackedOffset;
        };
    };
    UCHAR Reserved[0x50 - 0x38];
} IRP_EXTENSION;
static_assert(sizeof(IRP_EXTENSION) == 0x50);
#define IRP_EXT_ACTIVITY 0x1
#define IRP_EXT_GENERIC 0x4
#define IRP_EXT_ZEROING_OFFSET 0x10
#define IRP_EXT_TRACK_OFFSET 0x20
#define IRP_EXT_COPY_INFO 0x40
#define FO_EXT_TXN_SLOT 3u
#define FO_EXT_INITIATOR_SLOT 8u
#define STATUS_ALREADY_COMMITTED_ ((NTSTATUS)0xC0000021L)

static void set_priority(PIRP irp, ULONG hint)
{
    irp->Flags = (irp->Flags & ~IRP_PRIORITY_MASK) | ((hint + 1) << IRP_PRIORITY_SHIFT);
}

/* IopCompleteRequest for an irp the i/o manager built. */
void IopCompleteThreadedIrp(PIRP irp, CCHAR boost)
{
    if (irp->Flags & IRP_BUFFERED_IO) {
        if ((irp->Flags & IRP_INPUT_OPERATION) && !NT_ERROR(irp->IoStatus.Status) && irp->UserBuffer &&
            irp->AssociatedIrp.SystemBuffer && irp->IoStatus.Information)
            memcpy(irp->UserBuffer, irp->AssociatedIrp.SystemBuffer, irp->IoStatus.Information);
        if (irp->Flags & IRP_DEALLOCATE_BUFFER_)
            ExFreePool(irp->AssociatedIrp.SystemBuffer);
    }
    for (PMDL mdl = irp->MdlAddress, next; mdl; mdl = next) {
        next = mdl->Next;
        if (mdl->MdlFlags & MDL_PAGES_LOCKED)
            MmUnlockPages(mdl);
        IoFreeMdl(mdl);
    }
    irp->MdlAddress = nullptr;
    if (irp->UserIosb)
        *irp->UserIosb = irp->IoStatus;
    if (irp->UserEvent)
        KeSetEvent(irp->UserEvent, boost, FALSE);
    IoFreeIrp(irp);
}

static PIRP allocate(PDEVICE_OBJECT device)
{
    PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
    if (irp) {
        irp->AllocationFlags |= IRP_MIME_THREADED;
        irp->Tail.Overlay.Thread = PsCurrentThread();
        irp->RequestorMode = KernelMode;
    }
    return irp;
}

static void release(PIRP irp)
{
    if ((irp->Flags & IRP_DEALLOCATE_BUFFER_) && irp->AssociatedIrp.SystemBuffer)
        ExFreePool(irp->AssociatedIrp.SystemBuffer);
    if (irp->MdlAddress)
        IoFreeMdl(irp->MdlAddress);
    IoFreeIrp(irp);
}

/* IopBuildAsynchronousFsdRequest: the buffer as the device takes it, for the requests that carry one. */
PIRP NTAPI IoBuildAsynchronousFsdRequest(ULONG major, PDEVICE_OBJECT device, PVOID buffer, ULONG length,
                                         PLARGE_INTEGER offset, PIO_STATUS_BLOCK iosb)
{
    PIRP irp = allocate(device);
    if (!irp)
        return nullptr;
    PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = (UCHAR)major;
    if (major != IRP_MJ_SHUTDOWN && major != IRP_MJ_POWER && major != IRP_MJ_PNP) {
        if (device->Flags & DO_BUFFERED_IO) {
            irp->AssociatedIrp.SystemBuffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, length ? length : 1, IRP_TAG);
            if (!irp->AssociatedIrp.SystemBuffer) {
                IoFreeIrp(irp);
                return nullptr;
            }
            if (major == IRP_MJ_WRITE) {
                memcpy(irp->AssociatedIrp.SystemBuffer, buffer, length);
                irp->Flags = IRP_BUFFERED_IO | IRP_DEALLOCATE_BUFFER_;
            } else {
                irp->UserBuffer = buffer;
                irp->Flags = IRP_BUFFERED_IO | IRP_DEALLOCATE_BUFFER_ | IRP_INPUT_OPERATION;
            }
        } else if (device->Flags & DO_DIRECT_IO) {
            irp->MdlAddress = IoAllocateMdl(buffer, length, FALSE, FALSE, nullptr);
            if (!irp->MdlAddress) {
                IoFreeIrp(irp);
                return nullptr;
            }
            MmProbeAndLockPages(irp->MdlAddress, KernelMode, major == IRP_MJ_READ ? IoWriteAccess : IoReadAccess);
        } else {
            irp->UserBuffer = buffer;
        }
        stack->Parameters.Read.Length = length;
        if (offset)
            stack->Parameters.Read.ByteOffset = *offset;
    }
    set_priority(irp, IO_PRIORITY_NORMAL);
    irp->UserIosb = iosb;
    return irp;
}

PIRP NTAPI IoBuildSynchronousFsdRequest(ULONG major, PDEVICE_OBJECT device, PVOID buffer, ULONG length,
                                        PLARGE_INTEGER offset, PKEVENT event, PIO_STATUS_BLOCK iosb)
{
    PIRP irp = IoBuildAsynchronousFsdRequest(major, device, buffer, length, offset, iosb);
    if (irp)
        irp->UserEvent = event;
    return irp;
}

/* IopBuildDeviceIoControlRequest: buffered, direct or neither, by the method in the code's low bits. */
PIRP NTAPI IoBuildDeviceIoControlRequest(ULONG code, PDEVICE_OBJECT device, PVOID input, ULONG in_len, PVOID output,
                                         ULONG out_len, BOOLEAN internal, PKEVENT event, PIO_STATUS_BLOCK iosb)
{
    PIRP irp = allocate(device);
    if (!irp)
        return nullptr;
    PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = internal ? IRP_MJ_INTERNAL_DEVICE_CONTROL : IRP_MJ_DEVICE_CONTROL;
    stack->Parameters.DeviceIoControl.OutputBufferLength = out_len;
    stack->Parameters.DeviceIoControl.InputBufferLength = in_len;
    stack->Parameters.DeviceIoControl.IoControlCode = code;
    switch (code & 3) {
    case METHOD_BUFFERED:
        if (in_len || out_len) {
            ULONG size = in_len > out_len ? in_len : out_len;
            irp->AssociatedIrp.SystemBuffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, IRP_TAG);
            if (!irp->AssociatedIrp.SystemBuffer)
                goto fail;
            if (input)
                memcpy(irp->AssociatedIrp.SystemBuffer, input, in_len);
            irp->Flags = IRP_BUFFERED_IO | IRP_DEALLOCATE_BUFFER_;
            irp->UserBuffer = output;
            if (output)
                irp->Flags |= IRP_INPUT_OPERATION;
        }
        break;
    case 1: /* METHOD_IN_DIRECT */
    case 2: /* METHOD_OUT_DIRECT */
        if (input) {
            irp->AssociatedIrp.SystemBuffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, in_len ? in_len : 1, IRP_TAG);
            if (!irp->AssociatedIrp.SystemBuffer)
                goto fail;
            memcpy(irp->AssociatedIrp.SystemBuffer, input, in_len);
            irp->Flags = IRP_BUFFERED_IO | IRP_DEALLOCATE_BUFFER_;
        }
        if (output) {
            irp->MdlAddress = IoAllocateMdl(output, out_len, FALSE, FALSE, nullptr);
            if (!irp->MdlAddress)
                goto fail;
            MmProbeAndLockPages(irp->MdlAddress, KernelMode, (code & 3) == 1 ? IoReadAccess : IoWriteAccess);
        }
        break;
    default:
        irp->UserBuffer = output;
        stack->Parameters.DeviceIoControl.Type3InputBuffer = input;
        break;
    }
    irp->UserIosb = iosb;
    irp->UserEvent = event;
    set_priority(irp, IO_PRIORITY_NORMAL);
    return irp;
fail:
    release(irp);
    return nullptr;
}

/* IoCancelIrp: the cancel routine is called with the cancel lock held, which it lets go. */
BOOLEAN NTAPI IoCancelIrp(PIRP irp)
{
    KIRQL irql;
    IoAcquireCancelSpinLock(&irql);
    irp->Cancel = TRUE;
    PDRIVER_CANCEL routine = __atomic_exchange_n(&irp->CancelRoutine, nullptr, __ATOMIC_ACQ_REL);
    if (!routine) {
        IoReleaseCancelSpinLock(irql);
        return FALSE;
    }
    if (irp->CurrentLocation > irp->StackCount + 1)
        KeBugCheckEx(0x48, (ULONG_PTR)irp, (ULONG_PTR)routine, 0, 0); /* CANCEL_STATE_IN_COMPLETED_IRP. */
    irp->CancelIrql = irql;
    KiInvokeCallback4((PVOID)routine, FALSE,
                      (ULONG_PTR)irp->Tail.Overlay.CurrentStackLocation
                        ->DeviceObject,
                      (ULONG_PTR)irp, 0, 0);
    return TRUE;
}

void NTAPI IoInitializeIrp(PIRP irp, USHORT size, CCHAR stack_size)
{
    memset(irp, 0, size);
    irp->Type = IO_TYPE_IRP;
    irp->Size = size;
    irp->StackCount = stack_size;
    irp->CurrentLocation = (CHAR)(stack_size + 1);
    irp->ApcEnvironment = KiCurrentThread()->ApcStateProcess != KiCurrentThread()->Process;
    InitializeListHead(&irp->ThreadListEntry);
    irp->Tail.Overlay.CurrentStackLocation = (PIO_STACK_LOCATION)(irp + 1) + stack_size;
}

/* the irp as new, keeping how it was allocated, its extension and the activity id in it. */
void NTAPI IoReuseIrp(PIRP irp, NTSTATUS status)
{
    UCHAR allocation = irp->AllocationFlags & 0x6D;
    IRP_EXTENSION *ext = (irp->AllocationFlags & IRP_EXTENSION_POOL) ? irp->Tail.Overlay.IrpExtension : nullptr;
    USHORT size = irp->Size;
    CCHAR stack_size = irp->StackCount;
    IoInitializeIrp(irp, size, stack_size);
    irp->AllocationFlags = allocation;
    irp->IoStatus.Status = status;
    if (ext) {
        ext->TypesAllocated &= IRP_EXT_ACTIVITY;
        irp->Tail.Overlay.IrpExtension = ext;
        irp->AllocationFlags |= IRP_EXTENSION_POOL;
    }
}

PIRP NTAPI IoAllocateIrpEx(PDEVICE_OBJECT device, CCHAR stack_size, BOOLEAN charge_quota)
{
    return IoAllocateIrp(stack_size, charge_quota);
}

/* the irp's own extension block, made on first use. */
static IRP_EXTENSION *extension(PIRP irp)
{
    if (irp->AllocationFlags & IRP_EXTENSION_POOL)
        return irp->Tail.Overlay.IrpExtension;
    IRP_EXTENSION *ext = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ext), KI_TAG('I', 'r', 'p', 'X'));
    if (!ext)
        return nullptr;
    ext->TypesAllocated = 0;
    if (irp->AllocationFlags & IRP_EXTENSION_GENERIC_ONLY) {
        memcpy(ext->GenericExtension, (PUCHAR)&irp->Tail.Overlay.IrpExtension, sizeof(ext->GenericExtension));
        ext->TypesAllocated |= IRP_EXT_GENERIC;
    }
    ext->Flags = 1;
    irp->Tail.Overlay.IrpExtension = ext;
    irp->AllocationFlags = (irp->AllocationFlags & ~IRP_EXTENSION_GENERIC_ONLY) | IRP_EXTENSION_POOL;
    return ext;
}

NTSTATUS NTAPI IoGetActivityIdIrp(PIRP irp, GUID *guid)
{
    IRP_EXTENSION *ext = (irp->AllocationFlags & IRP_EXTENSION_POOL) ? irp->Tail.Overlay.IrpExtension : nullptr;
    if (!ext || !(ext->TypesAllocated & IRP_EXT_ACTIVITY))
        return STATUS_NOT_FOUND_;
    *guid = ext->ActivityId;
    return STATUS_SUCCESS;
}

/* with no id given, the thread's own, which only the thread that owns the irp may give. */
NTSTATUS NTAPI IoSetActivityIdIrp(PIRP irp, const GUID *guid)
{
    if (!guid && irp->Tail.Overlay.Thread != PsCurrentThread())
        return STATUS_INVALID_DEVICE_STATE;
    IRP_EXTENSION *ext = extension(irp);
    if (!ext)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (guid)
        ext->ActivityId = *guid;
    else
        memset(&ext->ActivityId, 0, sizeof(ext->ActivityId));
    ext->TypesAllocated |= IRP_EXT_ACTIVITY;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoGetGenericIrpExtension(PIRP irp, PUCHAR data, USHORT length)
{
    if (length > 4)
        return STATUS_INVALID_PARAMETER;
    if (irp->AllocationFlags & IRP_EXTENSION_GENERIC_ONLY) {
        memcpy(data, &irp->Tail.Overlay.IrpExtension, length);
        return STATUS_SUCCESS;
    }
    IRP_EXTENSION *ext = (irp->AllocationFlags & IRP_EXTENSION_POOL) ? irp->Tail.Overlay.IrpExtension : nullptr;
    if (!ext || !(ext->TypesAllocated & IRP_EXT_GENERIC))
        return STATUS_NOT_FOUND_;
    memcpy(data, ext->GenericExtension, length);
    return STATUS_SUCCESS;
}

/* four bytes kept in the extension field itself while the irp has no extension block. */
NTSTATUS NTAPI IoSetGenericIrpExtension(PIRP irp, const UCHAR *data, USHORT length, BOOLEAN overwrite)
{
    if (length > 4)
        return STATUS_INVALID_PARAMETER;
    IRP_EXTENSION *ext = (irp->AllocationFlags & IRP_EXTENSION_POOL) ? irp->Tail.Overlay.IrpExtension : nullptr;
    if (!overwrite && ((irp->AllocationFlags & IRP_EXTENSION_GENERIC_ONLY) || (ext && (ext->TypesAllocated & IRP_EXT_GENERIC))))
        return STATUS_ALREADY_REGISTERED_;
    if (ext) {
        ext->TypesAllocated |= IRP_EXT_GENERIC;
        memcpy(ext->GenericExtension, data, length);
    } else {
        if (!(irp->AllocationFlags & IRP_EXTENSION_GENERIC_ONLY))
            irp->Tail.Overlay.IrpExtension = nullptr;
        irp->AllocationFlags |= IRP_EXTENSION_GENERIC_ONLY;
        memcpy(&irp->Tail.Overlay.IrpExtension, data, length);
    }
    return STATUS_SUCCESS;
}

void NTAPI IoPropagateIrpExtension(PIRP source, PIRP destination, ULONG flags)
{
    if (source->AllocationFlags & IRP_EXTENSION_GENERIC_ONLY) {
        IoSetGenericIrpExtension(destination, (const UCHAR *)&source->Tail.Overlay.IrpExtension, 4, TRUE);
        return;
    }
    IRP_EXTENSION *from = (source->AllocationFlags & IRP_EXTENSION_POOL) ? source->Tail.Overlay.IrpExtension : nullptr;
    if (!from)
        return;
    if (from->TypesAllocated & IRP_EXT_ACTIVITY)
        IoSetActivityIdIrp(destination, &from->ActivityId);
    if (from->TypesAllocated & IRP_EXT_GENERIC)
        IoSetGenericIrpExtension(destination, from->GenericExtension, 4, TRUE);
}

NTSTATUS NTAPI IoPropagateIrpExtensionEx(PIRP source, PIRP destination, ULONG flags, ULONG_PTR reserved)
{
    IoPropagateIrpExtension(source, destination, flags);
    return STATUS_SUCCESS;
}

ULONG NTAPI IoGetIoPriorityHint(PIRP irp)
{
    ULONG value = (irp->Flags & IRP_PRIORITY_MASK) >> IRP_PRIORITY_SHIFT;
    return value ? value - 1 : IO_PRIORITY_NORMAL;
}

NTSTATUS NTAPI IoSetIoPriorityHint(PIRP irp, ULONG hint)
{
    if (hint >= IO_PRIORITY_TYPES)
        return STATUS_INVALID_PARAMETER;
    set_priority(irp, hint);
    return STATUS_SUCCESS;
}

/* a synchronous api, or a file opened for synchronous i/o, and never asynchronous paging i/o. */
BOOLEAN NTAPI IoIsOperationSynchronous(PIRP irp)
{
    ULONG paging = irp->Flags & (IRP_PAGING_IO | 0x40);
    PFILE_OBJECT file = irp->Tail.Overlay.CurrentStackLocation->FileObject;
    if ((file && (file->Flags & FO_SYNCHRONOUS_IO)) || (irp->Flags & IRP_SYNCHRONOUS_API))
        return paging != IRP_PAGING_IO;
    return paging == (IRP_PAGING_IO | 0x40);
}

static NTSTATUS NTAPI signal_completion(PDEVICE_OBJECT device, PIRP irp, PVOID context)
{
    KeSetEvent(context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

NTSTATUS NTAPI IoSynchronousCallDriver(PDEVICE_OBJECT device, PIRP irp)
{
    KEVENT event;
    KeInitializeEvent(&event, NotificationEvent, FALSE);
    PIO_STACK_LOCATION next = IoGetNextIrpStackLocation(irp);
    next->CompletionRoutine = signal_completion;
    next->Context = &event;
    next->Control = SL_INVOKE_ON_SUCCESS | SL_INVOKE_ON_ERROR | SL_INVOKE_ON_CANCEL;
    NTSTATUS status = IofCallDriver(device, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Suspended, KernelMode, FALSE, nullptr);
        status = irp->IoStatus.Status;
    }
    return status;
}

/* the current location copied down without its completion routine, then sent and waited for. */
BOOLEAN NTAPI IoForwardIrpSynchronously(PDEVICE_OBJECT device, PIRP irp)
{
    if (irp->CurrentLocation == 1)
        return FALSE;
    PIO_STACK_LOCATION current = irp->Tail.Overlay.CurrentStackLocation, next = current - 1;
    memcpy(next, current, offsetof(IO_STACK_LOCATION, CompletionRoutine));
    next->Control = 0;
    IoSynchronousCallDriver(device, irp);
    return TRUE;
}

typedef struct {
    PDEVICE_OBJECT Device;
    PVOID Context;
    PIO_COMPLETION_ROUTINE Routine;
    BOOLEAN OnError, OnSuccess, OnCancel;
} UNLOAD_SAFE;

/* IopUnloadSafeCompletion: the device stays referenced while the routine of its driver runs. */
static NTSTATUS NTAPI unload_safe(PDEVICE_OBJECT device, PIRP irp, PVOID context)
{
    UNLOAD_SAFE *safe = context;
    BOOLEAN call = irp->Cancel ? safe->OnCancel : NT_SUCCESS(irp->IoStatus.Status) ? safe->OnSuccess : safe->OnError;
    NTSTATUS status = STATUS_SUCCESS;
    PDEVICE_OBJECT owner = safe->Device;
    if (call) {
        ObReferenceObject(owner);
        status = safe->Routine(device, irp, safe->Context);
        ExFreePool(safe);
        ObDereferenceObject(owner);
    } else {
        ExFreePool(safe);
        if (irp->PendingReturned && irp->CurrentLocation <= irp->StackCount)
            irp->Tail.Overlay.CurrentStackLocation->Control |= SL_PENDING_RETURNED;
    }
    return status;
}

NTSTATUS NTAPI IoSetCompletionRoutineEx(PDEVICE_OBJECT device, PIRP irp, PIO_COMPLETION_ROUTINE routine, PVOID context,
                                        BOOLEAN on_success, BOOLEAN on_error, BOOLEAN on_cancel)
{
    if (!on_success && !on_error && !on_cancel)
        return STATUS_INVALID_PARAMETER;
    UNLOAD_SAFE *safe = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*safe), KI_TAG('I', 'o', 'U', 's'));
    if (!safe)
        return STATUS_INSUFFICIENT_RESOURCES;
    *safe = (UNLOAD_SAFE){device, context, routine, on_error, on_success, on_cancel};
    PIO_STACK_LOCATION next = IoGetNextIrpStackLocation(irp);
    next->CompletionRoutine = unload_safe;
    next->Context = safe;
    next->Control = SL_INVOKE_ON_SUCCESS | SL_INVOKE_ON_ERROR | SL_INVOKE_ON_CANCEL;
    return STATUS_SUCCESS;
}

/* an irp whose completion counts down its master's, made with the master's thread, file and priority. */
PIRP NTAPI IoMakeAssociatedIrpEx(PIRP master, PDEVICE_OBJECT device, CCHAR stack_size)
{
    PIRP irp = IoAllocateIrp(stack_size, FALSE);
    if (!irp)
        return nullptr;
    irp->Flags |= IRP_ASSOCIATED_IRP | (master->Flags & IRP_PRIORITY_MASK);
    irp->AssociatedIrp.MasterIrp = master;
    irp->RequestorMode = master->RequestorMode;
    irp->Tail.Overlay.Thread = master->Tail.Overlay.Thread;
    irp->Tail.Overlay.OriginalFileObject = master->Tail.Overlay.OriginalFileObject;
    return irp;
}

PIRP NTAPI IoMakeAssociatedIrp(PIRP master, CCHAR stack_size)
{
    return IoMakeAssociatedIrpEx(master, nullptr, stack_size);
}

/* an error replaces a success or a warning, a warning a success; the read from a copy and verify win as windows has. */
void NTAPI IoSetMasterIrpStatus(PIRP master, NTSTATUS status)
{
    NTSTATUS current = __atomic_load_n(&master->IoStatus.Status, __ATOMIC_ACQUIRE);
    for (;;) {
        if (status != STATUS_VERIFY_REQUIRED_) {
            if (current == STATUS_VERIFY_REQUIRED_)
                return;
            if (current != STATUS_FT_READ_FROM_COPY_) {
                if (status == STATUS_FT_READ_FROM_COPY_)
                    return;
                if (((ULONG)status & 0xC0000000u) <= ((ULONG)current & 0xC0000000u))
                    return;
            }
        }
        if (__atomic_compare_exchange_n(&master->IoStatus.Status, &current, status, FALSE, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE))
            return;
    }
}

/* the part of the source's pages the address and length name, a whole source from the address with a length 0. */
void NTAPI IoBuildPartialMdl(PMDL source, PMDL target, PVOID address, ULONG length)
{
    PUCHAR start = (PUCHAR)source->StartVa + source->ByteOffset;
    ULONG_PTR end = (ULONG_PTR)start + source->ByteCount;
    ULONG_PTR limit = (source->MdlFlags & 0x80) ? end : (end + PAGE_SIZE - 1) & ~(ULONG_PTR)(PAGE_SIZE - 1);
    ULONG_PTR va = (ULONG_PTR)address;
    if (va < (ULONG_PTR)start || va >= end || va + length < va || va + length > limit)
        KeBugCheckEx(0x12E, (ULONG_PTR)source, (ULONG_PTR)target, va, length); /* INVALID_MDL_RANGE. */
    ULONG delta = (ULONG)(va - (ULONG_PTR)start);
    if (!length)
        length = source->ByteCount - delta;
    target->Process = source->Process;
    target->StartVa = (PVOID)(va & ~(ULONG_PTR)(PAGE_SIZE - 1));
    target->ByteOffset = (ULONG)(va & (PAGE_SIZE - 1));
    target->ByteCount = length;
    target->MdlFlags = (CSHORT)((target->MdlFlags & 0x8) | (source->MdlFlags & 0x48C5) | 0x10);
    target->MappedSystemVa = (PUCHAR)source->MappedSystemVa + delta;
    ULONG_PTR *from = (ULONG_PTR *)(source + 1) + (((ULONG_PTR)target->StartVa - (ULONG_PTR)source->StartVa) >> PAGE_SHIFT);
    ULONG_PTR *to = (ULONG_PTR *)(target + 1);
    ULONG pages = (ULONG)(((va & (PAGE_SIZE - 1)) + length + PAGE_SIZE - 1) >> PAGE_SHIFT);
    for (ULONG i = 0; i < pages; i++)
        to[i] = from[i];
}

static const GENERIC_MAPPING g_file_mapping = {
    0x00120089, /* FILE_GENERIC_READ */
    0x00120116, /* FILE_GENERIC_WRITE */
    0x001200A0, /* FILE_GENERIC_EXECUTE */
    0x001F01FF, /* FILE_ALL_ACCESS */
};

PGENERIC_MAPPING NTAPI IoGetFileObjectGenericMapping(void)
{
    return (PGENERIC_MAPPING)&g_file_mapping;
}

PEPROCESS NTAPI IoGetInitiatorProcess(PFILE_OBJECT file)
{
  if (!file || !file->FileObjectExtension)
    return nullptr;
  PVOID *ext = (PVOID *)file->FileObjectExtension;
  return (PEPROCESS)__atomic_load_n(&ext[FO_EXT_INITIATOR_SLOT],
                                    __ATOMIC_ACQUIRE);
}

PVOID NTAPI IoGetTransactionParameterBlock(PFILE_OBJECT file)
{
  if (!file || !file->FileObjectExtension)
    return nullptr;
  PVOID *ext = (PVOID *)file->FileObjectExtension;
  return __atomic_load_n(&ext[FO_EXT_TXN_SLOT], __ATOMIC_ACQUIRE);
}

static IRP_EXTENSION *existing_extension(PIRP irp, USHORT type)
{
    IRP_EXTENSION *ext = (irp->AllocationFlags & IRP_EXTENSION_POOL) ? irp->Tail.Overlay.IrpExtension : nullptr;
    return ext && (ext->TypesAllocated & type) ? ext : nullptr;
}

/* the offset a file system tracks for the extra create parameter, which excludes a zeroing offset on the same irp. */
NTSTATUS NTAPI IoSetFsTrackOffsetState(PIRP irp, PVOID ecp, LONGLONG offset)
{
    if (existing_extension(irp, IRP_EXT_ZEROING_OFFSET))
        return STATUS_NOT_SUPPORTED;
    IRP_EXTENSION *ext = extension(irp);
    if (!ext)
        return STATUS_INSUFFICIENT_RESOURCES;
    ext->TrackOffsetEcp = ecp;
    ext->TrackedOffset = offset;
    ext->TypesAllocated |= IRP_EXT_TRACK_OFFSET;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoGetFsTrackOffsetState(PIRP irp, PVOID *ecp, PLONGLONG offset)
{
    IRP_EXTENSION *ext = existing_extension(irp, IRP_EXT_TRACK_OFFSET);
    if (!ext)
        return STATUS_NOT_FOUND_;
    *ecp = ext->TrackOffsetEcp;
    *offset = ext->TrackedOffset;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoClearFsTrackOffsetState(PIRP irp)
{
    IRP_EXTENSION *ext = existing_extension(irp, IRP_EXT_TRACK_OFFSET);
    if (!ext)
        return STATUS_NOT_FOUND_;
    ext->TrackOffsetEcp = nullptr;
    ext->TrackedOffset = 0;
    ext->TypesAllocated &= ~IRP_EXT_TRACK_OFFSET;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoSetFsZeroingOffsetRequired(PIRP irp)
{
    if (existing_extension(irp, IRP_EXT_ZEROING_OFFSET))
        return STATUS_ALREADY_COMMITTED_;
    if (existing_extension(irp, IRP_EXT_TRACK_OFFSET))
        return STATUS_NOT_SUPPORTED;
    IRP_EXTENSION *ext = extension(irp);
    if (!ext)
        return STATUS_INSUFFICIENT_RESOURCES;
    ext->ZeroingOffset = 0;
    ext->TypesAllocated |= IRP_EXT_ZEROING_OFFSET;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoSetFsZeroingOffset(PIRP irp, ULONG offset)
{
    IRP_EXTENSION *ext = existing_extension(irp, IRP_EXT_ZEROING_OFFSET);
    if (!ext)
        return STATUS_NOT_FOUND_;
    ext->ZeroingOffset = offset;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoGetFsZeroingOffset(PIRP irp, PULONG offset)
{
    IRP_EXTENSION *ext = existing_extension(irp, IRP_EXT_ZEROING_OFFSET);
    if (!ext)
        return STATUS_NOT_FOUND_;
    *offset = ext->ZeroingOffset;
    return STATUS_SUCCESS;
}

/* an irp a driver built in its own memory is done with: no longer an irp, and its extension freed. */
void NTAPI IoCleanupIrp(PIRP irp)
{
    if (irp->Type != IO_TYPE_IRP)
        KeBugCheckEx(0x44, (ULONG_PTR)irp, 0x27ED, 0, 0); /* MULTIPLE_IRP_COMPLETE_REQUESTS. */
    irp->Type = 0;
    if ((irp->AllocationFlags & IRP_EXTENSION_POOL) && irp->Tail.Overlay.IrpExtension) {
        ExFreePool(irp->Tail.Overlay.IrpExtension);
        irp->Tail.Overlay.IrpExtension = nullptr;
        irp->AllocationFlags &= ~IRP_EXTENSION_POOL;
    }
}

typedef struct {
    ULONG Size;
    ULONG ThreadPriority;
    ULONG PagePriority;
    ULONG IoPriority;
} IO_PRIORITY_INFO_;

/*
 * the priorities an operation runs with: the irp's, then the file object's, then the thread's. the scheduling and page
 * priorities come from the thread, -1 without one.
 */
NTSTATUS NTAPI IoRetrievePriorityInfo(PIRP irp, PFILE_OBJECT file, PETHREAD thread, IO_PRIORITY_INFO_ *info)
{
    info->IoPriority = IO_PRIORITY_NORMAL;
    if (irp && (irp->Flags & IRP_PRIORITY_MASK)) {
        info->IoPriority = IoGetIoPriorityHint(irp);
    } else if (file) {
        PULONG extension = file->FileObjectExtension;
        if (extension && extension[22])
            info->IoPriority = extension[22] - 1;
        else if (thread)
            info->IoPriority = thread->IoPriority;
    } else if (thread) {
        info->IoPriority = thread->IoPriority;
    }
    if (!thread) {
        info->ThreadPriority = info->PagePriority = (ULONG)-1;
        return STATUS_SUCCESS;
    }
    info->ThreadPriority = (ULONG)thread->Tcb.BasePriority;
    info->PagePriority = thread->PagePriority;
    return STATUS_SUCCESS;
}

/* sets what the input holds, -1 for what stays, and answers the priorities the thread had. */
NTSTATUS NTAPI IoApplyPriorityInfoThread(IO_PRIORITY_INFO_ *in, IO_PRIORITY_INFO_ *out, PETHREAD thread)
{
    if (in->ThreadPriority == 0xFFFF)
        return STATUS_INVALID_PARAMETER_1;
    IO_PRIORITY_INFO_ old = {.Size = sizeof(old), .IoPriority = thread->IoPriority};
    thread->IoPriority = (UCHAR)in->IoPriority;
    old.PagePriority = in->PagePriority == (ULONG)-1 ? (ULONG)-1 : thread->PagePriority;
    if (in->PagePriority != (ULONG)-1)
        thread->PagePriority = (UCHAR)(in->PagePriority & 7);
    old.ThreadPriority = in->ThreadPriority == (ULONG)-1 ? (ULONG)-1 : (ULONG)thread->Tcb.BasePriority;
    if (out)
        *out = old;
    return STATUS_SUCCESS;
}

BOOLEAN NTAPI IoIrpHasFsTrackOffsetExtensionType(PIRP irp)
{
    return existing_extension(irp, IRP_EXT_TRACK_OFFSET) != nullptr;
}

NTSTATUS NTAPI IoGetCopyInformationExtension(PIRP irp, PVOID copy_information)
{
  if (!irp || !copy_information)
    return STATUS_INVALID_PARAMETER;
  IRP_EXTENSION *ext = existing_extension(irp, IRP_EXT_COPY_INFO);
  if (!ext)
    return STATUS_NOT_FOUND_;
  memcpy(copy_information, ext->Reserved, 16);
  return STATUS_SUCCESS;
}

#define IRP_CREATE_OP_FLAG_ 0x00000080u
#define REPARSE_TAG_MOUNT_POINT_ 0xA0000003u
#define REPARSE_TAG_SYMLINK_ 0xA000000Cu

void NTAPI IoQueueThreadIrp(PIRP irp);

void NTAPI IoClearIrpExtraCreateParameter(PIRP irp)
{
  if (!irp)
    return;
  if (irp->Flags & IRP_CREATE_OP_FLAG_)
    irp->UserBuffer = nullptr;
}

void NTAPI IoEnqueueIrp(PIRP irp)
{
  if (!irp)
    return;
  IoQueueThreadIrp(irp);
}

BOOLEAN NTAPI IoIsValidIrpStatus(NTSTATUS status)
{
  ULONG s = (ULONG)status;
  if (s & 0x20000000u)
    return TRUE;

  ULONG facility = s & 0x0FFF0000u;
  if (facility >= 0x00F00000u)
    return FALSE;

  ULONG code = s & 0xFFFFu;
  ULONG severity = s >> 30;
  if (severity == 0u)
    return code < 0x250u;
  if (severity == 1u)
    return code < 0x400u;
  if (severity == 2u)
    return facility == 0x00070000u || code < 0x400u;

  return TRUE;
}

static volatile USHORT g_generic_irp_ext_size =
  (USHORT)sizeof(((IRP_EXTENSION *)0)->GenericExtension);

USHORT NTAPI IoSizeofGenericIrpExtension(void)
{
  return __atomic_load_n(&g_generic_irp_ext_size, __ATOMIC_RELAXED);
}

BOOLEAN NTAPI IoIsValidNameGraftingBuffer(PIRP irp, PVOID reparse_buffer)
{
  if (!irp || !reparse_buffer)
    return FALSE;

  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  ULONG input_len = stack->Parameters.DeviceIoControl.InputBufferLength;

  const UCHAR *raw = reparse_buffer;
  ULONG tag = *(const ULONG *)raw;
  USHORT data_len = *(const USHORT *)(raw + 4);
  if (input_len && input_len < (ULONG)data_len + 8u)
    return FALSE;

  if (tag != REPARSE_TAG_MOUNT_POINT_ && tag != REPARSE_TAG_SYMLINK_)
    return FALSE;

  ULONG hdr_size = tag == REPARSE_TAG_SYMLINK_ ? 12u : 8u;
  if (data_len < hdr_size)
    return FALSE;

  USHORT sub_off = *(const USHORT *)(raw + 8);
  USHORT sub_len = *(const USHORT *)(raw + 10);
  USHORT prt_off = *(const USHORT *)(raw + 12);
  USHORT prt_len = *(const USHORT *)(raw + 14);

  if ((sub_off & 1u) || (sub_len & 1u) || (prt_off & 1u) || (prt_len & 1u))
    return FALSE;
  if (!sub_len)
    return FALSE;

  ULONG path_cap = data_len - hdr_size;
  if ((ULONG)sub_off + sub_len > path_cap ||
      (ULONG)prt_off + prt_len > path_cap) {
    return FALSE;
  }

  const WCHAR *path_base = (const WCHAR *)(raw + 8u + hdr_size);
  const WCHAR *sub_name = (const WCHAR *)((const UCHAR *)path_base + sub_off);
  ULONG sub_chars = sub_len / sizeof(WCHAR);
  for (ULONG i = 0; i < sub_chars; i++) {
    if (sub_name[i] == 0)
      return FALSE;
  }

  return TRUE;
}
