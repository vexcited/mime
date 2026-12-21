#include "../ntos.h"

/* the smaller i/o manager routines drivers import: thread activity ids, file object names and states, ea buffers. */
#define STATUS_EA_LIST_INCONSISTENT_ ((NTSTATUS)0x80000014L)
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define FO_DIRECT_DEVICE_OPEN_ 0x00000800
#define FO_FILE_OPEN_CANCELLED_ 0x00400000
#define IO_PRIORITY_TYPES 5

/* the activity id a thread works for, a pointer the caller keeps alive while it is set. */
const GUID *NTAPI IoGetActivityIdThread(void)
{
    return PsCurrentThread()->ActivityId;
}

const GUID *NTAPI IoSetActivityIdThread(const GUID *activity)
{
    PETHREAD thread = PsCurrentThread();
    const GUID *previous = thread->ActivityId;
    thread->ActivityId = activity;
    return previous;
}

void NTAPI IoClearActivityIdThread(const GUID *original)
{
    PsCurrentThread()->ActivityId = original;
}

NTSTATUS NTAPI IoGetActivityIdIrp(PIRP irp, GUID *guid);

/* the irp's activity becomes the thread's while it works for the irp, the one before handed back. */
NTSTATUS NTAPI IoPropagateActivityIdToThread(PIRP irp, GUID *activity, const GUID **original)
{
    NTSTATUS status = IoGetActivityIdIrp(irp, activity);
    if (!NT_SUCCESS(status))
        return status;
    *original = IoSetActivityIdThread(activity);
    return STATUS_SUCCESS;
}

static volatile LONG64 g_io_activity_transfers;
static volatile LONG64 g_io_attributions;

NTSTATUS NTAPI IoTransferActivityId(const GUID *activity, const GUID *related)
{
  if (!activity)
    return STATUS_INVALID_PARAMETER;
  (void)related;
  __atomic_add_fetch(&g_io_activity_transfers, 1, __ATOMIC_RELAXED);
  return STATUS_SUCCESS;
}

/* the name buffer grows in steps of 56, 120 and 248 bytes, as windows sizes it. */
NTSTATUS NTAPI IoReplaceFileObjectName(PFILE_OBJECT file, PWSTR name, USHORT length)
{
    USHORT maximum = file->FileName.MaximumLength;
    if (length > maximum) {
        maximum = length < 56 ? 56 : length < 120 ? 120 : length < 248 ? 248 : length;
        PWSTR buffer = ExAllocatePool2(POOL_FLAG_PAGED, maximum, KI_TAG('I', 'o', 'N', 'm'));
        if (!buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
        if (file->FileName.Buffer)
            ExFreePool(file->FileName.Buffer);
        file->FileName.Buffer = buffer;
        file->FileName.MaximumLength = maximum;
    }
    file->FileName.Length = length;
    if (length) {
        memset(file->FileName.Buffer, 0, maximum);
        memmove(file->FileName.Buffer, name, length);
    }
    return STATUS_SUCCESS;
}

/* IoCheckEaBufferValidity: each entry padded to four bytes up to the next, its name ended with a null. */
NTSTATUS NTAPI IoCheckEaBufferValidity(PVOID buffer, ULONG length, PULONG error_offset)
{
    const UCHAR *e = buffer;
    if (length > 0x7FFFFFFF) {
        *error_offset = 0;
        return STATUS_EA_LIST_INCONSISTENT_;
    }
    while (length >= 8) {
        UCHAR name_length = e[5];
        USHORT value_length = *(const USHORT *)(e + 6);
        ULONG size = name_length + value_length + 9u;
        if (length < size || e[8 + name_length])
            break;
        ULONG next = *(const ULONG *)e;
        if (!next)
            return STATUS_SUCCESS;
        if (((size + 3) & ~3u) != next || (LONG)next < 0 || length < next)
            break;
        length -= next;
        e += next;
    }
    *error_offset = (ULONG)(e - (const UCHAR *)buffer);
    return STATUS_EA_LIST_INCONSISTENT_;
}

#define FO_EXT_SILO_SLOT 6u
#define FO_EXT_SILO_PARAMS_SLOT 7u
#define FO_EXT_IGNORE_SHARING_BIT 0x00000010u

PVOID NTAPI IoGetSilo(PFILE_OBJECT file)
{
  if (!file || !file->FileObjectExtension)
    return nullptr;
  PVOID *ext = (PVOID *)file->FileObjectExtension;
  return __atomic_load_n(&ext[FO_EXT_SILO_SLOT], __ATOMIC_ACQUIRE);
}

PVOID NTAPI IoGetSiloParameters(PFILE_OBJECT file)
{
  if (!file || !file->FileObjectExtension)
    return nullptr;
  PVOID *ext = (PVOID *)file->FileObjectExtension;
  return __atomic_load_n(&ext[FO_EXT_SILO_PARAMS_SLOT], __ATOMIC_ACQUIRE);
}

BOOLEAN NTAPI IoIsFileObjectIgnoringSharing(PFILE_OBJECT file)
{
  if (!file || !file->FileObjectExtension)
    return FALSE;
  PULONG flags = (PULONG)file->FileObjectExtension;
  return (__atomic_load_n(&flags[0], __ATOMIC_ACQUIRE) &
          FO_EXT_IGNORE_SHARING_BIT) != 0;
}

/* the file system device the volume is mounted with, else the device the file object was opened on. */
PDEVICE_OBJECT NTAPI IoGetBaseFileSystemDeviceObject(PFILE_OBJECT file)
{
  if (file->Vpb && file->Vpb->DeviceObject) {
    return file->Vpb->DeviceObject;
  }

  PDEVICE_OBJECT device = file->DeviceObject;
  if (!device || (file->Flags & FO_DIRECT_DEVICE_OPEN_) ||
      !device->Vpb || !device->Vpb->DeviceObject) {
    return device;
  }

  return device->Vpb->DeviceObject;
}

NTSTATUS NTAPI IoGetDeviceNumaNode(PDEVICE_OBJECT pdo, PUSHORT node)
{
  if (!pdo || !node)
    return STATUS_INVALID_PARAMETER;
  *node = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoGetIoAttributionHandle(PIRP irp, PVOID *handle)
{
  if (!irp || !handle)
    return STATUS_INVALID_PARAMETER;
  *handle = nullptr;
  return STATUS_NOT_FOUND_;
}

NTSTATUS NTAPI IoRecordIoAttribution(PVOID context, PVOID information)
{
  if (!context || !information)
    return STATUS_INVALID_PARAMETER;
  __atomic_add_fetch(&g_io_attributions, 1, __ATOMIC_RELAXED);
  return STATUS_SUCCESS;
}

static NTSTATUS send_simple(PDEVICE_OBJECT device, PFILE_OBJECT file, UCHAR major)
{
    PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
    if (!irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    KEVENT done;
    IO_STATUS_BLOCK iosb = {};
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    irp->UserEvent = &done;
    irp->UserIosb = &iosb;
    irp->RequestorMode = KernelMode;
    irp->Flags = IRP_SYNCHRONOUS_API;
    irp->Tail.Overlay.Thread = PsCurrentThread();
    irp->Tail.Overlay.OriginalFileObject = file;
    PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = major;
    stack->FileObject = file;
    NTSTATUS status = IofCallDriver(device, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
        status = iosb.Status;
    }
    IoFreeIrp(irp);
    return status;
}

/*
 * a filter undoes an open the file system below it let through: the file system hears the cleanup and the close, and
 * the file object stays as cancelled. once a handle exists that is a bug of the caller.
 */
void NTAPI IoCancelFileOpen(PDEVICE_OBJECT device, PFILE_OBJECT file)
{
    if (file->Flags & FO_HANDLE_CREATED)
        KeBugCheckEx(0xE8, (ULONG_PTR)file, (ULONG_PTR)device, 0, 0); /* INVALID_CANCEL_OF_FILE_OPEN. */
    send_simple(device, file, IRP_MJ_CLEANUP);
    send_simple(device, file, IRP_MJ_CLOSE);
    file->Flags |= FO_FILE_OPEN_CANCELLED_;
}

NTSTATUS NTAPI IoSetIoPriorityHintIntoThread(PETHREAD thread, ULONG hint)
{
    if (hint >= IO_PRIORITY_TYPES)
        return STATUS_INVALID_PARAMETER;
    thread->IoPriority = (UCHAR)hint;
    return STATUS_SUCCESS;
}

PVOID *FsRtlpFileObjectExtension(PFILE_OBJECT file, BOOLEAN create);

/* the hint plus one in the file object's extension, where IoRetrievePriorityInfo reads it. */
NTSTATUS NTAPI IoSetIoPriorityHintIntoFileObject(PFILE_OBJECT file, ULONG hint)
{
    if (hint >= IO_PRIORITY_TYPES)
        return STATUS_INVALID_PARAMETER;
    PULONG extension = (PULONG)FsRtlpFileObjectExtension(file, TRUE);
    if (!extension)
        return STATUS_INSUFFICIENT_RESOURCES;
    extension[22] = hint + 1;
    return STATUS_SUCCESS;
}

#define TAG_IORING KI_TAG('I', 'o', 'R', 'g')
#define IORING_ALL_ACCESS 0x1F0003u

#define IORING_VERSION_1 1u
#define IORING_VERSION_2 2u
#define IORING_VERSION_3_SHORT 3u
#define IORING_VERSION_3 300u
#define IORING_VERSION_4 400u

#define IORING_MAX_SQ_SIZE 0x10000u
#define IORING_MAX_CQ_SIZE 0x20000u
#define IORING_MAX_REG_ENTRIES 0x10000u
#define IORING_BOUNCE_SIZE 0x10000u

#define IORING_FEATURE_SET_COMPLETION_EVENT 0x2u

#define IORING_OP_FLAG_REGISTERED_FILE 0x1u
#define IORING_OP_FLAG_REGISTERED_BUFFER 0x2u

enum {
  IORING_OP_NOP = 0,
  IORING_OP_READ = 1,
  IORING_OP_REGISTER_FILES = 2,
  IORING_OP_REGISTER_BUFFERS = 3,
  IORING_OP_CANCEL = 4,
  IORING_OP_WRITE = 5,
  IORING_OP_FLUSH = 6,
  IORING_OP_READ_SCATTER = 7,
  IORING_OP_WRITE_GATHER = 8,
  IORING_OP_MAX = 9,
};

enum {
  IoRingInvalidClass = 0,
  IoRingRegisterUserCompletionEventClass = 1,
  IoRingRegisterFileHandlesClass = 2,
  IoRingRegisterBuffersClass = 3,
};

typedef struct NT_IORING_CAPABILITIES {
  ULONG IoRingVersion;
  ULONG MaxOpCode;
  ULONG FlagsSupported;
  ULONG MaxSubmissionQueueSize;
  ULONG MaxCompletionQueueSize;
} NT_IORING_CAPABILITIES;
MIME_STATIC_ASSERT(sizeof(NT_IORING_CAPABILITIES) == 0x14,
                   "NT_IORING_CAPABILITIES");

typedef struct NT_IORING_CREATE_PARAMETERS {
  ULONG IoRingVersion;
  ULONG SubmissionQueueSize;
  ULONG CompletionQueueSize;
  ULONG RequiredFlags;
  ULONG AdvisoryFlags;
} NT_IORING_CREATE_PARAMETERS;
MIME_STATIC_ASSERT(sizeof(NT_IORING_CREATE_PARAMETERS) == 0x14,
                   "NT_IORING_CREATE_PARAMETERS");

typedef struct NT_IORING_INFO {
  ULONG IoRingVersion;
  ULONG RequiredFlags;
  ULONG AdvisoryFlags;
  ULONG SubmissionQueueSize;
  ULONG SubmissionQueueRingMask;
  ULONG CompletionQueueSize;
  ULONG CompletionQueueRingMask;
  ULONG Pad;
  PVOID SubmissionQueue;
  PVOID CompletionQueue;
} NT_IORING_INFO;
MIME_STATIC_ASSERT(sizeof(NT_IORING_INFO) == 0x30, "NT_IORING_INFO");

typedef struct NT_IORING_OP_READ {
  ULONG CommonOpFlags;
  ULONG Padding;
  ULONG64 File;
  ULONG64 Buffer;
  ULONG64 Offset;
  ULONG Length;
  ULONG Key;
} NT_IORING_OP_READ;

typedef struct NT_IORING_OP_WRITE {
  ULONG CommonOpFlags;
  ULONG Flags;
  ULONG64 File;
  ULONG64 Buffer;
  ULONG64 Offset;
  ULONG Length;
  ULONG Key;
} NT_IORING_OP_WRITE;

typedef struct NT_IORING_OP_REGISTER_FILES {
  ULONG CommonOpFlags;
  ULONG Flags;
  ULONG Pad;
  ULONG Count;
  ULONG64 Handles;
} NT_IORING_OP_REGISTER_FILES;

typedef struct NT_IORING_OP_REGISTER_BUFFERS {
  ULONG CommonOpFlags;
  ULONG Flags;
  ULONG Pad;
  ULONG Count;
  ULONG64 Buffers;
} NT_IORING_OP_REGISTER_BUFFERS;

typedef struct NT_IORING_OP_CANCEL {
  ULONG CommonOpFlags;
  ULONG Pad;
  ULONG64 File;
  ULONG64 CancelId;
} NT_IORING_OP_CANCEL;

typedef struct NT_IORING_OP_FLUSH {
  ULONG CommonOpFlags;
  ULONG FlushMode;
  ULONG64 File;
} NT_IORING_OP_FLUSH;

typedef struct NT_IORING_OP_READ_SCATTER {
  ULONG CommonOpFlags;
  ULONG Pad;
  ULONG64 File;
  ULONG SegmentCount;
  ULONG Pad2;
  ULONG64 SegmentArray;
  ULONG64 Offset;
  ULONG Length;
  ULONG Key;
} NT_IORING_OP_READ_SCATTER;

typedef struct NT_IORING_OP_WRITE_GATHER {
  ULONG CommonOpFlags;
  ULONG Flags;
  ULONG64 File;
  ULONG SegmentCount;
  ULONG Pad2;
  ULONG64 SegmentArray;
  ULONG64 Offset;
  ULONG Length;
  ULONG Key;
} NT_IORING_OP_WRITE_GATHER;

typedef struct NT_IORING_SQE {
  ULONG OpCode;
  ULONG Flags;
  ULONG64 UserData;
  union {
    NT_IORING_OP_READ Read;
    NT_IORING_OP_WRITE Write;
    NT_IORING_OP_REGISTER_FILES RegisterFiles;
    NT_IORING_OP_REGISTER_BUFFERS RegisterBuffers;
    NT_IORING_OP_CANCEL Cancel;
    NT_IORING_OP_FLUSH Flush;
    NT_IORING_OP_READ_SCATTER ReadScatter;
    NT_IORING_OP_WRITE_GATHER WriteGather;
    UCHAR Raw[0x30];
  };
} NT_IORING_SQE;
MIME_STATIC_ASSERT(sizeof(NT_IORING_SQE) == 0x40, "NT_IORING_SQE");

typedef struct NT_IORING_SUBMISSION_QUEUE {
  ULONG Head;
  ULONG Tail;
  ULONG Flags;
  ULONG Pad;
  NT_IORING_SQE Entries[];
} NT_IORING_SUBMISSION_QUEUE;
MIME_STATIC_ASSERT(offsetof(NT_IORING_SUBMISSION_QUEUE, Entries) == 0x10,
                   "NT_IORING_SUBMISSION_QUEUE");

typedef struct NT_IORING_CQE {
  ULONG64 UserData;
  NTSTATUS ResultCode;
  ULONG Pad;
  ULONG_PTR Information;
} NT_IORING_CQE;
MIME_STATIC_ASSERT(sizeof(NT_IORING_CQE) == 0x18, "NT_IORING_CQE");

typedef struct NT_IORING_COMPLETION_QUEUE {
  ULONG Head;
  ULONG Tail;
  NT_IORING_CQE Entries[];
} NT_IORING_COMPLETION_QUEUE;
MIME_STATIC_ASSERT(offsetof(NT_IORING_COMPLETION_QUEUE, Entries) == 0x08,
                   "NT_IORING_COMPLETION_QUEUE");

typedef struct NT_IORING_BUFFER_INFO {
  PVOID Address;
  ULONG Length;
  ULONG Pad;
} NT_IORING_BUFFER_INFO;
MIME_STATIC_ASSERT(sizeof(NT_IORING_BUFFER_INFO) == 0x10,
                   "NT_IORING_BUFFER_INFO");

typedef struct IORING_REG_FILE {
  PFILE_OBJECT File;
  ACCESS_MASK Access;
} IORING_REG_FILE;

typedef struct IORING_OBJECT {
  ULONG Version;
  ULONG RequiredFlags;
  ULONG AdvisoryFlags;
  ULONG SqSize;
  ULONG SqMask;
  ULONG CqSize;
  ULONG CqMask;
  PEPROCESS Owner;
  PSECTION SqSection;
  PSECTION CqSection;
  PVOID SqUser;
  PVOID CqUser;
  PKEVENT CompletionEvent;
  KEVENT WaitEvent;
  IORING_REG_FILE *Files;
  ULONG FileCount;
  NT_IORING_BUFFER_INFO *Buffers;
  ULONG BufferCount;
} IORING_OBJECT;

static POBJECT_TYPE g_ioring_type;

static NTSTATUS ioring_read_caller(void *dst, const void *src, SIZE_T length)
{
  if (!length)
    return STATUS_SUCCESS;
  if (!src)
    return STATUS_ACCESS_VIOLATION;
  if (KeGetPreviousMode() == UserMode)
    return KiCopyFromUser(dst, src, length);
  memcpy(dst, src, length);
  return STATUS_SUCCESS;
}

static NTSTATUS ioring_write_caller(void *dst, const void *src, SIZE_T length)
{
  if (!length)
    return STATUS_SUCCESS;
  if (!dst)
    return STATUS_ACCESS_VIOLATION;
  if (KeGetPreviousMode() == UserMode)
    return KiCopyToUser(dst, src, length);
  memcpy(dst, src, length);
  return STATUS_SUCCESS;
}

static ULONG ioring_round_pow2(ULONG value, ULONG max_value)
{
  if (value <= 1)
    return 1;
  ULONG result = 1;
  while (result < value && result < max_value)
    result <<= 1;
  return result > max_value ? max_value : result;
}

static BOOLEAN ioring_valid_version(ULONG version)
{
  return version == IORING_VERSION_1 ||
         version == IORING_VERSION_2 ||
         version == IORING_VERSION_3_SHORT ||
         version == IORING_VERSION_3 ||
         version == IORING_VERSION_4;
}

static void ioring_free_files(IORING_OBJECT *ring)
{
  if (!ring->Files)
    return;
  for (ULONG i = 0; i < ring->FileCount; i++) {
    if (ring->Files[i].File)
      ObDereferenceObject(ring->Files[i].File);
  }
  ExFreePool(ring->Files);
  ring->Files = nullptr;
  ring->FileCount = 0;
}

static void ioring_free_buffers(IORING_OBJECT *ring)
{
  if (!ring->Buffers)
    return;
  ExFreePool(ring->Buffers);
  ring->Buffers = nullptr;
  ring->BufferCount = 0;
}

static void ioring_unmap_queues(IORING_OBJECT *ring)
{
  if (ring->Owner && ring->Owner->AddressSpace.Root) {
    if (ring->SqUser)
      MiUnmapViewOfSectionEx(ring->Owner, ring->SqUser, 0);
    if (ring->CqUser)
      MiUnmapViewOfSectionEx(ring->Owner, ring->CqUser, 0);
  }
  ring->SqUser = nullptr;
  ring->CqUser = nullptr;
}

static void ioring_close(PEPROCESS process, PVOID object, ULONG handle_count)
{
  IORING_OBJECT *ring = object;
  if (handle_count != 1)
    return;
  ioring_unmap_queues(ring);
}

static void ioring_delete(PVOID object)
{
  IORING_OBJECT *ring = object;
  ioring_unmap_queues(ring);
  ioring_free_files(ring);
  ioring_free_buffers(ring);
  if (ring->CompletionEvent) {
    ObDereferenceObject(ring->CompletionEvent);
    ring->CompletionEvent = nullptr;
  }
  if (ring->SqSection) {
    ObDereferenceObject(ring->SqSection);
    ring->SqSection = nullptr;
  }
  if (ring->CqSection) {
    ObDereferenceObject(ring->CqSection);
    ring->CqSection = nullptr;
  }
  if (ring->Owner) {
    ObDereferenceObject(ring->Owner);
    ring->Owner = nullptr;
  }
}

static POBJECT_TYPE ioring_get_type(void)
{
  if (!g_ioring_type) {
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = IORING_ALL_ACCESS;
    init.CloseProcedure = ioring_close;
    init.DeleteProcedure = ioring_delete;
    ObSetGenericMapping(&init, 0x120001, 0x120002, 0x120000, IORING_ALL_ACCESS);
    g_ioring_type = ObCreateObjectType(L"IoRing", &init);
  }
  return g_ioring_type;
}

static NTSTATUS ioring_register_files(IORING_OBJECT *ring, ULONG count,
                                      PVOID user_handles)
{
  if (count > IORING_MAX_REG_ENTRIES)
    return STATUS_INVALID_PARAMETER;

  if (!count) {
    ioring_free_files(ring);
    return STATUS_SUCCESS;
  }
  if (!user_handles)
    return STATUS_INVALID_PARAMETER;

  HANDLE stack_raw[32];
  HANDLE *raw = count <= 32u
                    ? stack_raw
                    : ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                      count * sizeof(HANDLE), TAG_IORING);
  if (!raw)
    return STATUS_INSUFFICIENT_RESOURCES;

  NTSTATUS status = ioring_read_caller(raw, user_handles,
                                       count * sizeof(HANDLE));
  if (!NT_SUCCESS(status)) {
    if (raw != stack_raw)
      ExFreePool(raw);
    return status;
  }

  IORING_REG_FILE *files = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                           count * sizeof(*files), TAG_IORING);
  if (!files) {
    if (raw != stack_raw)
      ExFreePool(raw);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(files, 0, count * sizeof(*files));

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  for (ULONG i = 0; i < count; i++) {
    if (!raw[i] || raw[i] == (HANDLE)(LONG_PTR)-1)
      continue;
    PFILE_OBJECT f = nullptr;
    ACCESS_MASK granted = 0;
    status = ObReferenceHandle(raw[i], IoFileObjectTypeObject, mode,
                               (PVOID *)&f, &granted);
    if (!NT_SUCCESS(status)) {
      for (ULONG j = 0; j < i; j++) {
        if (files[j].File)
          ObDereferenceObject(files[j].File);
      }
      ExFreePool(files);
      if (raw != stack_raw)
        ExFreePool(raw);
      return status;
    }
    files[i].File = f;
    files[i].Access = granted;
  }

  if (raw != stack_raw)
    ExFreePool(raw);
  ioring_free_files(ring);
  ring->Files = files;
  ring->FileCount = count;
  return STATUS_SUCCESS;
}

static NTSTATUS ioring_register_buffers(IORING_OBJECT *ring, ULONG count,
                                        PVOID user_buffers)
{
  if (count > IORING_MAX_REG_ENTRIES)
    return STATUS_INVALID_PARAMETER;

  if (!count) {
    ioring_free_buffers(ring);
    return STATUS_SUCCESS;
  }
  if (!user_buffers)
    return STATUS_INVALID_PARAMETER;

  NT_IORING_BUFFER_INFO *bufs = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                                count * sizeof(*bufs),
                                                TAG_IORING);
  if (!bufs)
    return STATUS_INSUFFICIENT_RESOURCES;

  NTSTATUS status = ioring_read_caller(bufs, user_buffers,
                                       count * sizeof(*bufs));
  if (!NT_SUCCESS(status)) {
    ExFreePool(bufs);
    return status;
  }

  for (ULONG i = 0; i < count; i++) {
    if (!bufs[i].Address && bufs[i].Length) {
      ExFreePool(bufs);
      return STATUS_INVALID_PARAMETER;
    }
  }

  ioring_free_buffers(ring);
  ring->Buffers = bufs;
  ring->BufferCount = count;
  return STATUS_SUCCESS;
}

static NTSTATUS ioring_resolve_file(IORING_OBJECT *ring, ULONG common_flags,
                                    ULONG64 file_ref, ACCESS_MASK needed,
                                    PFILE_OBJECT *out_file)
{
  if (common_flags & IORING_OP_FLAG_REGISTERED_FILE) {
    ULONG idx = (ULONG)file_ref;
    if (idx >= ring->FileCount || !ring->Files[idx].File)
      return STATUS_INVALID_HANDLE;
    if (needed && !(ring->Files[idx].Access & needed))
      return STATUS_ACCESS_DENIED;
    ObReferenceObject(ring->Files[idx].File);
    *out_file = ring->Files[idx].File;
    return STATUS_SUCCESS;
  }

  PFILE_OBJECT file = nullptr;
  ACCESS_MASK granted = 0;
  NTSTATUS status = ObReferenceHandle((HANDLE)(ULONG_PTR)file_ref,
                                      IoFileObjectTypeObject,
                                      KeGetPreviousMode(),
                                      (PVOID *)&file, &granted);
  if (!NT_SUCCESS(status))
    return status;

  if (needed && !(granted & needed)) {
    ObDereferenceObject(file);
    return STATUS_ACCESS_DENIED;
  }

  *out_file = file;
  return STATUS_SUCCESS;
}

static NTSTATUS ioring_resolve_buffer(IORING_OBJECT *ring, ULONG common_flags,
                                      ULONG64 buffer_ref, ULONG length,
                                      PVOID *out_buffer)
{
  if (common_flags & IORING_OP_FLAG_REGISTERED_BUFFER) {
    ULONG idx = (ULONG)buffer_ref;
    ULONG off = (ULONG)(buffer_ref >> 32);
    if (idx >= ring->BufferCount)
      return STATUS_INVALID_PARAMETER;
    NT_IORING_BUFFER_INFO *info = &ring->Buffers[idx];
    if (off > info->Length || length > info->Length - off)
      return STATUS_INVALID_PARAMETER;
    *out_buffer = info->Address ? (PUCHAR)info->Address + off : nullptr;
    return STATUS_SUCCESS;
  }

  if (!buffer_ref && length)
    return STATUS_INVALID_PARAMETER;
  *out_buffer = (PVOID)(ULONG_PTR)buffer_ref;
  return STATUS_SUCCESS;
}

static NTSTATUS ioring_exec_rw(IORING_OBJECT *ring, BOOLEAN write,
                               ULONG common_flags, ULONG write_flags,
                               ULONG64 file_ref, ULONG64 buffer_ref,
                               ULONG64 offset, ULONG length,
                               PULONG_PTR bytes_done)
{
  *bytes_done = 0;
  ACCESS_MASK needed = write ? (FILE_WRITE_DATA | FILE_APPEND_DATA)
                             : FILE_READ_DATA;
  PFILE_OBJECT file = nullptr;
  NTSTATUS status = ioring_resolve_file(ring, common_flags, file_ref,
                                        needed, &file);
  if (!NT_SUCCESS(status))
    return status;

  PVOID user_buf = nullptr;
  status = ioring_resolve_buffer(ring, common_flags, buffer_ref, length,
                                 &user_buf);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(file);
    return status;
  }

  if (!length) {
    ObDereferenceObject(file);
    return STATUS_SUCCESS;
  }

  UCHAR stack_bounce[2048];
  ULONG bounce_size = length < IORING_BOUNCE_SIZE ? length : IORING_BOUNCE_SIZE;
  PUCHAR bounce = bounce_size <= sizeof(stack_bounce)
                      ? stack_bounce
                      : ExAllocatePool2(POOL_FLAG_NON_PAGED |
                                            POOL_FLAG_UNINITIALIZED,
                                        bounce_size, TAG_IORING);
  if (!bounce) {
    ObDereferenceObject(file);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ULONG done = 0;
  while (done < length) {
    ULONG chunk = length - done;
    if (chunk > bounce_size)
      chunk = bounce_size;

    if (write) {
      status = ioring_read_caller(bounce, (PUCHAR)user_buf + done, chunk);
      if (!NT_SUCCESS(status))
        break;
    }

    IO_STACK_LOCATION params = {};
    IO_STATUS_BLOCK io = {};
    params.Parameters.Read.Length = chunk;
    params.Parameters.Read.ByteOffset.QuadPart = (LONGLONG)(offset + done);
    status = IopSynchronousRequest(file, write ? IRP_MJ_WRITE : IRP_MJ_READ, 0,
                                   bounce, chunk, &params, &io);
    if (!NT_SUCCESS(status))
      break;

    ULONG got = (ULONG)io.Information;
    if (!write && got) {
      status = ioring_write_caller((PUCHAR)user_buf + done, bounce, got);
      if (!NT_SUCCESS(status))
        break;
    }
    done += got;
    if (got < chunk)
      break;
  }

  if (bounce != stack_bounce)
    ExFreePool(bounce);

  if (status == STATUS_END_OF_FILE && done)
    status = STATUS_SUCCESS;

  if (NT_SUCCESS(status) && write && (write_flags & 1u)) {
    IO_STATUS_BLOCK flush_io = {};
    IopSynchronousRequest(file, IRP_MJ_FLUSH_BUFFERS, 0, nullptr, 0,
                          nullptr, &flush_io);
  }

  ObDereferenceObject(file);
  *bytes_done = done;
  return status;
}

static NTSTATUS ioring_exec_sg(IORING_OBJECT *ring, BOOLEAN write,
                               ULONG common_flags, ULONG write_flags,
                               ULONG64 file_ref, ULONG seg_count,
                               ULONG64 seg_array, ULONG64 offset,
                               ULONG length, PULONG_PTR bytes_done)
{
  *bytes_done = 0;
  if ((length & (PAGE_SIZE - 1)) || !seg_array)
    return STATUS_INVALID_PARAMETER;

  ULONG needed_pages = length / PAGE_SIZE;
  if (needed_pages > seg_count || seg_count > IORING_MAX_REG_ENTRIES)
    return STATUS_INVALID_PARAMETER;

  ACCESS_MASK needed = write ? (FILE_WRITE_DATA | FILE_APPEND_DATA)
                             : FILE_READ_DATA;
  PFILE_OBJECT file = nullptr;
  NTSTATUS status = ioring_resolve_file(ring, common_flags, file_ref,
                                        needed, &file);
  if (!NT_SUCCESS(status))
    return status;

  if (!needed_pages) {
    ObDereferenceObject(file);
    return STATUS_SUCCESS;
  }

  ULONG64 stack_segs[16];
  ULONG64 *segments = needed_pages <= 16u
                          ? stack_segs
                          : ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                            needed_pages * sizeof(ULONG64),
                                            TAG_IORING);
  PUCHAR bounce = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_UNINITIALIZED,
                                  PAGE_SIZE, TAG_IORING);
  if (!segments || !bounce) {
    if (segments && segments != stack_segs)
      ExFreePool(segments);
    if (bounce)
      ExFreePool(bounce);
    ObDereferenceObject(file);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  status = ioring_read_caller(segments, (PVOID)(ULONG_PTR)seg_array,
                              needed_pages * sizeof(ULONG64));
  for (ULONG i = 0; NT_SUCCESS(status) && i < needed_pages; i++) {
    if (!segments[i] || (segments[i] & (PAGE_SIZE - 1)))
      status = STATUS_INVALID_PARAMETER;
  }

  ULONG done = 0;
  for (ULONG i = 0; NT_SUCCESS(status) && i < needed_pages; i++) {
    PVOID page_buf = (PVOID)(ULONG_PTR)segments[i];
    if (write) {
      status = ioring_read_caller(bounce, page_buf, PAGE_SIZE);
      if (!NT_SUCCESS(status))
        break;
    }

    IO_STACK_LOCATION params = {};
    IO_STATUS_BLOCK io = {};
    params.Parameters.Read.Length = PAGE_SIZE;
    params.Parameters.Read.ByteOffset.QuadPart = (LONGLONG)(offset + done);
    status = IopSynchronousRequest(file, write ? IRP_MJ_WRITE : IRP_MJ_READ, 0,
                                   bounce, PAGE_SIZE, &params, &io);
    if (!NT_SUCCESS(status))
      break;

    ULONG got = (ULONG)io.Information;
    if (!write && got) {
      status = ioring_write_caller(page_buf, bounce, got);
      if (!NT_SUCCESS(status))
        break;
    }
    done += got;
    if (got < PAGE_SIZE)
      break;
  }

  ExFreePool(bounce);
  if (segments != stack_segs)
    ExFreePool(segments);

  if (status == STATUS_END_OF_FILE && done)
    status = STATUS_SUCCESS;

  if (NT_SUCCESS(status) && write && (write_flags & 1u)) {
    IO_STATUS_BLOCK flush_io = {};
    IopSynchronousRequest(file, IRP_MJ_FLUSH_BUFFERS, 0, nullptr, 0,
                          nullptr, &flush_io);
  }

  ObDereferenceObject(file);
  *bytes_done = done;
  return status;
}

static NTSTATUS ioring_exec_sqe(IORING_OBJECT *ring, const NT_IORING_SQE *sqe,
                                PULONG_PTR info)
{
  *info = 0;
  switch (sqe->OpCode) {
    case IORING_OP_NOP:
      return STATUS_SUCCESS;

    case IORING_OP_READ:
      return ioring_exec_rw(ring, FALSE, sqe->Read.CommonOpFlags, 0,
                            sqe->Read.File, sqe->Read.Buffer,
                            sqe->Read.Offset, sqe->Read.Length, info);

    case IORING_OP_WRITE:
      return ioring_exec_rw(ring, TRUE, sqe->Write.CommonOpFlags,
                            sqe->Write.Flags, sqe->Write.File,
                            sqe->Write.Buffer, sqe->Write.Offset,
                            sqe->Write.Length, info);

    case IORING_OP_FLUSH: {
      PFILE_OBJECT file = nullptr;
      NTSTATUS status = ioring_resolve_file(ring, sqe->Flush.CommonOpFlags,
                                            sqe->Flush.File,
                                            FILE_WRITE_DATA | FILE_APPEND_DATA,
                                            &file);
      if (!NT_SUCCESS(status))
        return status;
      IO_STATUS_BLOCK io = {};
      status = IopSynchronousRequest(file, IRP_MJ_FLUSH_BUFFERS, 0,
                                     nullptr, 0, nullptr, &io);
      ObDereferenceObject(file);
      return status;
    }

    case IORING_OP_REGISTER_FILES:
      return ioring_register_files(
        ring, sqe->RegisterFiles.Count,
        (PVOID)(ULONG_PTR)sqe->RegisterFiles.Handles);

    case IORING_OP_REGISTER_BUFFERS:
      return ioring_register_buffers(
        ring, sqe->RegisterBuffers.Count,
        (PVOID)(ULONG_PTR)sqe->RegisterBuffers.Buffers);

    case IORING_OP_CANCEL: {
      PFILE_OBJECT file = nullptr;
      NTSTATUS status = ioring_resolve_file(ring, sqe->Cancel.CommonOpFlags,
                                            sqe->Cancel.File, 0, &file);
      if (!NT_SUCCESS(status))
        return status;
      ObDereferenceObject(file);
      return STATUS_NOT_FOUND_;
    }

    case IORING_OP_READ_SCATTER:
      return ioring_exec_sg(ring, FALSE, sqe->ReadScatter.CommonOpFlags, 0,
                            sqe->ReadScatter.File,
                            sqe->ReadScatter.SegmentCount,
                            sqe->ReadScatter.SegmentArray,
                            sqe->ReadScatter.Offset,
                            sqe->ReadScatter.Length, info);

    case IORING_OP_WRITE_GATHER:
      return ioring_exec_sg(ring, TRUE, sqe->WriteGather.CommonOpFlags,
                            sqe->WriteGather.Flags, sqe->WriteGather.File,
                            sqe->WriteGather.SegmentCount,
                            sqe->WriteGather.SegmentArray,
                            sqe->WriteGather.Offset,
                            sqe->WriteGather.Length, info);

    default:
      return STATUS_NOT_SUPPORTED;
  }
}

NTSTATUS NTAPI NtQueryIoRingCapabilities(SIZE_T capabilities_length,
                                         PVOID capabilities)
{
  if (capabilities_length < sizeof(NT_IORING_CAPABILITIES))
    return STATUS_BUFFER_TOO_SMALL;
  if (!capabilities)
    return STATUS_ACCESS_VIOLATION;

  NT_IORING_CAPABILITIES caps = {};
  caps.IoRingVersion = IORING_VERSION_4;
  caps.MaxOpCode = IORING_OP_MAX;
  caps.FlagsSupported = IORING_FEATURE_SET_COMPLETION_EVENT;
  caps.MaxSubmissionQueueSize = IORING_MAX_SQ_SIZE;
  caps.MaxCompletionQueueSize = IORING_MAX_CQ_SIZE;
  return ioring_write_caller(capabilities, &caps, sizeof(caps));
}

NTSTATUS NTAPI NtCreateIoRing(PHANDLE handle,
                              ULONG create_parameters_length,
                              PVOID create_parameters,
                              ULONG output_parameters_length,
                              PVOID output_parameters)
{
  if (!handle || !create_parameters || !output_parameters)
    return STATUS_INVALID_PARAMETER;
  if (create_parameters_length != sizeof(NT_IORING_CREATE_PARAMETERS) ||
      output_parameters_length != sizeof(NT_IORING_INFO))
    return STATUS_INFO_LENGTH_MISMATCH;

  NT_IORING_CREATE_PARAMETERS params = {};
  NTSTATUS status = ioring_read_caller(&params, create_parameters,
                                       sizeof(params));
  if (!NT_SUCCESS(status))
    return status;

  if (!ioring_valid_version(params.IoRingVersion))
    return (NTSTATUS)0xC0000A51L;
  if (params.RequiredFlags)
    return (NTSTATUS)0xC0000A52L;
  if (!params.SubmissionQueueSize ||
      params.SubmissionQueueSize > IORING_MAX_SQ_SIZE ||
      params.CompletionQueueSize > IORING_MAX_CQ_SIZE)
    return STATUS_INVALID_PARAMETER;

  ULONG sq_entries = ioring_round_pow2(params.SubmissionQueueSize,
                                       IORING_MAX_SQ_SIZE);
  ULONG cq_req = params.CompletionQueueSize
    ? params.CompletionQueueSize : sq_entries * 2;
  if (cq_req < sq_entries)
    cq_req = sq_entries;
  ULONG cq_entries = ioring_round_pow2(cq_req, IORING_MAX_CQ_SIZE);

  SIZE_T sq_bytes = sizeof(NT_IORING_SUBMISSION_QUEUE) +
                    (SIZE_T)sq_entries * sizeof(NT_IORING_SQE);
  sq_bytes = (sq_bytes + PAGE_SIZE - 1) & ~(SIZE_T)(PAGE_SIZE - 1);

  SIZE_T cq_bytes = sizeof(NT_IORING_COMPLETION_QUEUE) +
                    (SIZE_T)cq_entries * sizeof(NT_IORING_CQE);
  cq_bytes = (cq_bytes + PAGE_SIZE - 1) & ~(SIZE_T)(PAGE_SIZE - 1);

  POBJECT_TYPE type = ioring_get_type();
  if (!type)
    return STATUS_INSUFFICIENT_RESOURCES;

  IORING_OBJECT *ring = nullptr;
  status = ObCreateObject(type, nullptr, KeGetPreviousMode(), sizeof(*ring),
                          (PVOID *)&ring);
  if (!NT_SUCCESS(status))
    return status;

  memset(ring, 0, sizeof(*ring));
  ring->Version = params.IoRingVersion;
  ring->RequiredFlags = params.RequiredFlags;
  ring->AdvisoryFlags = params.AdvisoryFlags;
  ring->SqSize = sq_entries;
  ring->SqMask = sq_entries - 1;
  ring->CqSize = cq_entries;
  ring->CqMask = cq_entries - 1;
  ring->Owner = PsCurrentProcess();
  ObReferenceObject(ring->Owner);
  KeInitializeEvent(&ring->WaitEvent, SynchronizationEvent, FALSE);

  status = MiCreateDataSection(nullptr, sq_bytes, PAGE_READWRITE, SEC_COMMIT,
                               &ring->SqSection);
  if (NT_SUCCESS(status))
    status = MiCreateDataSection(nullptr, cq_bytes, PAGE_READWRITE, SEC_COMMIT,
                                 &ring->CqSection);

  if (NT_SUCCESS(status)) {
    SIZE_T mapped = sq_bytes;
    status = MiMapViewOfSection(ring->SqSection, ring->Owner, &ring->SqUser,
                                0, &mapped, PAGE_READWRITE, 0);
  }
  if (NT_SUCCESS(status)) {
    SIZE_T mapped = cq_bytes;
    status = MiMapViewOfSection(ring->CqSection, ring->Owner, &ring->CqUser,
                                0, &mapped, PAGE_READWRITE, 0);
  }

  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(ring);
    return status;
  }

  NT_IORING_INFO info = {};
  info.IoRingVersion = ring->Version;
  info.RequiredFlags = ring->RequiredFlags;
  info.AdvisoryFlags = ring->AdvisoryFlags;
  info.SubmissionQueueSize = ring->SqSize;
  info.SubmissionQueueRingMask = ring->SqMask;
  info.CompletionQueueSize = ring->CqSize;
  info.CompletionQueueRingMask = ring->CqMask;
  info.SubmissionQueue = ring->SqUser;
  info.CompletionQueue = ring->CqUser;

  status = ioring_write_caller(output_parameters, &info, sizeof(info));
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(ring);
    return status;
  }

  HANDLE h = nullptr;
  status = ObInsertObject(ring, IORING_ALL_ACCESS, 0, &h);
  if (NT_SUCCESS(status)) {
    status = ObStoreHandle(handle, h);
    if (!NT_SUCCESS(status))
      NtClose(h);
  }
  return status;
}

NTSTATUS NTAPI NtSetInformationIoRing(HANDLE handle, ULONG information_class,
                                      ULONG information_length,
                                      PVOID information)
{
  POBJECT_TYPE type = ioring_get_type();
  if (!type)
    return STATUS_INVALID_HANDLE;

  IORING_OBJECT *ring = nullptr;
  NTSTATUS status = ObReferenceHandle(handle, type, KeGetPreviousMode(),
                                      (PVOID *)&ring, nullptr);
  if (!NT_SUCCESS(status))
    return status;

  switch (information_class) {
    case IoRingRegisterUserCompletionEventClass: {
      if (information_length < sizeof(HANDLE)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      HANDLE event_handle = nullptr;
      status = ioring_read_caller(&event_handle, information,
                                  sizeof(event_handle));
      if (!NT_SUCCESS(status))
        break;

      PKEVENT ev = nullptr;
      if (event_handle) {
        status = ObReferenceHandleFor(event_handle, EVENT_MODIFY_STATE,
                                      ExEventType, KeGetPreviousMode(), &ev);
        if (!NT_SUCCESS(status))
          break;
      }

      if (ring->CompletionEvent)
        ObDereferenceObject(ring->CompletionEvent);
      ring->CompletionEvent = ev;
      status = STATUS_SUCCESS;
      break;
    }

    case IoRingRegisterFileHandlesClass: {
      if (information_length % sizeof(HANDLE)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      ULONG count = information_length / sizeof(HANDLE);
      status = ioring_register_files(ring, count, information);
      break;
    }

    case IoRingRegisterBuffersClass: {
      if (information_length % sizeof(NT_IORING_BUFFER_INFO)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      ULONG count = information_length / sizeof(NT_IORING_BUFFER_INFO);
      status = ioring_register_buffers(ring, count, information);
      break;
    }

    default:
      status = STATUS_INVALID_INFO_CLASS;
      break;
  }

  ObDereferenceObject(ring);
  return status;
}

NTSTATUS NTAPI NtSubmitIoRing(HANDLE handle, ULONG flags, ULONG wait_operations,
                              PLARGE_INTEGER timeout)
{
  if (flags)
    return STATUS_INVALID_PARAMETER;

  LARGE_INTEGER wait = {};
  if (timeout && !NT_SUCCESS(ioring_read_caller(&wait, timeout, sizeof(wait))))
    return STATUS_ACCESS_VIOLATION;

  POBJECT_TYPE type = ioring_get_type();
  if (!type)
    return STATUS_INVALID_HANDLE;

  IORING_OBJECT *ring = nullptr;
  NTSTATUS status = ObReferenceHandle(handle, type, KeGetPreviousMode(),
                                      (PVOID *)&ring, nullptr);
  if (!NT_SUCCESS(status))
    return status;

  if (ring->Owner != PsCurrentProcess() || !ring->SqUser || !ring->CqUser) {
    ObDereferenceObject(ring);
    return STATUS_ACCESS_DENIED;
  }
  if (wait_operations > ring->CqSize) {
    ObDereferenceObject(ring);
    return STATUS_INVALID_PARAMETER;
  }

  ULONG sq_head = 0;
  ULONG sq_tail = 0;
  ULONG cq_head = 0;
  ULONG cq_tail = 0;

  PUCHAR sq_base = ring->SqUser;
  PUCHAR cq_base = ring->CqUser;

  status = ioring_read_caller(&sq_head, sq_base, sizeof(sq_head));
  if (NT_SUCCESS(status))
    status = ioring_read_caller(&sq_tail, sq_base + 4, sizeof(sq_tail));
  if (NT_SUCCESS(status))
    status = ioring_read_caller(&cq_head, cq_base, sizeof(cq_head));
  if (NT_SUCCESS(status))
    status = ioring_read_caller(&cq_tail, cq_base + 4, sizeof(cq_tail));
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(ring);
    return status;
  }

  ULONG pending = sq_tail - sq_head;
  if (pending > ring->SqSize)
    pending = ring->SqSize;

  ULONG posted = 0;
  for (ULONG i = 0; i < pending; i++) {
    if ((cq_tail - cq_head) >= ring->CqSize)
      break;

    ULONG sq_idx = sq_head & ring->SqMask;
    NT_IORING_SQE sqe = {};
    status = ioring_read_caller(
      &sqe, sq_base + offsetof(NT_IORING_SUBMISSION_QUEUE, Entries) +
      (SIZE_T)sq_idx * sizeof(NT_IORING_SQE), sizeof(sqe));
    if (!NT_SUCCESS(status))
      break;

    sq_head++;
    status = ioring_write_caller(sq_base, &sq_head, sizeof(sq_head));
    if (!NT_SUCCESS(status))
      break;

    ULONG_PTR info = 0;
    NTSTATUS op_status = ioring_exec_sqe(ring, &sqe, &info);

    NT_IORING_CQE cqe = {};
    cqe.UserData = sqe.UserData;
    cqe.ResultCode = op_status;
    cqe.Information = info;

    ULONG cq_idx = cq_tail & ring->CqMask;
    status = ioring_write_caller(
      cq_base + offsetof(NT_IORING_COMPLETION_QUEUE, Entries) +
      (SIZE_T)cq_idx * sizeof(NT_IORING_CQE), &cqe, sizeof(cqe));
    if (!NT_SUCCESS(status))
      break;

    cq_tail++;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    status = ioring_write_caller(cq_base + 4, &cq_tail, sizeof(cq_tail));
    if (!NT_SUCCESS(status))
      break;
    posted++;
  }

  if (posted && ring->CompletionEvent)
    KeSetEvent(ring->CompletionEvent, IO_NO_INCREMENT, FALSE);

  if (NT_SUCCESS(status) && wait_operations) {
    ULONG available = cq_tail - cq_head;
    if (available < wait_operations) {
      status = KeWaitForSingleObject(&ring->WaitEvent, WrIoRing, UserMode,
                                     FALSE, timeout ? &wait : nullptr);
      if (status == STATUS_WAIT_0)
        status = STATUS_SUCCESS;
    }
  }

  ObDereferenceObject(ring);
  return status;
}

#define FO_REMOTE_ORIGIN_TAIL_ 0x01000000u
#define FO_EXT_OPLOCK_KEY_SLOT_ 9u

typedef struct _IO_OPLOCK_KEY_CTX {
  USHORT Version;
  USHORT Flags;
  GUID ParentOplockKey;
  GUID TargetOplockKey;
} IO_OPLOCK_KEY_CTX;

BOOLEAN NTAPI IoUpdateLinkShareAccessEx(PFILE_OBJECT file, PSHARE_ACCESS share,
                                        PVOID link, ULONG flags);
void NTAPI IoRemoveLinkShareAccessEx(PFILE_OBJECT file, PSHARE_ACCESS share,
                                     PVOID link, ULONG flags);

ULONG IoReadOperationCount;
ULONG IoWriteOperationCount;
LARGE_INTEGER IoReadTransferCount;
LARGE_INTEGER IoWriteTransferCount;
#ifdef MIME_KERNEL_LAYOUT
[[gnu::section("CACHEALI")]] KSPIN_LOCK IoStatisticsLock;
#else
KSPIN_LOCK IoStatisticsLock;
#endif
KI_ALMOSTRO POBJECT_TYPE IoAdapterObjectType;
KI_ALMOSTRO POBJECT_TYPE IoDeviceHandlerObjectType;
KI_ALMOSTRO ULONG IoDeviceHandlerObjectSize;

BOOLEAN NTAPI IoIsFileOriginRemote(PFILE_OBJECT file)
{
  if (!file)
    return FALSE;

  return (file->Flags & FO_REMOTE_ORIGIN_TAIL_) != 0;
}

NTSTATUS NTAPI IoSetFileObjectIgnoreSharing(PFILE_OBJECT file)
{
  if (!file)
    return STATUS_INVALID_PARAMETER;

  PULONG ext = (PULONG)FsRtlpFileObjectExtension(file, TRUE);
  if (!ext)
    return STATUS_INSUFFICIENT_RESOURCES;

  __atomic_or_fetch(&ext[0], FO_EXT_IGNORE_SHARING_BIT, __ATOMIC_ACQ_REL);
  return STATUS_SUCCESS;
}

PVOID NTAPI IoGetOplockKeyContext(PFILE_OBJECT file)
{
  if (!file || !file->FileObjectExtension)
    return nullptr;

  PVOID *ext = (PVOID *)file->FileObjectExtension;
  IO_OPLOCK_KEY_CTX *ctx =
    __atomic_load_n(&ext[FO_EXT_OPLOCK_KEY_SLOT_], __ATOMIC_ACQUIRE);
  if (!ctx || !(ctx->Flags & 2u))
    return nullptr;

  return &ctx->TargetOplockKey;
}

PVOID NTAPI IoGetOplockKeyContextEx(PFILE_OBJECT file)
{
  if (!file || !file->FileObjectExtension)
    return nullptr;

  PVOID *ext = (PVOID *)file->FileObjectExtension;
  IO_OPLOCK_KEY_CTX *ctx =
    __atomic_load_n(&ext[FO_EXT_OPLOCK_KEY_SLOT_], __ATOMIC_ACQUIRE);
  if (!ctx || !(ctx->Flags & 3u))
    return nullptr;

  return ctx;
}

void NTAPI IoRemoveLinkShareAccess(PFILE_OBJECT file, PSHARE_ACCESS share,
                                   PVOID link_share)
{
  IoRemoveLinkShareAccessEx(file, share, link_share, 0);
}

void NTAPI IoUpdateLinkShareAccess(PFILE_OBJECT file, PSHARE_ACCESS share,
                                   PVOID link_share)
{
  IoUpdateLinkShareAccessEx(file, share, link_share, 0);
}
