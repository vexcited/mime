/*
 * file system services: NtCreateFile, NtReadFile and friends.
 */
#include "../ntos.h"

#define FILE_USE_FILE_POINTER_POSITION 0xFFFFFFFE
#define FILE_WRITE_TO_END_OF_FILE 0xFFFFFFFF
#define IO_BOUNCE_SIZE (256 * 1024)
#define IO_BOUNCE_CACHE_CAP 8u
static PUCHAR g_io_bounce_cache[IO_BOUNCE_CACHE_CAP];
static ULONG g_io_bounce_count;
static volatile LONG g_io_bounce_lock;

static PUCHAR alloc_io_bounce(ULONG size, BOOLEAN *cached_out)
{
  *cached_out = FALSE;
  if (size <= IO_BOUNCE_SIZE) {
    ULONG64 state = KiAcquireRawLock(&g_io_bounce_lock);
    PUCHAR cached =
      g_io_bounce_count ? g_io_bounce_cache[--g_io_bounce_count] : nullptr;
    KiReleaseRawLock(&g_io_bounce_lock, state);
    if (cached) {
      *cached_out = TRUE;
      return cached;
    }
    ULONG64 pa = MmAllocateContiguousNoZero(BYTES_TO_PAGES(IO_BOUNCE_SIZE));
    if (pa) {
      *cached_out = TRUE;
      return HalPhysmap(pa);
    }
  }
  return ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_UNINITIALIZED, size,
                         KI_TAG('I', 'o', 'B', 'n'));
}

static void free_io_bounce(PUCHAR buf, BOOLEAN cached)
{
  if (!buf)
    return;
  if (!cached) {
    ExFreePool(buf);
    return;
  }
  ULONG64 state = KiAcquireRawLock(&g_io_bounce_lock);
  BOOLEAN kept = g_io_bounce_count < IO_BOUNCE_CACHE_CAP;
  if (kept)
    g_io_bounce_cache[g_io_bounce_count++] = buf;
  KiReleaseRawLock(&g_io_bounce_lock, state);
  if (!kept)
    MmFreeContiguous(HalPhysicalOf(buf), BYTES_TO_PAGES(IO_BOUNCE_SIZE));
}

/* the longest write at the end of a file that no other writer can get into the middle of. */
#define IO_APPEND_ATOMIC (1024 * 1024)
/* the offset of a request that writes at the end of the file, as in an irp of windows. */
#define IO_WRITE_TO_END (-1LL)
/* the longest scatter or gather request, in pages. */
#define IO_MAX_SEGMENTS (64 * 1024)
/* Windows IO_NO_PARAMETER_CHECKING (bit 8): IoCreateFileEx sets it unconditionally. */
#define IO_NO_PARAMETER_CHECKING_ 0x0100

static NTSTATUS store_iosb(PIO_STATUS_BLOCK user, const IO_STATUS_BLOCK *iosb)
{
    PETHREAD thread = PsCurrentThread();
    if (thread->IoCountKind && iosb->Status != STATUS_PENDING) {
        IopCountBytes(PsCurrentProcess(), thread->IoCountKind, iosb->Status, iosb->Information);
        thread->IoCountKind = 0;
    }
    if (!user)
        return STATUS_SUCCESS;
    ULONG64 image[2];
    PVOID address;
    ULONG length = IopIosbImage(user, iosb->Status, iosb->Information, &address, image);
    if (KeGetPreviousMode() == UserMode)
        return KiCopyToUser(address, image, length);
    memcpy(address, image, length);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoCreateFile(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                            PLARGE_INTEGER allocation, ULONG file_attributes, ULONG share, ULONG disposition,
                            ULONG options, PVOID ea, ULONG ea_length, ULONG create_file_type, PVOID parameters,
                            ULONG flags)
{
    if (flags & IO_NO_PARAMETER_CHECKING_) {
        PKTHREAD t_ = KiCurrentThread();
        KPROCESSOR_MODE old_ = t_->PreviousMode;
        t_->PreviousMode = KernelMode;
        NTSTATUS st_ = IoCreateFile(handle, access, attributes, iosb, allocation, file_attributes, share, disposition,
                                    options, ea, ea_length, create_file_type, parameters,
                                    flags & ~IO_NO_PARAMETER_CHECKING_);
        t_->PreviousMode = old_;
        return st_;
    }
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = ObCaptureObjectAttributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    if (!oa.ObjectName) {
        KiFreeCapturedString(&name);
        /* measured on windows 11: an open with neither a name nor a root counts and is a bad path. */
        if (!oa.RootDirectory) {
            IopCountOperation(IO_COUNT_OTHER, FALSE);
            return STATUS_OBJECT_PATH_SYNTAX_BAD;
        }
        return STATUS_OBJECT_NAME_INVALID;
    }
    IO_STATUS_BLOCK local = {};
    HANDLE h = nullptr;
    /* the security quality of service a named pipe server impersonates the client with. */
    PETHREAD thread = PsCurrentThread();
    thread->CreateQos = 0;
    if (oa.SecurityQualityOfService) {
        ULONG qos[3];
        if (mode == UserMode ? NT_SUCCESS(KiCopyFromUser(qos, oa.SecurityQualityOfService, sizeof(qos)))
                             : (memcpy(qos, oa.SecurityQualityOfService, sizeof(qos)), TRUE)) {
            if (qos[0] == sizeof(qos) && qos[1] <= 3) {
                thread->CreateQos = (UCHAR)(qos[1] + 1);
                thread->CreateQosEffective = ((PUCHAR)&qos[2])[1] != 0;
            }
        }
    }
    PVOID ea_copy = nullptr;
    if (ea && ea_length) {
        if (ea_length > 0x10000) {
            KiFreeCapturedString(&name);
            return ((NTSTATUS)0xC0000050L);
        }
        ea_copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, ea_length, KI_TAG('I', 'o', 'E', 'a'));
        if (!ea_copy) {
            KiFreeCapturedString(&name);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        status = mode == UserMode ? KiCopyFromUser(ea_copy, ea, ea_length) : (memcpy(ea_copy, ea, ea_length), STATUS_SUCCESS);
        if (!NT_SUCCESS(status)) {
            ExFreePool(ea_copy);
            KiFreeCapturedString(&name);
            return status;
        }
    }
    PVOID outer_ea = thread->CreateEa;
    ULONG outer_ea_length = thread->CreateEaLength;
    thread->CreateEa = ea_copy;
    thread->CreateEaLength = ea_copy ? ea_length : 0;
    status = IopCreateFile(&h, access, &oa, &local, file_attributes, share, disposition, options, mode);
    /*
     * a file of a feature on demand that a program opens to read or to run: the feature is asked for, once. a folder
     * opened to list it is only looked at.
     */
    if ((status == STATUS_OBJECT_NAME_NOT_FOUND || status == STATUS_OBJECT_PATH_NOT_FOUND) && mode == UserMode &&
        disposition == FILE_OPEN && !oa.RootDirectory &&
        (access & (FILE_READ_DATA | FILE_EXECUTE | GENERIC_READ | GENERIC_EXECUTE)) &&
        ExFeatureFileFault(oa.ObjectName, (options & FILE_DIRECTORY_FILE) != 0))
        status = IopCreateFile(&h, access, &oa, &local, file_attributes, share, disposition, options, mode);
    thread->CreateEa = outer_ea;
    thread->CreateEaLength = outer_ea_length;
    if (ea_copy)
        ExFreePool(ea_copy);
    thread->CreateQos = 0;
    KiFreeCapturedString(&name);
    if (!NT_SUCCESS(status)) {
        /* Windows leaves the status block of a program alone when the open fails with an error. */
        if (mode == UserMode && NT_ERROR(status))
            return status;
        local.Status = status;
        store_iosb(iosb, &local);
        return status;
    }
    local.Status = status;
    store_iosb(iosb, &local);
    return ObStoreHandle(handle, h);
}

NTSTATUS NTAPI NtCreateFile(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                            PLARGE_INTEGER allocation, ULONG file_attributes, ULONG share, ULONG disposition,
                            ULONG options, PVOID ea, ULONG ea_length)
{
    return IoCreateFile(handle, access, attributes, iosb, allocation, file_attributes, share, disposition, options, ea,
                        ea_length, 0, nullptr, 0);
}

NTSTATUS NTAPI NtOpenFile(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                          ULONG share, ULONG options)
{
    return IoCreateFile(handle, access, attributes, iosb, nullptr, 0, share, FILE_OPEN, options, nullptr, 0, 0, nullptr, 0);
}

/* an open for the caller, checked in its mode, whose handle is the kernel's. */
static NTSTATUS open_for_caller(POBJECT_ATTRIBUTES attributes, ACCESS_MASK access, ULONG options, PHANDLE handle)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = ObCaptureObjectAttributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    oa.Attributes |= OBJ_KERNEL_HANDLE;
    IO_STATUS_BLOCK iosb = {};
    *handle = nullptr;
    ULONG share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    status = oa.ObjectName ? IopCreateFile(handle, access, &oa, &iosb, 0, share, FILE_OPEN, options, KeGetPreviousMode())
                           : STATUS_OBJECT_NAME_INVALID;
    KiFreeCapturedString(&name);
    return status;
}

/* the file opened to be deleted when the open closes, in the caller's mode; the open of a link deletes the link. */
NTSTATUS NTAPI NtDeleteFile(POBJECT_ATTRIBUTES attributes)
{
    HANDLE handle;
    NTSTATUS status = open_for_caller(attributes, DELETE, FILE_DELETE_ON_CLOSE | FILE_OPEN_REPARSE_POINT, &handle);
    if (NT_SUCCESS(status))
        ZwClose(handle);
    return status;
}


#define ZW_WRAP(call)                                                                                             \
    PKTHREAD t_ = KiCurrentThread();                                                                              \
    KPROCESSOR_MODE old_ = t_->PreviousMode;                                                                      \
    t_->PreviousMode = KernelMode;                                                                                \
    NTSTATUS st_ = call;                                                                                          \
    t_->PreviousMode = old_;                                                                                      \
    return st_

NTSTATUS NTAPI ZwCreateFile(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                            PLARGE_INTEGER allocation, ULONG file_attributes, ULONG share, ULONG disposition,
                            ULONG options, PVOID ea, ULONG ea_length)
{
    ZW_WRAP(NtCreateFile(handle, access, attributes, iosb, allocation, file_attributes, share, disposition, options, ea,
                         ea_length));
}

NTSTATUS NTAPI ZwOpenFile(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                          ULONG share, ULONG options)
{
    ZW_WRAP(NtOpenFile(handle, access, attributes, iosb, share, options));
}

/*
 * like windows, a synchronous i/o file serves one request at a time: the shared position and enumeration state would
 * not survive two at once. a request releases the kernel lock while it talks to the host, so without this a second
 * request on the same handle could start in the middle of the first.
 */
static void lock_file(PFILE_OBJECT file)
{
    if (!(file->Flags & FO_SYNCHRONOUS_IO))
        return;
    while (__atomic_exchange_n(&file->Busy, 1, __ATOMIC_ACQUIRE)) {
        __atomic_add_fetch(&file->Waiters, 1, __ATOMIC_RELAXED);
        KeWaitForSingleObject(&file->Lock, Executive, KernelMode, FALSE, nullptr);
        __atomic_sub_fetch(&file->Waiters, 1, __ATOMIC_RELAXED);
    }
}

static void unlock_file(PFILE_OBJECT file)
{
    if (!(file->Flags & FO_SYNCHRONOUS_IO))
        return;
    __atomic_store_n(&file->Busy, 0, __ATOMIC_RELEASE);
    if (__atomic_load_n(&file->Waiters, __ATOMIC_RELAXED))
        KeSetEvent(&file->Lock, IO_NO_INCREMENT, FALSE);
}

/* a user mode caller needs every right of all in the handle, and one of any when some are given. */
static NTSTATUS reference_file_for(HANDLE handle, ACCESS_MASK all, ACCESS_MASK any, PFILE_OBJECT *file, PCSTR service,
                                   PACCESS_MASK rights)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    ACCESS_MASK granted = 0;
    NTSTATUS status = ObReferenceHandle(handle, IoFileObjectTypeObject, mode, (PVOID *)file, &granted);
    if (!NT_SUCCESS(status))
        return status;
    if (rights)
        *rights = ObHandleRights(*file, granted);
    /* with none of them the first one is reported as missing. */
    if (any && !(ObHandleRights(*file, granted) & any))
        all |= any & (~any + 1);
    if (!ObHandleAllows(*file, granted, all, mode, service)) {
        ObDereferenceObject(*file);
        *file = nullptr;
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

#define reference_file(handle, all, any, file) reference_file_for(handle, all, any, file, __func__, nullptr)

/* a class or a length windows refuses before it makes a request counts nothing. */
static BOOLEAN reached_driver(NTSTATUS status)
{
    return status != STATUS_INVALID_INFO_CLASS && status != STATUS_INFO_LENGTH_MISMATCH;
}
#define FILE_WRITE_OR_APPEND (FILE_WRITE_DATA | FILE_APPEND_DATA)

/* the rights a device or file system control asks for are in bits 14 and 15 of its code. */
static ACCESS_MASK control_rights(ULONG code)
{
    return (code & 0x4000 ? FILE_READ_DATA : 0) | (code & 0x8000 ? FILE_WRITE_DATA : 0);
}

/*
 * moves the bytes from done on between a kernel buffer and the user's: one buffer, or the pages of a scatter or gather
 * request, whose addresses are in an array.
 */
static NTSTATUS copy_user(BOOLEAN to_user, PVOID buffer, const ULONG64 *pages, ULONG done, PUCHAR kernel, ULONG count)
{
    while (count) {
        PUCHAR user = pages ? (PUCHAR)(ULONG_PTR)pages[done / PAGE_SIZE] + done % PAGE_SIZE : (PUCHAR)buffer + done;
        ULONG n = pages ? PAGE_SIZE - done % PAGE_SIZE : count;
        if (n > count)
            n = count;
        NTSTATUS status = to_user ? KiCopyToUser(user, kernel, n) : KiCopyFromUser(kernel, user, n);
        if (!NT_SUCCESS(status))
            return status;
        done += n;
        kernel += n;
        count -= n;
    }
    return STATUS_SUCCESS;
}

/* a request with pages reads or writes one buffer made of the pages, in the order of the array. */
static NTSTATUS rw_file(BOOLEAN write, HANDLE handle, HANDLE event, PVOID apc_routine, PVOID apc_context,
                        PIO_STATUS_BLOCK iosb, PVOID buffer, ULONG length, PLARGE_INTEGER byte_offset, PULONG key,
                        const ULONG64 *pages)
{
    PFILE_OBJECT file;
    NTSTATUS status = reference_file_for(handle, write ? 0 : FILE_READ_DATA, write ? FILE_WRITE_OR_APPEND : 0, &file,
                                         write ? "NtWriteFile" : "NtReadFile", nullptr);
    if (!NT_SUCCESS(status))
        return status;
    IopCountOperation(write ? IO_COUNT_WRITE : IO_COUNT_READ, TRUE);
    IopTakeWow64Iosb(file, &apc_routine, &iosb);
    /* scatter and gather i/o is for files with no buffering that do not serve one request at a time. */
    if (pages && ((file->Flags & FO_SYNCHRONOUS_IO) || !(file->Flags & FO_NO_INTERMEDIATE_BUFFERING))) {
        ObDereferenceObject(file);
        return STATUS_INVALID_PARAMETER;
    }
    /* a request with no event of its own is waited for on the file, which is signaled again when this one is done. */
    if (!event && !(file->Flags & FO_SKIP_SET_EVENT))
        KeClearEvent(&file->Event);
    if (IopIsNamedPipe(file)) {
        status = NpfsReadWrite(file, write, event, apc_routine, apc_context, iosb, buffer, length);
        ObDereferenceObject(file);
        return status;
    }
    if (IopIsAfd(file)) {
        status = AfdReadWrite(file, write, event, apc_routine, apc_context, iosb, buffer, length);
        ObDereferenceObject(file);
        return status;
    }
    if (IopIsPad(file)) {
        status = PadReadWrite(file, write, event, apc_routine, apc_context, iosb, buffer, length);
        ObDereferenceObject(file);
        return status;
    }
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    LARGE_INTEGER offset;
    offset.QuadPart = -1;
    if (byte_offset) {
        if (mode == UserMode)
            status = KiCopyFromUser(&offset, byte_offset, sizeof(offset));
        else
            offset = *byte_offset;
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(file);
            return status;
        }
    }
    ULONG lock_key = 0;
    if (key) {
        status = mode == UserMode ? KiCopyFromUser(&lock_key, key, sizeof(lock_key)) :
                                    (lock_key = *key, STATUS_SUCCESS);
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(file);
            return status;
        }
    }
    BOOLEAN use_position = offset.QuadPart == -1 || (offset.LowPart == FILE_USE_FILE_POINTER_POSITION && offset.HighPart == -1);
    /* writes go to the end of the file when the handle only appends, or when the offset names the end. */
    BOOLEAN to_end = write && ((file->Flags & FO_APPEND_ONLY) ||
                               (byte_offset && offset.LowPart == FILE_WRITE_TO_END_OF_FILE && offset.HighPart == -1));
    /*
     * the file system finds the end of the file itself, in the same step as the write, because the size read here
     * would be out of date when another writer got in between. the others get the size now.
     */
    BOOLEAN at_end = to_end && IopIsMimeFs(file);
    lock_file(file);
    if (at_end) {
        ULONG64 size = 0;
        offset.QuadPart = FsLocksHeld(file) && NT_SUCCESS(IoQueryFileSize(file, &size)) ? (LONGLONG)size : 0;
    } else if (to_end) {
        ULONG64 size = 0;
        /* a device with no size is written at its current position. */
        offset.QuadPart = NT_SUCCESS(IoQueryFileSize(file, &size)) ? (LONGLONG)size : file->CurrentByteOffset.QuadPart;
    } else if (use_position) {
        offset = file->CurrentByteOffset;
    }

    status = FsLocksCheck(file, write, offset.QuadPart, length, lock_key);
    if (!NT_SUCCESS(status)) {
        unlock_file(file);
        IO_STATUS_BLOCK denied = {{status}, 0};
        store_iosb(iosb, &denied);
        ObDereferenceObject(file);
        return status;
    }
    ULONG done = 0;
    IO_STATUS_BLOCK io = {};
    if (!pages && IopIsLoadedDriverDevice(file)) {
        status = IopDriverReadWrite(file, write, buffer, length, offset.QuadPart, lock_key, mode, &io);
        done = (ULONG)io.Information;
    } else {
        PUCHAR bounce = nullptr;
        BOOLEAN bounce_cached = FALSE;
        ULONG bounce_size = at_end ? IO_APPEND_ATOMIC : IO_BOUNCE_SIZE;
        if (mode == UserMode && length) {
            bounce = alloc_io_bounce(length < bounce_size ? length : bounce_size,
                                     &bounce_cached);
            if (!bounce) {
                unlock_file(file);
                ObDereferenceObject(file);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
        }
        while (done < length || length == 0) {
            ULONG chunk = length - done;
            if (bounce && chunk > bounce_size)
                chunk = bounce_size;
            PVOID buf = bounce ? bounce : (PUCHAR)buffer + done;
            if (write && bounce) {
                status = copy_user(FALSE, buffer, pages, done, bounce, chunk);
                if (!NT_SUCCESS(status))
                    break;
            }
            IO_STACK_LOCATION params;
            memset(&params, 0, sizeof(params));
            params.Parameters.Read.Length = chunk;
            params.Parameters.Read.ByteOffset.QuadPart = at_end ? IO_WRITE_TO_END : offset.QuadPart + done;
            status = IopSynchronousRequest(file, write ? IRP_MJ_WRITE : IRP_MJ_READ, 0, buf, chunk, &params, &io);
            if (!NT_SUCCESS(status))
                break;
            ULONG got = (ULONG)io.Information;
            if (!write && bounce && got) {
                status = copy_user(TRUE, buffer, pages, done, bounce, got);
                if (!NT_SUCCESS(status))
                    break;
            }
            done += got;
            if (got < chunk || length == 0)
                break;
        }
        if (bounce)
            free_io_bounce(bounce, bounce_cached);
    }
    if (status == STATUS_END_OF_FILE && done)
        status = STATUS_SUCCESS;
    /* the file system leaves the position of a handle that wrote at the end where the data ended. */
    if (NT_SUCCESS(status) && !at_end && (use_position || (file->Flags & FO_SYNCHRONOUS_IO)))
        file->CurrentByteOffset.QuadPart = offset.QuadPart + done;
    unlock_file(file);
    io.Status = status;
    io.Information = done;
    store_iosb(iosb, &io);
    if (event) {
        PKEVENT ev;
        if (NT_SUCCESS(ObReferenceHandleFor(event, EVENT_MODIFY_STATE, ExEventType, mode, &ev))) {
            KeSetEvent(ev, 0, FALSE);
            ObDereferenceObject(ev);
        }
    }
    IopSignalFile(file);
    /* errors detected before the request started post nothing, like windows. */
    if (!NT_ERROR(status) || done) {
        if (apc_routine)
            IopQueueCompletionApc(PsCurrentThread(), apc_routine, apc_context, iosb);
        else
            IopPostCompletion(file, apc_context, status, done, TRUE);
    }
    ObDereferenceObject(file);
    return status;
}

NTSTATUS NTAPI NtReadFile(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context, PIO_STATUS_BLOCK iosb,
                          PVOID buffer, ULONG length, PLARGE_INTEGER offset, PULONG key)
{
    PVOID routine = (PVOID)apc;
    if (KeGetPreviousMode() == UserMode)
        IopTakeIosb32(&routine, &iosb);
    NTSTATUS status = rw_file(FALSE, handle, event, routine, apc_context, iosb, buffer, length, offset, key, nullptr);
    IopCountDone();
    return status;
}

NTSTATUS NTAPI NtWriteFile(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context, PIO_STATUS_BLOCK iosb,
                           PVOID buffer, ULONG length, PLARGE_INTEGER offset, PULONG key)
{
    PVOID routine = (PVOID)apc;
    if (KeGetPreviousMode() == UserMode)
        IopTakeIosb32(&routine, &iosb);
    NTSTATUS status = rw_file(TRUE, handle, event, routine, apc_context, iosb, buffer, length, offset, key, nullptr);
    IopCountDone();
    return status;
}

/*
 * scatter and gather i/o: the file is read or written through an array of pages that ends with an element of zero.
 * the offset is not optional and the length is whole pages of the array, as windows requires.
 */
static NTSTATUS sg_file(BOOLEAN write, HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context,
                        PIO_STATUS_BLOCK iosb, PVOID segments, ULONG length, PLARGE_INTEGER offset, PULONG key)
{
    PVOID routine = (PVOID)apc;
    if (KeGetPreviousMode() != UserMode)
        return STATUS_NOT_IMPLEMENTED;
    IopTakeIosb32(&routine, &iosb);
    if (!offset || (length & (PAGE_SIZE - 1)) || length / PAGE_SIZE > IO_MAX_SEGMENTS)
        return STATUS_INVALID_PARAMETER;
    /* a handle that is not a file is refused before the array is looked at. */
    PFILE_OBJECT probe;
    NTSTATUS status = reference_file(handle, 0, 0, &probe);
    if (!NT_SUCCESS(status))
        return status;
    ObDereferenceObject(probe);
    ULONG count = length / PAGE_SIZE;
    ULONG64 *pages = nullptr;
    if (count) {
        pages = ExAllocatePool2(POOL_FLAG_NON_PAGED, count * sizeof(ULONG64), KI_TAG('I', 'o', 'S', 'g'));
        if (!pages)
            return STATUS_INSUFFICIENT_RESOURCES;
        status = KiCopyFromUser(pages, segments, count * sizeof(ULONG64));
        for (ULONG i = 0; NT_SUCCESS(status) && i < count; i++) {
            if (!pages[i] || (pages[i] & (PAGE_SIZE - 1)))
                status = STATUS_INVALID_PARAMETER;
        }
        if (!NT_SUCCESS(status)) {
            ExFreePool(pages);
            return status;
        }
    }
    status = rw_file(write, handle, event, routine, apc_context, iosb, nullptr, length, offset, key, pages);
    IopCountDone();
    if (pages)
        ExFreePool(pages);
    return status;
}

NTSTATUS NTAPI NtReadFileScatter(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context,
                                 PIO_STATUS_BLOCK iosb, PVOID segments, ULONG length, PLARGE_INTEGER offset,
                                 PULONG key)
{
    return sg_file(FALSE, handle, event, apc, apc_context, iosb, segments, length, offset, key);
}

NTSTATUS NTAPI NtWriteFileGather(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context,
                                 PIO_STATUS_BLOCK iosb, PVOID segments, ULONG length, PLARGE_INTEGER offset,
                                 PULONG key)
{
    return sg_file(TRUE, handle, event, apc, apc_context, iosb, segments, length, offset, key);
}

NTSTATUS NTAPI ZwQueryDirectoryFile(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context,
                                    PIO_STATUS_BLOCK iosb, PVOID info, ULONG length, FILE_INFORMATION_CLASS klass,
                                    BOOLEAN single, PUNICODE_STRING pattern, BOOLEAN restart)
{
    ZW_WRAP(NtQueryDirectoryFile(handle, event, apc, apc_context, iosb, info, length, klass, single, pattern, restart));
}

NTSTATUS NTAPI ZwReadFile(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context, PIO_STATUS_BLOCK iosb,
                          PVOID buffer, ULONG length, PLARGE_INTEGER offset, PULONG key)
{
    ZW_WRAP(rw_file(FALSE, handle, event, nullptr, nullptr, iosb, buffer, length, offset, key, nullptr));
}

NTSTATUS NTAPI ZwWriteFile(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context, PIO_STATUS_BLOCK iosb,
                           PVOID buffer, ULONG length, PLARGE_INTEGER offset, PULONG key)
{
    ZW_WRAP(rw_file(TRUE, handle, event, nullptr, nullptr, iosb, buffer, length, offset, key, nullptr));
}

static NTSTATUS query_file(PFILE_OBJECT file, PVOID info, ULONG length, FILE_INFORMATION_CLASS klass, PULONG written)
{
    if (klass == FilePositionInformation) {
        if (length < sizeof(FILE_POSITION_INFORMATION))
            return STATUS_INFO_LENGTH_MISMATCH;
        ((PFILE_POSITION_INFORMATION)info)->CurrentByteOffset = file->CurrentByteOffset;
        *written = sizeof(FILE_POSITION_INFORMATION);
        return STATUS_SUCCESS;
    }
    if (klass == FileModeInformation) {
        if (length < sizeof(ULONG))
            return STATUS_INFO_LENGTH_MISMATCH;
        *(PULONG)info = (file->Flags & FO_SYNCHRONOUS_IO) ? FILE_SYNCHRONOUS_IO_NONALERT : 0;
        *written = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    /* the i/o manager answers the alignment of the device itself. */
    if (klass == 17) {
        if (length < sizeof(ULONG))
            return STATUS_INFO_LENGTH_MISMATCH;
        *(PULONG)info = file->DeviceObject ? file->DeviceObject->AlignmentRequirement : 0;
        *written = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.Parameters.QueryFile.Length = length;
    params.Parameters.QueryFile.FileInformationClass = klass;
    IO_STATUS_BLOCK io;
    NTSTATUS status = IopSynchronousRequest(file, IRP_MJ_QUERY_INFORMATION, 0, info, length, &params, &io);
    *written = (ULONG)io.Information;
    return status;
}

/* the handle's granted access with generic rights mapped to file rights. the i/o manager answers this, not drivers. */
static NTSTATUS query_access(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID info, ULONG length)
{
    PFILE_OBJECT file;
    ACCESS_MASK granted = 0;
    NTSTATUS status = ObReferenceHandle(handle, IoFileObjectTypeObject, KeGetPreviousMode(), (PVOID *)&file, &granted);
    if (!NT_SUCCESS(status))
        return status;
    ObDereferenceObject(file);
    IopCountOperation(IO_COUNT_OTHER, FALSE);
    if (granted & (GENERIC_ALL | MAXIMUM_ALLOWED))
        granted |= FILE_ALL_ACCESS;
    if (granted & GENERIC_READ)
        granted |= FILE_GENERIC_READ;
    if (granted & GENERIC_WRITE)
        granted |= FILE_GENERIC_WRITE;
    if (granted & GENERIC_EXECUTE)
        granted |= FILE_GENERIC_EXECUTE;
    granted &= ~(GENERIC_ALL | GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | MAXIMUM_ALLOWED);
    if (length < sizeof(granted))
        return STATUS_INFO_LENGTH_MISMATCH;
    status = KeGetPreviousMode() == UserMode ? KiCopyToUser(info, &granted, sizeof(granted))
                                             : (memcpy(info, &granted, sizeof(granted)), STATUS_SUCCESS);
    IO_STATUS_BLOCK io = {.Status = status, .Information = sizeof(granted)};
    store_iosb(iosb, &io);
    return status;
}

/* the attributes of a file and the state of a pipe are told to a handle that may read the attributes. */
/*
 * IopQueryOperationLength and IopQueryOperationAccess: the least length of each class and the rights it needs. a
 * class with no length is not one a program may query, and windows refuses both before the request is made.
 */
static const UCHAR g_query_length[0x54] = {
    0, 0, 0, 0, 40, 24, 8, 4, 4, 8, 0, 0, 0, 0, 8, 0,
    4, 4, 104, 0, 0, 8, 32, 8, 40, 16, 24, 0, 16, 72, 0, 0,
    56, 16, 56, 8, 0, 0, 0, 0, 0, 4, 0, 4, 20, 12, 32, 16,
    8, 8, 0, 1, 0, 2, 12, 116, 0, 0, 8, 24, 0, 0, 36, 0,
    0, 0, 0, 8, 72, 0, 96, 4, 0, 0, 4, 4, 4, 104, 0, 0,
    0, 0, 16, 0,
};
static const ACCESS_MASK g_query_access[0x54] = {
    0, 0, 0, 0, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x8,
    0, 0, 0x80, 0, 0, 0, 0, 0x80, 0x80, 0x80, 0, 0, 0, 0, 0, 0,
    0, 0, 0x80, 0x80, 0, 0, 0, 0, 0, 0x80, 0x80, 0x1, 0x1, 0x80, 0, 0x80,
    0, 0, 0, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0x80, 0x80, 0, 0x88, 0, 0, 0, 0x80, 0, 0x80, 0x80, 0, 0,
    0, 0, 0x80, 0,
};

static ACCESS_MASK query_rights(FILE_INFORMATION_CLASS klass)
{
    return (ULONG)klass < RTL_NUMBER_OF(g_query_access) ? g_query_access[klass] : 0;
}

static ACCESS_MASK set_rights(FILE_INFORMATION_CLASS klass)
{
    switch ((ULONG)klass) {
    case FileBasicInformation:
    case FilePipeInformation:
        return FILE_WRITE_ATTRIBUTES;
    case FileRenameInformation:
    case FileDispositionInformation:
    case FileDispositionInformationEx:
    case FileRenameInformationEx:
        return DELETE;
    case FileAllocationInformation:
    case FileEndOfFileInformation:
    case 39: /* FileValidDataLengthInformation. */
        return FILE_WRITE_DATA;
    default:
        return 0;
    }
}

/* IopGetFileVolumeNameInformation: the name of the file's device, as much of it as fits. */
static NTSTATUS query_volume_name(PFILE_OBJECT file, PUCHAR buf, ULONG length, ULONG *written)
{
    WCHAR name[256];
    UNICODE_STRING device = {};
    NTSTATUS status = file->DeviceObject ? ObpQueryNameString(file->DeviceObject, &device, name, RTL_NUMBER_OF(name))
                                         : STATUS_INVALID_DEVICE_REQUEST;
    if (!NT_SUCCESS(status))
        return status;
    ULONG room = length - sizeof(ULONG), copy = device.Length;
    if (room < copy)
        copy = room & ~1u;
    *(PULONG)buf = device.Length;
    memcpy(buf + sizeof(ULONG), device.Buffer, copy);
    *written = sizeof(ULONG) + copy;
    return copy < device.Length ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtQueryInformationFile(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID info, ULONG length,
                                      FILE_INFORMATION_CLASS klass)
{
    if (KeGetPreviousMode() == UserMode) {
        if ((ULONG)klass >= RTL_NUMBER_OF(g_query_length) || !g_query_length[klass])
            return STATUS_INVALID_INFO_CLASS;
        if (length < g_query_length[klass])
            return STATUS_INFO_LENGTH_MISMATCH;
    }
    if (klass == FileAccessInformation)
        return query_access(handle, iosb, info, length);
    PFILE_OBJECT file;
    NTSTATUS status = reference_file(handle, query_rights(klass), 0, &file);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, length ? length : 1, KI_TAG('I', 'o', 'Q', 'i'));
    if (!buf) {
        ObDereferenceObject(file);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    ULONG written = 0;
    status = klass == FileVolumeNameInformation ? query_volume_name(file, buf, length, &written)
                                                : query_file(file, buf, length, klass, &written);
    if (NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW) {
        if (KeGetPreviousMode() == UserMode) {
            NTSTATUS st = KiCopyToUser(info, buf, written);
            if (!NT_SUCCESS(st))
                status = st;
        } else {
            memcpy(info, buf, written);
        }
    }
    /* the basic, standard and position classes answer from the fast path windows counts nothing for. */
    if (klass != FileBasicInformation && klass != FileStandardInformation && klass != FilePositionInformation &&
        reached_driver(status))
        IopCountOperation(IO_COUNT_OTHER, TRUE);
    IO_STATUS_BLOCK io = {.Status = status, .Information = written};
    store_iosb(iosb, &io);
    ExFreePool(buf);
    ObDereferenceObject(file);
    return status;
}

NTSTATUS NTAPI ZwQueryInformationFile(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID info, ULONG length,
                                      FILE_INFORMATION_CLASS klass)
{
    ZW_WRAP(NtQueryInformationFile(handle, iosb, info, length, klass));
}

/* the information of a file object a driver holds, with no handle and no check of the rights. */
NTSTATUS NTAPI IoQueryFileInformation(PFILE_OBJECT file, FILE_INFORMATION_CLASS klass, ULONG length, PVOID info,
                                      PULONG returned)
{
    ULONG written = 0;
    NTSTATUS status = klass == FileVolumeNameInformation ? query_volume_name(file, info, length, &written)
                                                         : query_file(file, info, length, klass, &written);
    *returned = written;
    return status;
}

NTSTATUS NTAPI ZwFlushBuffersFile(HANDLE handle, PIO_STATUS_BLOCK iosb)
{
    ZW_WRAP(NtFlushBuffersFile(handle, iosb));
}

/*
 * IoCreateFile with the context of a driver that opens below a filter. the device hint and the extra create
 * parameters are for filter stacks, which mime's file systems do not have, so the open is the plain one.
 */
NTSTATUS NTAPI IoCreateFileEx(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                              PLARGE_INTEGER allocation, ULONG file_attributes, ULONG share, ULONG disposition,
                              ULONG options, PVOID ea, ULONG ea_length, ULONG create_file_type, PVOID parameters,
                              ULONG flags, PVOID driver_context)
{
    (void)driver_context;
    return IoCreateFile(handle, access, attributes, iosb, allocation, file_attributes, share, disposition, options, ea,
                        ea_length, create_file_type, parameters, flags | IO_NO_PARAMETER_CHECKING_);
}

/*
 * a name that is replaced goes as a file deleted does: the program needs the right to delete it, or to delete the
 * entries of its directory. a name that is not there is nothing to replace.
 */
static NTSTATUS check_replaced_name(HANDLE root, PWCHAR name, ULONG bytes)
{
    UNICODE_STRING target = {(USHORT)bytes, (USHORT)bytes, name};
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &target, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, root, nullptr);
    HANDLE h;
    IO_STATUS_BLOCK io;
    PKTHREAD t = KiCurrentThread();
    KPROCESSOR_MODE old = t->PreviousMode;
    t->PreviousMode = KernelMode;
    NTSTATUS status = IopCreateFileChecked(&h, DELETE | SYNCHRONIZE, &oa, &io,
                                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                                           FILE_SYNCHRONOUS_IO_NONALERT);
    t->PreviousMode = old;
    if (NT_SUCCESS(status)) {
        ObCloseHandle(h, KernelMode);
        return STATUS_SUCCESS;
    }
    return status == STATUS_ACCESS_DENIED ? status : STATUS_SUCCESS;
}

static BOOLEAN is_disk_rename_or_link(PFILE_OBJECT file,
                                      FILE_INFORMATION_CLASS klass)
{
  if (klass != FileRenameInformation && klass != FileRenameInformationEx &&
      klass != FileLinkInformation && klass != FileLinkInformationEx) {
    return FALSE;
  }

  PDEVICE_OBJECT fs = IoGetBaseFileSystemDeviceObject(file);
  return fs && fs->DeviceType == FILE_DEVICE_DISK_FILE_SYSTEM;
}

/*
 * rename and link give the file system the directory the new name goes in, opened here, and the name in it. a name
 * that starts with a backslash is a full path, one given with a root directory is relative to that directory, and
 * one that is neither is a name in the file's own directory, which the file system finds itself. a link is made as the
 * program that asked, so the directory must allow it to add a file; the kernel's own renames are not held to that.
 */
static NTSTATUS retarget_file(PFILE_OBJECT file, PUCHAR buf, ULONG length, FILE_INFORMATION_CLASS klass,
                              ACCESS_MASK granted)
{
    const ULONG name_offset = 20;
    BOOLEAN link = klass == FileLinkInformation || klass == FileLinkInformationEx;
    BOOLEAN user = KeGetPreviousMode() == UserMode;
    if (length < name_offset || (user && length < 24))
        return STATUS_INFO_LENGTH_MISMATCH;
    ULONG name_length = *(PULONG)(buf + 16);
    if (!name_length || (name_length & 1) || name_length > length - name_offset)
        return STATUS_INVALID_PARAMETER;
    HANDLE root = *(HANDLE *)(buf + 8);
    BOOLEAN ex = klass == FileRenameInformationEx || klass == FileLinkInformationEx;
    BOOLEAN replace = ex ? (*(PULONG)buf & 1) != 0 : buf[0] != 0;
    PWCHAR name = (PWCHAR)(buf + name_offset);
    ULONG chars = name_length / sizeof(WCHAR), slash = chars;
    while (slash && name[slash - 1] != '\\')
        slash--;
    /* a name that ends in a backslash has no last part. */
    if (slash == chars)
        return STATUS_OBJECT_NAME_INVALID;

    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.Parameters.SetFile.Length = length;
    params.Parameters.SetFile.FileInformationClass = klass;
    params.Parameters.SetFile.ReplaceIfExists = replace;
    /* a program that opened the file without the right to write its attributes is held to the descriptor for a link. */
    if (link && user && !(granted & FILE_WRITE_ATTRIBUTES))
        params.Flags |= SL_LINK_CHECK_SOURCE;
    IO_STATUS_BLOCK ignored = {};
    if (!root && name[0] != '\\') {
        /* a name of the file's own directory has no directory part. */
        if (slash)
            return STATUS_OBJECT_NAME_INVALID;
        return IopSynchronousRequest(file, IRP_MJ_SET_INFORMATION, 0, buf, length, &params, &ignored);
    }

    PFILE_OBJECT directory = nullptr;
    HANDLE h = nullptr;
    NTSTATUS status;
    if (root && slash <= 1) {
        /* the leaf is a name in the root directory itself. */
        status = ObReferenceHandle(root, IoFileObjectTypeObject, KeGetPreviousMode(), (PVOID *)&directory, nullptr);
    } else {
        if (!root && slash < 2)
            return STATUS_OBJECT_NAME_INVALID;
        /* The last separator distinguishes the root from the volume. */
        USHORT parent_bytes = (USHORT)(slash * sizeof(WCHAR));
        UNICODE_STRING parent = {parent_bytes, parent_bytes, name};
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa, &parent, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, root, nullptr);
        IO_STATUS_BLOCK io;
        PKTHREAD t = KiCurrentThread();
        KPROCESSOR_MODE old = t->PreviousMode;
        t->PreviousMode = KernelMode;
        if (link)
            status = IopCreateFileChecked(&h, FILE_ADD_FILE | SYNCHRONIZE, &oa, &io,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                                          FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
        else
            status = IopCreateFile(&h, FILE_TRAVERSE | SYNCHRONIZE, &oa, &io, 0,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                                   FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, KernelMode);
        t->PreviousMode = old;
        if (!NT_SUCCESS(status))
            return status == STATUS_OBJECT_NAME_NOT_FOUND ? STATUS_OBJECT_PATH_NOT_FOUND : status;
        status = ObReferenceHandle(h, IoFileObjectTypeObject, KernelMode, (PVOID *)&directory, nullptr);
    }
    if (NT_SUCCESS(status)) {
        if (IoGetBaseFileSystemDeviceObject(directory) !=
            IoGetBaseFileSystemDeviceObject(file)) {
            status = STATUS_NOT_SAME_DEVICE;
        } else if (link && user && replace && !NT_SUCCESS(status = check_replaced_name(root, name, name_length))) {
            /* the program may not delete what the link would replace. */
        } else {
            params.Parameters.SetFile.FileObject = directory;
            status = IopSynchronousRequest(file, IRP_MJ_SET_INFORMATION, 0, buf, length, &params, &ignored);
        }
        ObDereferenceObject(directory);
    }
    if (h)
        ObCloseHandle(h, KernelMode);
    return status;
}

/* renames an open file to a full path for the kernel, replacing an existing file when asked. */
NTSTATUS IoRenameFileObject(PFILE_OBJECT file, PCWSTR new_name, BOOLEAN replace)
{
    ULONG name_length = (ULONG)wcslen(new_name) * sizeof(WCHAR), size = 20 + name_length;
    PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, KI_TAG('I', 'o', 'R', 'n'));
    if (!buf)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(buf, 0, 20);
    buf[0] = replace;
    *(PULONG)(buf + 16) = name_length;
    memcpy(buf + 20, new_name, name_length);
    NTSTATUS status = retarget_file(file, buf, size, FileRenameInformation, 0);
    ExFreePool(buf);
    return status;
}

NTSTATUS NTAPI NtSetInformationFile(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID info, ULONG length,
                                    FILE_INFORMATION_CLASS klass)
{
    PFILE_OBJECT file;
    ACCESS_MASK granted = 0;
    NTSTATUS status = ObReferenceHandle(handle, IoFileObjectTypeObject, KeGetPreviousMode(), (PVOID *)&file, &granted);
    if (!NT_SUCCESS(status))
        return status;
    if (!ObHandleGrants(file, granted, set_rights(klass), KeGetPreviousMode())) {
        ObDereferenceObject(file);
        return STATUS_ACCESS_DENIED;
    }
    PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, length ? length : 1, KI_TAG('I', 'o', 'S', 'i'));
    if (!buf) {
        ObDereferenceObject(file);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (KeGetPreviousMode() == UserMode)
        status = KiCopyFromUser(buf, info, length);
    else
        memcpy(buf, info, length);
    IO_STATUS_BLOCK io = {};
    if (NT_SUCCESS(status)) {
        if (klass == FilePositionInformation && length >= sizeof(FILE_POSITION_INFORMATION)) {
            file->CurrentByteOffset = ((PFILE_POSITION_INFORMATION)buf)->CurrentByteOffset;
            /* the i/o manager sets the position itself: windows adds the length to the other bytes and no operation. */
            IopCountBytes(PsCurrentProcess(), IO_COUNT_OTHER + 1, STATUS_SUCCESS, length);
        } else if (klass == FileModeInformation) {
            /* the i/o manager keeps the mode: a synchronous handle stays synchronous and the others stay not. */
            ULONG mode = length >= sizeof(ULONG) ? *(PULONG)buf : 0;
            BOOLEAN sync = (file->Flags & FO_SYNCHRONOUS_IO) != 0;
            if (length < sizeof(ULONG))
                status = STATUS_INFO_LENGTH_MISMATCH;
            else if ((mode & ~(FILE_WRITE_THROUGH | FILE_SEQUENTIAL_ONLY | FILE_SYNCHRONOUS_IO_ALERT |
                               FILE_SYNCHRONOUS_IO_NONALERT)) ||
                     sync != ((mode & (FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT)) != 0) ||
                     (mode & FILE_SYNCHRONOUS_IO_ALERT && mode & FILE_SYNCHRONOUS_IO_NONALERT))
                status = STATUS_INVALID_PARAMETER;
            else if (sync)
                file->Flags = (file->Flags & ~FO_ALERTABLE_IO) | (mode & FILE_SYNCHRONOUS_IO_ALERT ? FO_ALERTABLE_IO : 0);
        } else if (klass == FileIoCompletionNotificationInformation) {
            /* like windows, modes can only be added. */
            ULONG flags = length >= sizeof(ULONG) ? *(PULONG)buf : 0;
            if (length < sizeof(ULONG))
                status = STATUS_INFO_LENGTH_MISMATCH;
            else if (flags & ~7u)
                status = STATUS_INVALID_PARAMETER;
            else
                file->Flags |= (flags & 1 ? FO_SKIP_COMPLETION_PORT : 0) | (flags & 2 ? FO_SKIP_SET_EVENT : 0);
        } else if (klass == FileCompletionInformation) {
            /* port and key, handled by the i/o manager itself. */
            status = length >= 2 * sizeof(PVOID) ? IopSetCompletion(file, ((HANDLE *)buf)[0], ((PVOID *)buf)[1])
                                                 : STATUS_INFO_LENGTH_MISMATCH;
        }
        else if (is_disk_rename_or_link(file, klass)) {
          status = retarget_file(file, buf, length, klass, granted);
        }
        else {
            IO_STACK_LOCATION params;
            memset(&params, 0, sizeof(params));
            params.Parameters.SetFile.Length = length;
            params.Parameters.SetFile.FileInformationClass = klass;
            status = IopSynchronousRequest(file, IRP_MJ_SET_INFORMATION, 0, buf, length, &params, &io);
        }
    }
    if (klass != FilePositionInformation && reached_driver(status))
        IopCountOperation(IO_COUNT_OTHER, TRUE);
    io.Status = status;
    store_iosb(iosb, &io);
    ExFreePool(buf);
    ObDereferenceObject(file);
    return status;
}

/*
 * the information of a file object a driver holds set from the kernel, the information its own. the classes that
 * bypass the access check are the plain ones here, where a kernel caller is not checked anyway.
 */
NTSTATUS NTAPI IoSetInformation(PFILE_OBJECT file, FILE_INFORMATION_CLASS klass, ULONG length, PVOID info)
{
    switch ((ULONG)klass) {
    case 56: /* FileRenameInformationBypassAccessCheck. */
        klass = FileRenameInformation;
        break;
    case 57: /* FileLinkInformationBypassAccessCheck. */
        klass = FileLinkInformation;
        break;
    case 66: /* FileRenameInformationExBypassAccessCheck. */
        klass = FileRenameInformationEx;
        break;
    case 73: /* FileLinkInformationExBypassAccessCheck. */
        klass = FileLinkInformationEx;
        break;
    case FileCaseSensitiveInformationForceAccessCheck:
        klass = FileCaseSensitiveInformation;
        break;
    default:
        break;
    }
    if (klass == FileModeInformation) {
        if (length < sizeof(ULONG))
            return STATUS_INFO_LENGTH_MISMATCH;
        ULONG mode = *(PULONG)info;
        /* FO_WRITE_THROUGH and FO_SEQUENTIAL_ONLY follow the mode; the alert bit only with write through, as windows has it. */
        if (!(file->Flags & FO_NO_INTERMEDIATE_BUFFERING))
            file->Flags = mode & FILE_WRITE_THROUGH ? file->Flags | 0x10 : file->Flags & ~0x10u;
        file->Flags = mode & FILE_SEQUENTIAL_ONLY ? file->Flags | 0x20 : file->Flags & ~0x20u;
        if (mode & FILE_WRITE_THROUGH)
            file->Flags = mode & FILE_SYNCHRONOUS_IO_ALERT ? file->Flags | FO_ALERTABLE_IO : file->Flags & ~FO_ALERTABLE_IO;
        return STATUS_SUCCESS;
    }
    if (is_disk_rename_or_link(file, klass)) {
      return retarget_file(file, info, length, klass, ~(ACCESS_MASK)0);
    }

    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.Parameters.SetFile.Length = length;
    params.Parameters.SetFile.FileInformationClass = klass;
    IO_STATUS_BLOCK io = {};
    return IopSynchronousRequest(file, IRP_MJ_SET_INFORMATION, 0, info, length, &params, &io);
}

/* opens the named file just long enough to ask its file system. */
static NTSTATUS query_by_name(POBJECT_ATTRIBUTES attributes, PVOID info, ULONG length, FILE_INFORMATION_CLASS klass)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = ObCaptureObjectAttributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    HANDLE h;
    IO_STATUS_BLOCK io;
    PKTHREAD t = KiCurrentThread();
    KPROCESSOR_MODE old = t->PreviousMode;
    oa.Attributes |= OBJ_KERNEL_HANDLE;
    /* the open runs as kernel mode and would read a caller's descriptor as kernel memory, and nothing is created anyway. */
    oa.SecurityDescriptor = nullptr;
    oa.SecurityQualityOfService = nullptr;
    t->PreviousMode = KernelMode;
    /* a name only queried is not opened on the host, the open returns the attributes. */
    status = IopCreateFileEx(&h, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &oa, &io, 0,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                             FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT | FILE_OPEN_FOR_BACKUP_INTENT, KernelMode, TRUE);
    /* the program of a feature on demand or an assembly of one, which a search looks at before anything opens it. */
    if ((status == STATUS_OBJECT_NAME_NOT_FOUND || status == STATUS_OBJECT_PATH_NOT_FOUND) && old == UserMode &&
        !oa.RootDirectory) {
        t->PreviousMode = old;
        BOOLEAN arrived = ExFeatureFileFault(oa.ObjectName, TRUE);
        t->PreviousMode = KernelMode;
        if (arrived)
            status = IopCreateFileEx(&h, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &oa, &io, 0,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                                     FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_REPARSE_POINT | FILE_OPEN_FOR_BACKUP_INTENT,
                                     KernelMode, TRUE);
    }
    if (NT_SUCCESS(status)) {
        PFILE_OBJECT file;
        status = ObReferenceHandle(h, IoFileObjectTypeObject, KernelMode, (PVOID *)&file, nullptr);
        if (NT_SUCCESS(status)) {
            ULONG written;
            status = query_file(file, info, length, klass, &written);
            ObDereferenceObject(file);
        }
        ObCloseHandle(h, KernelMode);
    }
    t->PreviousMode = old;
    KiFreeCapturedString(&name);
    return status;
}

NTSTATUS NTAPI NtQueryAttributesFile(POBJECT_ATTRIBUTES attributes, PFILE_BASIC_INFORMATION info)
{
    FILE_BASIC_INFORMATION basic;
    NTSTATUS status = query_by_name(attributes, &basic, sizeof(basic), FileBasicInformation);
    if (NT_SUCCESS(status))
        status = KeGetPreviousMode() == UserMode ? KiCopyToUser(info, &basic, sizeof(basic))
                                                 : (memcpy(info, &basic, sizeof(basic)), STATUS_SUCCESS);
    return status;
}

NTSTATUS NTAPI NtQueryFullAttributesFile(POBJECT_ATTRIBUTES attributes, PFILE_NETWORK_OPEN_INFORMATION info)
{
    FILE_NETWORK_OPEN_INFORMATION net;
    NTSTATUS status = query_by_name(attributes, &net, sizeof(net), FileNetworkOpenInformation);
    if (NT_SUCCESS(status))
        status = KeGetPreviousMode() == UserMode ? KiCopyToUser(info, &net, sizeof(net))
                                                 : (memcpy(info, &net, sizeof(net)), STATUS_SUCCESS);
    return status;
}

NTSTATUS NTAPI NtQueryDirectoryFile(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context,
                                    PIO_STATUS_BLOCK iosb, PVOID info, ULONG length, FILE_INFORMATION_CLASS klass,
                                    BOOLEAN single, PUNICODE_STRING pattern, BOOLEAN restart)
{
    PFILE_OBJECT file;
    NTSTATUS status = reference_file(handle, FILE_LIST_DIRECTORY, 0, &file);
    if (!NT_SUCCESS(status))
        return status;
    UNICODE_STRING pat = {};
    if (pattern) {
        status = KiCaptureUnicodeString(&pat, pattern);
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(file);
            return status;
        }
    }
    PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, length ? length : 1, KI_TAG('I', 'o', 'Q', 'd'));
    if (!buf) {
        KiFreeCapturedString(&pat);
        ObDereferenceObject(file);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.Flags = (single ? SL_RETURN_SINGLE_ENTRY : 0) | (restart ? SL_RESTART_SCAN : 0);
    params.Parameters.QueryDirectory.Length = length;
    params.Parameters.QueryDirectory.FileName = pattern ? &pat : nullptr;
    params.Parameters.QueryDirectory.FileInformationClass = klass;
    IO_STATUS_BLOCK io;
    lock_file(file);
    status = IopSynchronousRequest(file, IRP_MJ_DIRECTORY_CONTROL, IRP_MN_QUERY_DIRECTORY, buf, length, &params, &io);
    unlock_file(file);
    if (status == STATUS_NO_SUCH_FILE && KeGetPreviousMode() == UserMode && pattern &&
        ExFeatureDirectoryFault(file, &pat)) {
        params.Flags |= SL_RESTART_SCAN;
        lock_file(file);
        status = IopSynchronousRequest(file, IRP_MJ_DIRECTORY_CONTROL, IRP_MN_QUERY_DIRECTORY, buf, length, &params, &io);
        unlock_file(file);
    }
    if (NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW) {
        NTSTATUS st = KeGetPreviousMode() == UserMode ? KiCopyToUser(info, buf, (ULONG)io.Information)
                                                      : (memcpy(info, buf, io.Information), STATUS_SUCCESS);
        if (!NT_SUCCESS(st))
            status = st;
    }
    IopCountOperation(IO_COUNT_OTHER, TRUE);
    io.Status = status;
    store_iosb(iosb, &io);
    ExFreePool(buf);
    KiFreeCapturedString(&pat);
    ObDereferenceObject(file);
    return status;
}

NTSTATUS NTAPI NtQueryDirectoryFileEx(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context,
                                      PIO_STATUS_BLOCK iosb, PVOID info, ULONG length, FILE_INFORMATION_CLASS klass,
                                      ULONG flags, PUNICODE_STRING pattern)
{
    return NtQueryDirectoryFile(handle, event, apc, apc_context, iosb, info, length, klass, (flags & 2) != 0,
                                pattern, (flags & 1) != 0);
}

NTSTATUS NTAPI NtQueryVolumeInformationFile(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID info, ULONG length,
                                            FS_INFORMATION_CLASS klass)
{
    PFILE_OBJECT file;
    NTSTATUS status = reference_file(handle, 0, 0, &file);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, length ? length : 1, KI_TAG('I', 'o', 'Q', 'v'));
    if (!buf) {
        ObDereferenceObject(file);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.Parameters.QueryVolume.Length = length;
    params.Parameters.QueryVolume.FsInformationClass = klass;
    IO_STATUS_BLOCK io;
    status = IopSynchronousRequest(file, IRP_MJ_QUERY_VOLUME_INFORMATION, 0, buf, length, &params, &io);
    /* the device's type and characteristics, for drivers that leave the question to the i/o manager. */
    if (status == STATUS_INVALID_DEVICE_REQUEST && klass == FileFsDeviceInformation && file->DeviceObject) {
        FILE_FS_DEVICE_INFORMATION d = {file->DeviceObject->DeviceType, file->DeviceObject->Characteristics};
        status = length < sizeof(d) ? STATUS_INFO_LENGTH_MISMATCH : STATUS_SUCCESS;
        if (NT_SUCCESS(status)) {
            memcpy(buf, &d, sizeof(d));
            io.Information = sizeof(d);
        }
    }
    if (NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW)
        KiCopyToUser(info, buf, (ULONG)io.Information);
    /* the device class is the i/o manager's own answer, which windows does not count. */
    if (klass != FileFsDeviceInformation && reached_driver(status))
        IopCountOperation(IO_COUNT_OTHER, TRUE);
    io.Status = status;
    store_iosb(iosb, &io);
    ExFreePool(buf);
    ObDereferenceObject(file);
    return status;
}

NTSTATUS NTAPI NtSetVolumeInformationFile(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID info, ULONG length,
                                          FS_INFORMATION_CLASS klass)
{
    PFILE_OBJECT file;
    NTSTATUS status = reference_file(handle, 0, 0, &file);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, length ? length : 1, KI_TAG('I', 'o', 'S', 'v'));
    if (!buf) {
        ObDereferenceObject(file);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (KeGetPreviousMode() == UserMode)
        status = KiCopyFromUser(buf, info, length);
    else
        memcpy(buf, info, length);
    IO_STATUS_BLOCK io = {};
    if (NT_SUCCESS(status)) {
        IO_STACK_LOCATION params;
        memset(&params, 0, sizeof(params));
        params.Parameters.QueryVolume.Length = length;
        params.Parameters.QueryVolume.FsInformationClass = klass;
        status = IopSynchronousRequest(file, IRP_MJ_SET_VOLUME_INFORMATION, 0, buf, length, &params, &io);
    }
    if (reached_driver(status))
        IopCountOperation(IO_COUNT_OTHER, TRUE);
    io.Status = status;
    store_iosb(iosb, &io);
    ExFreePool(buf);
    ObDereferenceObject(file);
    return status;
}

NTSTATUS NTAPI NtFlushBuffersFile(HANDLE handle, PIO_STATUS_BLOCK iosb)
{
    PFILE_OBJECT file;
    NTSTATUS status = reference_file(handle, 0, FILE_WRITE_OR_APPEND, &file);
    if (!NT_SUCCESS(status))
        return status;
    IO_STATUS_BLOCK io = {};
    IopCountOperation(IO_COUNT_OTHER, FALSE);
    status = IopSynchronousRequest(file, IRP_MJ_FLUSH_BUFFERS, 0, nullptr, 0, nullptr, &io);
    ObDereferenceObject(file);
    io.Status = status;
    NTSTATUS stored = store_iosb(iosb, &io);
    return NT_SUCCESS(status) ? stored : status;
}

/* the flags choose the data or the metadata too, and the file systems of the machine flush a file whole either way. */
NTSTATUS NTAPI NtFlushBuffersFileEx(HANDLE handle, ULONG flags, PVOID parameters, ULONG length, PIO_STATUS_BLOCK iosb)
{
    if (flags & ~0x7u || (!parameters && length) || (parameters && !length))
        return STATUS_INVALID_PARAMETER;
    return NtFlushBuffersFile(handle, iosb);
}

/* a device or file system control with buffered input and output, completed before it returns. */
static NTSTATUS buffered_control(PFILE_OBJECT file, ACCESS_MASK rights, UCHAR major, HANDLE event, PVOID apc,
                                 PVOID apc_context, PIO_STATUS_BLOCK iosb, ULONG code, PVOID input, ULONG in_len,
                                 PVOID output, ULONG out_len)
{
    NTSTATUS status = STATUS_SUCCESS;
    IO_STATUS_BLOCK io = {};
    PUCHAR buf = nullptr;
    ULONG size = in_len > out_len ? in_len : out_len;
    if (IopIsLoadedDriverDevice(file)) {
        BOOLEAN async = !(file->Flags & FO_SYNCHRONOUS_IO);
        status = IopDriverControl(file, major, code, input, in_len, output, out_len, KeGetPreviousMode(), rights,
                                  &io, async, event, apc, apc_context, iosb);
        /* an overlapped handle has its completion signaled by the driver's own apc. */
        if (async && status == STATUS_PENDING)
            return STATUS_PENDING;
    } else {
        buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, size ? size : 1, KI_TAG('I', 'o', 'C', 't'));
        if (!buf)
            return STATUS_INSUFFICIENT_RESOURCES;
        if (in_len)
            status = KiCopyFromUser(buf, input, in_len);
    }
    if (buf && NT_SUCCESS(status)) {
        IO_STACK_LOCATION params;
        memset(&params, 0, sizeof(params));
        params.Parameters.DeviceIoControl.IoControlCode = code;
        params.Parameters.DeviceIoControl.InputBufferLength = in_len;
        params.Parameters.DeviceIoControl.OutputBufferLength = out_len;
        status = IopSynchronousRequestMode(file, major, 0, buf, size, &params,
                                           KeGetPreviousMode(), &io);
        /* an overflow is a partial answer, copied like a whole one. */
        if ((NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW) && out_len && io.Information)
            KiCopyToUser(output, buf, (ULONG)(io.Information < out_len ? io.Information : out_len));
    }
    if (buf)
        io.Status = status;
    store_iosb(iosb, &io);
    if (event) {
        PKEVENT ev;
        if (NT_SUCCESS(ObReferenceHandleFor(event, EVENT_MODIFY_STATE, ExEventType, KeGetPreviousMode(), &ev))) {
            KeSetEvent(ev, 0, FALSE);
            ObDereferenceObject(ev);
        }
    }
    if (!NT_ERROR(io.Status))
        IopPostCompletion(file, apc_context, io.Status, io.Information, TRUE);
    if (buf)
        ExFreePool(buf);
    return status;
}

NTSTATUS NTAPI NtDeviceIoControlFile(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context,
                                     PIO_STATUS_BLOCK iosb, ULONG code, PVOID input, ULONG in_len, PVOID output,
                                     ULONG out_len)
{
    PFILE_OBJECT file;
    ACCESS_MASK rights = 0;
    NTSTATUS status = reference_file_for(handle, control_rights(code), 0, &file, __func__, &rights);
    if (!NT_SUCCESS(status))
        return status;
    IopCountOperation(IO_COUNT_OTHER, TRUE);
    PVOID routine = (PVOID)apc;
    if (KeGetPreviousMode() == UserMode)
        IopTakeIosb32(&routine, &iosb);
    IopTakeWow64Iosb(file, &routine, &iosb);
    /* sockets and game controllers read the caller's buffers themselves and may stay pending. */
    if (IopIsAfd(file))
        status = AfdDeviceControl(file, event, routine, apc_context, iosb, code, input, in_len, output, out_len);
    else if (IopIsHttp(file))
        status = HttpDeviceControl(file, event, routine, apc_context, iosb, code, input, in_len, output, out_len);
    else if (IopIsPad(file))
        status = PadDeviceControl(file, event, routine, apc_context, iosb, code, input, in_len, output, out_len);
    else if (IopIsNsi(file))
        status = NsiDeviceControl(file, event, routine, apc_context, iosb, code, input, in_len, output, out_len);
    else if (IopIsNetbt(file))
        status = NetbtDeviceControl(file, event, routine, apc_context, iosb, code, input, in_len, output, out_len);
    else
        status = buffered_control(file, rights, IRP_MJ_DEVICE_CONTROL, event, routine, apc_context, iosb, code, input,
                                  in_len, output, out_len);
    IopCountDone();
    ObDereferenceObject(file);
    return status;
}

NTSTATUS NTAPI NtFsControlFile(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context,
                               PIO_STATUS_BLOCK iosb, ULONG code, PVOID input, ULONG in_len, PVOID output,
                               ULONG out_len)
{
    PFILE_OBJECT file;
    ACCESS_MASK rights = 0;
    NTSTATUS status = reference_file_for(handle, control_rights(code), 0, &file, __func__, &rights);
    if (!NT_SUCCESS(status))
        return status;
    IopCountOperation(IO_COUNT_OTHER, TRUE);
    PVOID routine = (PVOID)apc;
    if (KeGetPreviousMode() == UserMode)
        IopTakeIosb32(&routine, &iosb);
    IopTakeWow64Iosb(file, &routine, &iosb);
    if (IopIsNamedPipe(file))
        status = NpfsFsControl(file, event, routine, apc_context, iosb, code, input, in_len, output, out_len);
    else
        status = buffered_control(file, rights, IRP_MJ_FILE_SYSTEM_CONTROL, event, routine, apc_context, iosb, code,
                                  input, in_len, output, out_len);
    IopCountDone();
    ObDereferenceObject(file);
    return status;
}

/* only named pipes and sockets have requests that stay pending; everything else completed already. */
NTSTATUS NTAPI NtCancelIoFile(HANDLE handle, PIO_STATUS_BLOCK iosb)
{
    PFILE_OBJECT file;
    NTSTATUS status = reference_file(handle, 0, 0, &file);
    if (!NT_SUCCESS(status))
        return status;
    IopCountOperation(IO_COUNT_OTHER, FALSE);
    if (IopIsNamedPipe(file))
        NpfsCancel(file, PsCurrentProcess(), FALSE, nullptr);
    else if (IopIsAfd(file))
        AfdCancel(file, PsCurrentThread(), nullptr);
    else if (IopIsHttp(file))
        HttpCancel(file, PsCurrentThread(), nullptr);
    else if (IopIsPad(file))
        PadCancel(file, PsCurrentThread(), nullptr);
    else if (IopIsNsi(file))
        NsiCancel(file, PsCurrentThread(), nullptr);
    else if (IopIsMimeFs(file)) {
        FsNotifyCancel(file, PsCurrentThread(), nullptr);
        FsLocksCancel(file, PsCurrentThread(), nullptr);
    }
    ObDereferenceObject(file);
    IO_STATUS_BLOCK io = {};
    store_iosb(iosb, &io);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtCancelIoFileEx(HANDLE handle, PIO_STATUS_BLOCK request, PIO_STATUS_BLOCK iosb)
{
    PFILE_OBJECT file;
    NTSTATUS status = reference_file(handle, 0, 0, &file);
    if (!NT_SUCCESS(status))
        return status;
    IopCountOperation(IO_COUNT_OTHER, FALSE);
    /* the request is identified by its i/o status block, the start of its OVERLAPPED. */
    if (IopIsNamedPipe(file))
        status = NpfsCancel(file, PsCurrentProcess(), request != nullptr, request);
    else if (IopIsAfd(file))
        status = AfdCancel(file, nullptr, request);
    else if (IopIsHttp(file))
        status = HttpCancel(file, nullptr, request);
    else if (IopIsPad(file))
        status = PadCancel(file, nullptr, request);
    else if (IopIsNsi(file))
        status = NsiCancel(file, nullptr, request);
    else if (IopIsMimeFs(file)) {
        status = FsNotifyCancel(file, nullptr, request);
        NTSTATUS locks = FsLocksCancel(file, nullptr, request);
        if (NT_SUCCESS(locks))
            status = locks;
    }
    else
        status = STATUS_NOT_FOUND;
    ObDereferenceObject(file);
    IO_STATUS_BLOCK io = {{status}, 0};
    store_iosb(iosb, &io);
    return status;
}

/*
 * mime keeps no list of the synchronous requests a thread is blocked in: the sockets, pipes and files it waits on
 * are all asynchronous below the call, which windows does not cancel here either. what is left is the answer of a
 * thread with nothing to cancel, STATUS_NOT_FOUND, measured on windows 11 for a thread waiting in select.
 */
NTSTATUS NTAPI NtCancelSynchronousIoFile(HANDLE thread_handle, PIO_STATUS_BLOCK request, PIO_STATUS_BLOCK iosb)
{
    PETHREAD thread;
    NTSTATUS status = PsReferenceThreadHandle(thread_handle, THREAD_TERMINATE, &thread);
    if (!NT_SUCCESS(status))
        return status;
    ObDereferenceObject(thread);
    (void)request;
    IO_STATUS_BLOCK io = {{STATUS_NOT_FOUND}, 0};
    store_iosb(iosb, &io);
    return STATUS_NOT_FOUND;
}

#define COPY_CHUNK_BUFFER (64 * 1024)

/*
 * the copy of a range of one file into another that kernelbase's CopyFile makes since windows 11 24h2: the bytes from
 * the source offset to the destination offset, as reads and writes of the two files, done before it returns. a source
 * that ends before the range answers what it had, and a range past its end the end of file.
 */
NTSTATUS NTAPI NtCopyFileChunk(HANDLE source, HANDLE dest, HANDLE event, PIO_STATUS_BLOCK iosb, ULONG length,
                               PLARGE_INTEGER source_offset, PLARGE_INTEGER dest_offset, PULONG source_key,
                               PULONG dest_key, ULONG flags)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    if (flags || !source_offset || !dest_offset)
        return STATUS_INVALID_PARAMETER;
    LARGE_INTEGER from, to;
    NTSTATUS status = mode == UserMode ? KiCopyFromUser(&from, source_offset, sizeof(from))
                                       : (from = *source_offset, STATUS_SUCCESS);
    if (NT_SUCCESS(status))
        status = mode == UserMode ? KiCopyFromUser(&to, dest_offset, sizeof(to)) : (to = *dest_offset, STATUS_SUCCESS);
    if (!NT_SUCCESS(status))
        return status;
    if (from.QuadPart < 0 || to.QuadPart < 0)
        return STATUS_INVALID_PARAMETER;
    PFILE_OBJECT in, out;
    status = ObReferenceHandleFor(source, FILE_READ_DATA, IoFileObjectTypeObject, mode, &in);
    if (!NT_SUCCESS(status))
        return status;
    status = ObReferenceHandleFor(dest, FILE_WRITE_DATA, IoFileObjectTypeObject, mode, &out);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(in);
        return status;
    }
    PUCHAR buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, COPY_CHUNK_BUFFER, KI_TAG('I', 'o', 'C', 'c'));
    ULONG done = 0;
    if (!buffer)
        status = STATUS_INSUFFICIENT_RESOURCES;
    while (NT_SUCCESS(status) && done < length) {
        ULONG want = length - done < COPY_CHUNK_BUFFER ? length - done : COPY_CHUNK_BUFFER, got = 0, put = 0;
        status = IoReadFileObject(in, buffer, want, (ULONG64)from.QuadPart + done, &got);
        if (status == STATUS_END_OF_FILE) {
            status = done ? STATUS_SUCCESS : STATUS_END_OF_FILE;
            break;
        }
        if (!NT_SUCCESS(status) || !got)
            break;
        status = IoWriteFileObject(out, buffer, got, (ULONG64)to.QuadPart + done, &put);
        done += put;
        if (NT_SUCCESS(status) && put < got)
            status = STATUS_DISK_FULL;
        if (got < want)
            break;
    }
    if (buffer)
        ExFreePool(buffer);
    ObDereferenceObject(out);
    ObDereferenceObject(in);
    IO_STATUS_BLOCK io = {.Status = status, .Information = done};
    store_iosb(iosb, &io);
    if (event) {
        PKEVENT ev;
        if (NT_SUCCESS(ObReferenceHandleFor(event, EVENT_MODIFY_STATE, ExEventType, mode, &ev))) {
            KeSetEvent(ev, 0, FALSE);
            ObDereferenceObject(ev);
        }
    }
    return status;
}

/*
 * the extended attributes of a file from its file system, the list of names asked copied in and the entries copied
 * out, with the restart, single entry and index of the scan in the flags of the request.
 */
NTSTATUS NTAPI NtQueryEaFile(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID buffer, ULONG length, BOOLEAN single,
                             PVOID ea_list, ULONG ea_list_length, PULONG ea_index, BOOLEAN restart)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    PFILE_OBJECT file;
    NTSTATUS status = reference_file(handle, FILE_READ_EA, 0, &file);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR out = ExAllocatePool2(POOL_FLAG_NON_PAGED, length ? length : 1, KI_TAG('I', 'o', 'E', 'a'));
    PUCHAR list = ea_list_length ? ExAllocatePool2(POOL_FLAG_NON_PAGED, ea_list_length, KI_TAG('I', 'o', 'E', 'a'))
                                 : nullptr;
    ULONG index = 0;
    if (!out || (ea_list_length && !list))
        status = STATUS_INSUFFICIENT_RESOURCES;
    else if (ea_list_length)
        status = mode == UserMode ? KiCopyFromUser(list, ea_list, ea_list_length)
                                  : (memcpy(list, ea_list, ea_list_length), STATUS_SUCCESS);
    if (NT_SUCCESS(status) && ea_index)
        status = mode == UserMode ? KiCopyFromUser(&index, ea_index, sizeof(index)) : (index = *ea_index, STATUS_SUCCESS);
    IO_STATUS_BLOCK io = {};
    if (NT_SUCCESS(status)) {
        IO_STACK_LOCATION params;
        memset(&params, 0, sizeof(params));
        params.Flags = (restart ? SL_RESTART_SCAN : 0) | (single ? SL_RETURN_SINGLE_ENTRY : 0) |
                       (ea_index ? SL_INDEX_SPECIFIED : 0);
        params.Parameters.Others.Argument1 = (PVOID)(ULONG_PTR)length;
        params.Parameters.Others.Argument2 = list;
        params.Parameters.Others.Argument3 = (PVOID)(ULONG_PTR)ea_list_length;
        params.Parameters.Others.Argument4 = (PVOID)(ULONG_PTR)index;
        status = IopSynchronousRequest(file, IRP_MJ_QUERY_EA, 0, out, length, &params, &io);
        ULONG written = (ULONG)(io.Information < length ? io.Information : length);
        if ((NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW) && written) {
            NTSTATUS copied = mode == UserMode ? KiCopyToUser(buffer, out, written)
                                               : (memcpy(buffer, out, written), STATUS_SUCCESS);
            if (!NT_SUCCESS(copied))
                status = copied;
        }
    }
    io.Status = status;
    store_iosb(iosb, &io);
    if (out)
        ExFreePool(out);
    if (list)
        ExFreePool(list);
    ObDereferenceObject(file);
    return status;
}

NTSTATUS NTAPI IoCheckEaBufferValidity(PVOID buffer, ULONG length, PULONG error_offset);
NTSTATUS NTAPI IoCheckQuotaBufferValidity(PVOID quota, ULONG length, PULONG error_offset);

/* a caller's buffer copied into pool, or a kernel caller's used as it is. */
static NTSTATUS capture_buffer(KPROCESSOR_MODE mode, PVOID from, ULONG length, PUCHAR *out)
{
    *out = nullptr;
    if (!length)
        return STATUS_SUCCESS;
    PUCHAR copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, length, KI_TAG('I', 'o', 'E', 'a'));
    if (!copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = mode == UserMode ? KiCopyFromUser(copy, from, length) : (memcpy(copy, from, length), STATUS_SUCCESS);
    if (!NT_SUCCESS(status)) {
        ExFreePool(copy);
        return status;
    }
    *out = copy;
    return STATUS_SUCCESS;
}

/* extended attributes written to a file, the list checked first: a bad entry's offset comes back in the status block. */
NTSTATUS NTAPI NtSetEaFile(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID buffer, ULONG length)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    PFILE_OBJECT file;
    NTSTATUS status = reference_file(handle, FILE_WRITE_EA, 0, &file);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR eas;
    status = capture_buffer(mode, buffer, length, &eas);
    IO_STATUS_BLOCK io = {};
    if (NT_SUCCESS(status)) {
        ULONG offset = 0;
        status = IoCheckEaBufferValidity(eas, length, &offset);
        if (!NT_SUCCESS(status)) {
            io.Information = offset;
        } else {
            IO_STACK_LOCATION params;
            memset(&params, 0, sizeof(params));
            params.Parameters.Others.Argument1 = (PVOID)(ULONG_PTR)length;
            status = IopSynchronousRequest(file, IRP_MJ_SET_EA, 0, eas, length, &params, &io);
        }
    }
    io.Status = status;
    store_iosb(iosb, &io);
    if (eas)
        ExFreePool(eas);
    ObDereferenceObject(file);
    return status;
}

NTSTATUS NTAPI ZwSetEaFile(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID buffer, ULONG length);

/* the quota entries of the volume of a file, all or those of the sids listed, from a start or where the last left off. */
NTSTATUS NTAPI NtQueryQuotaInformationFile(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID buffer, ULONG length,
                                           BOOLEAN single, PVOID sid_list, ULONG sid_list_length, PVOID start_sid,
                                           BOOLEAN restart)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    PFILE_OBJECT file;
    NTSTATUS status = reference_file(handle, 0, 0, &file);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR out = ExAllocatePool2(POOL_FLAG_NON_PAGED, length ? length : 1, KI_TAG('I', 'o', 'Q', 'q'));
    PUCHAR list = nullptr, start = nullptr;
    status = out ? capture_buffer(mode, sid_list, sid_list_length, &list) : STATUS_INSUFFICIENT_RESOURCES;
    if (NT_SUCCESS(status) && start_sid) {
        UCHAR head[2];
        status = mode == UserMode ? KiCopyFromUser(head, start_sid, sizeof(head)) : (memcpy(head, start_sid, 2), STATUS_SUCCESS);
        if (NT_SUCCESS(status))
            status = head[1] > 15 ? STATUS_INVALID_SID : capture_buffer(mode, start_sid, 8 + 4 * (ULONG)head[1], &start);
    }
    IO_STATUS_BLOCK io = {};
    if (NT_SUCCESS(status)) {
        IO_STACK_LOCATION params;
        memset(&params, 0, sizeof(params));
        params.Flags = (restart ? SL_RESTART_SCAN : 0) | (single ? SL_RETURN_SINGLE_ENTRY : 0);
        params.Parameters.Others.Argument1 = (PVOID)(ULONG_PTR)length;
        params.Parameters.Others.Argument2 = list;
        params.Parameters.Others.Argument3 = (PVOID)(ULONG_PTR)sid_list_length;
        params.Parameters.Others.Argument4 = start;
        status = IopSynchronousRequest(file, IRP_MJ_QUERY_QUOTA, 0, out, length, &params, &io);
        ULONG written = (ULONG)(io.Information < length ? io.Information : length);
        if ((NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW) && written) {
            NTSTATUS copied = mode == UserMode ? KiCopyToUser(buffer, out, written) : (memcpy(buffer, out, written), STATUS_SUCCESS);
            if (!NT_SUCCESS(copied))
                status = copied;
        }
    }
    io.Status = status;
    store_iosb(iosb, &io);
    if (out)
        ExFreePool(out);
    if (list)
        ExFreePool(list);
    if (start)
        ExFreePool(start);
    ObDereferenceObject(file);
    return status;
}

/* quota entries written to the volume of a file, the list checked first as the ea list is. */
NTSTATUS NTAPI NtSetQuotaInformationFile(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID buffer, ULONG length)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    PFILE_OBJECT file;
    NTSTATUS status = reference_file(handle, 0, 0, &file);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR quota;
    status = capture_buffer(mode, buffer, length, &quota);
    IO_STATUS_BLOCK io = {};
    if (NT_SUCCESS(status)) {
        ULONG offset = 0;
        status = IoCheckQuotaBufferValidity(quota, length, &offset);
        if (!NT_SUCCESS(status)) {
            io.Information = offset;
        } else {
            IO_STACK_LOCATION params;
            memset(&params, 0, sizeof(params));
            params.Parameters.Others.Argument1 = (PVOID)(ULONG_PTR)length;
            status = IopSynchronousRequest(file, IRP_MJ_SET_QUOTA, 0, quota, length, &params, &io);
        }
    }
    io.Status = status;
    store_iosb(iosb, &io);
    if (quota)
        ExFreePool(quota);
    ObDereferenceObject(file);
    return status;
}

/* the volume information of a file object a driver holds, asked of the file system without a handle. */
NTSTATUS NTAPI IoQueryVolumeInformation(PFILE_OBJECT file, FS_INFORMATION_CLASS klass, ULONG length, PVOID info,
                                        PULONG returned)
{
    IO_STACK_LOCATION params;
    memset(&params, 0, sizeof(params));
    params.Parameters.QueryVolume.Length = length;
    params.Parameters.QueryVolume.FsInformationClass = klass;
    IO_STATUS_BLOCK io = {};
    NTSTATUS status = IopSynchronousRequest(file, IRP_MJ_QUERY_VOLUME_INFORMATION, 0, info, length, &params, &io);
    *returned = (ULONG)io.Information;
    return status;
}

/* a query of a file by its name, opened and closed for the caller, of the classes windows allows that for. */
NTSTATUS NTAPI NtQueryInformationByName(POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb, PVOID info,
                                        ULONG length, FILE_INFORMATION_CLASS klass)
{
    if (klass != 68 && klass != 70 && klass != 71 && klass != 77) /* the stat, stat lx, case sensitive, stat basic. */
        return STATUS_INVALID_PARAMETER;
    if ((ULONG)klass >= RTL_NUMBER_OF(g_query_length) || length < g_query_length[klass])
        return STATUS_INFO_LENGTH_MISMATCH;
    HANDLE handle;
    NTSTATUS status = open_for_caller(attributes, FILE_READ_ATTRIBUTES, 0, &handle);
    if (!NT_SUCCESS(status))
        return status;
    PFILE_OBJECT file;
    status = ObReferenceObjectByHandle(handle, 0, IoFileObjectTypeObject, KernelMode, (PVOID *)&file, nullptr);
    ZwClose(handle);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, length, KI_TAG('I', 'o', 'Q', 'n'));
    ULONG written = 0;
    status = buf ? query_file(file, buf, length, klass, &written) : STATUS_INSUFFICIENT_RESOURCES;
    if (NT_SUCCESS(status) || status == STATUS_BUFFER_OVERFLOW) {
        NTSTATUS copied = KeGetPreviousMode() == UserMode ? KiCopyToUser(info, buf, written)
                                                          : (memcpy(info, buf, written), STATUS_SUCCESS);
        if (!NT_SUCCESS(copied))
            status = copied;
    }
    IO_STATUS_BLOCK io = {.Status = status, .Information = written};
    store_iosb(iosb, &io);
    if (buf)
        ExFreePool(buf);
    ObDereferenceObject(file);
    return status;
}

/*
 * the information of a file by name for a driver, checked as the kernel unless the options force the caller's
 * check. a kernel caller may also ask for case sensitivity through the class that forces the check.
 */
NTSTATUS NTAPI IoQueryInformationByName(POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb, PVOID info, ULONG length,
                                        FILE_INFORMATION_CLASS klass, ULONG options, PVOID driver_context)
{
    PKTHREAD thread = KiCurrentThread();
    KPROCESSOR_MODE mode = thread->PreviousMode;
    if (!(options & 0x100)) /* IO_FORCE_ACCESS_CHECK. */
        thread->PreviousMode = KernelMode;
    if (thread->PreviousMode == KernelMode && klass == 75)
        klass = 71;
    NTSTATUS status = NtQueryInformationByName(attributes, iosb, info, length, klass);
    thread->PreviousMode = mode;
    return status;
}
