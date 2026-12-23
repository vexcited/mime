#include <mime/ddk.h>
#include <mime/ntse.h>
#include "rtl.h"

#define FLT_TAG 'nfMF'
#define FLT_SD_TAG 'dsMF'
#define FLT_RP_TAG 'prMF'

#define STATUS_FLT_NOT_INITIALIZED ((NTSTATUS)0xC01C0001L)
#define STATUS_FLT_INVALID_NAME_REQUEST ((NTSTATUS)0xC01C0005L)
#define STATUS_FLT_NOT_SAFE_TO_POST_OPERATION ((NTSTATUS)0xC01C000AL)
#define STATUS_FLT_DELETING_OBJECT ((NTSTATUS)0xC01C000BL)
#define STATUS_FLT_MUST_BE_NONPAGED_POOL ((NTSTATUS)0xC01C000CL)
#define STATUS_FLT_DUPLICATE_ENTRY ((NTSTATUS)0xC01C000DL)
#define STATUS_FLT_CBDQ_DISABLED ((NTSTATUS)0xC01C000EL)
#define STATUS_FLT_DO_NOT_ATTACH ((NTSTATUS)0xC01C000FL)
#define INSTANCE_FLAG_DISABLE_AUTOMATIC_ATTACHMENT 0x1u
#define INSTANCE_FLAG_DISABLE_MANUAL_ATTACHMENT 0x2u
#define STATUS_FLT_DO_NOT_DETACH ((NTSTATUS)0xC01C0010L)
#define STATUS_FLT_INSTANCE_ALTITUDE_COLLISION ((NTSTATUS)0xC01C0011L)
#define STATUS_FLT_INSTANCE_NAME_COLLISION ((NTSTATUS)0xC01C0012L)
#define STATUS_FLT_FILTER_NOT_FOUND ((NTSTATUS)0xC01C0013L)
#define STATUS_FLT_VOLUME_NOT_FOUND ((NTSTATUS)0xC01C0014L)
#define STATUS_FLT_INSTANCE_NOT_FOUND ((NTSTATUS)0xC01C0015L)
#define STATUS_FLT_CONTEXT_ALREADY_DEFINED ((NTSTATUS)0xC01C0016L)
#define STATUS_FLT_NO_DEVICE_OBJECT ((NTSTATUS)0xC01C0019L)
#define STATUS_FLT_VOLUME_ALREADY_MOUNTED ((NTSTATUS)0xC01C001AL)
#define STATUS_FLT_ALREADY_ENLISTED ((NTSTATUS)0xC01C001BL)
#define STATUS_FLT_NO_WAITER_FOR_REPLY ((NTSTATUS)0xC01C0020L)
#define STATUS_FLT_INVALID_ASYNCHRONOUS_REQUEST ((NTSTATUS)0xC01C0003L)
#define STATUS_FLT_DISALLOW_FAST_IO ((NTSTATUS)0xC01C0004L)
#define STATUS_PORT_DISCONNECTED_ ((NTSTATUS)0xC0000037L)
#define STATUS_CONNECTION_REFUSED_ ((NTSTATUS)0xC0000236L)
#define STATUS_INVALID_BUFFER_SIZE_ ((NTSTATUS)0xC0000206L)
#define STATUS_INVALID_PARAMETER_1_ ((NTSTATUS)0xC00000EFL)
#define STATUS_INVALID_PARAMETER_2_ ((NTSTATUS)0xC00000F0L)
#define STATUS_INVALID_PARAMETER_3_ ((NTSTATUS)0xC00000F1L)
#define STATUS_INVALID_PARAMETER_4_ ((NTSTATUS)0xC00000F2L)
#define STATUS_INVALID_PARAMETER_11_ ((NTSTATUS)0xC00000F9L)
#define STATUS_MORE_PROCESSING_REQUIRED_ ((NTSTATUS)0xC0000016L)
#define STATUS_NO_MORE_ENTRIES_ ((NTSTATUS)0x8000001AL)
#define STATUS_RANGE_NOT_LOCKED_ ((NTSTATUS)0xC000007EL)
#define STATUS_IO_REPARSE_TAG_INVALID_ ((NTSTATUS)0xC0000276L)
#define STATUS_IO_REPARSE_TAG_MISMATCH_ ((NTSTATUS)0xC0000277L)
#define STATUS_IO_REPARSE_DATA_INVALID_ ((NTSTATUS)0xC0000278L)

#define FLT_MAGIC_FILTER 0x544C4646u
#define FLT_MAGIC_VOLUME 0x544C4656u
#define FLT_MAGIC_INSTANCE 0x544C4649u
#define FLT_MAGIC_PORT 0x544C4650u
#define FLT_MAGIC_CTX 0x544C4643u
#define FLT_MAGIC_CBD 0x544C4644u
#define FLT_MAGIC_GWI 0x544C4647u
#define FLT_MAGIC_DWI 0x544C4657u

extern IMAGE_DOS_HEADER __ImageBase;
extern NTKERNELAPI PSE_EXPORTS SeExports;
extern NTKERNELAPI POBJECT_TYPE IoDriverObjectType;

NTKERNELAPI PEPROCESS NTAPI IoThreadToProcess(PETHREAD thread);
NTKERNELAPI NTSTATUS NTAPI IoGetDiskDeviceObject(PDEVICE_OBJECT fs_device,
                                                 PDEVICE_OBJECT *disk);
NTKERNELAPI void NTAPI FsRtlRegisterFltMgrCalls(PVOID calls);
NTKERNELAPI NTSTATUS NTAPI ZwCreateDirectoryObject(
    PHANDLE directory_handle, ACCESS_MASK desired_access,
    POBJECT_ATTRIBUTES object_attributes);
NTKERNELAPI NTSTATUS NTAPI ZwOpenSymbolicLinkObject(
    PHANDLE link_handle, ACCESS_MASK desired_access,
    POBJECT_ATTRIBUTES object_attributes);
NTKERNELAPI NTSTATUS NTAPI ZwQuerySymbolicLinkObject(
    HANDLE link_handle, PUNICODE_STRING link_target, PULONG returned_length);
NTKERNELAPI NTSTATUS NTAPI ZwSetInformationFile(HANDLE file,
                                                PIO_STATUS_BLOCK iosb,
                                                PVOID info, ULONG length,
                                                FILE_INFORMATION_CLASS klass);
NTKERNELAPI NTSTATUS NTAPI ZwFlushBuffersFile(HANDLE file,
                                              PIO_STATUS_BLOCK iosb);
NTKERNELAPI NTSTATUS NTAPI ZwFlushBuffersFileEx(HANDLE file, ULONG flags,
                                                PVOID parameters, ULONG length,
                                                PIO_STATUS_BLOCK iosb);
NTKERNELAPI NTSTATUS NTAPI ZwQueryVolumeInformationFile(
    HANDLE file, PIO_STATUS_BLOCK iosb, PVOID fs_info, ULONG length,
    FS_INFORMATION_CLASS klass);
NTKERNELAPI NTSTATUS NTAPI ZwFsControlFile(
    HANDLE file, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context,
    PIO_STATUS_BLOCK iosb, ULONG code, PVOID input, ULONG in_length,
    PVOID output, ULONG out_length);
NTKERNELAPI NTSTATUS NTAPI ZwQueryDirectoryFileEx(
    HANDLE file, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context,
    PIO_STATUS_BLOCK iosb, PVOID info, ULONG length,
    FILE_INFORMATION_CLASS klass, ULONG flags, PUNICODE_STRING pattern);
NTKERNELAPI NTSTATUS NTAPI ZwQueryEaFile(
    HANDLE file, PIO_STATUS_BLOCK iosb, PVOID buffer, ULONG length,
    BOOLEAN single, PVOID ea_list, ULONG ea_list_length, PULONG ea_index,
    BOOLEAN restart);
NTKERNELAPI NTSTATUS NTAPI ZwSetEaFile(HANDLE file, PIO_STATUS_BLOCK iosb,
                                       PVOID buffer, ULONG length);
NTKERNELAPI NTSTATUS NTAPI ZwQueryInformationByName(
    POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb, PVOID info,
    ULONG length, FILE_INFORMATION_CLASS klass);
NTKERNELAPI NTSTATUS NTAPI ZwQuerySecurityObject(
    HANDLE handle, SECURITY_INFORMATION info, PSECURITY_DESCRIPTOR descriptor,
    ULONG length, PULONG returned);
NTKERNELAPI NTSTATUS NTAPI ZwSetSecurityObject(
    HANDLE handle, SECURITY_INFORMATION info, PSECURITY_DESCRIPTOR descriptor);

NTKERNELAPI void NTAPI ExAcquirePushLockExclusiveEx(PEX_PUSH_LOCK lock,
                                                    ULONG flags);
NTKERNELAPI void NTAPI ExAcquirePushLockSharedEx(PEX_PUSH_LOCK lock,
                                                 ULONG flags);
NTKERNELAPI void NTAPI ExReleasePushLockEx(PEX_PUSH_LOCK lock, ULONG flags);

typedef struct _WORK_QUEUE_ITEM {
  LIST_ENTRY List;
  void(NTAPI *WorkerRoutine)(PVOID parameter);
  PVOID Parameter;
} WORK_QUEUE_ITEM, *PWORK_QUEUE_ITEM;

NTKERNELAPI void NTAPI ExQueueWorkItem(PWORK_QUEUE_ITEM item, ULONG type);

typedef struct _ECP_LIST {
  ULONG Signature;
  ULONG Flags;
  LIST_ENTRY EcpList;
} ECP_LIST, *PECP_LIST;

typedef void(NTAPI *PFSRTL_EXTRA_CREATE_PARAMETER_CLEANUP_CALLBACK)(
    PVOID ecp_context, const GUID *ecp_type);

NTKERNELAPI void NTAPI FsRtlAcknowledgeEcp(PVOID context);
NTKERNELAPI NTSTATUS NTAPI FsRtlAllocateExtraCreateParameter(
    const GUID *type, ULONG size, ULONG flags,
    PFSRTL_EXTRA_CREATE_PARAMETER_CLEANUP_CALLBACK cleanup, ULONG tag,
    PVOID *context);
NTKERNELAPI NTSTATUS NTAPI FsRtlAllocateExtraCreateParameterFromLookasideList(
    const GUID *type, ULONG size, ULONG flags,
    PFSRTL_EXTRA_CREATE_PARAMETER_CLEANUP_CALLBACK cleanup, PVOID lookaside,
    PVOID *context);
NTKERNELAPI NTSTATUS NTAPI FsRtlAllocateExtraCreateParameterList(
    ULONG flags, PECP_LIST *list);
NTKERNELAPI void NTAPI FsRtlDeleteExtraCreateParameterLookasideList(
    PVOID lookaside, ULONG flags);
NTKERNELAPI NTSTATUS NTAPI FsRtlFindExtraCreateParameter(
    PECP_LIST list, const GUID *type, PVOID *context, ULONG *size);
NTKERNELAPI void NTAPI FsRtlFreeExtraCreateParameter(PVOID context);
NTKERNELAPI void NTAPI FsRtlFreeExtraCreateParameterList(PECP_LIST list);
NTKERNELAPI NTSTATUS NTAPI FsRtlGetEcpListFromIrp(PIRP irp, PECP_LIST *list);
NTKERNELAPI NTSTATUS NTAPI FsRtlGetNextExtraCreateParameter(
    PECP_LIST list, PVOID current, GUID *next_type, PVOID *next_context,
    ULONG *next_size);
NTKERNELAPI void NTAPI FsRtlInitExtraCreateParameterLookasideList(
    PVOID lookaside, ULONG flags, SIZE_T size, ULONG tag);
NTKERNELAPI NTSTATUS NTAPI FsRtlInsertExtraCreateParameter(PECP_LIST list,
                                                           PVOID context);
NTKERNELAPI BOOLEAN NTAPI FsRtlIsEcpAcknowledged(PVOID context);
NTKERNELAPI BOOLEAN NTAPI FsRtlIsEcpFromUserMode(PVOID context);
NTKERNELAPI void NTAPI FsRtlPrepareToReuseEcp(PVOID context);
NTKERNELAPI NTSTATUS NTAPI FsRtlRemoveExtraCreateParameter(
    PECP_LIST list, const GUID *type, PVOID *context, ULONG *size);
NTKERNELAPI NTSTATUS NTAPI FsRtlSetEcpListIntoIrp(PIRP irp, PECP_LIST list);

typedef struct _FILE_LOCK_INFO {
  LARGE_INTEGER StartingByte;
  LARGE_INTEGER Length;
  BOOLEAN ExclusiveLock;
  ULONG Key;
  PFILE_OBJECT FileObject;
  PVOID ProcessId;
  LARGE_INTEGER EndingByte;
} FILE_LOCK_INFO, *PFILE_LOCK_INFO;
MIME_STATIC_ASSERT(sizeof(FILE_LOCK_INFO) == 0x30, "FILE_LOCK_INFO");

typedef NTSTATUS(NTAPI *PCOMPLETE_LOCK_IRP_ROUTINE)(PVOID context, PIRP irp);
typedef void(NTAPI *PUNLOCK_ROUTINE)(PVOID context, PFILE_LOCK_INFO info);

typedef struct _FILE_LOCK {
  PCOMPLETE_LOCK_IRP_ROUTINE CompleteLockIrpRoutine;
  PUNLOCK_ROUTINE UnlockRoutine;
  BOOLEAN FastIoIsQuestionable;
  BOOLEAN SpareC[3];
  PVOID LockInformation;
  FILE_LOCK_INFO LastReturnedLockInfo;
  PVOID LastReturnedLock;
  volatile LONG LockRequestsInProgress;
} FILE_LOCK, *PFILE_LOCK;
MIME_STATIC_ASSERT(sizeof(FILE_LOCK) == 0x60, "FILE_LOCK");

NTKERNELAPI void NTAPI FsRtlInitializeFileLock(
    PFILE_LOCK lock, PCOMPLETE_LOCK_IRP_ROUTINE complete,
    PUNLOCK_ROUTINE unlock);
NTKERNELAPI void NTAPI FsRtlUninitializeFileLock(PFILE_LOCK lock);
NTKERNELAPI BOOLEAN NTAPI FsRtlPrivateLock(
    PFILE_LOCK lock, PFILE_OBJECT file, PLARGE_INTEGER offset,
    PLARGE_INTEGER length, PEPROCESS process, ULONG key,
    BOOLEAN fail_immediately, BOOLEAN exclusive, PIO_STATUS_BLOCK iosb,
    PIRP irp, PVOID context, BOOLEAN already_synchronized);
NTKERNELAPI NTSTATUS NTAPI FsRtlFastUnlockSingle(
    PFILE_LOCK lock, PFILE_OBJECT file, PLARGE_INTEGER offset,
    PLARGE_INTEGER length, PEPROCESS process, ULONG key, PVOID context,
    BOOLEAN already_synchronized);
NTKERNELAPI NTSTATUS NTAPI FsRtlFastUnlockAll(
    PFILE_LOCK lock, PFILE_OBJECT file, PEPROCESS process, PVOID context);
NTKERNELAPI NTSTATUS NTAPI FsRtlFastUnlockAllByKey(
    PFILE_LOCK lock, PFILE_OBJECT file, PEPROCESS process, ULONG key,
    PVOID context);
NTKERNELAPI BOOLEAN NTAPI FsRtlFastCheckLockForRead(
    PFILE_LOCK lock, PLARGE_INTEGER offset, PLARGE_INTEGER length, ULONG key,
    PFILE_OBJECT file, PEPROCESS process);
NTKERNELAPI BOOLEAN NTAPI FsRtlFastCheckLockForWrite(
    PFILE_LOCK lock, PLARGE_INTEGER offset, PLARGE_INTEGER length, ULONG key,
    PFILE_OBJECT file, PEPROCESS process);
NTKERNELAPI NTSTATUS NTAPI FsRtlCancellableWaitForSingleObject(
    PVOID object, PLARGE_INTEGER timeout, PIRP irp);

NTKERNELAPI BOOLEAN NTAPI IoCancelIrp(PIRP irp);
NTKERNELAPI BOOLEAN NTAPI IoIs32bitProcess(PIRP irp);
NTKERNELAPI NTSTATUS NTAPI IoGetRequestorSessionId(PIRP irp, PULONG session);
NTKERNELAPI ULONG NTAPI PsGetProcessSessionId(PEPROCESS process);
NTKERNELAPI ULONG NTAPI IoGetIoPriorityHint(PIRP irp);
NTKERNELAPI NTSTATUS NTAPI IoSetIoPriorityHint(PIRP irp, ULONG hint);
NTKERNELAPI NTSTATUS NTAPI IoSetIoPriorityHintIntoFileObject(
    PFILE_OBJECT file, ULONG hint);
NTKERNELAPI NTSTATUS NTAPI IoSetIoPriorityHintIntoThread(
    PETHREAD thread, ULONG hint);

typedef struct _IO_PRIORITY_INFO {
  ULONG Size;
  ULONG ThreadPriority;
  ULONG PagePriority;
  ULONG IoPriority;
} IO_PRIORITY_INFO, *PIO_PRIORITY_INFO;

NTKERNELAPI NTSTATUS NTAPI IoRetrievePriorityInfo(
    PIRP irp, PFILE_OBJECT file, PETHREAD thread, PIO_PRIORITY_INFO info);
NTKERNELAPI NTSTATUS NTAPI IoGetActivityIdIrp(PIRP irp, GUID *guid);
NTKERNELAPI NTSTATUS NTAPI IoSetActivityIdIrp(PIRP irp, const GUID *guid);
NTKERNELAPI const GUID *NTAPI IoSetActivityIdThread(const GUID *activity);
NTKERNELAPI NTSTATUS NTAPI IoPropagateActivityIdToThread(
    PIRP irp, GUID *activity, const GUID **original);
NTKERNELAPI void NTAPI IoPropagateIrpExtension(
    PIRP source, PIRP destination, ULONG flags);
NTKERNELAPI NTSTATUS NTAPI IoGetFsZeroingOffset(PIRP irp, PULONG offset);
NTKERNELAPI NTSTATUS NTAPI IoSetFsZeroingOffsetRequired(PIRP irp);
NTKERNELAPI PIRP NTAPI IoGetTopLevelIrp(void);
NTKERNELAPI BOOLEAN NTAPI IoIsOperationSynchronous(PIRP irp);

static PVOID flt_mdl_va(PMDL mdl)
{
  if (!mdl)
    return nullptr;
  if (mdl->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL))
    return mdl->MappedSystemVa;
  return MmMapLockedPagesSpecifyCache(mdl, KernelMode, MmCached, nullptr, FALSE,
                                      16);
}

#define FLT_MAX_OPS 64
#define FLT_MAX_ACTIVE_CALLS 64
#define IRP_MJ_OPERATION_END 0x80u
#define IRP_MJ_RELEASE_FOR_SECTION_SYNCHRONIZATION 0xFEu
#define IRP_MJ_ACQUIRE_FOR_SECTION_SYNCHRONIZATION 0xFFu
#define FLTFL_CALLBACK_DATA_IRP_OPERATION 0x00000001u
#define FLTFL_CALLBACK_DATA_FS_FILTER_OPERATION 0x00000004u

#define FLT_PREOP_SUCCESS_WITH_CALLBACK 0u
#define FLT_PREOP_SUCCESS_NO_CALLBACK 1u
#define FLT_PREOP_PENDING 2u
#define FLT_PREOP_DISALLOW_FASTIO 3u
#define FLT_PREOP_COMPLETE 4u
#define FLT_PREOP_SYNCHRONIZE 5u
#define FLT_PREOP_DISALLOW_FSFILTER_IO 6u

#define FLT_POSTOP_FINISHED_PROCESSING 0u
#define FLT_POSTOP_MORE_PROCESSING_REQUIRED 1u

#define FLTFL_CALLBACK_DATA_FAST_IO_OPERATION 0x00000002u
#define FLTFL_CALLBACK_DATA_SYSTEM_BUFFER 0x00000008u
#define FLTFL_CALLBACK_DATA_GENERATED_IO 0x00010000u
#define FLTFL_CALLBACK_DATA_REISSUED_IO 0x00020000u
#define FLTFL_CALLBACK_DATA_POST_OPERATION 0x00040000u
#define FLTFL_CALLBACK_DATA_DRAINING_IO 0x00080000u

#define FLTFL_IO_OPERATION_NON_CACHED 0x00000001u
#define FLTFL_IO_OPERATION_PAGING 0x00000002u
#define FLTFL_IO_OPERATION_DO_NOT_UPDATE_BYTE_OFFSET 0x00000004u
#define FLTFL_IO_OPERATION_SYNCHRONOUS_PAGING 0x00000008u

#define FO_WRITE_THROUGH_ 0x00000010u
#define IRP_SYNCHRONOUS_PAGING_IO_ 0x00000040u
#define SL_WRITE_THROUGH_ 0x04u
#define SL_FORCE_ACCESS_CHECK_ 0x01u
#define FILE_WRITE_TO_END_OF_FILE_ (-1)
#define FILE_USE_FILE_POINTER_ (-2)

#define FLT_FSTYPE_UNKNOWN 0u
#define FLT_FSTYPE_RAW 1u
#define FLT_FSTYPE_NTFS 2u
#define FLT_FSTYPE_FAT 3u
#define FLT_FSTYPE_CDFS 4u
#define FLT_FSTYPE_UDFS 5u
#define FLT_FSTYPE_LANMAN 6u
#define FLT_FSTYPE_WEBDAV 7u
#define FLT_FSTYPE_RDPDR 8u
#define FLT_FSTYPE_NFS 9u
#define FLT_FSTYPE_MS_NETWARE 10u
#define FLT_FSTYPE_NETWARE 11u
#define FLT_FSTYPE_BSUDF 12u
#define FLT_FSTYPE_MUP 13u
#define FLT_FSTYPE_RSFX 14u
#define FLT_FSTYPE_ROXIO_UDF1 15u
#define FLT_FSTYPE_ROXIO_UDF2 16u
#define FLT_FSTYPE_ROXIO_UDF3 17u
#define FLT_FSTYPE_TACIT 18u
#define FLT_FSTYPE_FS_REC 19u
#define FLT_FSTYPE_INCD 20u
#define FLT_FSTYPE_INCD_FAT 21u
#define FLT_FSTYPE_EXFAT 22u
#define FLT_FSTYPE_PSFS 23u
#define FLT_FSTYPE_GPFS 24u
#define FLT_FSTYPE_NPFS 25u
#define FLT_FSTYPE_MSFS 26u
#define FLT_FSTYPE_CSVFS 27u
#define FLT_FSTYPE_REFS 28u
#define FLT_FSTYPE_OPENAFS 29u
#define FLT_FSTYPE_CIMFS 30u

NTKERNELAPI NTSTATUS NTAPI IoCreateDriver(PCWSTR name, PDRIVER_INITIALIZE init,
                                          PDRIVER_OBJECT *out);
#if !defined(__aarch64__)
NTKERNELAPI LONG NTAPI RtlCompareAltitudes(PCUNICODE_STRING first,
                                           PCUNICODE_STRING second);
#endif

static LONG flt_compare_altitudes(PCUNICODE_STRING first,
                                  PCUNICODE_STRING second)
{
#if !defined(__aarch64__)
  return RtlCompareAltitudes(first, second);
#else
  const WCHAR *a = first->Buffer;
  const WCHAR *b = second->Buffer;
  LONG na = first->Length / sizeof(WCHAR);
  LONG nb = second->Length / sizeof(WCHAR);
  LONG wa = 0;
  LONG wb = 0;
  while (wa < na && a[wa] != L'.') {
    wa++;
  }
  while (wb < nb && b[wb] != L'.') {
    wb++;
  }
  while (wa > 0 && *a == L'0') {
    a++;
    wa--;
    na--;
  }
  while (wb > 0 && *b == L'0') {
    b++;
    wb--;
    nb--;
  }
  if (wa != wb) {
    return wa > wb ? 1 : -1;
  }
  for (LONG i = 0; i < wa; i++) {
    if (a[i] != b[i]) {
      return a[i] > b[i] ? 1 : -1;
    }
  }
  LONG fa = na - wa - 1 > 0 ? na - wa - 1 : 0;
  LONG fb = nb - wb - 1 > 0 ? nb - wb - 1 : 0;
  for (LONG i = na - 1; i > wa && a[i] == L'0'; i--) {
    fa--;
  }
  for (LONG i = nb - 1; i > wb && b[i] == L'0'; i--) {
    fb--;
  }
  for (LONG i = 0; i < fa && i < fb; i++) {
    if (a[wa + 1 + i] != b[wb + 1 + i]) {
      return a[wa + 1 + i] > b[wb + 1 + i] ? 1 : -1;
    }
  }
  if (fa == fb) {
    return 0;
  }
  return fa > fb ? 1 : -1;
#endif
}

typedef NTSTATUS(NTAPI *PFLT_FILTER_UNLOAD_CALLBACK)(ULONG flags);
typedef void(NTAPI *PFLT_CONTEXT_CLEANUP_CALLBACK)(PVOID context,
                                                   USHORT context_type);
typedef PVOID(NTAPI *PFLT_CONTEXT_ALLOCATE_CALLBACK)(POOL_TYPE pool_type,
                                                     SIZE_T size,
                                                     USHORT context_type);
typedef void(NTAPI *PFLT_CONTEXT_FREE_CALLBACK)(PVOID pool,
                                                USHORT context_type);

typedef struct _FLT_CONTEXT_REGISTRATION {
  USHORT ContextType;
  USHORT Flags;
  PFLT_CONTEXT_CLEANUP_CALLBACK ContextCleanupCallback;
  SIZE_T Size;
  ULONG PoolTag;
  PFLT_CONTEXT_ALLOCATE_CALLBACK ContextAllocateCallback;
  PFLT_CONTEXT_FREE_CALLBACK ContextFreeCallback;
  PVOID Reserved1;
} FLT_CONTEXT_REGISTRATION;
MIME_STATIC_ASSERT(sizeof(FLT_CONTEXT_REGISTRATION) == 0x38,
                   "FLT_CONTEXT_REGISTRATION");

#define FLT_CONTEXT_END 0xFFFFu
#define FLT_MAX_CTX_REGS 16u

typedef struct _FLT_PORT FLT_PORT, *PFLT_PORT;
typedef NTSTATUS(NTAPI *PFLT_CONNECT_NOTIFY)(
  PFLT_PORT client_port, PVOID server_cookie, PVOID conn_ctx,
  ULONG conn_ctx_size, PVOID *conn_cookie);
typedef void(NTAPI *PFLT_DISCONNECT_NOTIFY)(PVOID conn_cookie);
typedef NTSTATUS(NTAPI *PFLT_MESSAGE_NOTIFY)(
  PVOID port_cookie, PVOID in_buf, ULONG in_len, PVOID out_buf, ULONG out_len,
  PULONG ret_out_len);

#define IOCTL_FLT_SEND_MESSAGE     0x0008801Bu
#define IOCTL_FLT_GET_MESSAGE_WIN  0x0008401Fu
#define IOCTL_FLT_GET_MESSAGE      0x0008801Fu
#define IOCTL_FLT_REPLY_MESSAGE    0x00088023u
#define FLT_PORT_CONNECT_ACCESS    0x00000001u
#define FLT_PORT_ALL_ACCESS_MASK   0x001F0001u

typedef struct _FLT_FILTER FLT_FILTER, *PFLT_FILTER;
typedef struct _FLT_VOLUME FLT_VOLUME, *PFLT_VOLUME;
typedef struct _FLT_INSTANCE FLT_INSTANCE, *PFLT_INSTANCE;
typedef struct _FLT_CALLBACK_DATA FLT_CALLBACK_DATA, *PFLT_CALLBACK_DATA;

typedef struct _FLT_RELATED_OBJECTS {
  USHORT Size;
  USHORT TransactionContext;
  PFLT_FILTER Filter;
  PFLT_VOLUME Volume;
  PFLT_INSTANCE Instance;
  PFILE_OBJECT FileObject;
  PVOID Transaction;
} FLT_RELATED_OBJECTS, *PFLT_RELATED_OBJECTS;
MIME_STATIC_ASSERT(sizeof(FLT_RELATED_OBJECTS) == 0x30, "FLT_RELATED_OBJECTS");

typedef ULONG(NTAPI *PFLT_PRE_OPERATION_CALLBACK)(
    PFLT_CALLBACK_DATA data, const FLT_RELATED_OBJECTS *related,
    PVOID *completion_context);
typedef ULONG(NTAPI *PFLT_POST_OPERATION_CALLBACK)(
    PFLT_CALLBACK_DATA data, const FLT_RELATED_OBJECTS *related,
    PVOID completion_context, ULONG flags);
typedef NTSTATUS(NTAPI *PFLT_INSTANCE_SETUP_CALLBACK)(
    const FLT_RELATED_OBJECTS *related, ULONG flags, ULONG volume_device_type,
    ULONG volume_fs_type);
typedef NTSTATUS(NTAPI *PFLT_INSTANCE_QUERY_TEARDOWN_CALLBACK)(
    const FLT_RELATED_OBJECTS *related, ULONG flags);
typedef void(NTAPI *PFLT_INSTANCE_TEARDOWN_CALLBACK)(
    const FLT_RELATED_OBJECTS *related, ULONG flags);
typedef NTSTATUS(NTAPI *PFLT_TRANSACTION_NOTIFICATION_CALLBACK)(
    const FLT_RELATED_OBJECTS *related, PVOID transaction_context,
    ULONG notification_mask);

typedef struct _FLT_OPERATION_REGISTRATION {
  UCHAR MajorFunction;
  ULONG Flags;
  PFLT_PRE_OPERATION_CALLBACK PreOperation;
  PFLT_POST_OPERATION_CALLBACK PostOperation;
  PVOID Reserved1;
} FLT_OPERATION_REGISTRATION;
MIME_STATIC_ASSERT(sizeof(FLT_OPERATION_REGISTRATION) == 0x20,
                   "FLT_OPERATION_REGISTRATION");

typedef struct FLT_OBJ_HDR {
  ULONG Magic;
  volatile LONG Refs;
} FLT_OBJ_HDR;

typedef struct _FLT_FILTER {
  FLT_OBJ_HDR Hdr;
  LIST_ENTRY Links;
  LIST_ENTRY Instances;
  PDRIVER_OBJECT Driver;
  const void *Registration;
  PFLT_FILTER_UNLOAD_CALLBACK FilterUnloadCallback;
  PFLT_INSTANCE_SETUP_CALLBACK InstanceSetupCallback;
  PFLT_INSTANCE_QUERY_TEARDOWN_CALLBACK InstanceQueryTeardownCallback;
  PFLT_INSTANCE_TEARDOWN_CALLBACK InstanceTeardownStartCallback;
  PFLT_INSTANCE_TEARDOWN_CALLBACK InstanceTeardownCompleteCallback;
  PFLT_TRANSACTION_NOTIFICATION_CALLBACK TransactionNotificationCallback;
  FLT_CONTEXT_REGISTRATION Contexts[FLT_MAX_CTX_REGS];
  ULONG ContextCount;
  UNICODE_STRING DefaultInstanceName;
  PWCHAR DefaultInstanceNameBuf;
  UNICODE_STRING DefaultAltitude;
  PWCHAR DefaultAltitudeBuf;
  FLT_OPERATION_REGISTRATION Operations[FLT_MAX_OPS];
  UCHAR OpMap[256];
  ULONG OperationCount;
  ULONG DefaultInstanceFlags;
  BOOLEAN Filtering;
} FLT_FILTER, *PFLT_FILTER;

typedef struct _FLT_VOLUME {
  FLT_OBJ_HDR Hdr;
  LIST_ENTRY Links;
  LIST_ENTRY HashLinks;
  LIST_ENTRY Instances;
  PDEVICE_OBJECT DeviceObject;
  PDEVICE_OBJECT DiskDeviceObject;
  UNICODE_STRING Name;
  PWCHAR NameBuf;
  UNICODE_STRING GuidName;
  PWCHAR GuidNameBuf;
  ULONG FsType;
  BOOLEAN IsSnapshot;
  BOOLEAN IsWritable;
} FLT_VOLUME, *PFLT_VOLUME;

typedef struct _FLT_INSTANCE {
  FLT_OBJ_HDR Hdr;
  LIST_ENTRY FilterLinks;
  LIST_ENTRY VolumeLinks;
  LIST_ENTRY HashLinks;
  PFLT_FILTER Filter;
  PFLT_VOLUME Volume;
  UNICODE_STRING InstanceName;
  PWCHAR InstanceNameBuf;
  UNICODE_STRING Altitude;
  PWCHAR AltitudeBuf;
  BOOLEAN Detached;
  BOOLEAN InHash;
} FLT_INSTANCE, *PFLT_INSTANCE;

typedef struct FLT_PORT_MSG {
  LIST_ENTRY MsgLinks;
  LIST_ENTRY ReplyLinks;
  ULONGLONG MessageId;
  PUCHAR Data;
  ULONG DataLength;
  PVOID ReplyBuf;
  ULONG ReplyCap;
  ULONG ReplyWritten;
  NTSTATUS ReplyStatus;
  BOOLEAN ExpectReply;
  BOOLEAN Delivered;
  BOOLEAN Replied;
  KEVENT DoneEvent;
} FLT_PORT_MSG;

struct _FLT_PORT {
  FLT_OBJ_HDR Hdr;
  LIST_ENTRY Links;
  LIST_ENTRY Clients;
  PFLT_FILTER Filter;
  struct _FLT_PORT *Server;
  PDEVICE_OBJECT DeviceObject;
  PSECURITY_DESCRIPTOR SecurityDescriptor;
  UNICODE_STRING Name;
  PWCHAR NameBuf;
  PVOID Cookie;
  PVOID ConnectionCookie;
  PFLT_CONNECT_NOTIFY ConnectNotify;
  PFLT_DISCONNECT_NOTIFY DisconnectNotify;
  PFLT_MESSAGE_NOTIFY MessageNotify;
  FAST_MUTEX Lock;
  KEVENT MessageReady;
  LIST_ENTRY MessageQueue;
  LIST_ENTRY ReplyQueue;
  volatile LONG64 NextMessageId;
  LONG MaxConnections;
  LONG ConnectionCount;
  BOOLEAN IsClient;
  BOOLEAN Disconnected;
  BOOLEAN Closed;
};

typedef struct FLT_CTX_HDR {
  ULONG Magic;
  USHORT Type;
  USHORT Flags;
  volatile LONG Refs;
  PFLT_FILTER Filter;
  SIZE_T Size;
  PFLT_CONTEXT_CLEANUP_CALLBACK CleanupCallback;
} FLT_CTX_HDR;

#define FLT_VOL_BUCKETS 64u
#define FLT_VOL_MASK (FLT_VOL_BUCKETS - 1u)
#define FLT_INST_BUCKETS 128u
#define FLT_INST_MASK (FLT_INST_BUCKETS - 1u)
#define FLT_CTX_BUCKETS 512u
#define FLT_CTX_MASK (FLT_CTX_BUCKETS - 1u)
#define FLT_POST_POOL_MAX 32u

static LIST_ENTRY g_filters = {&g_filters, &g_filters};
static LIST_ENTRY g_volumes = {&g_volumes, &g_volumes};
static LIST_ENTRY g_ports = {&g_ports, &g_ports};
static PDRIVER_OBJECT g_flt_port_driver;
static PDEVICE_OBJECT g_flt_msg_device;
static LIST_ENTRY g_volume_buckets[FLT_VOL_BUCKETS];
static LIST_ENTRY g_instance_buckets[FLT_INST_BUCKETS];
static LIST_ENTRY g_ctx_buckets[FLT_CTX_BUCKETS];
static FAST_MUTEX g_lock;
static EX_PUSH_LOCK g_ctx_lock;
static KSPIN_LOCK g_active_calls_lock;
static KSPIN_LOCK g_post_free_lock;
static volatile LONG g_lock_state;
static volatile LONG g_active_filters;
static volatile LONG g_active_op_counts[256];
static BOOLEAN g_calls_registered;

static void register_fltmgr_calls(void);
static PFLT_VOLUME flt_find_or_create_volume(PDEVICE_OBJECT dev);
static PFLT_INSTANCE flt_find_or_attach_instance(PFLT_FILTER filter,
                                                 PFLT_VOLUME volume);
static void flt_discover_volumes(void);

static inline ULONG flt_ptr_hash(ULONG_PTR v)
{
  ULONG64 x = (ULONG64)v;
  x ^= x >> 33;
  x *= 0xFF51AFD7ED558CCDull;
  x ^= x >> 33;
  return (ULONG)x;
}

static inline ULONG flt_vol_bucket(PDEVICE_OBJECT dev)
{
  return flt_ptr_hash((ULONG_PTR)dev) & FLT_VOL_MASK;
}

static inline ULONG flt_inst_bucket(PFLT_FILTER filter, PFLT_VOLUME volume)
{
  return flt_ptr_hash((ULONG_PTR)filter ^ ((ULONG_PTR)volume >> 3)) &
         FLT_INST_MASK;
}

static inline ULONG flt_ctx_bucket(USHORT type, PVOID key, PFLT_FILTER filter)
{
  ULONG64 mix =
      (ULONG64)(ULONG_PTR)key ^ ((ULONG64)(ULONG_PTR)filter << 7) ^ type;
  return flt_ptr_hash((ULONG_PTR)mix) & FLT_CTX_MASK;
}

static void ensure_flt_lock(void)
{
  if (__builtin_expect(__atomic_load_n(&g_lock_state, __ATOMIC_ACQUIRE) == 2,
                       1)) {
    return;
  }
  LONG expected = 0;
  if (__atomic_compare_exchange_n(&g_lock_state, &expected, 1, 0,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    ExInitializeFastMutex(&g_lock);
    ExInitializePushLock(&g_ctx_lock);
    KeInitializeSpinLock(&g_active_calls_lock);
    KeInitializeSpinLock(&g_post_free_lock);
    for (ULONG i = 0; i < FLT_VOL_BUCKETS; i++) {
      InitializeListHead(&g_volume_buckets[i]);
    }
    for (ULONG i = 0; i < FLT_INST_BUCKETS; i++) {
      InitializeListHead(&g_instance_buckets[i]);
    }
    for (ULONG i = 0; i < FLT_CTX_BUCKETS; i++) {
      InitializeListHead(&g_ctx_buckets[i]);
    }
    __atomic_store_n(&g_lock_state, 2, __ATOMIC_RELEASE);
    return;
  }
  while (__atomic_load_n(&g_lock_state, __ATOMIC_ACQUIRE) != 2) {
    __asm__ __volatile__("pause");
  }
}

NTSTATUS NTAPI FltObjectReference(PVOID flt_object)
{
  FLT_OBJ_HDR *hdr = flt_object;
  if (!hdr)
    return STATUS_INVALID_PARAMETER;
  if (hdr->Magic != FLT_MAGIC_FILTER && hdr->Magic != FLT_MAGIC_VOLUME &&
      hdr->Magic != FLT_MAGIC_INSTANCE && hdr->Magic != FLT_MAGIC_PORT)
    return STATUS_INVALID_PARAMETER;
  __atomic_add_fetch(&hdr->Refs, 1, __ATOMIC_RELAXED);
  return STATUS_SUCCESS;
}

void NTAPI FltObjectDereference(PVOID flt_object)
{
  FLT_OBJ_HDR *hdr = flt_object;
  if (!hdr)
    return;
  if (hdr->Magic != FLT_MAGIC_FILTER && hdr->Magic != FLT_MAGIC_VOLUME &&
      hdr->Magic != FLT_MAGIC_INSTANCE && hdr->Magic != FLT_MAGIC_PORT)
    return;
  if (__atomic_sub_fetch(&hdr->Refs, 1, __ATOMIC_ACQ_REL) != 0)
    return;
  if (hdr->Magic == FLT_MAGIC_FILTER) {
    PFLT_FILTER flt = flt_object;
    if (flt->DefaultInstanceNameBuf) {
      ExFreePool(flt->DefaultInstanceNameBuf);
    }
    if (flt->DefaultAltitudeBuf) {
      ExFreePool(flt->DefaultAltitudeBuf);
    }
  }
  else if (hdr->Magic == FLT_MAGIC_VOLUME) {
    PFLT_VOLUME vol = flt_object;
    if (vol->NameBuf)
      ExFreePool(vol->NameBuf);
    if (vol->GuidNameBuf)
      ExFreePool(vol->GuidNameBuf);
  }
  else if (hdr->Magic == FLT_MAGIC_INSTANCE) {
    PFLT_INSTANCE inst = flt_object;
    if (inst->InstanceNameBuf)
      ExFreePool(inst->InstanceNameBuf);
    if (inst->AltitudeBuf)
      ExFreePool(inst->AltitudeBuf);
  }
  else if (hdr->Magic == FLT_MAGIC_PORT) {
    PFLT_PORT port = flt_object;
    if (port->NameBuf) {
      ExFreePool(port->NameBuf);
    }
    if (port->SecurityDescriptor) {
      ExFreePool(port->SecurityDescriptor);
    }
  }
  hdr->Magic = 0;
  ExFreePool(flt_object);
}

/* the routines are this image's exports. */
static PVOID own_export(PCSTR name)
{
    PUCHAR base = (PUCHAR)&__ImageBase;
    PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)(base + __ImageBase.e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress)
        return nullptr;
    PIMAGE_EXPORT_DIRECTORY exports = (PIMAGE_EXPORT_DIRECTORY)(base + dir.VirtualAddress);
    PULONG names = (PULONG)(base + exports->AddressOfNames), functions = (PULONG)(base + exports->AddressOfFunctions);
    PUSHORT ordinals = (PUSHORT)(base + exports->AddressOfNameOrdinals);
    for (ULONG i = 0; i < exports->NumberOfNames; i++)
        if (!strcmp((const char *)base + names[i], name))
            return base + functions[ordinals[i]];
    return nullptr;
}

PVOID NTAPI FltGetRoutineAddress(PCSTR name)
{
    return name ? own_export(name) : nullptr;
}

static BOOLEAN flt_read_reg_sz(PCWSTR key_path, PCWSTR value_name,
                               PWCHAR out_buf, ULONG out_chars,
                               USHORT *out_bytes)
{
  UNICODE_STRING kname;
  RtlInitUnicodeString(&kname, key_path);
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(
    &oa, &kname, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
  HANDLE key = nullptr;
  if (!NT_SUCCESS(ZwOpenKey(&key, 0x00020019u, &oa))) {
    return FALSE;
  }
  UNICODE_STRING vname;
  RtlInitUnicodeString(&vname, value_name);
  UCHAR raw[512];
  ULONG result_len = 0;
  NTSTATUS st = ZwQueryValueKey(key, &vname, 2u, raw, sizeof(raw), &result_len);
  ZwClose(key);
  if (!NT_SUCCESS(st) || result_len < 12u) {
    return FALSE;
  }
  ULONG type = *(ULONG *)(raw + 4);
  ULONG data_len = *(ULONG *)(raw + 8);
  if ((type != 1u && type != 2u) || data_len < sizeof(WCHAR) ||
      12u + data_len > result_len) {
    return FALSE;
  }
  const WCHAR *src = (const WCHAR *)(raw + 12);
  ULONG chars = data_len / sizeof(WCHAR);
  while (chars > 0 && src[chars - 1] == 0) {
    chars--;
  }
  if (!chars || chars >= out_chars) {
    return FALSE;
  }
  memcpy(out_buf, src, chars * sizeof(WCHAR));
  out_buf[chars] = 0;
  *out_bytes = (USHORT)(chars * sizeof(WCHAR));
  return TRUE;
}

static BOOLEAN flt_read_reg_dword(PCWSTR key_path, PCWSTR value_name,
                                  PULONG out)
{
  UNICODE_STRING name;
  RtlInitUnicodeString(&name, key_path);
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(
    &oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
  HANDLE key;
  if (!NT_SUCCESS(ZwOpenKey(&key, 0x00020019u, &oa)))
    return FALSE;
  RtlInitUnicodeString(&name, value_name);
  struct {
    ULONG TitleIndex, Type, DataLength, Data;
  } value;
  ULONG result_len = 0;
  NTSTATUS st = ZwQueryValueKey(key, &name, 2u, &value, sizeof(value),
                                &result_len);
  ZwClose(key);
  if (!NT_SUCCESS(st) || value.Type != 4u ||
      value.DataLength != sizeof(value.Data))
    return FALSE;
  *out = value.Data;
  return TRUE;
}

static BOOLEAN flt_key_exists(PCWSTR key_path)
{
  UNICODE_STRING name;
  RtlInitUnicodeString(&name, key_path);
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(
    &oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
  HANDLE key;
  if (!NT_SUCCESS(ZwOpenKey(&key, 0x00020019u, &oa)))
    return FALSE;
  ZwClose(key);
  return TRUE;
}

static void flt_filter_leaf_name(PFLT_FILTER filter, const WCHAR **out_buf,
                                 USHORT *out_bytes);

/*
 * the key of an instance, or the one that holds them all without a name. the
 * Parameters key of the service comes first, and the service itself only when
 * there are no instances there. the caller frees the path.
 */
static PWCHAR flt_instance_key(PFLT_FILTER filter, PCUNICODE_STRING instance)
{
  static const PCWSTR places[] = {L"\\Parameters\\Instances", L"\\Instances"};
  const WCHAR *leaf = nullptr;
  USHORT leaf_bytes = 0;
  flt_filter_leaf_name(filter, &leaf, &leaf_bytes);
  SIZE_T chars = 96 + leaf_bytes / sizeof(WCHAR) +
                 (instance ? instance->Length / sizeof(WCHAR) : 0);
  PWCHAR path = ExAllocatePool2(POOL_FLAG_PAGED, chars * sizeof(WCHAR),
                                FLT_TAG);
  if (!path)
    return nullptr;
  for (ULONG i = 0; i < RTL_NUMBER_OF(places); i++) {
    int at = _snwprintf(
      path, chars,
      L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\%.*ls%ls",
      (int)(leaf_bytes / sizeof(WCHAR)), leaf, places[i]);
    if (!flt_key_exists(path))
      continue;
    if (instance)
      _snwprintf(path + at, chars - at, L"\\%.*ls",
                 (int)(instance->Length / sizeof(WCHAR)), instance->Buffer);
    return path;
  }
  ExFreePool(path);
  return nullptr;
}

static void flt_load_filter_reg_defaults(PFLT_FILTER f)
{
  const WCHAR *leaf = nullptr;
  USHORT leaf_bytes = 0;
  flt_filter_leaf_name(f, &leaf, &leaf_bytes);
  ULONG leaf_chars = leaf_bytes / sizeof(WCHAR);

  WCHAR inst_buf[128] = {};
  USHORT inst_bytes = 0;
  WCHAR alt_buf[64] = {};
  USHORT alt_bytes = 0;

  PWCHAR key = flt_instance_key(f, nullptr);
  if (key) {
    flt_read_reg_sz(key, L"DefaultInstance", inst_buf, RTL_NUMBER_OF(inst_buf),
                    &inst_bytes);
    ExFreePool(key);
  }
  if (inst_bytes) {
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, inst_buf);
    key = flt_instance_key(f, &name);
    if (key) {
      flt_read_reg_sz(key, L"Altitude", alt_buf, RTL_NUMBER_OF(alt_buf),
                      &alt_bytes);
      flt_read_reg_dword(key, L"Flags", &f->DefaultInstanceFlags);
      ExFreePool(key);
    }
  }

  if (!inst_bytes && leaf_bytes) {
    ULONG copy_chars = leaf_chars < RTL_NUMBER_OF(inst_buf) - 1
                         ? leaf_chars
                         : RTL_NUMBER_OF(inst_buf) - 1;
    memcpy(inst_buf, leaf, copy_chars * sizeof(WCHAR));
    inst_buf[copy_chars] = 0;
    inst_bytes = (USHORT)(copy_chars * sizeof(WCHAR));
  }
  if (!alt_bytes) {
    static const WCHAR def_alt[] = L"320000";
    memcpy(alt_buf, def_alt, sizeof(def_alt));
    alt_bytes = (USHORT)(sizeof(def_alt) - sizeof(WCHAR));
  }

  if (inst_bytes) {
    f->DefaultInstanceNameBuf = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, inst_bytes + sizeof(WCHAR), FLT_TAG);
    if (f->DefaultInstanceNameBuf) {
      memcpy(f->DefaultInstanceNameBuf, inst_buf, inst_bytes);
      f->DefaultInstanceNameBuf[inst_bytes / sizeof(WCHAR)] = 0;
      f->DefaultInstanceName.Buffer = f->DefaultInstanceNameBuf;
      f->DefaultInstanceName.Length = inst_bytes;
      f->DefaultInstanceName.MaximumLength =
        (USHORT)(inst_bytes + sizeof(WCHAR));
    }
  }
  f->DefaultAltitudeBuf = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, alt_bytes + sizeof(WCHAR), FLT_TAG);
  if (f->DefaultAltitudeBuf) {
    memcpy(f->DefaultAltitudeBuf, alt_buf, alt_bytes);
    f->DefaultAltitudeBuf[alt_bytes / sizeof(WCHAR)] = 0;
    f->DefaultAltitude.Buffer = f->DefaultAltitudeBuf;
    f->DefaultAltitude.Length = alt_bytes;
    f->DefaultAltitude.MaximumLength = (USHORT)(alt_bytes + sizeof(WCHAR));
  }
}

/*
 * FLT_REGISTRATION grows with its version. a filter that generates names also
 * normalizes them, and one that does not has neither callback.
 */
static BOOLEAN flt_valid_registration(const UCHAR *reg)
{
  if (!reg)
    return FALSE;
  USHORT size = *(const USHORT *)reg;
  USHORT version = *(const USHORT *)(reg + 0x02);
  if ((version & 0xFF00u) != 0x0200u)
    return FALSE;
  USHORT need = version >= 0x0203u   ? 0x70u
                : version == 0x0202u ? 0x68u
                : version == 0x0201u ? 0x60u
                                     : 0x58u;
  if (size < need)
    return FALSE;
  PVOID generate = *(PVOID const *)(reg + 0x40);
  PVOID normalize = *(PVOID const *)(reg + 0x48);
  PVOID cleanup = *(PVOID const *)(reg + 0x50);
  PVOID normalize_ex =
    version >= 0x0202u ? *(PVOID const *)(reg + 0x60) : nullptr;
  if (generate)
    return normalize || normalize_ex;
  return !normalize && !normalize_ex && !cleanup;
}

NTSTATUS NTAPI FltRegisterFilter(PDRIVER_OBJECT driver, const void *registration, PFLT_FILTER *filter)
{
    if (!filter)
        return STATUS_INVALID_PARAMETER;
    *filter = nullptr;
    const UCHAR *reg = registration;
    if (!flt_valid_registration(reg))
        return STATUS_INVALID_PARAMETER;
    ensure_flt_lock();
    register_fltmgr_calls();
    PFLT_FILTER f = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*f), FLT_TAG);
    if (!f)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(f, 0, sizeof(*f));
    memset(f->OpMap, 0xFF, sizeof(f->OpMap));
    f->Hdr.Magic = FLT_MAGIC_FILTER;
    f->Hdr.Refs = 1;
    InitializeListHead(&f->Instances);
    f->Driver = driver;
    f->Registration = registration;
    const FLT_CONTEXT_REGISTRATION *ctxs =
      *(const FLT_CONTEXT_REGISTRATION *const *)(reg + 0x08);
    for (ULONG i = 0; ctxs && i < FLT_MAX_CTX_REGS; i++) {
      if (ctxs[i].ContextType == FLT_CONTEXT_END)
        break;
      f->Contexts[f->ContextCount++] = ctxs[i];
    }
    const FLT_OPERATION_REGISTRATION *ops =
      *(const FLT_OPERATION_REGISTRATION *const *)(reg + 0x10);
    for (ULONG i = 0; ops && i < FLT_MAX_OPS; i++) {
      if (ops[i].MajorFunction == IRP_MJ_OPERATION_END)
        break;
      ULONG idx = f->OperationCount++;
      f->Operations[idx] = ops[i];
      if (f->OpMap[ops[i].MajorFunction] == 0xFFu)
        f->OpMap[ops[i].MajorFunction] = (UCHAR)idx;
    }
    f->FilterUnloadCallback =
      *(PFLT_FILTER_UNLOAD_CALLBACK const *)(reg + 0x18);
    f->InstanceSetupCallback =
      *(PFLT_INSTANCE_SETUP_CALLBACK const *)(reg + 0x20);
    f->InstanceQueryTeardownCallback =
      *(PFLT_INSTANCE_QUERY_TEARDOWN_CALLBACK const *)(reg + 0x28);
    f->InstanceTeardownStartCallback =
      *(PFLT_INSTANCE_TEARDOWN_CALLBACK const *)(reg + 0x30);
    f->InstanceTeardownCompleteCallback =
      *(PFLT_INSTANCE_TEARDOWN_CALLBACK const *)(reg + 0x38);
    if (*(const USHORT *)(reg + 0x02) >= 0x0201u)
      f->TransactionNotificationCallback =
        *(PFLT_TRANSACTION_NOTIFICATION_CALLBACK const *)(reg + 0x58);
    flt_load_filter_reg_defaults(f);
    ExAcquireFastMutex(&g_lock);
    InsertTailList(&g_filters, &f->Links);
    ExReleaseFastMutex(&g_lock);
    *filter = f;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltStartFiltering(PFLT_FILTER filter)
{
    if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER)
        return STATUS_INVALID_PARAMETER;
    ensure_flt_lock();
    register_fltmgr_calls();
    if (!filter->Filtering) {
        filter->Filtering = TRUE;
        for (ULONG i = 0; i < filter->OperationCount; i++) {
            UCHAR mj = filter->Operations[i].MajorFunction;
            __atomic_add_fetch(&g_active_op_counts[mj], 1, __ATOMIC_RELEASE);
        }
        __atomic_add_fetch(&g_active_filters, 1, __ATOMIC_RELEASE);
    }
    flt_discover_volumes();
    PFLT_VOLUME vols[32];
    ULONG count = 0;
    ExAcquireFastMutex(&g_lock);
    for (PLIST_ENTRY e = g_volumes.Flink;
         e != &g_volumes && count < RTL_NUMBER_OF(vols); e = e->Flink) {
      PFLT_VOLUME v = CONTAINING_RECORD(e, FLT_VOLUME, Links);
      FltObjectReference(v);
      vols[count++] = v;
    }
    ExReleaseFastMutex(&g_lock);
    for (ULONG i = 0; i < count; i++) {
      PFLT_INSTANCE inst = flt_find_or_attach_instance(filter, vols[i]);
      if (inst)
        FltObjectDereference(inst);
      FltObjectDereference(vols[i]);
    }
    return STATUS_SUCCESS;
}

void NTAPI FltUnregisterFilter(PFLT_FILTER filter)
{
    if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER)
        return;
    ensure_flt_lock();
    ExAcquireFastMutex(&g_lock);
    if (filter->Filtering) {
        filter->Filtering = FALSE;
        for (ULONG i = 0; i < filter->OperationCount; i++) {
            UCHAR mj = filter->Operations[i].MajorFunction;
            __atomic_sub_fetch(&g_active_op_counts[mj], 1, __ATOMIC_ACQ_REL);
        }
        __atomic_sub_fetch(&g_active_filters, 1, __ATOMIC_ACQ_REL);
    }
    RemoveEntryList(&filter->Links);
    while (!IsListEmpty(&filter->Instances)) {
        PLIST_ENTRY e = RemoveHeadList(&filter->Instances);
        PFLT_INSTANCE inst = CONTAINING_RECORD(e, FLT_INSTANCE, FilterLinks);
        RemoveEntryList(&inst->VolumeLinks);
        if (inst->InHash) {
            RemoveEntryList(&inst->HashLinks);
            inst->InHash = FALSE;
        }
        inst->Detached = TRUE;
        FltObjectDereference(inst);
    }
    ExReleaseFastMutex(&g_lock);
    FltObjectDereference(filter);
}

/* windows' layouts of what callbacks get, which drivers read at fixed offsets. */
typedef struct _FLT_IO_PARAMETER_BLOCK {
    ULONG IrpFlags;
    UCHAR MajorFunction;
    UCHAR MinorFunction;
    UCHAR OperationFlags;
    UCHAR Reserved;
    PFILE_OBJECT TargetFileObject;
    PVOID TargetInstance;
    UCHAR Parameters[0x30];
} FLT_IO_PARAMETER_BLOCK;

typedef struct _FLT_CALLBACK_DATA {
    ULONG Flags;
    PETHREAD Thread;
    FLT_IO_PARAMETER_BLOCK *Iopb;
    IO_STATUS_BLOCK IoStatus;
    PVOID TagData;
    PVOID FilterContext[4];
    KPROCESSOR_MODE RequestorMode;
} FLT_CALLBACK_DATA;
MIME_STATIC_ASSERT(offsetof(FLT_CALLBACK_DATA, Iopb) == 0x10, "FLT_CALLBACK_DATA");
MIME_STATIC_ASSERT(offsetof(FLT_CALLBACK_DATA, RequestorMode) == 0x50, "FLT_CALLBACK_DATA");
MIME_STATIC_ASSERT(offsetof(FLT_IO_PARAMETER_BLOCK, TargetFileObject) == 0x8, "FLT_IO_PARAMETER_BLOCK");

#define FLT_CBD_FLAG_ALLOCATED 0x00000001u

typedef struct _FLT_CBD_WRAPPER {
  ULONG Magic;
  ULONG WrapperFlags;
  PFLT_CALLBACK_DATA Self;
  PIRP Irp;
  PECP_LIST EcpList;
  PFLT_INSTANCE AllocInstance;
  ULONG IoPriority;
  BOOLEAN HasIoPriority;
  BOOLEAN Canceled;
  BOOLEAN HasActivityId;
  BOOLEAN HasZeroingOffset;
  GUID ActivityId;
  ULONG ZeroingOffset;
  ULONG PendingStatus;
  PVOID PendingContext;
  KEVENT PendingEvent;
  BOOLEAN PendingInitialized;
  PVOID Cbdq;
  PVOID CbdqContext;
  PVOID CancelRoutine;
  PMDL LockedMdl;
  FLT_IO_PARAMETER_BLOCK InlineIopb;
  FLT_CALLBACK_DATA Data;
} FLT_CBD_WRAPPER;

static FLT_CBD_WRAPPER *flt_cbd_wrap(PFLT_CALLBACK_DATA data)
{
  if (!data)
    return nullptr;
  FLT_CBD_WRAPPER *w = CONTAINING_RECORD(data, FLT_CBD_WRAPPER, Data);
  if (w->Magic == FLT_MAGIC_CBD && w->Self == data)
    return w;
  return nullptr;
}

static void flt_cbd_init_wrapper(FLT_CBD_WRAPPER *w, PIRP irp)
{
  memset(w, 0, sizeof(*w));
  w->Magic = FLT_MAGIC_CBD;
  w->Self = &w->Data;
  w->Irp = irp;
  w->Data.Iopb = &w->InlineIopb;
  KeInitializeEvent(&w->PendingEvent, NotificationEvent, FALSE);
  w->PendingInitialized = TRUE;
}

typedef struct _FLT_FILE_NAME_INFORMATION {
    USHORT Size;
    USHORT NamesParsed;
    ULONG Format;
    UNICODE_STRING Name;
    UNICODE_STRING Volume;
    UNICODE_STRING Share;
    UNICODE_STRING Extension;
    UNICODE_STRING Stream;
    UNICODE_STRING FinalComponent;
    UNICODE_STRING ParentDir;
} FLT_FILE_NAME_INFORMATION, *PFLT_FILE_NAME_INFORMATION;

#define FLT_FILE_NAME_NORMALIZED 0x01
#define FLT_FILE_NAME_OPENED 0x02

typedef struct FLT_NAME_RECORD {
    volatile LONG Refs;
    ULONG Pad;
    FLT_FILE_NAME_INFORMATION Info;
} FLT_NAME_RECORD;

/* the file's name as the object manager has it, \Device\<volume>\<path>, with the volume and parts parsed. */
NTSTATUS NTAPI FltGetFileNameInformationUnsafe(PFILE_OBJECT file, PVOID instance, ULONG options,
                                               PFLT_FILE_NAME_INFORMATION *out)
{
    if (!file || !out)
        return STATUS_INVALID_PARAMETER;
    ULONG needed = 0;
    ObQueryNameString(file, nullptr, 0, &needed);
    if (needed <= sizeof(OBJECT_NAME_INFORMATION))
        return STATUS_FLT_INVALID_NAME_REQUEST;
    FLT_NAME_RECORD *rec = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*rec) + needed, FLT_TAG);
    if (!rec)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(rec, 0, sizeof(*rec));
    rec->Refs = 1;
    POBJECT_NAME_INFORMATION name = (POBJECT_NAME_INFORMATION)(rec + 1);
    NTSTATUS status = ObQueryNameString(file, name, needed, &needed);
    if (!NT_SUCCESS(status)) {
        ExFreePool(rec);
        return status;
    }
    rec->Info.Size = sizeof(rec->Info);
    rec->Info.Format = options & 0xFF ? options & 0xFF : FLT_FILE_NAME_OPENED;
    rec->Info.Name = name->Name;
    *out = &rec->Info;
    return STATUS_SUCCESS;
}

static FLT_NAME_RECORD *flt_alloc_name_record(const WCHAR *buf, USHORT bytes,
                                              ULONG options)
{
  FLT_NAME_RECORD *rec = ExAllocatePool2(
      POOL_FLAG_PAGED, sizeof(*rec) + bytes + sizeof(WCHAR), FLT_TAG);
  if (!rec)
    return nullptr;
  memset(rec, 0, sizeof(*rec));
  rec->Refs = 1;
  PWCHAR dst = (PWCHAR)(rec + 1);
  if (bytes)
    memcpy(dst, buf, bytes);
  dst[bytes / sizeof(WCHAR)] = 0;
  rec->Info.Size = sizeof(rec->Info);
  rec->Info.Format = options & 0xFF ? options & 0xFF : FLT_FILE_NAME_NORMALIZED;
  rec->Info.Name.Buffer = dst;
  rec->Info.Name.Length = bytes;
  rec->Info.Name.MaximumLength = (USHORT)(bytes + sizeof(WCHAR));
  return rec;
}

NTSTATUS NTAPI FltGetDestinationFileNameInformation(
    PFLT_INSTANCE instance, PFILE_OBJECT file, HANDLE root_dir,
    PWSTR file_name, ULONG file_name_len, ULONG options,
    PFLT_FILE_NAME_INFORMATION *out)
{
  if (!file || !file_name || !file_name_len || !out)
    return STATUS_INVALID_PARAMETER;
  *out = nullptr;
  ULONG chars = file_name_len / sizeof(WCHAR);
  if (!chars)
    return STATUS_OBJECT_NAME_INVALID;

  /* \??\X:\... resolves the drive symlink to \Device\HarddiskVolume... */
  if (chars >= 6 && file_name[0] == L'\\' && file_name[1] == L'?' &&
      file_name[2] == L'?' && file_name[3] == L'\\' && file_name[5] == L':') {
    WCHAR link_buf[8] = {L'\\', L'?', L'?', L'\\', file_name[4], L':', 0, 0};
    UNICODE_STRING link_name = {12, 14, link_buf};
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &link_name,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               nullptr, nullptr);
    HANDLE h = nullptr;
    if (NT_SUCCESS(ZwOpenSymbolicLinkObject(&h, 0x1u, &oa))) {
      WCHAR target_buf[256];
      UNICODE_STRING target = {0, sizeof(target_buf), target_buf};
      NTSTATUS st = ZwQuerySymbolicLinkObject(h, &target, nullptr);
      ZwClose(h);
      if (NT_SUCCESS(st) && target.Length) {
        ULONG rest_chars = chars - 6;
        ULONG total_bytes = target.Length + rest_chars * sizeof(WCHAR);
        if (total_bytes <= 0xFFFEu) {
          FLT_NAME_RECORD *rec =
              flt_alloc_name_record(nullptr, (USHORT)total_bytes, options);
          if (!rec)
            return STATUS_INSUFFICIENT_RESOURCES;
          memcpy(rec->Info.Name.Buffer, target.Buffer, target.Length);
          if (rest_chars)
            memcpy(rec->Info.Name.Buffer + target.Length / sizeof(WCHAR),
                   file_name + 6, rest_chars * sizeof(WCHAR));
          rec->Info.Name.Buffer[total_bytes / sizeof(WCHAR)] = 0;
          *out = &rec->Info;
          return STATUS_SUCCESS;
        }
      }
    }
  }

  /* already an NT device path. */
  if (chars >= 8 && file_name[0] == L'\\' &&
      (file_name[1] == L'D' || file_name[1] == L'd') &&
      (file_name[2] == L'e' || file_name[2] == L'E')) {
    if (file_name_len > 0xFFFEu)
      return STATUS_NAME_TOO_LONG;
    FLT_NAME_RECORD *rec =
        flt_alloc_name_record(file_name, (USHORT)file_name_len, options);
    if (!rec)
      return STATUS_INSUFFICIENT_RESOURCES;
    *out = &rec->Info;
    return STATUS_SUCCESS;
  }

  POBJECT_NAME_INFORMATION base_info = nullptr;
  UNICODE_STRING prefix = {};
  if (root_dir) {
    PFILE_OBJECT dir_obj = nullptr;
    NTSTATUS st = ObReferenceObjectByHandle(
        root_dir, 0, IoFileObjectType, KernelMode, (PVOID *)&dir_obj, nullptr);
    if (!NT_SUCCESS(st))
      return st;
    ULONG needed = 0;
    ObQueryNameString(dir_obj, nullptr, 0, &needed);
    if (needed > sizeof(OBJECT_NAME_INFORMATION)) {
      base_info = ExAllocatePool2(POOL_FLAG_PAGED, needed, FLT_TAG);
      if (base_info &&
          NT_SUCCESS(ObQueryNameString(dir_obj, base_info, needed, &needed)))
        prefix = base_info->Name;
    }
    ObDereferenceObject(dir_obj);
  }
  else if (file_name[0] == L'\\') {
    if (instance && instance->Hdr.Magic == FLT_MAGIC_INSTANCE &&
        instance->Volume && instance->Volume->Name.Length) {
      prefix = instance->Volume->Name;
    }
    else if (file->DeviceObject) {
      ULONG needed = 0;
      ObQueryNameString(file->DeviceObject, nullptr, 0, &needed);
      if (needed > sizeof(OBJECT_NAME_INFORMATION)) {
        base_info = ExAllocatePool2(POOL_FLAG_PAGED, needed, FLT_TAG);
        if (base_info && NT_SUCCESS(ObQueryNameString(
                             file->DeviceObject, base_info, needed, &needed)))
          prefix = base_info->Name;
      }
    }
  }
  else {
    ULONG needed = 0;
    ObQueryNameString(file, nullptr, 0, &needed);
    if (needed > sizeof(OBJECT_NAME_INFORMATION)) {
      base_info = ExAllocatePool2(POOL_FLAG_PAGED, needed, FLT_TAG);
      if (base_info &&
          NT_SUCCESS(ObQueryNameString(file, base_info, needed, &needed))) {
        prefix = base_info->Name;
        USHORT pchars = prefix.Length / sizeof(WCHAR);
        while (pchars > 0 && prefix.Buffer[pchars - 1] != L'\\')
          pchars--;
        prefix.Length = (USHORT)(pchars * sizeof(WCHAR));
      }
    }
  }

  BOOLEAN need_slash = prefix.Length > 0 &&
                       prefix.Buffer[prefix.Length / sizeof(WCHAR) - 1] != L'\\' &&
                       file_name[0] != L'\\';
  if (prefix.Length > 0 &&
      prefix.Buffer[prefix.Length / sizeof(WCHAR) - 1] == L'\\' &&
      file_name[0] == L'\\') {
    file_name++;
    chars--;
  }
  ULONG total = prefix.Length + (need_slash ? sizeof(WCHAR) : 0) +
                chars * sizeof(WCHAR);
  if (!total || total > 0xFFFEu) {
    if (base_info)
      ExFreePool(base_info);
    return STATUS_FLT_INVALID_NAME_REQUEST;
  }
  FLT_NAME_RECORD *rec = flt_alloc_name_record(nullptr, (USHORT)total, options);
  if (!rec) {
    if (base_info)
      ExFreePool(base_info);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  PUCHAR dst = (PUCHAR)rec->Info.Name.Buffer;
  if (prefix.Length) {
    memcpy(dst, prefix.Buffer, prefix.Length);
    dst += prefix.Length;
  }
  if (need_slash) {
    *(PWCHAR)dst = L'\\';
    dst += sizeof(WCHAR);
  }
  if (chars)
    memcpy(dst, file_name, chars * sizeof(WCHAR));
  rec->Info.Name.Buffer[total / sizeof(WCHAR)] = 0;
  if (base_info)
    ExFreePool(base_info);
  *out = &rec->Info;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetFileNameInformation(FLT_CALLBACK_DATA *data, ULONG options, PFLT_FILE_NAME_INFORMATION *out)
{
    if (!data || !data->Iopb)
        return STATUS_INVALID_PARAMETER;
    return FltGetFileNameInformationUnsafe(data->Iopb->TargetFileObject, data->Iopb->TargetInstance, options, out);
}

void NTAPI FltReferenceFileNameInformation(PFLT_FILE_NAME_INFORMATION info)
{
    if (!info)
        return;
    FLT_NAME_RECORD *rec = CONTAINING_RECORD(info, FLT_NAME_RECORD, Info);
    __atomic_add_fetch(&rec->Refs, 1, __ATOMIC_RELAXED);
}

void NTAPI FltReleaseFileNameInformation(PFLT_FILE_NAME_INFORMATION info)
{
    if (!info)
        return;
    FLT_NAME_RECORD *rec = CONTAINING_RECORD(info, FLT_NAME_RECORD, Info);
    if (__atomic_sub_fetch(&rec->Refs, 1, __ATOMIC_ACQ_REL) == 0)
        ExFreePool(rec);
}

/* the volume share and the parts of the name: the final component, its extension and the parent directory. */
NTSTATUS NTAPI FltParseFileNameInformation(PFLT_FILE_NAME_INFORMATION info)
{
  if (!info) {
    return STATUS_INVALID_PARAMETER;
  }
  UNICODE_STRING *name = &info->Name;
  info->Volume = (UNICODE_STRING){};
  info->Share = (UNICODE_STRING){};
  info->Extension = (UNICODE_STRING){};
  info->Stream = (UNICODE_STRING){};
  info->FinalComponent = (UNICODE_STRING){};
  info->ParentDir = (UNICODE_STRING){};

  USHORT n = name->Length / sizeof(WCHAR);
  USHORT slashes = 0;
  USHORT volume_end = n;
  USHORT last = 0;
  for (USHORT i = 0; i < n; i++) {
    if (name->Buffer[i] != L'\\') {
      continue;
    }
    if (++slashes == 3) {
      volume_end = i;
    }
    last = i;
  }
  info->Volume = (UNICODE_STRING){
    (USHORT)(volume_end * sizeof(WCHAR)),
    (USHORT)(volume_end * sizeof(WCHAR)),
    name->Buffer,
  };
  if (slashes < 3) {
    info->NamesParsed = 0x0Fu;
    return STATUS_SUCCESS;
  }
  USHORT final = (last + 1 < n) ? (USHORT)(last + 1) : n;
  info->FinalComponent = (UNICODE_STRING){
    (USHORT)((n - final) * sizeof(WCHAR)),
    (USHORT)((n - final) * sizeof(WCHAR)),
    name->Buffer + final,
  };
  info->ParentDir = (UNICODE_STRING){
    (USHORT)((final - volume_end) * sizeof(WCHAR)),
    (USHORT)((final - volume_end) * sizeof(WCHAR)),
    name->Buffer + volume_end,
  };
  USHORT ext_end = n;
  for (USHORT i = final; i < n; i++) {
    if (name->Buffer[i] == L':') {
      ext_end = i;
      info->Stream = (UNICODE_STRING){
        (USHORT)((n - i) * sizeof(WCHAR)),
        (USHORT)((n - i) * sizeof(WCHAR)),
        name->Buffer + i,
      };
      break;
    }
  }
  for (USHORT i = ext_end; i > final; i--) {
    if (name->Buffer[i - 1] == L'.') {
      info->Extension = (UNICODE_STRING){
        (USHORT)((ext_end - i) * sizeof(WCHAR)),
        (USHORT)((ext_end - i) * sizeof(WCHAR)),
        name->Buffer + i,
      };
      break;
    }
  }
  info->NamesParsed = 0x0Fu;
  return STATUS_SUCCESS;
}

PEPROCESS NTAPI FltGetRequestorProcess(FLT_CALLBACK_DATA *data)
{
    return data && data->Thread ? IoThreadToProcess(data->Thread) : PsGetCurrentProcess();
}

ULONG NTAPI FltGetRequestorProcessId(FLT_CALLBACK_DATA *data)
{
    return (ULONG)(ULONG_PTR)PsGetProcessId(FltGetRequestorProcess(data));
}

/* filters read and query below themselves; with no filters below, that is the file itself. */
static NTSTATUS file_handle(PFILE_OBJECT file, HANDLE *handle)
{
    return ObOpenObjectByPointer(file, OBJ_KERNEL_HANDLE, nullptr, 0, IoFileObjectType, KernelMode, handle);
}

NTSTATUS NTAPI FltCreateFile(PVOID filter, PVOID instance, PHANDLE file_handle, ACCESS_MASK desired_access,
                             POBJECT_ATTRIBUTES object_attributes, PIO_STATUS_BLOCK io_status_block,
                             PLARGE_INTEGER allocation_size, ULONG file_attributes, ULONG share_access,
                             ULONG create_disposition, ULONG create_options, PVOID ea_buffer, ULONG ea_length,
                             ULONG flags)
{
    if (!file_handle || !object_attributes || !io_status_block)
        return STATUS_INVALID_PARAMETER;
    OBJECT_ATTRIBUTES oa = *object_attributes;
    oa.Attributes |= OBJ_KERNEL_HANDLE;
    return ZwCreateFile(file_handle, desired_access, &oa, io_status_block, allocation_size, file_attributes,
                        share_access, create_disposition, create_options, ea_buffer, ea_length);
}

NTSTATUS NTAPI FltCreateFileEx(PVOID filter, PVOID instance,
                               PHANDLE file_handle, PFILE_OBJECT *file_object,
                               ACCESS_MASK desired_access,
                               POBJECT_ATTRIBUTES object_attributes,
                               PIO_STATUS_BLOCK io_status_block,
                               PLARGE_INTEGER allocation_size,
                               ULONG file_attributes, ULONG share_access,
                               ULONG create_disposition, ULONG create_options,
                               PVOID ea_buffer, ULONG ea_length, ULONG flags)
{
  if (file_object)
    *file_object = nullptr;
  NTSTATUS status = FltCreateFile(
      filter, instance, file_handle, desired_access, object_attributes,
      io_status_block, allocation_size, file_attributes, share_access,
      create_disposition, create_options, ea_buffer, ea_length, flags);
  if (!NT_SUCCESS(status) || !file_object)
    return status;
  status = ObReferenceObjectByHandle(*file_handle, desired_access,
                                     IoFileObjectType, KernelMode,
                                     (PVOID *)file_object, nullptr);
  if (!NT_SUCCESS(status)) {
    ZwClose(*file_handle);
    *file_handle = nullptr;
  }
  return status;
}

NTSTATUS NTAPI FltCreateFileEx2(PVOID filter, PVOID instance,
                                PHANDLE file_handle, PFILE_OBJECT *file_object,
                                ACCESS_MASK desired_access,
                                POBJECT_ATTRIBUTES object_attributes,
                                PIO_STATUS_BLOCK io_status_block,
                                PLARGE_INTEGER allocation_size,
                                ULONG file_attributes, ULONG share_access,
                                ULONG create_disposition, ULONG create_options,
                                PVOID ea_buffer, ULONG ea_length, ULONG flags,
                                PVOID driver_context)
{
  (void)driver_context;
  return FltCreateFileEx(filter, instance, file_handle, file_object,
                         desired_access, object_attributes, io_status_block,
                         allocation_size, file_attributes, share_access,
                         create_disposition, create_options, ea_buffer,
                         ea_length, flags);
}

NTSTATUS NTAPI FltClose(HANDLE file_handle)
{
    return ZwClose(file_handle);
}

typedef struct _FILTER_FULL_INFORMATION {
  ULONG NextEntryOffset;
  ULONG FrameID;
  ULONG NumberOfInstances;
  USHORT FilterNameLength;
  WCHAR FilterNameBuffer[1];
} FILTER_FULL_INFORMATION;

typedef struct _FILTER_AGGREGATE_BASIC_INFORMATION {
  ULONG NextEntryOffset;
  ULONG Flags;
  ULONG FrameID;
  ULONG NumberOfInstances;
  USHORT FilterNameLength;
  USHORT FilterNameBufferOffset;
  USHORT FilterAltitudeLength;
  USHORT FilterAltitudeBufferOffset;
} FILTER_AGGREGATE_BASIC_INFORMATION;

typedef struct _FILTER_AGGREGATE_STANDARD_INFORMATION {
  ULONG NextEntryOffset;
  ULONG Flags;
  ULONG MiniFlags;
  ULONG FrameID;
  ULONG NumberOfInstances;
  USHORT FilterNameLength;
  USHORT FilterNameBufferOffset;
  USHORT FilterAltitudeLength;
  USHORT FilterAltitudeBufferOffset;
} FILTER_AGGREGATE_STANDARD_INFORMATION;

NTSTATUS NTAPI FltEnumerateFilters(PFLT_FILTER *filter_list,
                                   ULONG filter_list_size,
                                   PULONG number_filters_returned)
{
  if (!number_filters_returned)
    return STATUS_INVALID_PARAMETER;
  ensure_flt_lock();
  ULONG total = 0;
  ULONG copied = 0;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_filters.Flink; e != &g_filters; e = e->Flink) {
    PFLT_FILTER f = CONTAINING_RECORD(e, FLT_FILTER, Links);
    if (filter_list && copied < filter_list_size) {
      FltObjectReference(f);
      filter_list[copied++] = f;
    }
    total++;
  }
  ExReleaseFastMutex(&g_lock);
  *number_filters_returned = total;
  return total > filter_list_size ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

NTSTATUS NTAPI FltEnumerateInstances(PFLT_VOLUME volume, PFLT_FILTER filter,
                                     PFLT_INSTANCE *instance_list,
                                     ULONG instance_list_size,
                                     PULONG number_instances_returned)
{
  if (!number_instances_returned || (!volume && !filter))
    return STATUS_INVALID_PARAMETER;
  ensure_flt_lock();
  ULONG total = 0;
  ULONG copied = 0;
  ExAcquireFastMutex(&g_lock);
  if (filter && filter->Hdr.Magic == FLT_MAGIC_FILTER) {
    for (PLIST_ENTRY e = filter->Instances.Flink; e != &filter->Instances;
         e = e->Flink) {
      PFLT_INSTANCE inst = CONTAINING_RECORD(e, FLT_INSTANCE, FilterLinks);
      if (volume && inst->Volume != volume)
        continue;
      if (instance_list && copied < instance_list_size) {
        FltObjectReference(inst);
        instance_list[copied++] = inst;
      }
      total++;
    }
  }
  else if (volume && volume->Hdr.Magic == FLT_MAGIC_VOLUME) {
    for (PLIST_ENTRY e = volume->Instances.Flink; e != &volume->Instances;
         e = e->Flink) {
      PFLT_INSTANCE inst = CONTAINING_RECORD(e, FLT_INSTANCE, VolumeLinks);
      if (instance_list && copied < instance_list_size) {
        FltObjectReference(inst);
        instance_list[copied++] = inst;
      }
      total++;
    }
  }
  ExReleaseFastMutex(&g_lock);
  *number_instances_returned = total;
  return total > instance_list_size ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

NTSTATUS NTAPI FltEnumerateVolumes(PFLT_FILTER filter, PFLT_VOLUME *volume_list,
                                   ULONG volume_list_size,
                                   PULONG number_volumes_returned)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER ||
      !number_volumes_returned)
    return STATUS_INVALID_PARAMETER;
  ensure_flt_lock();
  flt_discover_volumes();
  ULONG total = 0;
  ULONG copied = 0;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_volumes.Flink; e != &g_volumes; e = e->Flink) {
    PFLT_VOLUME v = CONTAINING_RECORD(e, FLT_VOLUME, Links);
    if (volume_list && copied < volume_list_size) {
      FltObjectReference(v);
      volume_list[copied++] = v;
    }
    total++;
  }
  ExReleaseFastMutex(&g_lock);
  *number_volumes_returned = total;
  return total > volume_list_size ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

static void flt_filter_leaf_name(PFLT_FILTER filter, const WCHAR **out_buf,
                                 USHORT *out_bytes)
{
  static const WCHAR fallback[] = L"Filter";
  *out_buf = fallback;
  *out_bytes = (USHORT)(sizeof(fallback) - sizeof(WCHAR));
  if (!filter->Driver || !filter->Driver->DriverName.Buffer ||
      !filter->Driver->DriverName.Length)
    return;
  const WCHAR *buf = filter->Driver->DriverName.Buffer;
  USHORT chars = filter->Driver->DriverName.Length / sizeof(WCHAR);
  USHORT start = 0;
  for (USHORT i = 0; i < chars; i++) {
    if (buf[i] == L'\\')
      start = (USHORT)(i + 1u);
  }
  if (start < chars) {
    *out_buf = buf + start;
    *out_bytes = (USHORT)((chars - start) * sizeof(WCHAR));
  }
}

NTSTATUS NTAPI FltGetFilterInformation(PFLT_FILTER filter, ULONG info_class,
                                       PVOID buffer, ULONG buffer_size,
                                       PULONG bytes_returned)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !bytes_returned)
    return STATUS_INVALID_PARAMETER;
  const WCHAR *name = nullptr;
  USHORT name_bytes = 0;
  flt_filter_leaf_name(filter, &name, &name_bytes);
  ULONG inst_count = 0;
  ensure_flt_lock();
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = filter->Instances.Flink; e != &filter->Instances;
       e = e->Flink)
    inst_count++;
  ExReleaseFastMutex(&g_lock);
  if (info_class == 0u) {
    ULONG hdr = (ULONG)offsetof(FILTER_FULL_INFORMATION, FilterNameBuffer);
    ULONG need = hdr + name_bytes;
    *bytes_returned = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    FILTER_FULL_INFORMATION *out = buffer;
    memset(out, 0, need);
    out->NumberOfInstances = inst_count;
    out->FilterNameLength = name_bytes;
    memcpy(out->FilterNameBuffer, name, name_bytes);
    return STATUS_SUCCESS;
  }
  if (info_class == 1u) {
    ULONG hdr = sizeof(FILTER_AGGREGATE_BASIC_INFORMATION);
    ULONG need = hdr + name_bytes;
    *bytes_returned = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    FILTER_AGGREGATE_BASIC_INFORMATION *out = buffer;
    memset(out, 0, need);
    out->Flags = 1u;
    out->NumberOfInstances = inst_count;
    out->FilterNameLength = name_bytes;
    out->FilterNameBufferOffset = (USHORT)hdr;
    memcpy((PUCHAR)out + hdr, name, name_bytes);
    return STATUS_SUCCESS;
  }
  if (info_class == 2u) {
    ULONG hdr = sizeof(FILTER_AGGREGATE_STANDARD_INFORMATION);
    ULONG need = hdr + name_bytes;
    *bytes_returned = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    FILTER_AGGREGATE_STANDARD_INFORMATION *out = buffer;
    memset(out, 0, need);
    out->Flags = 1u;
    out->NumberOfInstances = inst_count;
    out->FilterNameLength = name_bytes;
    out->FilterNameBufferOffset = (USHORT)hdr;
    memcpy((PUCHAR)out + hdr, name, name_bytes);
    return STATUS_SUCCESS;
  }
  return STATUS_INVALID_PARAMETER;
}

static void flt_port_wake_all(PFLT_PORT client)
{
  ExAcquireFastMutex(&client->Lock);
  client->Closed = TRUE;
  while (!IsListEmpty(&client->MessageQueue)) {
    PLIST_ENTRY e = RemoveHeadList(&client->MessageQueue);
    FLT_PORT_MSG *msg = CONTAINING_RECORD(e, FLT_PORT_MSG, MsgLinks);
    msg->MsgLinks.Flink = nullptr;
    msg->MsgLinks.Blink = nullptr;
    if (!msg->ExpectReply) {
      if (msg->Data) {
        ExFreePool(msg->Data);
      }
      ExFreePool(msg);
    }
  }
  while (!IsListEmpty(&client->ReplyQueue)) {
    PLIST_ENTRY e = RemoveHeadList(&client->ReplyQueue);
    FLT_PORT_MSG *msg = CONTAINING_RECORD(e, FLT_PORT_MSG, ReplyLinks);
    msg->ReplyLinks.Flink = nullptr;
    msg->ReplyLinks.Blink = nullptr;
    msg->ReplyStatus = STATUS_PORT_DISCONNECTED_;
    msg->Replied = TRUE;
    KeSetEvent(&msg->DoneEvent, IO_NO_INCREMENT, FALSE);
  }
  KeSetEvent(&client->MessageReady, IO_NO_INCREMENT, FALSE);
  ExReleaseFastMutex(&client->Lock);
}

static PSECURITY_DESCRIPTOR flt_clone_sd(PSECURITY_DESCRIPTOR src)
{
  if (!src)
    return nullptr;
  USHORT ctrl = *(const USHORT *)((const UCHAR *)src + 2);
  if (ctrl & 0x8000u) {
    ULONG len = RtlLengthSecurityDescriptor(src);
    if (!len || len > 0x10000u)
      return nullptr;
    PVOID copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, len, FLT_SD_TAG);
    if (copy)
      memcpy(copy, src, len);
    return copy;
  }
  ULONG len = 0;
  NTSTATUS st = RtlAbsoluteToSelfRelativeSD(src, nullptr, &len);
  if (st != STATUS_BUFFER_TOO_SMALL || !len || len > 0x10000u)
    return nullptr;
  PVOID copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, len, FLT_SD_TAG);
  if (!copy)
    return nullptr;
  if (!NT_SUCCESS(RtlAbsoluteToSelfRelativeSD(src, copy, &len))) {
    ExFreePool(copy);
    return nullptr;
  }
  return copy;
}

static BOOLEAN flt_port_name_equal(PCUNICODE_STRING a, PCUNICODE_STRING b)
{
  if (!a || !b || !a->Buffer || !b->Buffer || a->Length != b->Length)
    return FALSE;
  USHORT chars = a->Length / sizeof(WCHAR);
  return _wcsnicmp(a->Buffer, b->Buffer, chars) == 0;
}

static NTSTATUS flt_parse_port_ea(PIRP irp, PIO_STACK_LOCATION stack,
                                  PWCHAR *name_buf_out,
                                  UNICODE_STRING *name_out, PVOID *ctx_out,
                                  ULONG *ctx_len_out)
{
  *name_buf_out = nullptr;
  *ctx_out = nullptr;
  *ctx_len_out = 0;
  const UCHAR *ea = irp->AssociatedIrp.SystemBuffer;
  ULONG ea_len = stack->Parameters.Create.EaLength;
  if (!ea || ea_len < 16u)
    return STATUS_INVALID_PARAMETER;
  const UCHAR *found = nullptr;
  ULONG off = 0;
  while (off + 8u <= ea_len) {
    ULONG next = *(const ULONG *)(ea + off);
    UCHAR nlen = ea[off + 5u];
    USHORT vlen = *(const USHORT *)(ea + off + 6u);
    ULONG val_off = off + 8u + (ULONG)nlen + 1u;
    if (val_off > ea_len || val_off + vlen > ea_len)
      return STATUS_INVALID_PARAMETER;
    if (nlen == 7u && memcmp(ea + off + 8u, "FLTPORT", 7) == 0) {
      found = ea + off;
      break;
    }
    if (!next || next > ea_len - off)
      break;
    off += next;
  }
  if (!found)
    return STATUS_INVALID_PARAMETER;

  USHORT vlen = *(const USHORT *)(found + 6u);
  const UCHAR *val = found + 16u;
  BOOLEAN wow64 = IoIs32bitProcess(irp);
  ULONG hdr_size = wow64 ? 0x10u : 0x18u;
  if (vlen < hdr_size)
    return STATUS_INVALID_PARAMETER;

  ULONG_PTR ustr_addr = 0;
  USHORT ctx_size = 0;
  if (wow64) {
    ustr_addr = *(const ULONG *)(val + 0x00u);
    ctx_size = *(const USHORT *)(val + 0x08u);
  }
  else {
    ustr_addr = *(const ULONG64 *)(val + 0x00u);
    ctx_size = *(const USHORT *)(val + 0x10u);
  }
  if (!ustr_addr || (ULONG)hdr_size + ctx_size > vlen)
    return STATUS_INVALID_PARAMETER;

  USHORT str_len = 0;
  ULONG_PTR str_buf = 0;
  if (irp->RequestorMode == UserMode) {
    if (wow64) {
      struct {
        USHORT Length;
        USHORT MaximumLength;
        ULONG Buffer;
      } us32 = {};
      if (ustr_addr + sizeof(us32) > 0x7FFFFFFF0000ull ||
          !NT_SUCCESS(MimeCopyFromUser(&us32, (PVOID)ustr_addr, sizeof(us32)))) {
        return STATUS_ACCESS_VIOLATION;
      }
      str_len = us32.Length;
      str_buf = us32.Buffer;
    }
    else {
      UNICODE_STRING us = {};
      if (ustr_addr + sizeof(us) > 0x7FFFFFFF0000ull ||
          !NT_SUCCESS(MimeCopyFromUser(&us, (PVOID)ustr_addr, sizeof(us)))) {
        return STATUS_ACCESS_VIOLATION;
      }
      str_len = us.Length;
      str_buf = (ULONG_PTR)us.Buffer;
    }
  }
  else {
    const UNICODE_STRING *us = (const UNICODE_STRING *)ustr_addr;
    str_len = us->Length;
    str_buf = (ULONG_PTR)us->Buffer;
  }

  if (!str_len || (str_len & 1u) || str_len > 2048u || !str_buf)
    return STATUS_OBJECT_NAME_INVALID;

  PWCHAR copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, str_len + sizeof(WCHAR),
                                FLT_TAG);
  if (!copy)
    return STATUS_INSUFFICIENT_RESOURCES;
  if (irp->RequestorMode == UserMode) {
    if (str_buf + str_len < str_buf ||
        str_buf + str_len > 0x7FFFFFFF0000ull ||
        !NT_SUCCESS(MimeCopyFromUser(copy, (PVOID)str_buf, str_len))) {
      ExFreePool(copy);
      return STATUS_ACCESS_VIOLATION;
    }
  }
  else {
    memcpy(copy, (PVOID)str_buf, str_len);
  }
  copy[str_len / sizeof(WCHAR)] = 0;
  *name_buf_out = copy;
  name_out->Buffer = copy;
  name_out->Length = str_len;
  name_out->MaximumLength = (USHORT)(str_len + sizeof(WCHAR));
  if (ctx_size) {
    *ctx_out = (PVOID)(val + hdr_size);
    *ctx_len_out = ctx_size;
  }
  return STATUS_SUCCESS;
}

static NTSTATUS flt_port_check_access(PFLT_PORT server, PIRP irp)
{
  if (irp->RequestorMode == KernelMode || !server->SecurityDescriptor)
    return STATUS_SUCCESS;
  SECURITY_SUBJECT_CONTEXT subject = {};
  SeCaptureSubjectContext(&subject);
  SeLockSubjectContext(&subject);
  static GENERIC_MAPPING port_map = {
    0x00120001u,
    0x00120001u,
    0x00120001u,
    FLT_PORT_ALL_ACCESS_MASK,
  };
  ACCESS_MASK granted = 0;
  NTSTATUS acc_st = STATUS_ACCESS_DENIED;
  BOOLEAN ok = SeAccessCheck(server->SecurityDescriptor, &subject, TRUE,
                             FLT_PORT_CONNECT_ACCESS, 0, nullptr, &port_map,
                             UserMode, &granted, &acc_st);
  SeUnlockSubjectContext(&subject);
  SeReleaseSubjectContext(&subject);
  return ok ? STATUS_SUCCESS : acc_st;
}

static NTSTATUS NTAPI flt_port_create(PDEVICE_OBJECT device, PIRP irp)
{
  (void)device;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  PWCHAR name_buf = nullptr;
  UNICODE_STRING port_name = {};
  PVOID conn_ctx = nullptr;
  ULONG conn_len = 0;
  NTSTATUS st = flt_parse_port_ea(irp, stack, &name_buf, &port_name,
                                  &conn_ctx, &conn_len);
  if (!NT_SUCCESS(st)) {
    irp->IoStatus.Status = st;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
  }

  PFLT_PORT server = nullptr;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_ports.Flink; e != &g_ports; e = e->Flink) {
    PFLT_PORT p = CONTAINING_RECORD(e, FLT_PORT, Links);
    if (!p->Closed && flt_port_name_equal(&p->Name, &port_name)) {
      FltObjectReference(p);
      server = p;
      break;
    }
  }
  ExReleaseFastMutex(&g_lock);
  ExFreePool(name_buf);

  if (!server) {
    irp->IoStatus.Status = STATUS_OBJECT_NAME_NOT_FOUND;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_OBJECT_NAME_NOT_FOUND;
  }

  st = flt_port_check_access(server, irp);
  if (!NT_SUCCESS(st)) {
    FltObjectDereference(server);
    irp->IoStatus.Status = st;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
  }

  ExAcquireFastMutex(&server->Lock);
  if (server->Closed || server->ConnectionCount >= server->MaxConnections) {
    BOOLEAN closed = server->Closed;
    ExReleaseFastMutex(&server->Lock);
    FltObjectDereference(server);
    st = closed ? STATUS_PORT_DISCONNECTED_ : STATUS_CONNECTION_REFUSED_;
    irp->IoStatus.Status = st;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
  }
  PFLT_PORT client =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*client), FLT_TAG);
  if (!client) {
    ExReleaseFastMutex(&server->Lock);
    FltObjectDereference(server);
    irp->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(client, 0, sizeof(*client));
  client->Hdr.Magic = FLT_MAGIC_PORT;
  client->Hdr.Refs = 2;
  client->Filter = server->Filter;
  client->Server = server;
  client->IsClient = TRUE;
  ExInitializeFastMutex(&client->Lock);
  KeInitializeEvent(&client->MessageReady, NotificationEvent, FALSE);
  InitializeListHead(&client->MessageQueue);
  InitializeListHead(&client->ReplyQueue);
  server->ConnectionCount++;
  InsertTailList(&server->Clients, &client->Links);
  ExReleaseFastMutex(&server->Lock);

  st = STATUS_SUCCESS;
  if (server->ConnectNotify) {
    st = server->ConnectNotify(
      client, server->Cookie, conn_ctx, conn_len, &client->ConnectionCookie);
  }
  if (!NT_SUCCESS(st)) {
    ExAcquireFastMutex(&server->Lock);
    RemoveEntryList(&client->Links);
    server->ConnectionCount--;
    ExReleaseFastMutex(&server->Lock);
    client->Closed = TRUE;
    FltObjectDereference(server);
    FltObjectDereference(client);
    FltObjectDereference(client);
    irp->IoStatus.Status = st;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
  }
  if (stack->FileObject) {
    stack->FileObject->FsContext = client;
  }
  irp->IoStatus.Status = STATUS_SUCCESS;
  irp->IoStatus.Information = FILE_OPENED;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return STATUS_SUCCESS;
}

static void flt_port_disconnect_client(PFLT_PORT client)
{
  if (!client || client->Hdr.Magic != FLT_MAGIC_PORT || !client->IsClient) {
    return;
  }
  PFLT_PORT server = client->Server;
  BOOLEAN notify = FALSE;
  PVOID cookie = nullptr;
  ExAcquireFastMutex(&client->Lock);
  if (!client->Disconnected) {
    client->Disconnected = TRUE;
    notify = TRUE;
    cookie = client->ConnectionCookie;
  }
  ExReleaseFastMutex(&client->Lock);
  flt_port_wake_all(client);
  if (notify && server && server->DisconnectNotify) {
    server->DisconnectNotify(cookie);
  }
}

static NTSTATUS NTAPI flt_port_cleanup(PDEVICE_OBJECT device, PIRP irp)
{
  (void)device;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  PFLT_PORT client = stack->FileObject ? stack->FileObject->FsContext : nullptr;
  if (client && client->Hdr.Magic == FLT_MAGIC_PORT && client->IsClient) {
    flt_port_disconnect_client(client);
  }
  irp->IoStatus.Status = STATUS_SUCCESS;
  irp->IoStatus.Information = 0;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI flt_port_close(PDEVICE_OBJECT device, PIRP irp)
{
  (void)device;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  PFLT_PORT client = stack->FileObject ? stack->FileObject->FsContext : nullptr;
  if (client && client->Hdr.Magic == FLT_MAGIC_PORT && client->IsClient) {
    stack->FileObject->FsContext = nullptr;
    flt_port_disconnect_client(client);
    PFLT_PORT server = client->Server;
    if (server) {
      ExAcquireFastMutex(&server->Lock);
      if (client->Links.Flink && client->Links.Blink) {
        RemoveEntryList(&client->Links);
        client->Links.Flink = nullptr;
        client->Links.Blink = nullptr;
        server->ConnectionCount--;
      }
      ExReleaseFastMutex(&server->Lock);
      FltObjectDereference(server);
    }
    FltObjectDereference(client);
  }
  irp->IoStatus.Status = STATUS_SUCCESS;
  irp->IoStatus.Information = 0;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI flt_port_ioctl(PDEVICE_OBJECT device, PIRP irp)
{
  (void)device;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  PFLT_PORT client = stack->FileObject ? stack->FileObject->FsContext : nullptr;
  if (!client || client->Hdr.Magic != FLT_MAGIC_PORT || !client->IsClient ||
      client->Closed || !client->Server) {
    irp->IoStatus.Status = STATUS_PORT_DISCONNECTED_;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_PORT_DISCONNECTED_;
  }
  ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
  ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
  ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
  PVOID in_buf = irp->AssociatedIrp.SystemBuffer
                   ? irp->AssociatedIrp.SystemBuffer
                   : stack->Parameters.DeviceIoControl.Type3InputBuffer;
  PVOID out_buf = irp->AssociatedIrp.SystemBuffer
                    ? irp->AssociatedIrp.SystemBuffer
                    : irp->UserBuffer;
  NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
  ULONG_PTR info = 0;

  if (code == IOCTL_FLT_SEND_MESSAGE) {
    if (!client->Server->MessageNotify) {
      st = STATUS_NOT_SUPPORTED;
    }
    else {
      ULONG ret_len = 0;
      st = client->Server->MessageNotify(
        client->ConnectionCookie, in_buf, in_len, out_buf, out_len, &ret_len);
      info = ret_len;
    }
  }
  else if (code == IOCTL_FLT_GET_MESSAGE_WIN ||
           code == IOCTL_FLT_GET_MESSAGE) {
    const ULONG hdr_sz = 16u;
    if (!out_buf || out_len < hdr_sz) {
      st = STATUS_BUFFER_TOO_SMALL;
    }
    else {
      for (;;) {
        ExAcquireFastMutex(&client->Lock);
        if (client->Closed) {
          ExReleaseFastMutex(&client->Lock);
          st = STATUS_PORT_DISCONNECTED_;
          break;
        }
        if (!IsListEmpty(&client->MessageQueue)) {
          FLT_PORT_MSG *msg = CONTAINING_RECORD(
            client->MessageQueue.Flink, FLT_PORT_MSG, MsgLinks);
          ULONG need = hdr_sz + msg->DataLength;
          if (out_len < need) {
            ExReleaseFastMutex(&client->Lock);
            st = STATUS_BUFFER_TOO_SMALL;
            info = need;
            break;
          }
          RemoveEntryList(&msg->MsgLinks);
          msg->MsgLinks.Flink = nullptr;
          msg->MsgLinks.Blink = nullptr;
          msg->Delivered = TRUE;
          if (IsListEmpty(&client->MessageQueue)) {
            KeClearEvent(&client->MessageReady);
          }
          PUCHAR dst = out_buf;
          memset(dst, 0, hdr_sz);
          ULONG rlen = msg->ExpectReply ? msg->ReplyCap : 0;
          memcpy(dst, &rlen, 4);
          memcpy(dst + 8, &msg->MessageId, 8);
          if (msg->DataLength && msg->Data) {
            memcpy(dst + hdr_sz, msg->Data, msg->DataLength);
          }
          info = need;
          BOOLEAN free_now = !msg->ExpectReply;
          ExReleaseFastMutex(&client->Lock);
          if (free_now) {
            if (msg->Data) {
              ExFreePool(msg->Data);
            }
            ExFreePool(msg);
          }
          st = STATUS_SUCCESS;
          break;
        }
        ExReleaseFastMutex(&client->Lock);
        st = KeWaitForSingleObject(
          &client->MessageReady, Executive, KernelMode, FALSE, nullptr);
        if (!NT_SUCCESS(st)) {
          break;
        }
      }
    }
  }
  else if (code == IOCTL_FLT_REPLY_MESSAGE) {
    const ULONG hdr_sz = 16u;
    if (!in_buf || in_len < hdr_sz) {
      st = STATUS_INVALID_PARAMETER;
    }
    else {
      NTSTATUS reply_st = 0;
      ULONGLONG msg_id = 0;
      memcpy(&reply_st, in_buf, 4);
      memcpy(&msg_id, (const UCHAR *)in_buf + 8, 8);
      ULONG payload_len = in_len - hdr_sz;
      ExAcquireFastMutex(&client->Lock);
      FLT_PORT_MSG *found = nullptr;
      for (PLIST_ENTRY e = client->ReplyQueue.Flink; e != &client->ReplyQueue;
           e = e->Flink) {
        FLT_PORT_MSG *m = CONTAINING_RECORD(e, FLT_PORT_MSG, ReplyLinks);
        if (m->MessageId == msg_id) {
          RemoveEntryList(&m->ReplyLinks);
          m->ReplyLinks.Flink = nullptr;
          m->ReplyLinks.Blink = nullptr;
          found = m;
          break;
        }
      }
      if (!found) {
        ExReleaseFastMutex(&client->Lock);
        st = STATUS_FLT_NO_WAITER_FOR_REPLY;
      }
      else {
        ULONG copy = payload_len < found->ReplyCap ? payload_len
                                                   : found->ReplyCap;
        if (copy && found->ReplyBuf) {
          memcpy(found->ReplyBuf, (const UCHAR *)in_buf + hdr_sz, copy);
        }
        found->ReplyWritten = copy;
        found->ReplyStatus = reply_st;
        found->Replied = TRUE;
        KeSetEvent(&found->DoneEvent, IO_NO_INCREMENT, FALSE);
        ExReleaseFastMutex(&client->Lock);
        st = STATUS_SUCCESS;
      }
    }
  }

  irp->IoStatus.Status = st;
  irp->IoStatus.Information = info;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return st;
}

static NTSTATUS NTAPI flt_port_driver_init(PDRIVER_OBJECT drv,
                                           PUNICODE_STRING reg)
{
  (void)reg;
  drv->MajorFunction[IRP_MJ_CREATE] = flt_port_create;
  drv->MajorFunction[IRP_MJ_CLEANUP] = flt_port_cleanup;
  drv->MajorFunction[IRP_MJ_CLOSE] = flt_port_close;
  drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = flt_port_ioctl;
  drv->MajorFunction[IRP_MJ_FILE_SYSTEM_CONTROL] = flt_port_ioctl;
  return STATUS_SUCCESS;
}

static PDRIVER_OBJECT flt_ensure_port_driver(void)
{
  ExAcquireFastMutex(&g_lock);
  if (!g_flt_port_driver) {
    IoCreateDriver(nullptr, flt_port_driver_init, &g_flt_port_driver);
  }
  if (g_flt_port_driver && !g_flt_msg_device) {
    UNICODE_STRING dir_name = RTL_CONSTANT_STRING(L"\\FileSystem\\Filters");
    OBJECT_ATTRIBUTES dir_oa;
    InitializeObjectAttributes(
      &dir_oa, &dir_name,
      OBJ_PERMANENT | OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
      nullptr, nullptr);
    HANDLE dir_h = nullptr;
    if (NT_SUCCESS(ZwCreateDirectoryObject(&dir_h, 0xF000Fu, &dir_oa)) &&
        dir_h) {
      ZwClose(dir_h);
    }
    UNICODE_STRING msg_name =
      RTL_CONSTANT_STRING(L"\\FileSystem\\Filters\\FltMgrMsg");
    PDEVICE_OBJECT dev = nullptr;
    NTSTATUS st = IoCreateDevice(g_flt_port_driver, 0, &msg_name, 0x00000008u,
                                 FILE_DEVICE_SECURE_OPEN, FALSE, &dev);
    if (NT_SUCCESS(st) && dev) {
      dev->Flags &= ~(ULONG)DO_DEVICE_INITIALIZING;
      g_flt_msg_device = dev;
      UNICODE_STRING dev_link = RTL_CONSTANT_STRING(L"\\Device\\FltMgrMsg");
      UNICODE_STRING dos_link = RTL_CONSTANT_STRING(L"\\GLOBAL??\\FltMgrMsg");
      IoCreateSymbolicLink(&dev_link, &msg_name);
      IoCreateSymbolicLink(&dos_link, &msg_name);
    }
  }
  PDRIVER_OBJECT drv = g_flt_port_driver;
  ExReleaseFastMutex(&g_lock);
  return drv;
}

NTSTATUS NTAPI FltCreateCommunicationPort(PFLT_FILTER filter,
                                          PFLT_PORT *server_port,
                                          POBJECT_ATTRIBUTES oa, PVOID cookie,
                                          PVOID connect_cb,
                                          PVOID disconnect_cb,
                                          PVOID message_cb,
                                          LONG max_connections)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !server_port ||
      !oa || !oa->ObjectName || !oa->ObjectName->Buffer ||
      !oa->ObjectName->Length || max_connections <= 0) {
    return STATUS_INVALID_PARAMETER;
  }
  ensure_flt_lock();
  if (!flt_ensure_port_driver() || !g_flt_msg_device) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  PFLT_PORT port =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*port), FLT_TAG);
  if (!port) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(port, 0, sizeof(*port));
  port->Hdr.Magic = FLT_MAGIC_PORT;
  port->Hdr.Refs = 1;
  port->Filter = filter;
  port->Cookie = cookie;
  port->ConnectNotify = (PFLT_CONNECT_NOTIFY)connect_cb;
  port->DisconnectNotify = (PFLT_DISCONNECT_NOTIFY)disconnect_cb;
  port->MessageNotify = (PFLT_MESSAGE_NOTIFY)message_cb;
  port->MaxConnections = max_connections;
  ExInitializeFastMutex(&port->Lock);
  InitializeListHead(&port->Clients);
  InitializeListHead(&port->MessageQueue);
  InitializeListHead(&port->ReplyQueue);

  USHORT bytes = oa->ObjectName->Length;
  port->NameBuf =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes + sizeof(WCHAR), FLT_TAG);
  if (!port->NameBuf) {
    ExFreePool(port);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memcpy(port->NameBuf, oa->ObjectName->Buffer, bytes);
  port->NameBuf[bytes / sizeof(WCHAR)] = 0;
  port->Name.Buffer = port->NameBuf;
  port->Name.Length = bytes;
  port->Name.MaximumLength = (USHORT)(bytes + sizeof(WCHAR));

  if (oa->SecurityDescriptor) {
    port->SecurityDescriptor = flt_clone_sd(oa->SecurityDescriptor);
    if (!port->SecurityDescriptor) {
      ExFreePool(port->NameBuf);
      ExFreePool(port);
      return STATUS_INVALID_SECURITY_DESCR;
    }
  }

  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_ports.Flink; e != &g_ports; e = e->Flink) {
    PFLT_PORT existing = CONTAINING_RECORD(e, FLT_PORT, Links);
    if (!existing->Closed && flt_port_name_equal(&existing->Name, &port->Name)) {
      ExReleaseFastMutex(&g_lock);
      if (port->SecurityDescriptor)
        ExFreePool(port->SecurityDescriptor);
      ExFreePool(port->NameBuf);
      ExFreePool(port);
      return STATUS_OBJECT_NAME_COLLISION;
    }
  }
  InsertTailList(&g_ports, &port->Links);
  ExReleaseFastMutex(&g_lock);

  *server_port = port;
  return STATUS_SUCCESS;
}

void NTAPI FltCloseCommunicationPort(PFLT_PORT server_port)
{
  if (!server_port || server_port->Hdr.Magic != FLT_MAGIC_PORT) {
    return;
  }
  ExAcquireFastMutex(&g_lock);
  if (server_port->Links.Flink && server_port->Links.Blink) {
    RemoveEntryList(&server_port->Links);
    server_port->Links.Flink = nullptr;
    server_port->Links.Blink = nullptr;
  }
  ExReleaseFastMutex(&g_lock);

  ExAcquireFastMutex(&server_port->Lock);
  server_port->Closed = TRUE;
  for (PLIST_ENTRY e = server_port->Clients.Flink; e != &server_port->Clients;
       e = e->Flink) {
    PFLT_PORT client = CONTAINING_RECORD(e, FLT_PORT, Links);
    flt_port_wake_all(client);
  }
  server_port->DeviceObject = nullptr;
  ExReleaseFastMutex(&server_port->Lock);

  FltObjectDereference(server_port);
}

void NTAPI FltCloseClientPort(PFLT_FILTER filter, PFLT_PORT *client_port)
{
  (void)filter;
  if (!client_port || !*client_port) {
    return;
  }
  PFLT_PORT port = *client_port;
  *client_port = nullptr;
  if (port->Hdr.Magic == FLT_MAGIC_PORT) {
    flt_port_wake_all(port);
  }
  FltObjectDereference(port);
}

NTSTATUS NTAPI FltSendMessage(PFLT_FILTER filter, PFLT_PORT *client_port,
                              PVOID sender_buf, ULONG sender_len,
                              PVOID reply_buf, PULONG reply_len,
                              PLARGE_INTEGER timeout)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !client_port) {
    return STATUS_INVALID_PARAMETER;
  }
  PFLT_PORT port = *client_port;
  if (!port || port->Hdr.Magic != FLT_MAGIC_PORT || !port->IsClient ||
      port->Closed) {
    return STATUS_PORT_DISCONNECTED_;
  }
  if (sender_len && !sender_buf) {
    return STATUS_INVALID_PARAMETER;
  }
  BOOLEAN expect_reply = (reply_buf != nullptr && reply_len != nullptr);
  FLT_PORT_MSG *msg =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*msg), FLT_TAG);
  if (!msg) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(msg, 0, sizeof(*msg));
  if (sender_len) {
    msg->Data = ExAllocatePool2(POOL_FLAG_NON_PAGED, sender_len, FLT_TAG);
    if (!msg->Data) {
      ExFreePool(msg);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memcpy(msg->Data, sender_buf, sender_len);
    msg->DataLength = sender_len;
  }
  msg->MessageId = (ULONGLONG)__atomic_add_fetch(
    &port->NextMessageId, 1, __ATOMIC_RELAXED);
  msg->ExpectReply = expect_reply;
  if (expect_reply) {
    msg->ReplyBuf = reply_buf;
    msg->ReplyCap = *reply_len;
    KeInitializeEvent(&msg->DoneEvent, NotificationEvent, FALSE);
  }

  FltObjectReference(port);
  ExAcquireFastMutex(&port->Lock);
  if (port->Closed) {
    ExReleaseFastMutex(&port->Lock);
    FltObjectDereference(port);
    if (msg->Data) {
      ExFreePool(msg->Data);
    }
    ExFreePool(msg);
    return STATUS_PORT_DISCONNECTED_;
  }
  InsertTailList(&port->MessageQueue, &msg->MsgLinks);
  if (expect_reply) {
    InsertTailList(&port->ReplyQueue, &msg->ReplyLinks);
  }
  KeSetEvent(&port->MessageReady, IO_NO_INCREMENT, FALSE);
  ExReleaseFastMutex(&port->Lock);

  if (!expect_reply) {
    FltObjectDereference(port);
    return STATUS_SUCCESS;
  }

  NTSTATUS wst = KeWaitForSingleObject(
    &msg->DoneEvent, Executive, KernelMode, FALSE, timeout);
  ExAcquireFastMutex(&port->Lock);
  if (msg->MsgLinks.Flink && msg->MsgLinks.Blink) {
    RemoveEntryList(&msg->MsgLinks);
    msg->MsgLinks.Flink = nullptr;
    msg->MsgLinks.Blink = nullptr;
  }
  if (msg->ReplyLinks.Flink && msg->ReplyLinks.Blink) {
    RemoveEntryList(&msg->ReplyLinks);
    msg->ReplyLinks.Flink = nullptr;
    msg->ReplyLinks.Blink = nullptr;
  }
  NTSTATUS result = msg->Replied ? msg->ReplyStatus
                                 : (wst == STATUS_TIMEOUT
                                      ? STATUS_TIMEOUT
                                      : STATUS_PORT_DISCONNECTED_);
  ULONG written = msg->Replied ? msg->ReplyWritten : 0;
  ExReleaseFastMutex(&port->Lock);

  *reply_len = written;
  if (msg->Data) {
    ExFreePool(msg->Data);
  }
  ExFreePool(msg);
  FltObjectDereference(port);
  return result;
}

NTSTATUS NTAPI FltAllocateContext(PFLT_FILTER filter, USHORT context_type,
                                  SIZE_T context_size, POOL_TYPE pool_type,
                                  PVOID *returned_context)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !returned_context ||
      !context_size)
    return STATUS_INVALID_PARAMETER;
  if (context_type != 1u && context_type != 2u && context_type != 4u &&
      context_type != 8u && context_type != 16u && context_type != 32u &&
      context_type != 64u)
    return STATUS_INVALID_PARAMETER;
  PFLT_CONTEXT_CLEANUP_CALLBACK cleanup = nullptr;
  for (ULONG i = 0; i < filter->ContextCount; i++) {
    if (filter->Contexts[i].ContextType == context_type) {
      cleanup = filter->Contexts[i].ContextCleanupCallback;
      break;
    }
  }
  ULONG64 flags = (pool_type & 1) ? POOL_FLAG_PAGED : POOL_FLAG_NON_PAGED;
  FLT_CTX_HDR *hdr =
      ExAllocatePool2(flags, sizeof(*hdr) + context_size, FLT_TAG);
  if (!hdr)
    return STATUS_INSUFFICIENT_RESOURCES;
  memset(hdr, 0, sizeof(*hdr) + context_size);
  hdr->Magic = FLT_MAGIC_CTX;
  hdr->Type = context_type;
  hdr->Refs = 1;
  hdr->Filter = filter;
  hdr->Size = context_size;
  hdr->CleanupCallback = cleanup;
  *returned_context = hdr + 1;
  return STATUS_SUCCESS;
}

void NTAPI FltReferenceContext(PVOID context)
{
  if (!context)
    return;
  FLT_CTX_HDR *hdr = (FLT_CTX_HDR *)context - 1;
  if (hdr->Magic != FLT_MAGIC_CTX)
    return;
  __atomic_add_fetch(&hdr->Refs, 1, __ATOMIC_RELAXED);
}

void NTAPI FltReleaseContext(PVOID context)
{
  if (!context)
    return;
  FLT_CTX_HDR *hdr = (FLT_CTX_HDR *)context - 1;
  if (hdr->Magic != FLT_MAGIC_CTX)
    return;
  if (__atomic_sub_fetch(&hdr->Refs, 1, __ATOMIC_ACQ_REL) == 0) {
    if (hdr->CleanupCallback) {
      hdr->CleanupCallback(context, hdr->Type);
    }
    hdr->Magic = 0;
    ExFreePool(hdr);
  }
}

void NTAPI FltDeleteContext(PVOID context)
{
  if (!context)
    return;
  FLT_CTX_HDR *hdr = (FLT_CTX_HDR *)context - 1;
  if (hdr->Magic == FLT_MAGIC_CTX)
    hdr->Flags |= 1u;
}

static ULONG flt_detect_fs_type(PDEVICE_OBJECT dev)
{
  if (!dev)
    return FLT_FSTYPE_UNKNOWN;
  if (dev->DriverObject && dev->DriverObject->DriverName.Buffer &&
      dev->DriverObject->DriverName.Length) {
    UNICODE_STRING *dn = &dev->DriverObject->DriverName;
    USHORT chars = dn->Length / sizeof(WCHAR);
    USHORT start = 0;
    for (USHORT i = 0; i < chars; i++) {
      if (dn->Buffer[i] == L'\\')
        start = (USHORT)(i + 1u);
    }
    const WCHAR *leaf = dn->Buffer + start;
    USHORT len = (USHORT)(chars - start);
    if (len == 4 && !_wcsnicmp(leaf, L"Ntfs", 4))
      return FLT_FSTYPE_NTFS;
    if (len == 7 && !_wcsnicmp(leaf, L"Fastfat", 7))
      return FLT_FSTYPE_FAT;
    if (len == 5 && !_wcsnicmp(leaf, L"Exfat", 5))
      return FLT_FSTYPE_EXFAT;
    if (len == 4 && !_wcsnicmp(leaf, L"Refs", 4))
      return FLT_FSTYPE_REFS;
    if (len == 4 && !_wcsnicmp(leaf, L"Cdfs", 4))
      return FLT_FSTYPE_CDFS;
    if (len == 4 && !_wcsnicmp(leaf, L"Udfs", 4))
      return FLT_FSTYPE_UDFS;
    if (len == 3 && !_wcsnicmp(leaf, L"Mup", 3))
      return FLT_FSTYPE_MUP;
    if (len == 4 && !_wcsnicmp(leaf, L"Npfs", 4))
      return FLT_FSTYPE_NPFS;
    if (len == 4 && !_wcsnicmp(leaf, L"Msfs", 4))
      return FLT_FSTYPE_MSFS;
    if (len == 3 && !_wcsnicmp(leaf, L"Raw", 3))
      return FLT_FSTYPE_RAW;
  }
  if (dev->DeviceType == FILE_DEVICE_NETWORK_FILE_SYSTEM)
    return FLT_FSTYPE_LANMAN;
  if (dev->DeviceType == 0x00000003u /* FILE_DEVICE_CD_ROM_FILE_SYSTEM */)
    return FLT_FSTYPE_CDFS;
  return FLT_FSTYPE_NTFS;
}

static void flt_init_volume_guid_name(PFLT_VOLUME vol)
{
  if (vol->GuidNameBuf)
    return;
  ULONG h1 = 0x811C9DC5u;
  ULONG h2 = 0x21E6A5B3u;
  if (vol->Name.Buffer && vol->Name.Length) {
    const UCHAR *p = (const UCHAR *)vol->Name.Buffer;
    for (USHORT i = 0; i < vol->Name.Length; i++) {
      h1 = (h1 ^ p[i]) * 0x01000193u;
      h2 = (h2 * 33u) ^ p[i];
    }
  }
  else {
    ULONG_PTR v = (ULONG_PTR)vol->DeviceObject;
    h1 ^= (ULONG)v;
    h2 ^= (ULONG)(v >> 32);
  }
  USHORT d2 = (USHORT)(h2 & 0xFFFFu);
  USHORT d3 = (USHORT)(0x4000u | ((h2 >> 16) & 0x0FFFu));
  USHORT d4 = (USHORT)(0x8000u | ((h1 ^ h2) & 0x3FFFu));
  ULONG d5_hi = (h1 >> 8) & 0xFFFFu;
  ULONG d5_lo = (h1 ^ (h2 << 5)) & 0xFFFFFFFFu;
  WCHAR buf[64];
  int chars = _snwprintf(
      buf, RTL_NUMBER_OF(buf),
      L"\\??\\Volume{%08x-%04x-%04x-%04x-%04x%08x}",
      h1, d2, d3, d4, d5_hi, d5_lo);
  if (chars <= 0)
    return;
  USHORT bytes = (USHORT)((ULONG)chars * sizeof(WCHAR));
  vol->GuidNameBuf =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes + sizeof(WCHAR), FLT_TAG);
  if (!vol->GuidNameBuf)
    return;
  memcpy(vol->GuidNameBuf, buf, bytes + sizeof(WCHAR));
  vol->GuidName.Buffer = vol->GuidNameBuf;
  vol->GuidName.Length = bytes;
  vol->GuidName.MaximumLength = (USHORT)(bytes + sizeof(WCHAR));
}

static PFLT_VOLUME flt_find_or_create_volume(PDEVICE_OBJECT dev)
{
  if (!dev)
    return nullptr;
  ensure_flt_lock();
  ULONG b = flt_vol_bucket(dev);
  ExAcquireFastMutex(&g_lock);
  PLIST_ENTRY head = &g_volume_buckets[b];
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    PFLT_VOLUME v = CONTAINING_RECORD(e, FLT_VOLUME, HashLinks);
    if (v->DeviceObject == dev) {
      FltObjectReference(v);
      ExReleaseFastMutex(&g_lock);
      return v;
    }
  }
  ExReleaseFastMutex(&g_lock);
  PFLT_VOLUME vol =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*vol), FLT_TAG);
  if (!vol)
    return nullptr;
  memset(vol, 0, sizeof(*vol));
  vol->Hdr.Magic = FLT_MAGIC_VOLUME;
  vol->Hdr.Refs = 2;
  InitializeListHead(&vol->Instances);
  vol->DeviceObject = dev;
  vol->FsType = flt_detect_fs_type(dev);
  vol->IsWritable = (dev->Characteristics & 0x00040000u) == 0;
  vol->IsSnapshot = FALSE;
  PDEVICE_OBJECT disk = nullptr;
  if (NT_SUCCESS(IoGetDiskDeviceObject(dev, &disk)))
    vol->DiskDeviceObject = disk;
  ULONG needed = 0;
  ObQueryNameString(dev, nullptr, 0, &needed);
  if (needed > sizeof(OBJECT_NAME_INFORMATION)) {
    POBJECT_NAME_INFORMATION info =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, needed, FLT_TAG);
    if (info) {
      if (NT_SUCCESS(ObQueryNameString(dev, info, needed, &needed)) &&
          info->Name.Length && info->Name.Buffer) {
        vol->NameBuf = ExAllocatePool2(
            POOL_FLAG_NON_PAGED, info->Name.Length + sizeof(WCHAR), FLT_TAG);
        if (vol->NameBuf) {
          memcpy(vol->NameBuf, info->Name.Buffer, info->Name.Length);
          vol->NameBuf[info->Name.Length / sizeof(WCHAR)] = 0;
          vol->Name.Buffer = vol->NameBuf;
          vol->Name.Length = info->Name.Length;
          vol->Name.MaximumLength =
              (USHORT)(info->Name.Length + sizeof(WCHAR));
        }
      }
      ExFreePool(info);
    }
  }
  if (!vol->NameBuf) {
    static const WCHAR def_name[] = L"\\Device\\HarddiskVolume1";
    vol->NameBuf =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(def_name), FLT_TAG);
    if (vol->NameBuf) {
      memcpy(vol->NameBuf, def_name, sizeof(def_name));
      vol->Name.Buffer = vol->NameBuf;
      vol->Name.Length = (USHORT)(sizeof(def_name) - sizeof(WCHAR));
      vol->Name.MaximumLength = (USHORT)sizeof(def_name);
    }
  }
  flt_init_volume_guid_name(vol);
  ExAcquireFastMutex(&g_lock);
  InsertTailList(&g_volumes, &vol->Links);
  InsertTailList(&g_volume_buckets[b], &vol->HashLinks);
  ExReleaseFastMutex(&g_lock);
  return vol;
}

static void flt_discover_volumes(void)
{
  UNICODE_STRING ntfs_name;
  RtlInitUnicodeString(&ntfs_name, L"\\FileSystem\\Ntfs");
  PDRIVER_OBJECT drv = nullptr;
  if (!NT_SUCCESS(ObReferenceObjectByName(&ntfs_name, OBJ_CASE_INSENSITIVE,
                                          nullptr, 0, IoDriverObjectType,
                                          KernelMode, nullptr, (PVOID *)&drv)) ||
      !drv)
    return;
  for (PDEVICE_OBJECT dev = drv->DeviceObject; dev; dev = dev->NextDevice) {
    if (dev->DeviceType != FILE_DEVICE_DISK_FILE_SYSTEM &&
        dev->DeviceType != 0x00000002u)
      continue;
    ULONG needed = 0;
    ObQueryNameString(dev, nullptr, 0, &needed);
    BOOLEAN is_control = FALSE;
    if (needed > sizeof(OBJECT_NAME_INFORMATION)) {
      POBJECT_NAME_INFORMATION info =
          ExAllocatePool2(POOL_FLAG_NON_PAGED, needed, FLT_TAG);
      if (info) {
        if (NT_SUCCESS(ObQueryNameString(dev, info, needed, &needed)) &&
            info->Name.Length == 10 &&
            !memcmp(info->Name.Buffer, L"\\Ntfs", 10))
          is_control = TRUE;
        ExFreePool(info);
      }
    }
    if (is_control)
      continue;
    PFLT_VOLUME vol = flt_find_or_create_volume(dev);
    if (vol)
      FltObjectDereference(vol);
  }
  ObDereferenceObject(drv);
}

NTSTATUS NTAPI FltGetVolumeFromFileObject(PFLT_FILTER filter,
                                          PFILE_OBJECT file_object,
                                          PFLT_VOLUME *ret_volume)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !file_object ||
      !ret_volume)
    return STATUS_INVALID_PARAMETER;
  *ret_volume = nullptr;
  PDEVICE_OBJECT dev = file_object->Vpb && file_object->Vpb->DeviceObject
                           ? file_object->Vpb->DeviceObject
                           : file_object->DeviceObject;
  if (!dev)
    return STATUS_FLT_VOLUME_NOT_FOUND;
  PFLT_VOLUME vol = flt_find_or_create_volume(dev);
  if (!vol)
    return STATUS_INSUFFICIENT_RESOURCES;
  *ret_volume = vol;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetVolumeName(PFLT_VOLUME volume, PUNICODE_STRING volume_name,
                                PULONG buffer_size_needed)
{
  if (!volume || volume->Hdr.Magic != FLT_MAGIC_VOLUME)
    return STATUS_INVALID_PARAMETER;
  ULONG need = volume->Name.Length;
  if (buffer_size_needed)
    *buffer_size_needed = need;
  if (!volume_name)
    return buffer_size_needed ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
  if (!volume_name->Buffer || volume_name->MaximumLength < need)
    return STATUS_BUFFER_TOO_SMALL;
  memcpy(volume_name->Buffer, volume->Name.Buffer, need);
  volume_name->Length = (USHORT)need;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetDiskDeviceObject(PFLT_VOLUME volume,
                                      PDEVICE_OBJECT *disk_device_object)
{
  if (!volume || volume->Hdr.Magic != FLT_MAGIC_VOLUME || !disk_device_object)
    return STATUS_INVALID_PARAMETER;
  *disk_device_object = nullptr;
  if (volume->DiskDeviceObject) {
    ObReferenceObject(volume->DiskDeviceObject);
    *disk_device_object = volume->DiskDeviceObject;
    return STATUS_SUCCESS;
  }
  if (!volume->DeviceObject)
    return STATUS_FLT_NO_DEVICE_OBJECT;
  NTSTATUS status = IoGetDiskDeviceObject(volume->DeviceObject,
                                          disk_device_object);
  return NT_SUCCESS(status) ? STATUS_SUCCESS : STATUS_FLT_NO_DEVICE_OBJECT;
}

typedef void(NTAPI *PFLT_COMPLETED_ASYNC_IO_CALLBACK)(PFLT_CALLBACK_DATA data,
                                                      PVOID context);

static NTSTATUS flt_new_callback_data(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                      PFLT_CALLBACK_DATA *out);
void NTAPI FltFreeCallbackData(PFLT_CALLBACK_DATA data);
void NTAPI FltPerformSynchronousIo(PFLT_CALLBACK_DATA data);
NTSTATUS NTAPI FltPerformAsynchronousIo(
    PFLT_CALLBACK_DATA data, PFLT_COMPLETED_ASYNC_IO_CALLBACK callback_routine,
    PVOID callback_context);

NTSTATUS NTAPI FltQueryInformationFile(PVOID instance, PFILE_OBJECT file,
                                       PVOID info, ULONG length,
                                       FILE_INFORMATION_CLASS klass,
                                       PULONG returned)
{
  if (returned)
    *returned = 0;
  /* the file system leaves the position to the i/o manager. */
  if (klass == FilePositionInformation) {
    if (length < sizeof(FILE_POSITION_INFORMATION))
      return STATUS_INFO_LENGTH_MISMATCH;
    ((PFILE_POSITION_INFORMATION)info)->CurrentByteOffset =
        file->CurrentByteOffset;
    if (returned)
      *returned = sizeof(FILE_POSITION_INFORMATION);
    return STATUS_SUCCESS;
  }

  PFLT_CALLBACK_DATA data;
  NTSTATUS status = flt_new_callback_data(instance, file, &data);
  if (!NT_SUCCESS(status))
    return status;
  FLT_IO_PARAMETER_BLOCK *iopb = data->Iopb;
  if (klass == FileCaseSensitiveInformationForceAccessCheck) {
    klass = FileCaseSensitiveInformation;
    iopb->OperationFlags |= SL_FORCE_ACCESS_CHECK_;
  }
  iopb->MajorFunction = IRP_MJ_QUERY_INFORMATION;
  *(ULONG *)(iopb->Parameters + 0x00) = length;
  *(FILE_INFORMATION_CLASS *)(iopb->Parameters + 0x08) = klass;
  *(PVOID *)(iopb->Parameters + 0x10) = info;
  FltPerformSynchronousIo(data);
  status = data->IoStatus.Status;
  if (returned)
    *returned = (ULONG)data->IoStatus.Information;
  FltFreeCallbackData(data);
  return status;
}

typedef struct FLT_TRANSFER {
  PFLT_COMPLETED_ASYNC_IO_CALLBACK Callback;
  PVOID Context;
} FLT_TRANSFER;

static void NTAPI flt_transfer_done(PFLT_CALLBACK_DATA data, PVOID context)
{
  FLT_TRANSFER *transfer = context;
  transfer->Callback(data, transfer->Context);
  ExFreePool(transfer);
  FltFreeCallbackData(data);
}

/* where a transfer starts: the place it asks for, or the file's own. */
static BOOLEAN flt_transfer_offset(BOOLEAN write, PFILE_OBJECT file,
                                   const LARGE_INTEGER *asked,
                                   LARGE_INTEGER *offset)
{
  BOOLEAN positioned = (file->Flags & FO_SYNCHRONOUS_IO) != 0;
  if (!asked || (positioned && asked->QuadPart == FILE_USE_FILE_POINTER_)) {
    *offset = file->CurrentByteOffset;
    return positioned;
  }
  *offset = *asked;
  return asked->QuadPart >= 0 ||
         (write && asked->QuadPart == FILE_WRITE_TO_END_OF_FILE_);
}

static NTSTATUS flt_read_write(BOOLEAN write, PFLT_INSTANCE instance,
                               PFILE_OBJECT file, PLARGE_INTEGER asked,
                               ULONG length, PVOID buffer, ULONG flags,
                               PULONG bytes,
                               PFLT_COMPLETED_ASYNC_IO_CALLBACK callback,
                               PVOID context, PULONG key, PMDL mdl)
{
  if (bytes)
    *bytes = 0;
  LARGE_INTEGER offset;
  if (buffer && mdl)
    return STATUS_INVALID_PARAMETER_11_;
  if (!flt_transfer_offset(write, file, asked, &offset))
    return STATUS_INVALID_PARAMETER_3_;
  if (callback && (flags & FLTFL_IO_OPERATION_SYNCHRONOUS_PAGING))
    return STATUS_INVALID_PARAMETER_6;
  if (!callback && (flags & FLTFL_IO_OPERATION_PAGING))
    flags |= FLTFL_IO_OPERATION_SYNCHRONOUS_PAGING;

  PFLT_CALLBACK_DATA data;
  NTSTATUS status = flt_new_callback_data(instance, file, &data);
  if (!NT_SUCCESS(status))
    return status;
  FLT_IO_PARAMETER_BLOCK *iopb = data->Iopb;
  iopb->MajorFunction = write ? IRP_MJ_WRITE : IRP_MJ_READ;
  iopb->IrpFlags = write ? IRP_WRITE_OPERATION : IRP_READ_OPERATION;
  ULONG paging = FLTFL_IO_OPERATION_PAGING |
                 FLTFL_IO_OPERATION_SYNCHRONOUS_PAGING;
  if ((flags & (FLTFL_IO_OPERATION_NON_CACHED | paging)) ||
      (file->Flags & FO_NO_INTERMEDIATE_BUFFERING))
    iopb->IrpFlags |= IRP_NOCACHE;
  if (flags & paging)
    iopb->IrpFlags |= IRP_PAGING_IO;
  if (flags & FLTFL_IO_OPERATION_SYNCHRONOUS_PAGING)
    iopb->IrpFlags |= IRP_SYNCHRONOUS_PAGING_IO_;
  if (write && (file->Flags & FO_WRITE_THROUGH_))
    iopb->OperationFlags = SL_WRITE_THROUGH_;
  *(ULONG *)(iopb->Parameters + 0x00) = length;
  *(ULONG *)(iopb->Parameters + 0x08) = key ? *key : 0;
  *(LARGE_INTEGER *)(iopb->Parameters + 0x10) = offset;
  *(PVOID *)(iopb->Parameters + 0x18) = buffer;
  *(PMDL *)(iopb->Parameters + 0x20) = mdl;

  if (callback) {
    FLT_TRANSFER *transfer = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                             sizeof(*transfer), FLT_TAG);
    status = STATUS_INSUFFICIENT_RESOURCES;
    if (transfer) {
      *transfer = (FLT_TRANSFER){callback, context};
      status = FltPerformAsynchronousIo(data, flt_transfer_done, transfer);
    }
    if (NT_SUCCESS(status))
      return STATUS_PENDING;
    if (transfer)
      ExFreePool(transfer);
    FltFreeCallbackData(data);
    return status;
  }

  LARGE_INTEGER position = file->CurrentByteOffset;
  FltPerformSynchronousIo(data);
  if (flags & FLTFL_IO_OPERATION_DO_NOT_UPDATE_BYTE_OFFSET)
    file->CurrentByteOffset = position;
  status = data->IoStatus.Status;
  if (bytes)
    *bytes = (ULONG)data->IoStatus.Information;
  FltFreeCallbackData(data);
  return status;
}

NTSTATUS NTAPI FltReadFileEx(PVOID instance, PFILE_OBJECT file,
                             PLARGE_INTEGER offset, ULONG length, PVOID buffer,
                             ULONG flags, PULONG read,
                             PFLT_COMPLETED_ASYNC_IO_CALLBACK callback,
                             PVOID context, PULONG key, PMDL mdl)
{
  return flt_read_write(FALSE, instance, file, offset, length, buffer, flags,
                        read, callback, context, key, mdl);
}

NTSTATUS NTAPI FltReadFile(PVOID instance, PFILE_OBJECT file,
                           PLARGE_INTEGER offset, ULONG length, PVOID buffer,
                           ULONG flags, PULONG read,
                           PFLT_COMPLETED_ASYNC_IO_CALLBACK callback,
                           PVOID context)
{
  return flt_read_write(FALSE, instance, file, offset, length, buffer, flags,
                        read, callback, context, nullptr, nullptr);
}

NTSTATUS NTAPI FltWriteFileEx(PVOID instance, PFILE_OBJECT file,
                              PLARGE_INTEGER offset, ULONG length, PVOID buffer,
                              ULONG flags, PULONG written,
                              PFLT_COMPLETED_ASYNC_IO_CALLBACK callback,
                              PVOID context, PULONG key, PMDL mdl)
{
  return flt_read_write(TRUE, instance, file, offset, length, buffer, flags,
                        written, callback, context, key, mdl);
}

NTSTATUS NTAPI FltWriteFile(PVOID instance, PFILE_OBJECT file,
                            PLARGE_INTEGER offset, ULONG length, PVOID buffer,
                            ULONG flags, PULONG written,
                            PFLT_COMPLETED_ASYNC_IO_CALLBACK callback,
                            PVOID context)
{
  return flt_read_write(TRUE, instance, file, offset, length, buffer, flags,
                        written, callback, context, nullptr, nullptr);
}

NTSTATUS NTAPI FltSetInformationFile(PVOID instance, PFILE_OBJECT file,
                                     PVOID info, ULONG length,
                                     FILE_INFORMATION_CLASS klass)
{
  (void)instance;
  HANDLE handle;
  NTSTATUS status = file_handle(file, &handle);
  if (!NT_SUCCESS(status))
    return status;
  IO_STATUS_BLOCK iosb = {};
  status = ZwSetInformationFile(handle, &iosb, info, length, klass);
  ZwClose(handle);
  return status;
}

NTSTATUS NTAPI FltFlushBuffers(PVOID instance, PFILE_OBJECT file)
{
  (void)instance;
  HANDLE handle;
  NTSTATUS status = file_handle(file, &handle);
  if (!NT_SUCCESS(status))
    return status;
  IO_STATUS_BLOCK iosb = {};
  status = ZwFlushBuffersFile(handle, &iosb);
  ZwClose(handle);
  return status;
}

NTSTATUS NTAPI FltQueryVolumeInformationFile(PVOID instance, PFILE_OBJECT file,
                                             PVOID fs_info, ULONG length,
                                             FS_INFORMATION_CLASS klass,
                                             PULONG returned)
{
  (void)instance;
  HANDLE handle;
  NTSTATUS status = file_handle(file, &handle);
  if (!NT_SUCCESS(status))
    return status;
  IO_STATUS_BLOCK iosb = {};
  status = ZwQueryVolumeInformationFile(handle, &iosb, fs_info, length, klass);
  ZwClose(handle);
  if (returned)
    *returned = (ULONG)iosb.Information;
  return status;
}

PVOID NTAPI FltAllocatePoolAlignedWithTag(PFLT_INSTANCE instance,
                                          POOL_TYPE pool_type,
                                          SIZE_T number_of_bytes, ULONG tag)
{
  (void)instance;
  if (!number_of_bytes)
    return nullptr;
  SIZE_T alloc = number_of_bytes < PAGE_SIZE ? PAGE_SIZE : number_of_bytes;
  ULONG64 flags = (pool_type & 1) ? POOL_FLAG_PAGED : POOL_FLAG_NON_PAGED;
  return ExAllocatePool2(flags, alloc, tag);
}

void NTAPI FltFreePoolAlignedWithTag(PFLT_INSTANCE instance, PVOID buffer,
                                     ULONG tag)
{
  (void)instance;
  (void)tag;
  if (buffer)
    ExFreePool(buffer);
}

NTSTATUS NTAPI FltGetVolumeFromInstance(PFLT_INSTANCE instance,
                                        PFLT_VOLUME *ret_volume)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !ret_volume)
    return STATUS_INVALID_PARAMETER;
  FltObjectReference(instance->Volume);
  *ret_volume = instance->Volume;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetVolumeFromDeviceObject(PFLT_FILTER filter,
                                            PDEVICE_OBJECT device,
                                            PFLT_VOLUME *ret_volume)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !device ||
      !ret_volume)
    return STATUS_INVALID_PARAMETER;
  PFLT_VOLUME vol = flt_find_or_create_volume(device);
  if (!vol)
    return STATUS_INSUFFICIENT_RESOURCES;
  *ret_volume = vol;
  return STATUS_SUCCESS;
}

typedef struct _FLT_VOLUME_PROPERTIES {
  ULONG DeviceType;
  ULONG DeviceCharacteristics;
  ULONG DeviceObjectFlags;
  ULONG AlignmentRequirement;
  USHORT SectorSize;
  USHORT Flags;
  UNICODE_STRING FileSystemDriverName;
  UNICODE_STRING FileSystemDeviceName;
  UNICODE_STRING RealDeviceName;
} FLT_VOLUME_PROPERTIES, *PFLT_VOLUME_PROPERTIES;
MIME_STATIC_ASSERT(sizeof(FLT_VOLUME_PROPERTIES) == 0x48,
                   "FLT_VOLUME_PROPERTIES");

NTSTATUS NTAPI FltGetVolumeProperties(PFLT_VOLUME volume,
                                      PFLT_VOLUME_PROPERTIES props,
                                      ULONG length, PULONG returned)
{
  if (!volume || volume->Hdr.Magic != FLT_MAGIC_VOLUME || !returned)
    return STATUS_INVALID_PARAMETER;
  static const WCHAR fs_drv[] = L"\\FileSystem\\NTFS";
  static const WCHAR fs_dev[] = L"\\Ntfs";
  USHORT drv_bytes = (USHORT)(sizeof(fs_drv) - sizeof(WCHAR));
  USHORT dev_bytes = (USHORT)(sizeof(fs_dev) - sizeof(WCHAR));
  USHORT real_bytes = volume->Name.Length;
  ULONG needed = (ULONG)sizeof(*props) + drv_bytes + dev_bytes + real_bytes;
  *returned = needed;
  if (!props || length < sizeof(*props))
    return STATUS_BUFFER_TOO_SMALL;
  memset(props, 0, sizeof(*props));
  props->DeviceType = FILE_DEVICE_DISK_FILE_SYSTEM;
  props->SectorSize = 512;
  if (length < needed)
    return STATUS_BUFFER_OVERFLOW;
  PUCHAR cur = (PUCHAR)(props + 1);
  memcpy(cur, fs_drv, drv_bytes);
  props->FileSystemDriverName = (UNICODE_STRING){drv_bytes, drv_bytes, (PWSTR)cur};
  cur += drv_bytes;
  memcpy(cur, fs_dev, dev_bytes);
  props->FileSystemDeviceName = (UNICODE_STRING){dev_bytes, dev_bytes, (PWSTR)cur};
  cur += dev_bytes;
  if (real_bytes && volume->Name.Buffer) {
    memcpy(cur, volume->Name.Buffer, real_bytes);
    props->RealDeviceName = (UNICODE_STRING){real_bytes, real_bytes, (PWSTR)cur};
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltIsDirectory(PFILE_OBJECT file, PFLT_INSTANCE instance,
                              PBOOLEAN is_dir)
{
  if (!file || !is_dir)
    return STATUS_INVALID_PARAMETER;
  FILE_STANDARD_INFORMATION info = {};
  ULONG ret = 0;
  NTSTATUS st = FltQueryInformationFile(instance, file, &info, sizeof(info),
                                        FileStandardInformation, &ret);
  if (!NT_SUCCESS(st))
    return st;
  *is_dir = info.Directory;
  return STATUS_SUCCESS;
}

#define FLTFL_CALLBACK_DATA_DIRTY 0x80000000u

void NTAPI FltSetCallbackDataDirty(PFLT_CALLBACK_DATA data)
{
  if (data)
    data->Flags |= FLTFL_CALLBACK_DATA_DIRTY;
}

void NTAPI FltClearCallbackDataDirty(PFLT_CALLBACK_DATA data)
{
  if (data)
    data->Flags &= ~FLTFL_CALLBACK_DATA_DIRTY;
}

BOOLEAN NTAPI FltIsCallbackDataDirty(PFLT_CALLBACK_DATA data)
{
  return data && (data->Flags & FLTFL_CALLBACK_DATA_DIRTY) != 0;
}

BOOLEAN NTAPI FltIsOperationSynchronous(PFLT_CALLBACK_DATA data)
{
  (void)data;
  return TRUE;
}

#define FO_FILE_OPEN_CANCELLED_ 0x00004000u

static void flt_send_sync_major(PDEVICE_OBJECT dev, PFILE_OBJECT file,
                                UCHAR major)
{
  if (!dev || !file)
    return;
  PIRP irp = IoAllocateIrp(dev->StackSize, FALSE);
  if (!irp)
    return;
  KEVENT ev;
  KeInitializeEvent(&ev, NotificationEvent, FALSE);
  IO_STATUS_BLOCK iosb = {};
  irp->UserEvent = &ev;
  irp->UserIosb = &iosb;
  irp->RequestorMode = KernelMode;
  irp->Tail.Overlay.Thread = PsGetCurrentThread();
  irp->Tail.Overlay.OriginalFileObject = file;
  irp->Flags = IRP_SYNCHRONOUS_API;
  PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
  memset(stack, 0, sizeof(*stack));
  stack->MajorFunction = major;
  stack->FileObject = file;
  NTSTATUS st = IofCallDriver(dev, irp);
  if (st == STATUS_PENDING)
    KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, nullptr);
  IoFreeIrp(irp);
}

void NTAPI FltCancelFileOpen(PFLT_INSTANCE instance, PFILE_OBJECT file)
{
  if (!file)
    return;
  file->Flags |= FO_FILE_OPEN_CANCELLED_;
  PDEVICE_OBJECT dev =
      instance && instance->Hdr.Magic == FLT_MAGIC_INSTANCE &&
              instance->Volume && instance->Volume->DeviceObject
          ? instance->Volume->DeviceObject
          : file->DeviceObject;
  flt_send_sync_major(dev, file, IRP_MJ_CLEANUP);
  flt_send_sync_major(dev, file, IRP_MJ_CLOSE);
}

BOOLEAN NTAPI FltSupportsFileContexts(PFILE_OBJECT file)
{
  return file != nullptr;
}

BOOLEAN NTAPI FltSupportsStreamContexts(PFILE_OBJECT file)
{
  return file != nullptr;
}

BOOLEAN NTAPI FltSupportsStreamHandleContexts(PFILE_OBJECT file)
{
  return file != nullptr;
}

typedef struct FLT_CTX_BIND {
  LIST_ENTRY Links;
  USHORT Type;
  PVOID Key;
  PFLT_FILTER Filter;
  PVOID Context;
} FLT_CTX_BIND;

static NTSTATUS flt_get_ctx_common(USHORT type, PVOID key, PFLT_FILTER filter,
                                   PVOID *out)
{
  if (!key || !filter || !out)
    return STATUS_INVALID_PARAMETER;
  *out = nullptr;
  ensure_flt_lock();
  ULONG b = flt_ctx_bucket(type, key, filter);
  KeEnterCriticalRegion();
  ExAcquirePushLockSharedEx(&g_ctx_lock, 0);
  PLIST_ENTRY head = &g_ctx_buckets[b];
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    FLT_CTX_BIND *bind = CONTAINING_RECORD(e, FLT_CTX_BIND, Links);
    if (bind->Type == type && bind->Key == key && bind->Filter == filter) {
      FltReferenceContext(bind->Context);
      *out = bind->Context;
      ExReleasePushLockEx(&g_ctx_lock, 0);
      KeLeaveCriticalRegion();
      return STATUS_SUCCESS;
    }
  }
  ExReleasePushLockEx(&g_ctx_lock, 0);
  KeLeaveCriticalRegion();
  return STATUS_NOT_FOUND;
}

static NTSTATUS flt_set_ctx_common(USHORT type, PVOID key, PFLT_FILTER filter,
                                   ULONG op, PVOID new_ctx, PVOID *old_ctx)
{
  if (old_ctx)
    *old_ctx = nullptr;
  if (!key || !filter || !new_ctx)
    return STATUS_INVALID_PARAMETER;
  ensure_flt_lock();
  ULONG b = flt_ctx_bucket(type, key, filter);
  KeEnterCriticalRegion();
  ExAcquirePushLockExclusiveEx(&g_ctx_lock, 0);
  PLIST_ENTRY head = &g_ctx_buckets[b];
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    FLT_CTX_BIND *bind = CONTAINING_RECORD(e, FLT_CTX_BIND, Links);
    if (bind->Type == type && bind->Key == key && bind->Filter == filter) {
      if (op == 0u) {
        if (old_ctx) {
          FltReferenceContext(bind->Context);
          *old_ctx = bind->Context;
        }
        ExReleasePushLockEx(&g_ctx_lock, 0);
        KeLeaveCriticalRegion();
        return (NTSTATUS)0xC01C0016L;
      }
      PVOID prev = bind->Context;
      FltReferenceContext(new_ctx);
      bind->Context = new_ctx;
      ExReleasePushLockEx(&g_ctx_lock, 0);
      KeLeaveCriticalRegion();
      if (old_ctx)
        *old_ctx = prev;
      else
        FltReleaseContext(prev);
      return STATUS_SUCCESS;
    }
  }
  FLT_CTX_BIND *bind =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*bind), FLT_TAG);
  if (!bind) {
    ExReleasePushLockEx(&g_ctx_lock, 0);
    KeLeaveCriticalRegion();
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  bind->Type = type;
  bind->Key = key;
  bind->Filter = filter;
  bind->Context = new_ctx;
  FltReferenceContext(new_ctx);
  InsertTailList(head, &bind->Links);
  ExReleasePushLockEx(&g_ctx_lock, 0);
  KeLeaveCriticalRegion();
  return STATUS_SUCCESS;
}

static NTSTATUS flt_del_ctx_common(USHORT type, PVOID key, PFLT_FILTER filter,
                                   PVOID *old_ctx)
{
  if (old_ctx)
    *old_ctx = nullptr;
  if (!key || !filter)
    return STATUS_INVALID_PARAMETER;
  ensure_flt_lock();
  ULONG b = flt_ctx_bucket(type, key, filter);
  KeEnterCriticalRegion();
  ExAcquirePushLockExclusiveEx(&g_ctx_lock, 0);
  PLIST_ENTRY head = &g_ctx_buckets[b];
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    FLT_CTX_BIND *bind = CONTAINING_RECORD(e, FLT_CTX_BIND, Links);
    if (bind->Type == type && bind->Key == key && bind->Filter == filter) {
      RemoveEntryList(&bind->Links);
      PVOID prev = bind->Context;
      ExReleasePushLockEx(&g_ctx_lock, 0);
      KeLeaveCriticalRegion();
      ExFreePool(bind);
      if (old_ctx)
        *old_ctx = prev;
      else
        FltReleaseContext(prev);
      return STATUS_SUCCESS;
    }
  }
  ExReleasePushLockEx(&g_ctx_lock, 0);
  KeLeaveCriticalRegion();
  return STATUS_NOT_FOUND;
}

NTSTATUS NTAPI FltGetVolumeContext(PFLT_FILTER filter, PFLT_VOLUME volume,
                                   PVOID *context)
{
  return flt_get_ctx_common(1u, volume, filter, context);
}

NTSTATUS NTAPI FltSetVolumeContext(PFLT_VOLUME volume, ULONG op, PVOID new_ctx,
                                   PVOID *old_ctx)
{
  if (!new_ctx)
    return STATUS_INVALID_PARAMETER;
  FLT_CTX_HDR *hdr = (FLT_CTX_HDR *)new_ctx - 1;
  return flt_set_ctx_common(1u, volume, hdr->Filter, op, new_ctx, old_ctx);
}

NTSTATUS NTAPI FltDeleteVolumeContext(PFLT_FILTER filter, PFLT_VOLUME volume,
                                      PVOID *old_ctx)
{
  return flt_del_ctx_common(1u, volume, filter, old_ctx);
}

NTSTATUS NTAPI FltGetInstanceContext(PFLT_INSTANCE instance, PVOID *context)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE)
    return STATUS_INVALID_PARAMETER;
  return flt_get_ctx_common(2u, instance, instance->Filter, context);
}

NTSTATUS NTAPI FltSetInstanceContext(PFLT_INSTANCE instance, ULONG op,
                                     PVOID new_ctx, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE)
    return STATUS_INVALID_PARAMETER;
  return flt_set_ctx_common(2u, instance, instance->Filter, op, new_ctx,
                            old_ctx);
}

NTSTATUS NTAPI FltDeleteInstanceContext(PFLT_INSTANCE instance, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE)
    return STATUS_INVALID_PARAMETER;
  return flt_del_ctx_common(2u, instance, instance->Filter, old_ctx);
}

NTSTATUS NTAPI FltGetFileContext(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                 PVOID *context)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  PVOID key = file->FsContext ? file->FsContext : (PVOID)file;
  return flt_get_ctx_common(4u, key, instance->Filter, context);
}

NTSTATUS NTAPI FltSetFileContext(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                 ULONG op, PVOID new_ctx, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  PVOID key = file->FsContext ? file->FsContext : (PVOID)file;
  return flt_set_ctx_common(4u, key, instance->Filter, op, new_ctx, old_ctx);
}

NTSTATUS NTAPI FltDeleteFileContext(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                    PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  PVOID key = file->FsContext ? file->FsContext : (PVOID)file;
  return flt_del_ctx_common(4u, key, instance->Filter, old_ctx);
}

NTSTATUS NTAPI FltGetStreamContext(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                   PVOID *context)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  PVOID key = file->FsContext ? file->FsContext : (PVOID)file;
  return flt_get_ctx_common(8u, key, instance->Filter, context);
}

NTSTATUS NTAPI FltSetStreamContext(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                   ULONG op, PVOID new_ctx, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  PVOID key = file->FsContext ? file->FsContext : (PVOID)file;
  return flt_set_ctx_common(8u, key, instance->Filter, op, new_ctx, old_ctx);
}

NTSTATUS NTAPI FltDeleteStreamContext(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                      PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  PVOID key = file->FsContext ? file->FsContext : (PVOID)file;
  return flt_del_ctx_common(8u, key, instance->Filter, old_ctx);
}

NTSTATUS NTAPI FltGetStreamHandleContext(PFLT_INSTANCE instance,
                                         PFILE_OBJECT file, PVOID *context)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  return flt_get_ctx_common(16u, file, instance->Filter, context);
}

NTSTATUS NTAPI FltSetStreamHandleContext(PFLT_INSTANCE instance,
                                         PFILE_OBJECT file, ULONG op,
                                         PVOID new_ctx, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  return flt_set_ctx_common(16u, file, instance->Filter, op, new_ctx, old_ctx);
}

NTSTATUS NTAPI FltDeleteStreamHandleContext(PFLT_INSTANCE instance,
                                            PFILE_OBJECT file, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file)
    return STATUS_INVALID_PARAMETER;
  return flt_del_ctx_common(16u, file, instance->Filter, old_ctx);
}

/* --------------------------------------------------- operation dispatch */

#define MIME_FLTMGR_MAGIC 0xA7C39E51D284F60BULL

typedef struct _FS_FILTER_SECTION_SYNC_OUTPUT {
  ULONG StructureSize;
  ULONG SizeReturned;
  ULONG Flags;
  ULONG DesiredReadAlignment;
} FS_FILTER_SECTION_SYNC_OUTPUT;

typedef struct FLT_ACTIVE_CALL {
  PETHREAD Thread;
  PFLT_FILTER Filter;
} FLT_ACTIVE_CALL;

typedef struct FLT_POST_ENTRY {
  PFLT_FILTER Filter;
  PFLT_VOLUME Volume;
  PFLT_INSTANCE Instance;
  PFLT_POST_OPERATION_CALLBACK PostOp;
  PVOID CompletionContext;
  FLT_CBD_WRAPPER Wrapper;
} FLT_POST_ENTRY;

typedef struct FLT_POST_LIST {
  struct FLT_POST_LIST *NextFree;
  ULONG Count;
  FLT_POST_ENTRY Entries[8];
} FLT_POST_LIST;

static FLT_POST_LIST *g_post_free_head;
static ULONG g_post_free_count;

static FLT_POST_LIST *flt_alloc_post_list(void)
{
  FLT_POST_LIST *pl = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_post_free_lock, &irql);
  if (g_post_free_head) {
    pl = g_post_free_head;
    g_post_free_head = pl->NextFree;
    if (g_post_free_count > 0) {
      g_post_free_count--;
    }
  }
  KeReleaseSpinLock(&g_post_free_lock, irql);
  if (!pl) {
    pl = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*pl), FLT_TAG);
  }
  if (pl) {
    pl->NextFree = nullptr;
    pl->Count = 0;
  }
  return pl;
}

static void flt_free_post_list(FLT_POST_LIST *pl)
{
  if (!pl) {
    return;
  }
  KIRQL irql;
  KeAcquireSpinLock(&g_post_free_lock, &irql);
  if (g_post_free_count < FLT_POST_POOL_MAX) {
    pl->NextFree = g_post_free_head;
    g_post_free_head = pl;
    g_post_free_count++;
    KeReleaseSpinLock(&g_post_free_lock, irql);
    return;
  }
  KeReleaseSpinLock(&g_post_free_lock, irql);
  ExFreePool(pl);
}

static FLT_ACTIVE_CALL g_active_calls[FLT_MAX_ACTIVE_CALLS];
static ULONG64 g_active_calls_mask;

static LONG flt_enter_filter(PETHREAD thread, PFLT_FILTER filter)
{
  KIRQL irql;
  KeAcquireSpinLock(&g_active_calls_lock, &irql);
  ULONG64 occupied = g_active_calls_mask;
  while (occupied) {
    ULONG i = (ULONG)__builtin_ctzll(occupied);
    if (g_active_calls[i].Thread == thread &&
        g_active_calls[i].Filter == filter) {
      KeReleaseSpinLock(&g_active_calls_lock, irql);
      return -1;
    }
    occupied &= occupied - 1ull;
  }
  ULONG64 free_mask = ~g_active_calls_mask;
  if (!free_mask) {
    KeReleaseSpinLock(&g_active_calls_lock, irql);
    return -1;
  }
  ULONG slot = (ULONG)__builtin_ctzll(free_mask);
  g_active_calls_mask |= (1ull << slot);
  g_active_calls[slot].Thread = thread;
  g_active_calls[slot].Filter = filter;
  KeReleaseSpinLock(&g_active_calls_lock, irql);
  return (LONG)slot;
}

static void flt_leave_filter(LONG slot)
{
  if (slot < 0 || slot >= FLT_MAX_ACTIVE_CALLS) {
    return;
  }
  KIRQL irql;
  KeAcquireSpinLock(&g_active_calls_lock, &irql);
  g_active_calls[slot].Thread = nullptr;
  g_active_calls[slot].Filter = nullptr;
  g_active_calls_mask &= ~(1ull << (ULONG)slot);
  KeReleaseSpinLock(&g_active_calls_lock, irql);
}

static void flt_init_instance_strings(PFLT_INSTANCE inst, PFLT_FILTER filter,
                                      PCUNICODE_STRING altitude,
                                      PCUNICODE_STRING instance_name)
{
  const WCHAR *name_src = nullptr;
  USHORT name_bytes = 0;
  if (instance_name && instance_name->Buffer && instance_name->Length) {
    name_src = instance_name->Buffer;
    name_bytes = instance_name->Length;
  }
  else if (filter->DefaultInstanceName.Buffer &&
           filter->DefaultInstanceName.Length) {
    name_src = filter->DefaultInstanceName.Buffer;
    name_bytes = filter->DefaultInstanceName.Length;
  }
  else {
    flt_filter_leaf_name(filter, &name_src, &name_bytes);
  }
  if (name_bytes) {
    inst->InstanceNameBuf = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, name_bytes + sizeof(WCHAR), FLT_TAG);
    if (inst->InstanceNameBuf) {
      memcpy(inst->InstanceNameBuf, name_src, name_bytes);
      inst->InstanceNameBuf[name_bytes / sizeof(WCHAR)] = 0;
      inst->InstanceName.Buffer = inst->InstanceNameBuf;
      inst->InstanceName.Length = name_bytes;
      inst->InstanceName.MaximumLength = (USHORT)(name_bytes + sizeof(WCHAR));
    }
  }

  WCHAR reg_alt[64] = {};
  USHORT reg_alt_bytes = 0;
  if ((!altitude || !altitude->Buffer || !altitude->Length) &&
      instance_name && instance_name->Buffer && instance_name->Length) {
    PWCHAR key = flt_instance_key(filter, instance_name);
    if (key) {
      flt_read_reg_sz(key, L"Altitude", reg_alt, RTL_NUMBER_OF(reg_alt),
                      &reg_alt_bytes);
      ExFreePool(key);
    }
  }

  static const WCHAR def_alt[] = L"320000";
  const WCHAR *alt_src = def_alt;
  USHORT alt_bytes = (USHORT)(sizeof(def_alt) - sizeof(WCHAR));
  if (altitude && altitude->Buffer && altitude->Length) {
    alt_src = altitude->Buffer;
    alt_bytes = altitude->Length;
  }
  else if (reg_alt_bytes) {
    alt_src = reg_alt;
    alt_bytes = reg_alt_bytes;
  }
  else if (filter->DefaultAltitude.Buffer && filter->DefaultAltitude.Length) {
    alt_src = filter->DefaultAltitude.Buffer;
    alt_bytes = filter->DefaultAltitude.Length;
  }
  inst->AltitudeBuf = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, alt_bytes + sizeof(WCHAR), FLT_TAG);
  if (inst->AltitudeBuf) {
    memcpy(inst->AltitudeBuf, alt_src, alt_bytes);
    inst->AltitudeBuf[alt_bytes / sizeof(WCHAR)] = 0;
    inst->Altitude.Buffer = inst->AltitudeBuf;
    inst->Altitude.Length = alt_bytes;
    inst->Altitude.MaximumLength = (USHORT)(alt_bytes + sizeof(WCHAR));
  }
}

static void flt_insert_volume_instance_sorted(PFLT_VOLUME volume,
                                              PFLT_INSTANCE inst)
{
  for (PLIST_ENTRY e = volume->Instances.Flink; e != &volume->Instances;
       e = e->Flink) {
    PFLT_INSTANCE other = CONTAINING_RECORD(e, FLT_INSTANCE, VolumeLinks);
    if (flt_compare_altitudes(&inst->Altitude, &other->Altitude) > 0) {
      inst->VolumeLinks.Flink = e;
      inst->VolumeLinks.Blink = e->Blink;
      e->Blink->Flink = &inst->VolumeLinks;
      e->Blink = &inst->VolumeLinks;
      return;
    }
  }
  InsertTailList(&volume->Instances, &inst->VolumeLinks);
}

static NTSTATUS flt_attach_instance_ex(PFLT_FILTER filter, PFLT_VOLUME volume,
                                       PCUNICODE_STRING altitude,
                                       PCUNICODE_STRING instance_name,
                                       ULONG setup_flags,
                                       BOOLEAN allow_duplicate,
                                       PFLT_INSTANCE *ret_instance)
{
  if (ret_instance)
    *ret_instance = nullptr;
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !volume ||
      volume->Hdr.Magic != FLT_MAGIC_VOLUME)
    return STATUS_INVALID_PARAMETER;

  ensure_flt_lock();
  ULONG ib = flt_inst_bucket(filter, volume);
  if (!allow_duplicate) {
    ExAcquireFastMutex(&g_lock);
    PLIST_ENTRY head = &g_instance_buckets[ib];
    for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
      PFLT_INSTANCE inst = CONTAINING_RECORD(e, FLT_INSTANCE, HashLinks);
      if (inst->Filter == filter && inst->Volume == volume) {
        if (inst->Detached) {
          ExReleaseFastMutex(&g_lock);
          return STATUS_FLT_DO_NOT_ATTACH;
        }
        if (ret_instance) {
          FltObjectReference(inst);
          *ret_instance = inst;
        }
        ExReleaseFastMutex(&g_lock);
        return STATUS_SUCCESS;
      }
    }
    ExReleaseFastMutex(&g_lock);
  }
  else {
    ExAcquireFastMutex(&g_lock);
    for (PLIST_ENTRY e = filter->Instances.Flink; e != &filter->Instances;
         e = e->Flink) {
      PFLT_INSTANCE inst = CONTAINING_RECORD(e, FLT_INSTANCE, FilterLinks);
      if (inst->Volume != volume || inst->Detached)
        continue;
      if (instance_name && instance_name->Length && inst->InstanceName.Length &&
          RtlEqualUnicodeString(&inst->InstanceName, instance_name, TRUE)) {
        ExReleaseFastMutex(&g_lock);
        return STATUS_FLT_INSTANCE_NAME_COLLISION;
      }
      if (altitude && altitude->Length && inst->Altitude.Length &&
          RtlEqualUnicodeString(&inst->Altitude, altitude, TRUE)) {
        ExReleaseFastMutex(&g_lock);
        return STATUS_FLT_INSTANCE_ALTITUDE_COLLISION;
      }
    }
    ExReleaseFastMutex(&g_lock);
  }

  PFLT_INSTANCE inst =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*inst), FLT_TAG);
  if (!inst)
    return STATUS_INSUFFICIENT_RESOURCES;
  memset(inst, 0, sizeof(*inst));
  inst->Hdr.Magic = FLT_MAGIC_INSTANCE;
  inst->Hdr.Refs = 2;
  inst->Filter = filter;
  inst->Volume = volume;
  flt_init_instance_strings(inst, filter, altitude, instance_name);

  NTSTATUS setup_st = STATUS_SUCCESS;
  if (filter->InstanceSetupCallback) {
    FLT_RELATED_OBJECTS related = {
      .Size = sizeof(related),
      .Filter = filter,
      .Volume = volume,
      .Instance = inst,
    };
    ULONG dev_type = volume->DeviceObject ? volume->DeviceObject->DeviceType
                                          : FILE_DEVICE_DISK_FILE_SYSTEM;
    ULONG fs_type = volume->FsType ? volume->FsType : FLT_FSTYPE_NTFS;
    setup_st = filter->InstanceSetupCallback(&related, setup_flags, dev_type,
                                             fs_type);
    if (!NT_SUCCESS(setup_st))
      inst->Detached = TRUE;
  }

  ExAcquireFastMutex(&g_lock);
  if (!allow_duplicate) {
    for (PLIST_ENTRY e = filter->Instances.Flink; e != &filter->Instances;
         e = e->Flink) {
      PFLT_INSTANCE existing = CONTAINING_RECORD(e, FLT_INSTANCE, FilterLinks);
      if (existing->Volume == volume) {
        PFLT_INSTANCE out = existing->Detached ? nullptr : existing;
        if (out && ret_instance) {
          FltObjectReference(out);
          *ret_instance = out;
        }
        ExReleaseFastMutex(&g_lock);
        if (inst->InstanceNameBuf)
          ExFreePool(inst->InstanceNameBuf);
        if (inst->AltitudeBuf)
          ExFreePool(inst->AltitudeBuf);
        inst->Hdr.Magic = 0;
        ExFreePool(inst);
        return out ? STATUS_SUCCESS : STATUS_FLT_DO_NOT_ATTACH;
      }
    }
  }
  if (!inst->Detached) {
    InsertTailList(&filter->Instances, &inst->FilterLinks);
    flt_insert_volume_instance_sorted(volume, inst);
    InsertTailList(&g_instance_buckets[ib], &inst->HashLinks);
    inst->InHash = TRUE;
    ExReleaseFastMutex(&g_lock);
    if (ret_instance)
      *ret_instance = inst;
    else
      FltObjectDereference(inst);
    return STATUS_SUCCESS;
  }
  if (!allow_duplicate) {
    InsertTailList(&filter->Instances, &inst->FilterLinks);
    flt_insert_volume_instance_sorted(volume, inst);
    InsertTailList(&g_instance_buckets[ib], &inst->HashLinks);
    inst->InHash = TRUE;
  }
  ExReleaseFastMutex(&g_lock);
  FltObjectDereference(inst);
  if (allow_duplicate)
    FltObjectDereference(inst);
  return setup_st;
}

static PFLT_INSTANCE flt_find_or_attach_instance(PFLT_FILTER filter,
                                                 PFLT_VOLUME volume)
{
  PFLT_INSTANCE inst = nullptr;
  if (filter->DefaultInstanceFlags &
      INSTANCE_FLAG_DISABLE_AUTOMATIC_ATTACHMENT) {
    PLIST_ENTRY head = &g_instance_buckets[flt_inst_bucket(filter, volume)];
    ExAcquireFastMutex(&g_lock);
    for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
      PFLT_INSTANCE at = CONTAINING_RECORD(e, FLT_INSTANCE, HashLinks);
      if (at->Filter == filter && at->Volume == volume && !at->Detached) {
        FltObjectReference(at);
        inst = at;
        break;
      }
    }
    ExReleaseFastMutex(&g_lock);
    return inst;
  }
  if (!NT_SUCCESS(flt_attach_instance_ex(filter, volume, nullptr, nullptr, 1u,
                                         FALSE, &inst)))
    return nullptr;
  return inst;
}

static inline const FLT_OPERATION_REGISTRATION *flt_find_op(
  PFLT_FILTER filter,
  UCHAR major
)
{
  UCHAR idx = filter->OpMap[major];
  return idx != 0xFFu ? &filter->Operations[idx] : nullptr;
}

static PCUNICODE_STRING flt_effective_altitude(PFLT_FILTER f, PFLT_VOLUME vol)
{
  if (vol) {
    for (PLIST_ENTRY e = f->Instances.Flink; e != &f->Instances; e = e->Flink) {
      PFLT_INSTANCE inst = CONTAINING_RECORD(e, FLT_INSTANCE, FilterLinks);
      if (inst->Volume == vol && !inst->Detached && inst->Altitude.Length) {
        return &inst->Altitude;
      }
    }
  }
  return &f->DefaultAltitude;
}

/* a request a filter makes: only the filters below its instance see it. */
typedef struct FLT_BELOW_IO {
  PFLT_INSTANCE Instance;
  KEVENT Done;
} FLT_BELOW_IO;

/* the dispatch knows such a request by this routine and its context. */
static NTSTATUS NTAPI flt_below_done(PDEVICE_OBJECT device, PIRP irp,
                                     PVOID context)
{
  (void)device;
  (void)irp;
  FLT_BELOW_IO *below = context;
  KeSetEvent(&below->Done, IO_NO_INCREMENT, FALSE);
  return STATUS_MORE_PROCESSING_REQUIRED_;
}

static ULONG flt_snapshot_filters(UCHAR major, PFLT_VOLUME vol,
                                  PFLT_INSTANCE below, PFLT_FILTER *out,
                                  ULONG cap)
{
  ULONG n = 0;
  UNICODE_STRING alts[32];
  if (cap > RTL_NUMBER_OF(alts)) {
    cap = RTL_NUMBER_OF(alts);
  }
  ExAcquireFastMutex(&g_lock);
  PCUNICODE_STRING limit = nullptr;
  if (below)
    limit = below->Altitude.Length ? &below->Altitude
                                   : &below->Filter->DefaultAltitude;
  for (PLIST_ENTRY e = g_filters.Flink; e != &g_filters && n < cap;
       e = e->Flink) {
    PFLT_FILTER f = CONTAINING_RECORD(e, FLT_FILTER, Links);
    if (!f->Filtering)
      continue;
    if (!flt_find_op(f, major))
      continue;
    PCUNICODE_STRING alt = flt_effective_altitude(f, vol);
    if (limit && flt_compare_altitudes(alt, limit) >= 0)
      continue;
    FltObjectReference(f);
    ULONG pos = n;
    while (pos > 0 && flt_compare_altitudes(alt, &alts[pos - 1]) > 0) {
      out[pos] = out[pos - 1];
      alts[pos] = alts[pos - 1];
      pos--;
    }
    out[pos] = f;
    alts[pos] = *alt;
    n++;
  }
  ExReleaseFastMutex(&g_lock);
  return n;
}

static void flt_fill_irp_params(UCHAR major, PDEVICE_OBJECT device,
                                PIO_STACK_LOCATION stack, PIRP irp,
                                FLT_IO_PARAMETER_BLOCK *iopb,
                                PULONG data_flags)
{
  UCHAR *p = iopb->Parameters;
  if (major == IRP_MJ_CREATE) {
    *(PIO_SECURITY_CONTEXT *)(p + 0x00) =
      stack->Parameters.Create.SecurityContext;
    *(ULONG *)(p + 0x08) = stack->Parameters.Create.Options;
    *(USHORT *)(p + 0x10) = stack->Parameters.Create.FileAttributes;
    *(USHORT *)(p + 0x12) = stack->Parameters.Create.ShareAccess;
    *(ULONG *)(p + 0x18) = stack->Parameters.Create.EaLength;
    *(PVOID *)(p + 0x20) = irp->AssociatedIrp.SystemBuffer;
    *(LARGE_INTEGER *)(p + 0x28) = irp->Overlay.AllocationSize;
  }
  else if (major == IRP_MJ_QUERY_INFORMATION) {
    *(ULONG *)(p + 0x00) = stack->Parameters.QueryFile.Length;
    *(FILE_INFORMATION_CLASS *)(p + 0x08) =
        stack->Parameters.QueryFile.FileInformationClass;
    *(PVOID *)(p + 0x10) = irp->AssociatedIrp.SystemBuffer;
    if (irp->AssociatedIrp.SystemBuffer) {
      *data_flags |= FLTFL_CALLBACK_DATA_SYSTEM_BUFFER;
    }
  }
  else if (major == IRP_MJ_SET_INFORMATION) {
    *(ULONG *)(p + 0x00) = stack->Parameters.SetFile.Length;
    *(FILE_INFORMATION_CLASS *)(p + 0x08) =
        stack->Parameters.SetFile.FileInformationClass;
    *(PFILE_OBJECT *)(p + 0x10) = stack->Parameters.SetFile.FileObject;
    *(UCHAR *)(p + 0x18) = stack->Parameters.SetFile.ReplaceIfExists;
    *(PVOID *)(p + 0x20) = irp->AssociatedIrp.SystemBuffer
                               ? irp->AssociatedIrp.SystemBuffer
                               : irp->UserBuffer;
    if (irp->AssociatedIrp.SystemBuffer) {
      *data_flags |= FLTFL_CALLBACK_DATA_SYSTEM_BUFFER;
    }
  }
  else if (major == IRP_MJ_READ || major == IRP_MJ_WRITE) {
    *(ULONG *)(p + 0x00) = stack->Parameters.Read.Length;
    *(ULONG *)(p + 0x08) = stack->Parameters.Read.Key;
    *(LARGE_INTEGER *)(p + 0x10) = stack->Parameters.Read.ByteOffset;
    BOOLEAN buffered =
      ((irp->Flags & IRP_BUFFERED_IO) != 0) ||
      (device && (device->Flags & DO_BUFFERED_IO) != 0) ||
      (!irp->UserBuffer && irp->AssociatedIrp.SystemBuffer != nullptr);
    PVOID buf = buffered ? irp->AssociatedIrp.SystemBuffer : irp->UserBuffer;
    *(PVOID *)(p + 0x18) = buf;
    *(PMDL *)(p + 0x20) = irp->MdlAddress;
    if (buffered && buf) {
      *data_flags |= FLTFL_CALLBACK_DATA_SYSTEM_BUFFER;
    }
  }
  else if (major == IRP_MJ_QUERY_VOLUME_INFORMATION) {
    *(ULONG *)(p + 0x00) = stack->Parameters.QueryVolume.Length;
    *(FS_INFORMATION_CLASS *)(p + 0x08) =
        stack->Parameters.QueryVolume.FsInformationClass;
    *(PVOID *)(p + 0x10) = irp->AssociatedIrp.SystemBuffer;
    if (irp->AssociatedIrp.SystemBuffer) {
      *data_flags |= FLTFL_CALLBACK_DATA_SYSTEM_BUFFER;
    }
  }
  else if (major == IRP_MJ_DIRECTORY_CONTROL &&
           stack->MinorFunction == IRP_MN_QUERY_DIRECTORY) {
    *(ULONG *)(p + 0x00) = stack->Parameters.QueryDirectory.Length;
    *(PUNICODE_STRING *)(p + 0x08) = stack->Parameters.QueryDirectory.FileName;
    *(FILE_INFORMATION_CLASS *)(p + 0x10) =
        stack->Parameters.QueryDirectory.FileInformationClass;
    *(ULONG *)(p + 0x18) = stack->Parameters.QueryDirectory.FileIndex;
    *(PVOID *)(p + 0x20) = irp->UserBuffer;
    *(PMDL *)(p + 0x28) = irp->MdlAddress;
  }
  else if (major == IRP_MJ_FILE_SYSTEM_CONTROL ||
           major == IRP_MJ_DEVICE_CONTROL ||
           major == IRP_MJ_INTERNAL_DEVICE_CONTROL) {
    ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
    ULONG method = code & 3u;
    *(ULONG *)(p + 0x00) = stack->Parameters.DeviceIoControl.OutputBufferLength;
    *(ULONG *)(p + 0x08) = stack->Parameters.DeviceIoControl.InputBufferLength;
    *(ULONG *)(p + 0x10) = code;
    if (method == METHOD_BUFFERED) {
      *(PVOID *)(p + 0x18) = irp->AssociatedIrp.SystemBuffer;
      if (irp->AssociatedIrp.SystemBuffer) {
        *data_flags |= FLTFL_CALLBACK_DATA_SYSTEM_BUFFER;
      }
    }
    else if (method == METHOD_NEITHER) {
      *(PVOID *)(p + 0x18) = stack->Parameters.DeviceIoControl.Type3InputBuffer;
      *(PVOID *)(p + 0x20) = irp->UserBuffer;
      *(PMDL *)(p + 0x28) = irp->MdlAddress;
    }
    else {
      *(PVOID *)(p + 0x18) = irp->AssociatedIrp.SystemBuffer;
      *(PVOID *)(p + 0x20) = irp->UserBuffer;
      *(PMDL *)(p + 0x28) = irp->MdlAddress;
    }
  }
  else if (major == IRP_MJ_LOCK_CONTROL) {
    *(PLARGE_INTEGER *)(p + 0x00) =
      (PLARGE_INTEGER)stack->Parameters.Others.Argument1;
    *(ULONG *)(p + 0x08) = (ULONG)(ULONG_PTR)stack->Parameters.Others.Argument2;
    *(LARGE_INTEGER *)(p + 0x10) =
        *(const LARGE_INTEGER *)((const UCHAR *)&stack->Parameters + 0x10);
    *(PEPROCESS *)(p + 0x18) =
        irp->Tail.Overlay.Thread ? IoThreadToProcess(irp->Tail.Overlay.Thread)
                                 : PsGetCurrentProcess();
    *(BOOLEAN *)(p + 0x20) = (stack->Flags & 0x01u) != 0;
    *(BOOLEAN *)(p + 0x21) = (stack->Flags & 0x02u) != 0;
  }
  else if (major == IRP_MJ_QUERY_SECURITY) {
    *(ULONG *)(p + 0x00) = (ULONG)(ULONG_PTR)stack->Parameters.Others.Argument1;
    *(ULONG *)(p + 0x08) = (ULONG)(ULONG_PTR)stack->Parameters.Others.Argument2;
    *(PVOID *)(p + 0x10) = irp->UserBuffer;
    *(PMDL *)(p + 0x18) = irp->MdlAddress;
  }
  else if (major == IRP_MJ_SET_SECURITY) {
    *(ULONG *)(p + 0x00) = (ULONG)(ULONG_PTR)stack->Parameters.Others.Argument1;
    *(PVOID *)(p + 0x08) = stack->Parameters.Others.Argument2;
  }
}

static void flt_sync_dirty_to_irp(UCHAR major, PDEVICE_OBJECT device,
                                  PIO_STACK_LOCATION stack, PIRP irp,
                                  FLT_CALLBACK_DATA *data)
{
  FLT_IO_PARAMETER_BLOCK *iopb = data->Iopb;
  UCHAR *p = iopb->Parameters;
  irp->Flags = iopb->IrpFlags;
  stack->MinorFunction = iopb->MinorFunction;
  stack->Flags = iopb->OperationFlags;
  stack->FileObject = iopb->TargetFileObject;
  irp->IoStatus = data->IoStatus;

  if (major == IRP_MJ_CREATE) {
    stack->Parameters.Create.SecurityContext = *(PIO_SECURITY_CONTEXT *)(p + 0x00);
    stack->Parameters.Create.Options = *(ULONG *)(p + 0x08);
    stack->Parameters.Create.FileAttributes = *(USHORT *)(p + 0x10);
    stack->Parameters.Create.ShareAccess = *(USHORT *)(p + 0x12);
    stack->Parameters.Create.EaLength = *(ULONG *)(p + 0x18);
    irp->AssociatedIrp.SystemBuffer = *(PVOID *)(p + 0x20);
    irp->Overlay.AllocationSize = *(LARGE_INTEGER *)(p + 0x28);
  }
  else if (major == IRP_MJ_QUERY_INFORMATION) {
    stack->Parameters.QueryFile.Length = *(ULONG *)(p + 0x00);
    stack->Parameters.QueryFile.FileInformationClass =
      *(FILE_INFORMATION_CLASS *)(p + 0x08);
    irp->AssociatedIrp.SystemBuffer = *(PVOID *)(p + 0x10);
  }
  else if (major == IRP_MJ_SET_INFORMATION) {
    stack->Parameters.SetFile.Length = *(ULONG *)(p + 0x00);
    stack->Parameters.SetFile.FileInformationClass =
      *(FILE_INFORMATION_CLASS *)(p + 0x08);
    stack->Parameters.SetFile.FileObject = *(PFILE_OBJECT *)(p + 0x10);
    stack->Parameters.SetFile.ReplaceIfExists = *(UCHAR *)(p + 0x18);
    if (irp->AssociatedIrp.SystemBuffer ||
        (data->Flags & FLTFL_CALLBACK_DATA_SYSTEM_BUFFER)) {
      irp->AssociatedIrp.SystemBuffer = *(PVOID *)(p + 0x20);
    }
    else {
      irp->UserBuffer = *(PVOID *)(p + 0x20);
    }
  }
  else if (major == IRP_MJ_READ || major == IRP_MJ_WRITE) {
    stack->Parameters.Read.Length = *(ULONG *)(p + 0x00);
    stack->Parameters.Read.Key = *(ULONG *)(p + 0x08);
    stack->Parameters.Read.ByteOffset = *(LARGE_INTEGER *)(p + 0x10);
    BOOLEAN buffered =
      ((data->Flags & FLTFL_CALLBACK_DATA_SYSTEM_BUFFER) != 0) ||
      ((irp->Flags & IRP_BUFFERED_IO) != 0) ||
      (device && (device->Flags & DO_BUFFERED_IO) != 0);
    if (buffered) {
      irp->AssociatedIrp.SystemBuffer = *(PVOID *)(p + 0x18);
    }
    else {
      irp->UserBuffer = *(PVOID *)(p + 0x18);
    }
    irp->MdlAddress = *(PMDL *)(p + 0x20);
  }
  else if (major == IRP_MJ_QUERY_VOLUME_INFORMATION) {
    stack->Parameters.QueryVolume.Length = *(ULONG *)(p + 0x00);
    stack->Parameters.QueryVolume.FsInformationClass =
      *(FS_INFORMATION_CLASS *)(p + 0x08);
    irp->AssociatedIrp.SystemBuffer = *(PVOID *)(p + 0x10);
  }
  else if (major == IRP_MJ_DIRECTORY_CONTROL &&
           stack->MinorFunction == IRP_MN_QUERY_DIRECTORY) {
    stack->Parameters.QueryDirectory.Length = *(ULONG *)(p + 0x00);
    stack->Parameters.QueryDirectory.FileName = *(PUNICODE_STRING *)(p + 0x08);
    stack->Parameters.QueryDirectory.FileInformationClass =
      *(FILE_INFORMATION_CLASS *)(p + 0x10);
    stack->Parameters.QueryDirectory.FileIndex = *(ULONG *)(p + 0x18);
    irp->UserBuffer = *(PVOID *)(p + 0x20);
    irp->MdlAddress = *(PMDL *)(p + 0x28);
  }
  else if (major == IRP_MJ_FILE_SYSTEM_CONTROL ||
           major == IRP_MJ_DEVICE_CONTROL ||
           major == IRP_MJ_INTERNAL_DEVICE_CONTROL) {
    ULONG code = *(ULONG *)(p + 0x10);
    ULONG method = code & 3u;
    stack->Parameters.DeviceIoControl.OutputBufferLength = *(ULONG *)(p + 0x00);
    stack->Parameters.DeviceIoControl.InputBufferLength = *(ULONG *)(p + 0x08);
    stack->Parameters.DeviceIoControl.IoControlCode = code;
    if (method == METHOD_BUFFERED) {
      irp->AssociatedIrp.SystemBuffer = *(PVOID *)(p + 0x18);
    }
    else if (method == METHOD_NEITHER) {
      stack->Parameters.DeviceIoControl.Type3InputBuffer = *(PVOID *)(p + 0x18);
      irp->UserBuffer = *(PVOID *)(p + 0x20);
      irp->MdlAddress = *(PMDL *)(p + 0x28);
    }
    else {
      irp->AssociatedIrp.SystemBuffer = *(PVOID *)(p + 0x18);
      irp->UserBuffer = *(PVOID *)(p + 0x20);
      irp->MdlAddress = *(PMDL *)(p + 0x28);
    }
  }
  else if (major == IRP_MJ_QUERY_SECURITY) {
    stack->Parameters.Others.Argument1 =
      (PVOID)(ULONG_PTR)(*(ULONG *)(p + 0x00));
    stack->Parameters.Others.Argument2 =
      (PVOID)(ULONG_PTR)(*(ULONG *)(p + 0x08));
    irp->UserBuffer = *(PVOID *)(p + 0x10);
    irp->MdlAddress = *(PMDL *)(p + 0x18);
  }
  else if (major == IRP_MJ_SET_SECURITY) {
    stack->Parameters.Others.Argument1 =
      (PVOID)(ULONG_PTR)(*(ULONG *)(p + 0x00));
    stack->Parameters.Others.Argument2 = *(PVOID *)(p + 0x08);
  }
}

/* sends a read, a write or a query below the instance it is for. */
static NTSTATUS flt_send_below(PFLT_CALLBACK_DATA data)
{
  FLT_IO_PARAMETER_BLOCK *iopb = data->Iopb;
  PFILE_OBJECT file = iopb->TargetFileObject;
  BOOLEAN transfer = iopb->MajorFunction != IRP_MJ_QUERY_INFORMATION;
  PVOID buffer = *(PVOID *)(iopb->Parameters + (transfer ? 0x18 : 0x10));
  PMDL mdl = transfer ? *(PMDL *)(iopb->Parameters + 0x20) : nullptr;
  PDEVICE_OBJECT device = file ? IoGetBaseFileSystemDeviceObject(file)
                               : nullptr;
  memset(&data->IoStatus, 0, sizeof(data->IoStatus));
  data->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
  if (!device)
    return data->IoStatus.Status;

  /* the file system takes a buffer, not an mdl. */
  data->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
  if (!buffer && mdl) {
    buffer = flt_mdl_va(mdl);
    if (!buffer)
      return data->IoStatus.Status;
  }
  PIRP irp = IoAllocateIrp(device->StackSize, FALSE);
  if (!irp)
    return data->IoStatus.Status;

  FLT_BELOW_IO below = {.Instance = iopb->TargetInstance};
  KeInitializeEvent(&below.Done, NotificationEvent, FALSE);
  data->IoStatus.Status = STATUS_SUCCESS;
  PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
  stack->MajorFunction = iopb->MajorFunction;
  flt_sync_dirty_to_irp(iopb->MajorFunction, device, stack, irp, data);
  irp->Flags |= IRP_SYNCHRONOUS_API;
  irp->UserBuffer = buffer;
  irp->RequestorMode = data->RequestorMode;
  irp->Tail.Overlay.Thread = PsGetCurrentThread();
  irp->Tail.Overlay.OriginalFileObject = file;
  IoSetCompletionRoutine(irp, flt_below_done, &below, TRUE, TRUE, TRUE);
  if (IofCallDriver(device, irp) == STATUS_PENDING)
    KeWaitForSingleObject(&below.Done, Executive, KernelMode, FALSE, nullptr);
  data->IoStatus = irp->IoStatus;
  irp->MdlAddress = nullptr;
  IoFreeIrp(irp);

  LONGLONG offset = *(LONGLONG *)(iopb->Parameters + 0x10);
  if (transfer && offset >= 0 && NT_SUCCESS(data->IoStatus.Status) &&
      !(iopb->IrpFlags & IRP_PAGING_IO) && (file->Flags & FO_SYNCHRONOUS_IO))
    file->CurrentByteOffset.QuadPart =
        offset + (LONGLONG)data->IoStatus.Information;
  return data->IoStatus.Status;
}

static void NTAPI flt_post_irp(PDEVICE_OBJECT device, PIRP irp, PVOID post_ctx);

static NTSTATUS NTAPI flt_pre_irp(PDEVICE_OBJECT device, PIRP irp,
                                  PVOID *post_ctx, BOOLEAN *complete)
{
  *post_ctx = nullptr;
  *complete = FALSE;
  if (!__atomic_load_n(&g_active_filters, __ATOMIC_ACQUIRE) || !device || !irp)
    return STATUS_SUCCESS;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  if (!stack || !stack->FileObject)
    return STATUS_SUCCESS;
  UCHAR major = stack->MajorFunction;
  if (!__atomic_load_n(&g_active_op_counts[major], __ATOMIC_ACQUIRE))
    return STATUS_SUCCESS;
  const FLT_BELOW_IO *below =
      stack->CompletionRoutine == flt_below_done ? stack->Context : nullptr;
  if (below && !below->Instance)
    return STATUS_SUCCESS;
  PFLT_VOLUME vol = flt_find_or_create_volume(device);
  if (!vol)
    return STATUS_SUCCESS;

  PFLT_FILTER list[16];
  ULONG count = flt_snapshot_filters(major, vol, below ? below->Instance
                                                       : nullptr,
                                     list, RTL_NUMBER_OF(list));
  if (!count) {
    FltObjectDereference(vol);
    return STATUS_SUCCESS;
  }

  PETHREAD cur_thread = PsGetCurrentThread();
  FLT_POST_LIST *post_list = nullptr;
  NTSTATUS result = STATUS_SUCCESS;

  for (ULONG i = 0; i < count; i++) {
    PFLT_FILTER f = list[i];
    const FLT_OPERATION_REGISTRATION *op = flt_find_op(f, major);
    if (!op || (!op->PreOperation && !op->PostOperation))
      continue;
    LONG slot = flt_enter_filter(cur_thread, f);
    if (slot < 0)
      continue;
    PFLT_INSTANCE inst = flt_find_or_attach_instance(f, vol);
    if (!inst) {
      flt_leave_filter(slot);
      continue;
    }

    FLT_CBD_WRAPPER w;
    flt_cbd_init_wrapper(&w, irp);
    w.InlineIopb.IrpFlags = irp->Flags;
    w.InlineIopb.MajorFunction = major;
    w.InlineIopb.MinorFunction = stack->MinorFunction;
    w.InlineIopb.OperationFlags = stack->Flags;
    w.InlineIopb.TargetFileObject = stack->FileObject;
    w.InlineIopb.TargetInstance = inst;

    w.Data.Flags = FLTFL_CALLBACK_DATA_IRP_OPERATION;
    if (below)
      w.Data.Flags |= FLTFL_CALLBACK_DATA_GENERATED_IO;
    w.Data.Thread = cur_thread;
    w.Data.IoStatus = irp->IoStatus;
    w.Data.RequestorMode = irp->RequestorMode;
    flt_fill_irp_params(
      major, device, stack, irp, &w.InlineIopb, &w.Data.Flags);

    FLT_RELATED_OBJECTS related = {
      .Size = sizeof(related),
      .Filter = f,
      .Volume = vol,
      .Instance = inst,
      .FileObject = stack->FileObject,
    };

    PVOID comp_ctx = nullptr;
    ULONG action = FLT_PREOP_SUCCESS_NO_CALLBACK;
    if (op->PreOperation)
      action = op->PreOperation(&w.Data, &related, &comp_ctx);
    else if (op->PostOperation)
      action = FLT_PREOP_SUCCESS_WITH_CALLBACK;

    flt_leave_filter(slot);

    if (action == FLT_PREOP_PENDING) {
      KeWaitForSingleObject(&w.PendingEvent, Executive, KernelMode, FALSE,
                            nullptr);
      action = w.PendingStatus;
      comp_ctx = w.PendingContext;
    }

    if (FltIsCallbackDataDirty(&w.Data)) {
      flt_sync_dirty_to_irp(major, device, stack, irp, &w.Data);
      FltClearCallbackDataDirty(&w.Data);
    }

    if (action == FLT_PREOP_COMPLETE) {
      irp->IoStatus = w.Data.IoStatus;
      result = w.Data.IoStatus.Status;
      *complete = TRUE;
      FltObjectDereference(inst);
      break;
    }
    if ((action == FLT_PREOP_SUCCESS_WITH_CALLBACK ||
         action == FLT_PREOP_SYNCHRONIZE) &&
        op->PostOperation) {
      if (!post_list) {
        post_list = flt_alloc_post_list();
      }
      if (post_list && post_list->Count < RTL_NUMBER_OF(post_list->Entries)) {
        FLT_POST_ENTRY *pe = &post_list->Entries[post_list->Count++];
        FltObjectReference(f);
        FltObjectReference(vol);
        pe->Filter = f;
        pe->Volume = vol;
        pe->Instance = inst;
        pe->PostOp = op->PostOperation;
        pe->CompletionContext = comp_ctx;
        flt_cbd_init_wrapper(&pe->Wrapper, irp);
        pe->Wrapper.InlineIopb = w.InlineIopb;
        pe->Wrapper.Data = w.Data;
        pe->Wrapper.Data.Iopb = &pe->Wrapper.InlineIopb;
        pe->Wrapper.EcpList = w.EcpList;
        pe->Wrapper.HasActivityId = w.HasActivityId;
        pe->Wrapper.ActivityId = w.ActivityId;
        pe->Wrapper.HasIoPriority = w.HasIoPriority;
        pe->Wrapper.IoPriority = w.IoPriority;
        pe->Wrapper.HasZeroingOffset = w.HasZeroingOffset;
        pe->Wrapper.ZeroingOffset = w.ZeroingOffset;
        continue;
      }
    }
    FltObjectDereference(inst);
  }

  for (ULONG i = 0; i < count; i++)
    FltObjectDereference(list[i]);
  FltObjectDereference(vol);

  if (*complete && post_list) {
    flt_post_irp(device, irp, post_list);
    result = irp->IoStatus.Status;
    post_list = nullptr;
  }
  *post_ctx = post_list;
  return result;
}

static void NTAPI flt_post_irp(PDEVICE_OBJECT device, PIRP irp, PVOID post_ctx)
{
  (void)device;
  FLT_POST_LIST *post_list = post_ctx;
  if (!post_list)
    return;
  PETHREAD cur_thread = PsGetCurrentThread();
  for (ULONG i = post_list->Count; i > 0; i--) {
    FLT_POST_ENTRY *pe = &post_list->Entries[i - 1];
    pe->Wrapper.Irp = irp;
    pe->Wrapper.Data.Flags |= FLTFL_CALLBACK_DATA_POST_OPERATION;
    pe->Wrapper.Data.IoStatus = irp->IoStatus;
    pe->Wrapper.Data.Iopb = &pe->Wrapper.InlineIopb;
    KeClearEvent(&pe->Wrapper.PendingEvent);
    FLT_RELATED_OBJECTS related = {
      .Size = sizeof(related),
      .Filter = pe->Filter,
      .Volume = pe->Volume,
      .Instance = pe->Instance,
      .FileObject = pe->Wrapper.InlineIopb.TargetFileObject,
    };
    LONG slot = flt_enter_filter(cur_thread, pe->Filter);
    if (slot >= 0) {
      ULONG post_st = pe->PostOp(&pe->Wrapper.Data, &related,
                                 pe->CompletionContext, 0);
      flt_leave_filter(slot);
      if (post_st == FLT_POSTOP_MORE_PROCESSING_REQUIRED) {
        KeWaitForSingleObject(&pe->Wrapper.PendingEvent, Executive, KernelMode,
                              FALSE, nullptr);
      }
      irp->IoStatus = pe->Wrapper.Data.IoStatus;
    }
    FltObjectDereference(pe->Instance);
    FltObjectDereference(pe->Volume);
    FltObjectDereference(pe->Filter);
  }
  flt_free_post_list(post_list);
}

static NTSTATUS NTAPI flt_pre_section_sync(PFILE_OBJECT file, ULONG sync_type,
                                           ULONG protect, ULONG alloc_attrs,
                                           PVOID *post_ctx, BOOLEAN *complete)
{
  *post_ctx = nullptr;
  *complete = FALSE;
  if (!__atomic_load_n(
        &g_active_op_counts[IRP_MJ_ACQUIRE_FOR_SECTION_SYNCHRONIZATION],
        __ATOMIC_ACQUIRE
      ) || !file)
    return STATUS_SUCCESS;
  PDEVICE_OBJECT dev = file->Vpb && file->Vpb->DeviceObject
                           ? file->Vpb->DeviceObject
                           : file->DeviceObject;
  if (!dev)
    return STATUS_SUCCESS;

  PFLT_VOLUME vol = flt_find_or_create_volume(dev);
  if (!vol)
    return STATUS_SUCCESS;

  PFLT_FILTER list[16];
  ULONG count = flt_snapshot_filters(IRP_MJ_ACQUIRE_FOR_SECTION_SYNCHRONIZATION,
                                     vol, nullptr, list, RTL_NUMBER_OF(list));
  if (!count) {
    FltObjectDereference(vol);
    return STATUS_SUCCESS;
  }

  PETHREAD cur_thread = PsGetCurrentThread();
  FLT_POST_LIST *post_list = nullptr;
  NTSTATUS result = STATUS_SUCCESS;

  for (ULONG i = 0; i < count; i++) {
    PFLT_FILTER f = list[i];
    const FLT_OPERATION_REGISTRATION *op =
        flt_find_op(f, IRP_MJ_ACQUIRE_FOR_SECTION_SYNCHRONIZATION);
    if (!op || (!op->PreOperation && !op->PostOperation))
      continue;
    LONG slot = flt_enter_filter(cur_thread, f);
    if (slot < 0)
      continue;
    PFLT_INSTANCE inst = flt_find_or_attach_instance(f, vol);
    if (!inst) {
      flt_leave_filter(slot);
      continue;
    }

    FS_FILTER_SECTION_SYNC_OUTPUT sync_out = {
      .StructureSize = sizeof(sync_out),
    };
    FLT_CBD_WRAPPER w;
    flt_cbd_init_wrapper(&w, nullptr);
    w.InlineIopb.MajorFunction = IRP_MJ_ACQUIRE_FOR_SECTION_SYNCHRONIZATION;
    w.InlineIopb.TargetFileObject = file;
    w.InlineIopb.TargetInstance = inst;
    *(ULONG *)(w.InlineIopb.Parameters + 0x00) = sync_type;
    *(ULONG *)(w.InlineIopb.Parameters + 0x04) = protect;
    *(FS_FILTER_SECTION_SYNC_OUTPUT **)(w.InlineIopb.Parameters + 0x08) =
        &sync_out;
    *(ULONG *)(w.InlineIopb.Parameters + 0x10) = 0;
    *(ULONG *)(w.InlineIopb.Parameters + 0x14) = alloc_attrs;

    w.Data.Flags = FLTFL_CALLBACK_DATA_FS_FILTER_OPERATION;
    w.Data.Thread = cur_thread;
    w.Data.IoStatus.Status = STATUS_SUCCESS;
    w.Data.RequestorMode = KeGetPreviousMode();

    FLT_RELATED_OBJECTS related = {
      .Size = sizeof(related),
      .Filter = f,
      .Volume = vol,
      .Instance = inst,
      .FileObject = file,
    };

    PVOID comp_ctx = nullptr;
    ULONG action = FLT_PREOP_SUCCESS_NO_CALLBACK;
    if (op->PreOperation)
      action = op->PreOperation(&w.Data, &related, &comp_ctx);
    else if (op->PostOperation)
      action = FLT_PREOP_SUCCESS_WITH_CALLBACK;

    flt_leave_filter(slot);

    if (action == FLT_PREOP_PENDING) {
      KeWaitForSingleObject(&w.PendingEvent, Executive, KernelMode, FALSE,
                            nullptr);
      action = w.PendingStatus;
      comp_ctx = w.PendingContext;
    }

    if (action == FLT_PREOP_COMPLETE) {
      result = w.Data.IoStatus.Status;
      *complete = TRUE;
      FltObjectDereference(inst);
      break;
    }
    if ((action == FLT_PREOP_SUCCESS_WITH_CALLBACK ||
         action == FLT_PREOP_SYNCHRONIZE) &&
        op->PostOperation) {
      if (!post_list) {
        post_list = flt_alloc_post_list();
      }
      if (post_list && post_list->Count < RTL_NUMBER_OF(post_list->Entries)) {
        FLT_POST_ENTRY *pe = &post_list->Entries[post_list->Count++];
        FltObjectReference(f);
        FltObjectReference(vol);
        pe->Filter = f;
        pe->Volume = vol;
        pe->Instance = inst;
        pe->PostOp = op->PostOperation;
        pe->CompletionContext = comp_ctx;
        flt_cbd_init_wrapper(&pe->Wrapper, nullptr);
        pe->Wrapper.InlineIopb = w.InlineIopb;
        pe->Wrapper.Data = w.Data;
        pe->Wrapper.Data.Iopb = &pe->Wrapper.InlineIopb;
        continue;
      }
    }
    FltObjectDereference(inst);
  }

  for (ULONG i = 0; i < count; i++)
    FltObjectDereference(list[i]);
  FltObjectDereference(vol);

  if (*complete && post_list) {
    for (ULONG i = post_list->Count; i > 0; i--) {
      FLT_POST_ENTRY *pe = &post_list->Entries[i - 1];
      FltObjectDereference(pe->Instance);
      FltObjectDereference(pe->Volume);
      FltObjectDereference(pe->Filter);
    }
    flt_free_post_list(post_list);
    post_list = nullptr;
  }
  *post_ctx = post_list;
  return result;
}

static void NTAPI flt_post_section_sync(PFILE_OBJECT file, NTSTATUS status,
                                        PVOID post_ctx)
{
  (void)file;
  FLT_POST_LIST *post_list = post_ctx;
  if (!post_list)
    return;
  PETHREAD cur_thread = PsGetCurrentThread();
  for (ULONG i = post_list->Count; i > 0; i--) {
    FLT_POST_ENTRY *pe = &post_list->Entries[i - 1];
    pe->Wrapper.Data.Flags |= FLTFL_CALLBACK_DATA_POST_OPERATION;
    pe->Wrapper.Data.IoStatus.Status = status;
    pe->Wrapper.Data.Iopb = &pe->Wrapper.InlineIopb;
    KeClearEvent(&pe->Wrapper.PendingEvent);
    FLT_RELATED_OBJECTS related = {
      .Size = sizeof(related),
      .Filter = pe->Filter,
      .Volume = pe->Volume,
      .Instance = pe->Instance,
      .FileObject = pe->Wrapper.InlineIopb.TargetFileObject,
    };
    LONG slot = flt_enter_filter(cur_thread, pe->Filter);
    if (slot >= 0) {
      ULONG post_st = pe->PostOp(&pe->Wrapper.Data, &related,
                                 pe->CompletionContext, 0);
      flt_leave_filter(slot);
      if (post_st == FLT_POSTOP_MORE_PROCESSING_REQUIRED) {
        KeWaitForSingleObject(&pe->Wrapper.PendingEvent, Executive, KernelMode,
                              FALSE, nullptr);
      }
    }
    FltObjectDereference(pe->Instance);
    FltObjectDereference(pe->Volume);
    FltObjectDereference(pe->Filter);
  }
  flt_free_post_list(post_list);
}

static void NTAPI flt_release_section_sync(PFILE_OBJECT file)
{
  if (!__atomic_load_n(&g_active_filters, __ATOMIC_ACQUIRE) || !file)
    return;
  PDEVICE_OBJECT dev = file->Vpb && file->Vpb->DeviceObject
                           ? file->Vpb->DeviceObject
                           : file->DeviceObject;
  if (!dev)
    return;
  PFLT_VOLUME vol = flt_find_or_create_volume(dev);
  if (!vol)
    return;
  PFLT_FILTER list[16];
  ULONG count = flt_snapshot_filters(
      IRP_MJ_RELEASE_FOR_SECTION_SYNCHRONIZATION, vol, nullptr, list,
      RTL_NUMBER_OF(list));
  if (!count) {
    FltObjectDereference(vol);
    return;
  }
  PETHREAD cur_thread = PsGetCurrentThread();
  for (ULONG i = 0; i < count; i++) {
    PFLT_FILTER f = list[i];
    const FLT_OPERATION_REGISTRATION *op =
        flt_find_op(f, IRP_MJ_RELEASE_FOR_SECTION_SYNCHRONIZATION);
    if (!op || (!op->PreOperation && !op->PostOperation))
      continue;
    LONG slot = flt_enter_filter(cur_thread, f);
    if (slot < 0)
      continue;
    PFLT_INSTANCE inst = flt_find_or_attach_instance(f, vol);
    if (!inst) {
      flt_leave_filter(slot);
      continue;
    }
    FLT_CBD_WRAPPER w;
    flt_cbd_init_wrapper(&w, nullptr);
    w.InlineIopb.MajorFunction = IRP_MJ_RELEASE_FOR_SECTION_SYNCHRONIZATION;
    w.InlineIopb.TargetFileObject = file;
    w.InlineIopb.TargetInstance = inst;
    w.Data.Flags = FLTFL_CALLBACK_DATA_FS_FILTER_OPERATION;
    w.Data.Thread = cur_thread;
    w.Data.IoStatus.Status = STATUS_SUCCESS;
    w.Data.RequestorMode = KeGetPreviousMode();
    FLT_RELATED_OBJECTS related = {
      .Size = sizeof(related),
      .Filter = f,
      .Volume = vol,
      .Instance = inst,
      .FileObject = file,
    };
    PVOID comp_ctx = nullptr;
    ULONG action = FLT_PREOP_SUCCESS_NO_CALLBACK;
    if (op->PreOperation)
      action = op->PreOperation(&w.Data, &related, &comp_ctx);
    else if (op->PostOperation)
      action = FLT_PREOP_SUCCESS_WITH_CALLBACK;
    if ((action == FLT_PREOP_SUCCESS_WITH_CALLBACK ||
         action == FLT_PREOP_SYNCHRONIZE) &&
        op->PostOperation) {
      w.Data.Flags |= FLTFL_CALLBACK_DATA_POST_OPERATION;
      w.Data.IoStatus.Status = STATUS_SUCCESS;
      op->PostOperation(&w.Data, &related, comp_ctx, 0);
    }
    flt_leave_filter(slot);
    FltObjectDereference(inst);
  }
  for (ULONG i = 0; i < count; i++)
    FltObjectDereference(list[i]);
  FltObjectDereference(vol);
}

static NTSTATUS NTAPI flt_supported_features(PDEVICE_OBJECT device,
                                             PULONG features)
{
  (void)device;
  if (features)
    *features = 0;
  return STATUS_SUCCESS;
}

typedef struct _MIME_FLTMGR_CALLS {
  ULONG64 Magic;
  PVOID Reserved1;
  NTSTATUS(NTAPI *GetSupportedFeatures)(PDEVICE_OBJECT device, PULONG features);
  NTSTATUS(NTAPI *PreIrp)(PDEVICE_OBJECT device, PIRP irp, PVOID *post_ctx,
                          BOOLEAN *complete);
  void(NTAPI *PostIrp)(PDEVICE_OBJECT device, PIRP irp, PVOID post_ctx);
  NTSTATUS(NTAPI *PreSectionSync)(PFILE_OBJECT file, ULONG sync_type,
                                  ULONG protect, ULONG alloc_attrs,
                                  PVOID *post_ctx, BOOLEAN *complete);
  void(NTAPI *PostSectionSync)(PFILE_OBJECT file, NTSTATUS status,
                               PVOID post_ctx);
  void(NTAPI *ReleaseSectionSync)(PFILE_OBJECT file);
} MIME_FLTMGR_CALLS;

static const MIME_FLTMGR_CALLS g_flt_calls = {
  .Magic = MIME_FLTMGR_MAGIC,
  .GetSupportedFeatures = flt_supported_features,
  .PreIrp = flt_pre_irp,
  .PostIrp = flt_post_irp,
  .PreSectionSync = flt_pre_section_sync,
  .PostSectionSync = flt_post_section_sync,
  .ReleaseSectionSync = flt_release_section_sync,
};

static void register_fltmgr_calls(void)
{
  if (!g_calls_registered) {
    g_calls_registered = TRUE;
    FsRtlRegisterFltMgrCalls((PVOID)&g_flt_calls);
  }
}

/* --------------------------------------------------- push locks & resources */

void NTAPI FltInitializePushLock(PEX_PUSH_LOCK lock)
{
  if (lock)
    ExInitializePushLock(lock);
}

void NTAPI FltDeletePushLock(PEX_PUSH_LOCK lock)
{
  if (lock) {
    __atomic_store_n((volatile ULONG_PTR *)lock, 0, __ATOMIC_RELEASE);
  }
}

void NTAPI FltAcquirePushLockExclusive(PEX_PUSH_LOCK lock)
{
  KeEnterCriticalRegion();
  ExAcquirePushLockExclusiveEx(lock, 0);
}

void NTAPI FltAcquirePushLockExclusiveEx(PEX_PUSH_LOCK lock, ULONG flags)
{
  KeEnterCriticalRegion();
  ExAcquirePushLockExclusiveEx(lock, (flags & 2u) ? 2u : 0u);
}

void NTAPI FltAcquirePushLockShared(PEX_PUSH_LOCK lock)
{
  KeEnterCriticalRegion();
  ExAcquirePushLockSharedEx(lock, 0);
}

void NTAPI FltAcquirePushLockSharedEx(PEX_PUSH_LOCK lock, ULONG flags)
{
  KeEnterCriticalRegion();
  ExAcquirePushLockSharedEx(lock, (flags & 2u) ? 2u : 0u);
}

void NTAPI FltReleasePushLock(PEX_PUSH_LOCK lock)
{
  ExReleasePushLockEx(lock, 0);
  KeLeaveCriticalRegion();
}

void NTAPI FltReleasePushLockEx(PEX_PUSH_LOCK lock, ULONG flags)
{
  ExReleasePushLockEx(lock, (flags & 2u) ? 2u : 0u);
  KeLeaveCriticalRegion();
}

void NTAPI FltAcquireResourceExclusive(PERESOURCE resource)
{
  KeEnterCriticalRegion();
  ExAcquireResourceExclusiveLite(resource, TRUE);
}

void NTAPI FltAcquireResourceShared(PERESOURCE resource)
{
  KeEnterCriticalRegion();
  ExAcquireResourceSharedLite(resource, TRUE);
}

void NTAPI FltReleaseResource(PERESOURCE resource)
{
  ExReleaseResourceLite(resource);
  KeLeaveCriticalRegion();
}

/* ------------------------------------------- extra create parameters & ecp */

void NTAPI FltAcknowledgeEcp(PFLT_FILTER filter, PVOID ecp_context)
{
  (void)filter;
  if (ecp_context)
    FsRtlAcknowledgeEcp(ecp_context);
}

NTSTATUS NTAPI FltAllocateExtraCreateParameter(
    PFLT_FILTER filter, const GUID *ecp_type, ULONG size_of_context,
    ULONG flags, PFSRTL_EXTRA_CREATE_PARAMETER_CLEANUP_CALLBACK cleanup,
    ULONG pool_tag, PVOID *ecp_context)
{
  (void)filter;
  if (!ecp_type || !ecp_context)
    return STATUS_INVALID_PARAMETER;
  return FsRtlAllocateExtraCreateParameter(ecp_type, size_of_context, flags,
                                           cleanup, pool_tag, ecp_context);
}

NTSTATUS NTAPI FltAllocateExtraCreateParameterFromLookasideList(
    PFLT_FILTER filter, const GUID *ecp_type, ULONG size_of_context,
    ULONG flags, PFSRTL_EXTRA_CREATE_PARAMETER_CLEANUP_CALLBACK cleanup,
    PVOID lookaside, PVOID *ecp_context)
{
  (void)filter;
  if (!ecp_type || !lookaside || !ecp_context)
    return STATUS_INVALID_PARAMETER;
  return FsRtlAllocateExtraCreateParameterFromLookasideList(
      ecp_type, size_of_context, flags, cleanup, lookaside, ecp_context);
}

NTSTATUS NTAPI FltAllocateExtraCreateParameterList(PFLT_FILTER filter,
                                                   ULONG flags,
                                                   PECP_LIST *ecp_list)
{
  (void)filter;
  if (!ecp_list)
    return STATUS_INVALID_PARAMETER;
  return FsRtlAllocateExtraCreateParameterList(flags, ecp_list);
}

void NTAPI FltDeleteExtraCreateParameterLookasideList(PFLT_FILTER filter,
                                                      PVOID lookaside,
                                                      ULONG flags)
{
  (void)filter;
  if (lookaside)
    FsRtlDeleteExtraCreateParameterLookasideList(lookaside, flags);
}

NTSTATUS NTAPI FltFindExtraCreateParameter(PFLT_FILTER filter,
                                           PECP_LIST ecp_list,
                                           const GUID *ecp_type,
                                           PVOID *ecp_context,
                                           ULONG *ecp_context_size)
{
  (void)filter;
  if (!ecp_list || !ecp_type)
    return STATUS_INVALID_PARAMETER;
  return FsRtlFindExtraCreateParameter(ecp_list, ecp_type, ecp_context,
                                       ecp_context_size);
}

void NTAPI FltFreeExtraCreateParameter(PFLT_FILTER filter, PVOID ecp_context)
{
  (void)filter;
  if (ecp_context)
    FsRtlFreeExtraCreateParameter(ecp_context);
}

void NTAPI FltFreeExtraCreateParameterList(PFLT_FILTER filter,
                                           PECP_LIST ecp_list)
{
  (void)filter;
  if (ecp_list)
    FsRtlFreeExtraCreateParameterList(ecp_list);
}

NTSTATUS NTAPI FltGetEcpListFromCallbackData(PFLT_FILTER filter,
                                             PFLT_CALLBACK_DATA data,
                                             PECP_LIST *ecp_list)
{
  (void)filter;
  if (!ecp_list)
    return STATUS_INVALID_PARAMETER;
  *ecp_list = nullptr;
  if (!data || !data->Iopb)
    return STATUS_INVALID_PARAMETER;
  if (data->Iopb->MajorFunction != IRP_MJ_CREATE)
    return STATUS_INVALID_PARAMETER;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w)
    return STATUS_SUCCESS;
  if (w->Irp) {
    PECP_LIST irp_list = nullptr;
    NTSTATUS st = FsRtlGetEcpListFromIrp(w->Irp, &irp_list);
    if (NT_SUCCESS(st) && irp_list) {
      *ecp_list = irp_list;
      return STATUS_SUCCESS;
    }
  }
  *ecp_list = w->EcpList;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltSetEcpListIntoCallbackData(PFLT_FILTER filter,
                                             PFLT_CALLBACK_DATA data,
                                             PECP_LIST ecp_list)
{
  (void)filter;
  if (!data || !data->Iopb || !ecp_list)
    return STATUS_INVALID_PARAMETER;
  if (data->Iopb->MajorFunction != IRP_MJ_CREATE)
    return STATUS_INVALID_PARAMETER;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w)
    return STATUS_INVALID_PARAMETER;
  if (w->Irp) {
    NTSTATUS st = FsRtlSetEcpListIntoIrp(w->Irp, ecp_list);
    if (!NT_SUCCESS(st))
      return st;
  }
  else if (w->EcpList) {
    return STATUS_INVALID_PARAMETER_2_;
  }
  w->EcpList = ecp_list;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetNextExtraCreateParameter(PFLT_FILTER filter,
                                              PECP_LIST ecp_list,
                                              PVOID current_ecp_context,
                                              GUID *next_ecp_type,
                                              PVOID *next_ecp_context,
                                              ULONG *next_ecp_context_size)
{
  (void)filter;
  if (!ecp_list)
    return STATUS_INVALID_PARAMETER;
  return FsRtlGetNextExtraCreateParameter(ecp_list, current_ecp_context,
                                          next_ecp_type, next_ecp_context,
                                          next_ecp_context_size);
}

void NTAPI FltInitExtraCreateParameterLookasideList(PFLT_FILTER filter,
                                                    PVOID lookaside,
                                                    ULONG flags, SIZE_T size,
                                                    ULONG tag)
{
  (void)filter;
  if (lookaside)
    FsRtlInitExtraCreateParameterLookasideList(lookaside, flags, size, tag);
}

NTSTATUS NTAPI FltInsertExtraCreateParameter(PFLT_FILTER filter,
                                             PECP_LIST ecp_list,
                                             PVOID ecp_context)
{
  (void)filter;
  if (!ecp_list || !ecp_context)
    return STATUS_INVALID_PARAMETER;
  return FsRtlInsertExtraCreateParameter(ecp_list, ecp_context);
}

BOOLEAN NTAPI FltIsEcpAcknowledged(PFLT_FILTER filter, PVOID ecp_context)
{
  (void)filter;
  return ecp_context ? FsRtlIsEcpAcknowledged(ecp_context) : FALSE;
}

BOOLEAN NTAPI FltIsEcpFromUserMode(PFLT_FILTER filter, PVOID ecp_context)
{
  (void)filter;
  return ecp_context ? FsRtlIsEcpFromUserMode(ecp_context) : FALSE;
}

void NTAPI FltPrepareToReuseEcp(PFLT_FILTER filter, PVOID ecp_context)
{
  (void)filter;
  if (ecp_context)
    FsRtlPrepareToReuseEcp(ecp_context);
}

NTSTATUS NTAPI FltRemoveExtraCreateParameter(PFLT_FILTER filter,
                                             PECP_LIST ecp_list,
                                             const GUID *ecp_type,
                                             PVOID *ecp_context,
                                             ULONG *ecp_context_size)
{
  (void)filter;
  if (!ecp_list || !ecp_type || !ecp_context)
    return STATUS_INVALID_PARAMETER;
  return FsRtlRemoveExtraCreateParameter(ecp_list, ecp_type, ecp_context,
                                         ecp_context_size);
}

static const GUID g_ecp_open_reparse_list = {
  0x323eb6a8u, 0xaffdu, 0x4d95u,
  {0x82, 0x30, 0x86, 0x3b, 0xce, 0x09, 0xd3, 0x7a}
};

typedef struct _OPEN_REPARSE_LIST {
  LIST_ENTRY OpenReparseList;
} OPEN_REPARSE_LIST, *POPEN_REPARSE_LIST;

typedef struct _OPEN_REPARSE_LIST_ENTRY {
  LIST_ENTRY OpenReparseListEntry;
  ULONG ReparseTag;
  ULONG Flags;
  GUID ReparseGuid;
  USHORT Size;
  USHORT RemainingLength;
} OPEN_REPARSE_LIST_ENTRY, *POPEN_REPARSE_LIST_ENTRY;

NTSTATUS NTAPI FltAddOpenReparseEntry(PFLT_FILTER filter,
                                      PFLT_CALLBACK_DATA data,
                                      POPEN_REPARSE_LIST_ENTRY entry)
{
  if (
    !filter ||
    filter->Hdr.Magic != FLT_MAGIC_FILTER ||
    !data ||
    !data->Iopb ||
      !entry)
    return STATUS_INVALID_PARAMETER;
  if (data->Iopb->MajorFunction != IRP_MJ_CREATE)
    return STATUS_INVALID_PARAMETER;

  PECP_LIST ecp_list = nullptr;
  NTSTATUS st = FltGetEcpListFromCallbackData(filter, data, &ecp_list);
  if (!NT_SUCCESS(st))
    return st;

  if (!ecp_list) {
    st = FltAllocateExtraCreateParameterList(filter, 0, &ecp_list);
    if (!NT_SUCCESS(st))
      return st;
    st = FltSetEcpListIntoCallbackData(filter, data, ecp_list);
    if (!NT_SUCCESS(st)) {
      FltFreeExtraCreateParameterList(filter, ecp_list);
      return st;
    }
  }

  POPEN_REPARSE_LIST rep_list = nullptr;
  st = FltFindExtraCreateParameter(filter, ecp_list, &g_ecp_open_reparse_list,
                                   (PVOID *)&rep_list, nullptr);
  if (!NT_SUCCESS(st) || !rep_list) {
    st = FltAllocateExtraCreateParameter(filter, &g_ecp_open_reparse_list,
                                         sizeof(*rep_list), 0, nullptr,
                                         FLT_RP_TAG, (PVOID *)&rep_list);
    if (!NT_SUCCESS(st))
      return st;
    InitializeListHead(&rep_list->OpenReparseList);
    st = FltInsertExtraCreateParameter(filter, ecp_list, rep_list);
    if (!NT_SUCCESS(st)) {
      FltFreeExtraCreateParameter(filter, rep_list);
      return st;
    }
  }

  InitializeListHead(&entry->OpenReparseListEntry);
  InsertHeadList(&rep_list->OpenReparseList, &entry->OpenReparseListEntry);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltRemoveOpenReparseEntry(PFLT_FILTER filter,
                                         PFLT_CALLBACK_DATA data,
                                         POPEN_REPARSE_LIST_ENTRY entry)
{
  if (
    !filter ||
    filter->Hdr.Magic != FLT_MAGIC_FILTER ||
    !data ||
    !data->Iopb ||
      !entry)
    return STATUS_INVALID_PARAMETER;
  if (data->Iopb->MajorFunction != IRP_MJ_CREATE)
    return STATUS_INVALID_PARAMETER;

  PECP_LIST ecp_list = nullptr;
  NTSTATUS st = FltGetEcpListFromCallbackData(filter, data, &ecp_list);
  if (!NT_SUCCESS(st) || !ecp_list)
    return STATUS_NOT_FOUND;

  POPEN_REPARSE_LIST rep_list = nullptr;
  st = FltFindExtraCreateParameter(filter, ecp_list, &g_ecp_open_reparse_list,
                                   (PVOID *)&rep_list, nullptr);
  if (!NT_SUCCESS(st) || !rep_list)
    return STATUS_NOT_FOUND;

  for (PLIST_ENTRY e = rep_list->OpenReparseList.Flink;
       e != &rep_list->OpenReparseList; e = e->Flink) {
    if (e == &entry->OpenReparseListEntry) {
      RemoveEntryList(e);
      InitializeListHead(e);
      return STATUS_SUCCESS;
    }
  }
  return STATUS_NOT_FOUND;
}

/* ------------------------------------------- cancel-safe callback queues */

struct _FLT_CALLBACK_DATA_QUEUE;

typedef NTSTATUS(NTAPI *PFLT_CALLBACK_DATA_QUEUE_INSERT_IO)(
    struct _FLT_CALLBACK_DATA_QUEUE *cbdq, PFLT_CALLBACK_DATA cbd,
    PVOID insert_context);
typedef void(NTAPI *PFLT_CALLBACK_DATA_QUEUE_REMOVE_IO)(
    struct _FLT_CALLBACK_DATA_QUEUE *cbdq, PFLT_CALLBACK_DATA cbd);
typedef PFLT_CALLBACK_DATA(NTAPI *PFLT_CALLBACK_DATA_QUEUE_PEEK_NEXT_IO)(
    struct _FLT_CALLBACK_DATA_QUEUE *cbdq, PFLT_CALLBACK_DATA cbd,
    PVOID peek_context);
typedef void(NTAPI *PFLT_CALLBACK_DATA_QUEUE_ACQUIRE)(
    struct _FLT_CALLBACK_DATA_QUEUE *cbdq, PKIRQL irql);
typedef void(NTAPI *PFLT_CALLBACK_DATA_QUEUE_RELEASE)(
    struct _FLT_CALLBACK_DATA_QUEUE *cbdq, KIRQL irql);
typedef void(NTAPI *PFLT_CALLBACK_DATA_QUEUE_COMPLETE_CANCELED_IO)(
    struct _FLT_CALLBACK_DATA_QUEUE *cbdq, PFLT_CALLBACK_DATA cbd);

typedef struct _FLT_CALLBACK_DATA_QUEUE {
  IO_CSQ Csq;
  ULONG Flags;
  PFLT_INSTANCE Instance;
  PFLT_CALLBACK_DATA_QUEUE_INSERT_IO InsertIo;
  PFLT_CALLBACK_DATA_QUEUE_REMOVE_IO RemoveIo;
  PFLT_CALLBACK_DATA_QUEUE_PEEK_NEXT_IO PeekNextIo;
  PFLT_CALLBACK_DATA_QUEUE_ACQUIRE Acquire;
  PFLT_CALLBACK_DATA_QUEUE_RELEASE Release;
  PFLT_CALLBACK_DATA_QUEUE_COMPLETE_CANCELED_IO CompleteCanceledIo;
} FLT_CALLBACK_DATA_QUEUE, *PFLT_CALLBACK_DATA_QUEUE;
MIME_STATIC_ASSERT(sizeof(FLT_CALLBACK_DATA_QUEUE) == 0x80,
                   "FLT_CALLBACK_DATA_QUEUE");

typedef struct _FLT_CALLBACK_DATA_QUEUE_IO_CONTEXT {
  ULONG Type;
  PFLT_CALLBACK_DATA Cbd;
  PFLT_CALLBACK_DATA_QUEUE Cbdq;
} FLT_CALLBACK_DATA_QUEUE_IO_CONTEXT, *PFLT_CALLBACK_DATA_QUEUE_IO_CONTEXT;
MIME_STATIC_ASSERT(sizeof(FLT_CALLBACK_DATA_QUEUE_IO_CONTEXT) == 0x18,
                   "FLT_CALLBACK_DATA_QUEUE_IO_CONTEXT");

#define FLT_CBDQ_FLAG_DISABLED 0x00000001u

NTSTATUS NTAPI FltCbdqInitialize(
    PFLT_INSTANCE instance, PFLT_CALLBACK_DATA_QUEUE cbdq,
    PFLT_CALLBACK_DATA_QUEUE_INSERT_IO insert_io,
    PFLT_CALLBACK_DATA_QUEUE_REMOVE_IO remove_io,
    PFLT_CALLBACK_DATA_QUEUE_PEEK_NEXT_IO peek_next_io,
    PFLT_CALLBACK_DATA_QUEUE_ACQUIRE acquire,
    PFLT_CALLBACK_DATA_QUEUE_RELEASE release,
    PFLT_CALLBACK_DATA_QUEUE_COMPLETE_CANCELED_IO complete_canceled_io)
{
  if (!instance || !cbdq || !insert_io || !remove_io || !peek_next_io ||
      !acquire || !release || !complete_canceled_io)
    return STATUS_INVALID_PARAMETER;
  memset(cbdq, 0, sizeof(*cbdq));
  cbdq->Csq.Type = IO_TYPE_CSQ_EX;
  cbdq->Flags = 0;
  cbdq->Instance = instance;
  cbdq->InsertIo = insert_io;
  cbdq->RemoveIo = remove_io;
  cbdq->PeekNextIo = peek_next_io;
  cbdq->Acquire = acquire;
  cbdq->Release = release;
  cbdq->CompleteCanceledIo = complete_canceled_io;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltCbdqInsertIo(PFLT_CALLBACK_DATA_QUEUE cbdq,
                               PFLT_CALLBACK_DATA cbd,
                               PFLT_CALLBACK_DATA_QUEUE_IO_CONTEXT context,
                               PVOID insert_context)
{
  if (!cbdq || !cbd)
    return STATUS_INVALID_PARAMETER;
  NTSTATUS ref_st = FltObjectReference(cbdq->Instance);
  if (!NT_SUCCESS(ref_st))
    return ref_st;

  KIRQL irql = 0;
  cbdq->Acquire(cbdq, &irql);
  if (cbdq->Flags & FLT_CBDQ_FLAG_DISABLED) {
    cbdq->Release(cbdq, irql);
    FltObjectDereference(cbdq->Instance);
    return STATUS_FLT_CBDQ_DISABLED;
  }

  FLT_CBD_WRAPPER *w = flt_cbd_wrap(cbd);
  BOOLEAN already_canceled =
      (w && (w->Canceled || (w->Irp && w->Irp->Cancel)));
  if (already_canceled) {
    cbdq->Release(cbdq, irql);
    FltObjectDereference(cbdq->Instance);
    return STATUS_CANCELLED;
  }

  if (context) {
    context->Type = IO_TYPE_CSQ_IRP_CONTEXT;
    context->Cbd = cbd;
    context->Cbdq = cbdq;
  }
  if (w) {
    w->Cbdq = cbdq;
    w->CbdqContext = context;
  }

  NTSTATUS st = cbdq->InsertIo(cbdq, cbd, insert_context);
  if (!NT_SUCCESS(st)) {
    if (context) {
      context->Cbd = nullptr;
      context->Cbdq = nullptr;
    }
    if (w) {
      w->Cbdq = nullptr;
      w->CbdqContext = nullptr;
    }
    cbdq->Release(cbdq, irql);
    FltObjectDereference(cbdq->Instance);
    return st;
  }

  cbdq->Release(cbdq, irql);
  return STATUS_SUCCESS;
}

PFLT_CALLBACK_DATA NTAPI FltCbdqRemoveIo(
    PFLT_CALLBACK_DATA_QUEUE cbdq, PFLT_CALLBACK_DATA_QUEUE_IO_CONTEXT context)
{
  if (!cbdq || !context)
    return nullptr;
  KIRQL irql = 0;
  cbdq->Acquire(cbdq, &irql);
  PFLT_CALLBACK_DATA cbd = context->Cbd;
  if (!cbd) {
    cbdq->Release(cbdq, irql);
    return nullptr;
  }
  cbdq->RemoveIo(cbdq, cbd);
  context->Cbd = nullptr;
  context->Cbdq = nullptr;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(cbd);
  if (w) {
    w->Cbdq = nullptr;
    w->CbdqContext = nullptr;
  }
  cbdq->Release(cbdq, irql);
  FltObjectDereference(cbdq->Instance);
  return cbd;
}

PFLT_CALLBACK_DATA NTAPI FltCbdqRemoveNextIo(PFLT_CALLBACK_DATA_QUEUE cbdq,
                                             PVOID peek_context)
{
  if (!cbdq)
    return nullptr;
  KIRQL irql = 0;
  cbdq->Acquire(cbdq, &irql);
  PFLT_CALLBACK_DATA cbd = cbdq->PeekNextIo(cbdq, nullptr, peek_context);
  if (!cbd) {
    cbdq->Release(cbdq, irql);
    return nullptr;
  }
  cbdq->RemoveIo(cbdq, cbd);
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(cbd);
  if (w) {
    PFLT_CALLBACK_DATA_QUEUE_IO_CONTEXT ctx = w->CbdqContext;
    if (ctx) {
      ctx->Cbd = nullptr;
      ctx->Cbdq = nullptr;
    }
    w->Cbdq = nullptr;
    w->CbdqContext = nullptr;
  }
  cbdq->Release(cbdq, irql);
  FltObjectDereference(cbdq->Instance);
  return cbd;
}

void NTAPI FltCbdqDisable(PFLT_CALLBACK_DATA_QUEUE cbdq)
{
  if (!cbdq)
    return;
  KIRQL irql = 0;
  cbdq->Acquire(cbdq, &irql);
  cbdq->Flags |= FLT_CBDQ_FLAG_DISABLED;
  cbdq->Release(cbdq, irql);
}

/* ------------------------------------------- work items & cancellable wait */

typedef struct _FLT_GENERIC_WORKITEM FLT_GENERIC_WORKITEM,
    *PFLT_GENERIC_WORKITEM;
typedef struct _FLT_DEFERRED_IO_WORKITEM FLT_DEFERRED_IO_WORKITEM,
    *PFLT_DEFERRED_IO_WORKITEM;

typedef void(NTAPI *PFLT_GENERIC_WORKITEM_ROUTINE)(
    PFLT_GENERIC_WORKITEM work_item, PVOID flt_object, PVOID context);
typedef void(NTAPI *PFLT_DEFERRED_IO_WORKITEM_ROUTINE)(
    PFLT_DEFERRED_IO_WORKITEM work_item, PFLT_CALLBACK_DATA data,
    PVOID context);

struct _FLT_GENERIC_WORKITEM {
  ULONG Magic;
  WORK_QUEUE_ITEM WorkItem;
  PVOID FltObject;
  PFLT_GENERIC_WORKITEM_ROUTINE Routine;
  PVOID Context;
};

struct _FLT_DEFERRED_IO_WORKITEM {
  ULONG Magic;
  WORK_QUEUE_ITEM WorkItem;
  PFLT_CALLBACK_DATA Data;
  PFLT_INSTANCE Instance;
  PFLT_DEFERRED_IO_WORKITEM_ROUTINE Routine;
  PVOID Context;
};

static void NTAPI flt_generic_wi_trampoline(PVOID param)
{
  PFLT_GENERIC_WORKITEM wi = param;
  PVOID obj = wi->FltObject;
  PFLT_GENERIC_WORKITEM_ROUTINE routine = wi->Routine;
  PVOID ctx = wi->Context;
  wi->FltObject = nullptr;
  wi->Routine = nullptr;
  wi->Context = nullptr;
  if (routine)
    routine(wi, obj, ctx);
  if (obj)
    FltObjectDereference(obj);
}

static void NTAPI flt_deferred_wi_trampoline(PVOID param)
{
  PFLT_DEFERRED_IO_WORKITEM wi = param;
  PFLT_CALLBACK_DATA data = wi->Data;
  PFLT_INSTANCE inst = wi->Instance;
  PFLT_DEFERRED_IO_WORKITEM_ROUTINE routine = wi->Routine;
  PVOID ctx = wi->Context;
  wi->Data = nullptr;
  wi->Instance = nullptr;
  wi->Routine = nullptr;
  wi->Context = nullptr;
  if (routine)
    routine(wi, data, ctx);
  if (inst)
    FltObjectDereference(inst);
}

PFLT_GENERIC_WORKITEM NTAPI FltAllocateGenericWorkItem(void)
{
  PFLT_GENERIC_WORKITEM wi =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*wi), FLT_TAG);
  if (!wi)
    return nullptr;
  memset(wi, 0, sizeof(*wi));
  wi->Magic = FLT_MAGIC_GWI;
  return wi;
}

void NTAPI FltFreeGenericWorkItem(PFLT_GENERIC_WORKITEM work_item)
{
  if (!work_item)
    return;
  work_item->Magic = 0;
  ExFreePool(work_item);
}

NTSTATUS NTAPI FltQueueGenericWorkItem(PFLT_GENERIC_WORKITEM work_item,
                                       PVOID flt_object,
                                       PFLT_GENERIC_WORKITEM_ROUTINE routine,
                                       ULONG queue_type, PVOID context)
{
  if (!work_item || !flt_object || !routine)
    return STATUS_INVALID_PARAMETER;
  NTSTATUS st = FltObjectReference(flt_object);
  if (!NT_SUCCESS(st))
    return st;
  work_item->FltObject = flt_object;
  work_item->Routine = routine;
  work_item->Context = context;
  work_item->WorkItem.List.Flink = nullptr;
  work_item->WorkItem.List.Blink = nullptr;
  work_item->WorkItem.WorkerRoutine = flt_generic_wi_trampoline;
  work_item->WorkItem.Parameter = work_item;
  ExQueueWorkItem(&work_item->WorkItem, queue_type);
  return STATUS_SUCCESS;
}

PFLT_DEFERRED_IO_WORKITEM NTAPI FltAllocateDeferredIoWorkItem(void)
{
  PFLT_DEFERRED_IO_WORKITEM wi =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*wi), FLT_TAG);
  if (!wi)
    return nullptr;
  memset(wi, 0, sizeof(*wi));
  wi->Magic = FLT_MAGIC_DWI;
  return wi;
}

void NTAPI FltFreeDeferredIoWorkItem(PFLT_DEFERRED_IO_WORKITEM work_item)
{
  if (!work_item)
    return;
  work_item->Magic = 0;
  ExFreePool(work_item);
}

NTSTATUS NTAPI FltQueueDeferredIoWorkItem(
    PFLT_DEFERRED_IO_WORKITEM work_item, PFLT_CALLBACK_DATA data,
    PFLT_DEFERRED_IO_WORKITEM_ROUTINE routine, ULONG queue_type, PVOID context)
{
  if (!work_item || !data || !data->Iopb || !routine)
    return STATUS_INVALID_PARAMETER;
  if (data->Flags & FLTFL_CALLBACK_DATA_FAST_IO_OPERATION)
    return STATUS_FLT_NOT_SAFE_TO_POST_OPERATION;
  if (data->Iopb->IrpFlags & IRP_PAGING_IO)
    return STATUS_FLT_NOT_SAFE_TO_POST_OPERATION;
  PFLT_INSTANCE inst = data->Iopb->TargetInstance;
  if (inst && inst->Hdr.Magic == FLT_MAGIC_INSTANCE) {
    NTSTATUS st = FltObjectReference(inst);
    if (!NT_SUCCESS(st))
      return st;
  }
  else {
    inst = nullptr;
  }
  work_item->Data = data;
  work_item->Instance = inst;
  work_item->Routine = routine;
  work_item->Context = context;
  work_item->WorkItem.List.Flink = nullptr;
  work_item->WorkItem.List.Blink = nullptr;
  work_item->WorkItem.WorkerRoutine = flt_deferred_wi_trampoline;
  work_item->WorkItem.Parameter = work_item;
  ExQueueWorkItem(&work_item->WorkItem, queue_type);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltCancellableWaitForSingleObject(PVOID object,
                                                 PLARGE_INTEGER timeout,
                                                 PFLT_CALLBACK_DATA data)
{
  if (!object)
    return STATUS_INVALID_PARAMETER;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  PIRP irp = w ? w->Irp : nullptr;
  if (w && w->Canceled)
    return STATUS_CANCELLED;
  return FsRtlCancellableWaitForSingleObject(object, timeout, irp);
}

/* -------------------------------------------------------------- file locks */

typedef NTSTATUS(NTAPI *PFLT_COMPLETE_LOCK_CALLBACK_DATA_ROUTINE)(
    PVOID context, PFLT_CALLBACK_DATA data);

typedef struct _FLT_FILE_LOCK {
  FILE_LOCK Lock;
  PFLT_COMPLETE_LOCK_CALLBACK_DATA_ROUTINE CompleteCallback;
} FLT_FILE_LOCK, *PFLT_FILE_LOCK;
MIME_STATIC_ASSERT(offsetof(FLT_FILE_LOCK, CompleteCallback) == 0x60,
                   "FLT_FILE_LOCK");

PFILE_LOCK NTAPI FltAllocateFileLock(
    PFLT_COMPLETE_LOCK_CALLBACK_DATA_ROUTINE complete_routine,
    PUNLOCK_ROUTINE unlock_routine)
{
  PFLT_FILE_LOCK fl =
      ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*fl), FLT_TAG);
  if (!fl)
    return nullptr;
  memset(fl, 0, sizeof(*fl));
  FsRtlInitializeFileLock(&fl->Lock, nullptr, unlock_routine);
  fl->CompleteCallback = complete_routine;
  return &fl->Lock;
}

void NTAPI FltFreeFileLock(PFILE_LOCK file_lock)
{
  if (!file_lock)
    return;
  FsRtlUninitializeFileLock(file_lock);
  ExFreePool(file_lock);
}

ULONG NTAPI FltProcessFileLock(PFILE_LOCK file_lock, PFLT_CALLBACK_DATA data,
                               PVOID context)
{
  if (!file_lock || !data || !data->Iopb)
    return FLT_PREOP_COMPLETE;
  FLT_IO_PARAMETER_BLOCK *iopb = data->Iopb;
  UCHAR *p = iopb->Parameters;
  PFILE_OBJECT file = iopb->TargetFileObject;
  PLARGE_INTEGER length = *(PLARGE_INTEGER *)(p + 0x00);
  ULONG key = *(ULONG *)(p + 0x08);
  LARGE_INTEGER offset = *(LARGE_INTEGER *)(p + 0x10);
  PEPROCESS proc = *(PEPROCESS *)(p + 0x18);
  if (!proc)
    proc = FltGetRequestorProcess(data);
  BOOLEAN fail_imm = (*(BOOLEAN *)(p + 0x20)) != 0 ||
                     (iopb->OperationFlags & 0x01u) != 0;
  BOOLEAN exclusive = (*(BOOLEAN *)(p + 0x21)) != 0 ||
                      (iopb->OperationFlags & 0x02u) != 0;

  IO_STATUS_BLOCK iosb = {};
  NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
  switch (iopb->MinorFunction) {
  case 0x01: { /* IRP_MN_LOCK */
    LARGE_INTEGER zero = {};
    PLARGE_INTEGER len_ptr = length ? length : &zero;
    FsRtlPrivateLock(file_lock, file, &offset, len_ptr, proc, key, fail_imm,
                     exclusive, &iosb, nullptr, context, FALSE);
    st = iosb.Status;
    break;
  }
  case 0x02: { /* IRP_MN_UNLOCK_SINGLE */
    LARGE_INTEGER zero = {};
    PLARGE_INTEGER len_ptr = length ? length : &zero;
    st = FsRtlFastUnlockSingle(file_lock, file, &offset, len_ptr, proc, key,
                               context, FALSE);
    break;
  }
  case 0x03: /* IRP_MN_UNLOCK_ALL */
    st = FsRtlFastUnlockAll(file_lock, file, proc, context);
    break;
  case 0x04: /* IRP_MN_UNLOCK_ALL_BY_KEY */
    st = FsRtlFastUnlockAllByKey(file_lock, file, proc, key, context);
    break;
  default:
    st = STATUS_INVALID_DEVICE_REQUEST;
    break;
  }
  data->IoStatus.Status = st;
  data->IoStatus.Information = iosb.Information;
  PFLT_FILE_LOCK fl = CONTAINING_RECORD(file_lock, FLT_FILE_LOCK, Lock);
  if (fl->CompleteCallback)
    fl->CompleteCallback(context, data);
  return FLT_PREOP_COMPLETE;
}

BOOLEAN NTAPI FltCheckLockForReadAccess(PFILE_LOCK file_lock,
                                        PFLT_CALLBACK_DATA data)
{
  if (!file_lock || !data || !data->Iopb)
    return TRUE;
  FLT_IO_PARAMETER_BLOCK *iopb = data->Iopb;
  UCHAR *p = iopb->Parameters;
  LARGE_INTEGER len = {.QuadPart = *(ULONG *)(p + 0x00)};
  ULONG key = *(ULONG *)(p + 0x08);
  LARGE_INTEGER offset = *(LARGE_INTEGER *)(p + 0x10);
  PEPROCESS proc = FltGetRequestorProcess(data);
  return FsRtlFastCheckLockForRead(file_lock, &offset, &len, key,
                                   iopb->TargetFileObject, proc);
}

/* -------------------------------------- file i/o, fsctl, reparse, bypassio */

NTSTATUS NTAPI FltOpenVolume(PFLT_INSTANCE instance, PHANDLE volume_handle,
                             PFILE_OBJECT *volume_file_object);

NTSTATUS NTAPI FltDeviceIoControlFile(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                      ULONG io_control_code, PVOID input_buf,
                                      ULONG input_len, PVOID output_buf,
                                      ULONG output_len, PULONG length_returned)
{
  (void)instance;
  if (length_returned)
    *length_returned = 0;
  if (!file)
    return STATUS_INVALID_PARAMETER;
  HANDLE handle = nullptr;
  NTSTATUS st = file_handle(file, &handle);
  if (!NT_SUCCESS(st))
    return st;
  IO_STATUS_BLOCK iosb = {};
  st = ZwDeviceIoControlFile(handle, nullptr, nullptr, nullptr, &iosb,
                             io_control_code, input_buf, input_len, output_buf,
                             output_len);
  ZwClose(handle);
  if (length_returned)
    *length_returned = (ULONG)iosb.Information;
  return st;
}

NTSTATUS NTAPI FltFsControlFile(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                ULONG fs_control_code, PVOID input_buf,
                                ULONG input_len, PVOID output_buf,
                                ULONG output_len, PULONG length_returned)
{
  (void)instance;
  if (length_returned)
    *length_returned = 0;
  if (!file)
    return STATUS_INVALID_PARAMETER;
  HANDLE handle = nullptr;
  NTSTATUS st = file_handle(file, &handle);
  if (!NT_SUCCESS(st))
    return st;
  IO_STATUS_BLOCK iosb = {};
  st = ZwFsControlFile(handle, nullptr, nullptr, nullptr, &iosb,
                       fs_control_code, input_buf, input_len, output_buf,
                       output_len);
  ZwClose(handle);
  if (length_returned)
    *length_returned = (ULONG)iosb.Information;
  return st;
}

NTSTATUS NTAPI FltFlushBuffers2(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                ULONG flush_type, PFLT_CALLBACK_DATA data)
{
  (void)instance;
  (void)data;
  if (!file)
    return STATUS_INVALID_PARAMETER;
  HANDLE handle = nullptr;
  NTSTATUS st = file_handle(file, &handle);
  if (!NT_SUCCESS(st))
    return st;
  IO_STATUS_BLOCK iosb = {};
  st = ZwFlushBuffersFileEx(handle, flush_type, nullptr, 0, &iosb);
  ZwClose(handle);
  return st;
}

NTSTATUS NTAPI FltQueryDirectoryFile(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                     PVOID file_info, ULONG length,
                                     FILE_INFORMATION_CLASS info_class,
                                     BOOLEAN return_single_entry,
                                     PUNICODE_STRING file_name,
                                     BOOLEAN restart_scan,
                                     PULONG length_returned)
{
  (void)instance;
  if (length_returned)
    *length_returned = 0;
  if (!file || !file_info)
    return STATUS_INVALID_PARAMETER;
  HANDLE handle = nullptr;
  NTSTATUS st = file_handle(file, &handle);
  if (!NT_SUCCESS(st))
    return st;
  IO_STATUS_BLOCK iosb = {};
  st = ZwQueryDirectoryFile(handle, nullptr, nullptr, nullptr, &iosb, file_info,
                            length, info_class, return_single_entry, file_name,
                            restart_scan);
  ZwClose(handle);
  if (length_returned)
    *length_returned = (ULONG)iosb.Information;
  return st;
}

NTSTATUS NTAPI FltQueryDirectoryFileEx(PFLT_INSTANCE instance,
                                       PFILE_OBJECT file, PVOID file_info,
                                       ULONG length,
                                       FILE_INFORMATION_CLASS info_class,
                                       ULONG query_flags,
                                       PUNICODE_STRING file_name,
                                       PULONG length_returned)
{
  (void)instance;
  if (length_returned)
    *length_returned = 0;
  if (!file || !file_info)
    return STATUS_INVALID_PARAMETER;
  HANDLE handle = nullptr;
  NTSTATUS st = file_handle(file, &handle);
  if (!NT_SUCCESS(st))
    return st;
  IO_STATUS_BLOCK iosb = {};
  st = ZwQueryDirectoryFileEx(handle, nullptr, nullptr, nullptr, &iosb,
                              file_info, length, info_class, query_flags,
                              file_name);
  ZwClose(handle);
  if (length_returned)
    *length_returned = (ULONG)iosb.Information;
  return st;
}

NTSTATUS NTAPI FltQueryEaFile(PFLT_INSTANCE instance, PFILE_OBJECT file,
                              PVOID returned_ea_data, ULONG length,
                              BOOLEAN return_single_entry, PVOID ea_list,
                              ULONG ea_list_length, PULONG ea_index,
                              BOOLEAN restart_scan, PULONG length_returned)
{
  (void)instance;
  if (length_returned)
    *length_returned = 0;
  if (!file)
    return STATUS_INVALID_PARAMETER;
  HANDLE handle = nullptr;
  NTSTATUS st = file_handle(file, &handle);
  if (!NT_SUCCESS(st))
    return st;
  IO_STATUS_BLOCK iosb = {};
  st = ZwQueryEaFile(handle, &iosb, returned_ea_data, length,
                     return_single_entry, ea_list, ea_list_length, ea_index,
                     restart_scan);
  ZwClose(handle);
  if (length_returned)
    *length_returned = (ULONG)iosb.Information;
  return st;
}

NTSTATUS NTAPI FltSetEaFile(PFLT_INSTANCE instance, PFILE_OBJECT file,
                            PVOID ea_buffer, ULONG length)
{
  (void)instance;
  if (!file || !ea_buffer)
    return STATUS_INVALID_PARAMETER;
  HANDLE handle = nullptr;
  NTSTATUS st = file_handle(file, &handle);
  if (!NT_SUCCESS(st))
    return st;
  IO_STATUS_BLOCK iosb = {};
  st = ZwSetEaFile(handle, &iosb, ea_buffer, length);
  ZwClose(handle);
  return st;
}

NTSTATUS NTAPI FltQueryInformationByName(PFLT_FILTER filter,
                                         PFLT_INSTANCE instance,
                                         POBJECT_ATTRIBUTES object_attributes,
                                         PIO_STATUS_BLOCK iosb, PVOID file_info,
                                         ULONG length,
                                         FILE_INFORMATION_CLASS info_class,
                                         PVOID driver_context)
{
  (void)filter;
  (void)instance;
  (void)driver_context;
  if (!object_attributes || !iosb || !file_info)
    return STATUS_INVALID_PARAMETER;
  OBJECT_ATTRIBUTES oa = *object_attributes;
  oa.Attributes |= OBJ_KERNEL_HANDLE;
  return ZwQueryInformationByName(&oa, iosb, file_info, length, info_class);
}

NTSTATUS NTAPI FltQuerySecurityObject(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                      SECURITY_INFORMATION security_info,
                                      PSECURITY_DESCRIPTOR sd, ULONG length,
                                      PULONG length_needed)
{
  (void)instance;
  if (!file)
    return STATUS_INVALID_PARAMETER;
  HANDLE handle = nullptr;
  NTSTATUS st = file_handle(file, &handle);
  if (!NT_SUCCESS(st))
    return st;
  ULONG needed = 0;
  st = ZwQuerySecurityObject(handle, security_info, sd, length, &needed);
  ZwClose(handle);
  if (length_needed)
    *length_needed = needed;
  return st;
}

NTSTATUS NTAPI FltSetSecurityObject(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                    SECURITY_INFORMATION security_info,
                                    PSECURITY_DESCRIPTOR sd)
{
  (void)instance;
  if (!file || !sd)
    return STATUS_INVALID_PARAMETER;
  HANDLE handle = nullptr;
  NTSTATUS st = file_handle(file, &handle);
  if (!NT_SUCCESS(st))
    return st;
  st = ZwSetSecurityObject(handle, security_info, sd);
  ZwClose(handle);
  return st;
}

NTSTATUS NTAPI FltQueryVolumeInformation(PFLT_INSTANCE instance,
                                         PIO_STATUS_BLOCK iosb, PVOID fs_info,
                                         ULONG length,
                                         FS_INFORMATION_CLASS klass)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !iosb ||
      !fs_info)
    return STATUS_INVALID_PARAMETER;
  HANDLE vol_handle = nullptr;
  NTSTATUS st = FltOpenVolume(instance, &vol_handle, nullptr);
  if (!NT_SUCCESS(st)) {
    iosb->Status = st;
    iosb->Information = 0;
    return st;
  }
  st = ZwQueryVolumeInformationFile(vol_handle, iosb, fs_info, length, klass);
  ZwClose(vol_handle);
  return st;
}

#define FSCTL_SET_REPARSE_POINT_ 0x000900A4u
#define FSCTL_DELETE_REPARSE_POINT_ 0x000900ACu
#define FSCTL_SET_REPARSE_POINT_EX_ 0x0009040Cu
#define FSCTL_MANAGE_BYPASS_IO_ 0x00090448u

static NTSTATUS flt_validate_reparse_tag(ULONG tag, const GUID *guid)
{
  if (tag & 0x80000000u) {
    if (guid)
      return STATUS_IO_REPARSE_TAG_INVALID_;
  }
  else {
    if (!guid)
      return STATUS_IO_REPARSE_TAG_INVALID_;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltTagFile(PFLT_INSTANCE instance, PFILE_OBJECT file,
                          ULONG file_tag, GUID *guid, PVOID data_buffer,
                          USHORT data_buffer_length)
{
  if (!instance || !file)
    return STATUS_INVALID_PARAMETER;
  NTSTATUS st = flt_validate_reparse_tag(file_tag, guid);
  if (!NT_SUCCESS(st))
    return st;
  ULONG hdr_size = guid ? 0x18u : 0x08u;
  ULONG total = hdr_size + data_buffer_length;
  PUCHAR buf = ExAllocatePool2(POOL_FLAG_PAGED, total, FLT_RP_TAG);
  if (!buf)
    return STATUS_INSUFFICIENT_RESOURCES;
  memset(buf, 0, total);
  *(ULONG *)(buf + 0x00) = file_tag;
  *(USHORT *)(buf + 0x04) = data_buffer_length;
  *(USHORT *)(buf + 0x06) = 0;
  if (guid)
    memcpy(buf + 0x08, guid, sizeof(GUID));
  if (data_buffer && data_buffer_length)
    memcpy(buf + hdr_size, data_buffer, data_buffer_length);
  st = FltFsControlFile(instance, file, FSCTL_SET_REPARSE_POINT_, buf, total,
                        nullptr, 0, nullptr);
  ExFreePool(buf);
  return st;
}

NTSTATUS NTAPI FltTagFileEx(PFLT_INSTANCE instance, PFILE_OBJECT file,
                            ULONG file_tag, GUID *guid, PVOID data_buffer,
                            USHORT data_buffer_length, ULONG existing_file_tag,
                            GUID *existing_guid, ULONG flags)
{
  if (!instance || !file)
    return STATUS_INVALID_PARAMETER;
  NTSTATUS st = flt_validate_reparse_tag(file_tag, guid);
  if (!NT_SUCCESS(st))
    return st;
  if (existing_file_tag) {
    st = flt_validate_reparse_tag(existing_file_tag, existing_guid);
    if (!NT_SUCCESS(st))
      return st;
  }
  ULONG hdr_size = guid ? 0x38u : 0x28u;
  ULONG total = hdr_size + data_buffer_length;
  PUCHAR buf = ExAllocatePool2(POOL_FLAG_PAGED, total, FLT_RP_TAG);
  if (!buf)
    return STATUS_INSUFFICIENT_RESOURCES;
  memset(buf, 0, total);
  *(ULONG *)(buf + 0x00) = flags;
  *(ULONG *)(buf + 0x04) = existing_file_tag;
  if (existing_guid)
    memcpy(buf + 0x08, existing_guid, sizeof(GUID));
  *(ULONG *)(buf + 0x20) = file_tag;
  *(USHORT *)(buf + 0x24) = data_buffer_length;
  *(USHORT *)(buf + 0x26) = 0;
  if (guid)
    memcpy(buf + 0x28, guid, sizeof(GUID));
  if (data_buffer && data_buffer_length)
    memcpy(buf + hdr_size, data_buffer, data_buffer_length);
  st = FltFsControlFile(instance, file, FSCTL_SET_REPARSE_POINT_EX_, buf, total,
                        nullptr, 0, nullptr);
  ExFreePool(buf);
  return st;
}

NTSTATUS NTAPI FltUntagFile(PFLT_INSTANCE instance, PFILE_OBJECT file,
                            ULONG file_tag, GUID *guid)
{
  if (!instance || !file)
    return STATUS_INVALID_PARAMETER;
  NTSTATUS st = flt_validate_reparse_tag(file_tag, guid);
  if (!NT_SUCCESS(st))
    return st;
  ULONG total = guid ? 0x18u : 0x08u;
  UCHAR buf[0x18];
  memset(buf, 0, sizeof(buf));
  *(ULONG *)(buf + 0x00) = file_tag;
  if (guid)
    memcpy(buf + 0x08, guid, sizeof(GUID));
  return FltFsControlFile(instance, file, FSCTL_DELETE_REPARSE_POINT_, buf,
                          total, nullptr, 0, nullptr);
}

NTSTATUS NTAPI FltVetoBypassIo(PFLT_CALLBACK_DATA data,
                               const FLT_RELATED_OBJECTS *related,
                               NTSTATUS operation_status,
                               PCUNICODE_STRING failure_reason)
{
  if (!data || !data->Iopb || !related || !related->Filter)
    return STATUS_NOT_SUPPORTED;
  FLT_IO_PARAMETER_BLOCK *iopb = data->Iopb;
  if (iopb->MajorFunction != IRP_MJ_FILE_SYSTEM_CONTROL)
    return STATUS_NOT_SUPPORTED;
  UCHAR *p = iopb->Parameters;
  ULONG out_len = *(ULONG *)(p + 0x00);
  ULONG in_len = *(ULONG *)(p + 0x08);
  ULONG fsctl = *(ULONG *)(p + 0x10);
  PVOID sys_buf = *(PVOID *)(p + 0x18);
  if (fsctl != FSCTL_MANAGE_BYPASS_IO_)
    return STATUS_NOT_SUPPORTED;
  if (in_len < 0x18u || !sys_buf)
    return STATUS_INVALID_BUFFER_SIZE_;

  ULONG op = *(ULONG *)sys_buf;
  if (((op - 1u) & ~6u) != 0 || op == 5u)
    return STATUS_NOT_SUPPORTED;
  if (data->Flags & (FLTFL_CALLBACK_DATA_POST_OPERATION |
                     FLTFL_CALLBACK_DATA_DRAINING_IO))
    return STATUS_NOT_SUPPORTED;
  if (NT_SUCCESS(operation_status))
    return STATUS_INVALID_PARAMETER_3_;
  if (!failure_reason || !failure_reason->Buffer ||
      !failure_reason->MaximumLength)
    return STATUS_INVALID_PARAMETER_4_;

  if (out_len >= 0x160u) {
    PUCHAR out = sys_buf;
    memset(out, 0, out_len);
    *(ULONG *)(out + 0x00) = op;
    *(ULONG *)(out + 0x04) = 0;
    *(NTSTATUS *)(out + 0x18) = operation_status;

    const WCHAR *fname = nullptr;
    USHORT fname_bytes = 0;
    flt_filter_leaf_name(related->Filter, &fname, &fname_bytes);
    USHORT fname_chars = fname_bytes / sizeof(WCHAR);
    if (fname_chars > 32u)
      fname_chars = 32u;
    *(USHORT *)(out + 0x1C) = fname_chars;
    if (fname_chars)
      memcpy(out + 0x1E, fname, (SIZE_T)fname_chars * sizeof(WCHAR));

    USHORT rchars = failure_reason->Length / sizeof(WCHAR);
    if (rchars > 128u)
      rchars = 128u;
    *(USHORT *)(out + 0x5E) = rchars;
    if (rchars)
      memcpy(
        out + 0x60, failure_reason->Buffer, (SIZE_T)rchars * sizeof(WCHAR)
      );
  }
  return STATUS_SUCCESS;
}

static const GUID g_ecp_query_on_create = {
  0x1aca62e9u, 0xabb4u, 0x4ff2u,
  {0xbb, 0x5c, 0x1c, 0x79, 0x02, 0x5e, 0x41, 0x7f}
};

PVOID NTAPI FltRetrieveFileInfoOnCreateCompletion(PFLT_FILTER filter,
                                                  PFLT_CALLBACK_DATA data,
                                                  ULONG info_class,
                                                  PULONG ret_info_size)
{
  if (ret_info_size)
    *ret_info_size = 0;
  if (!data || !data->Iopb || !ret_info_size)
    return nullptr;
  PECP_LIST ecp_list = nullptr;
  if (!NT_SUCCESS(FltGetEcpListFromCallbackData(filter, data, &ecp_list)) ||
      !ecp_list)
    return nullptr;
  PUCHAR qoc = nullptr;
  if (!NT_SUCCESS(FltFindExtraCreateParameter(filter, ecp_list,
                                              &g_ecp_query_on_create,
                                              (PVOID *)&qoc, nullptr)) ||
      !qoc)
    return nullptr;
  if (!FsRtlIsEcpAcknowledged(qoc))
    return nullptr;

  ULONG processed = *(ULONG *)(qoc + 0x04);
  ULONG with_errors = *(ULONG *)(qoc + 0x08);
  ULONG with_no_data = *(ULONG *)(qoc + 0x0C);
  if (!(processed & info_class) || (with_errors & info_class) ||
      (with_no_data & info_class))
    return nullptr;

  switch (info_class) {
  case 0x01u:
    *ret_info_size = 0x48u;
    return qoc + 0x10;
  case 0x02u:
    *ret_info_size = 0x1Cu;
    return qoc + 0x58;
  case 0x04u:
    *ret_info_size = 0x10u;
    return qoc + 0x78;
  case 0x08u:
    *ret_info_size = 0x18u;
    return qoc + 0x98;
  case 0x10u:
    *ret_info_size = 0x10u;
    return qoc + 0xB8;
  default:
    return nullptr;
  }
}

/* ---------------- callback data alloc, i/o execution, cancel & redirection */

/* with no instance, the request goes straight to the file system. */
static NTSTATUS flt_new_callback_data(PFLT_INSTANCE instance, PFILE_OBJECT file,
                                      PFLT_CALLBACK_DATA *out)
{
  if (instance && instance->Hdr.Magic != FLT_MAGIC_INSTANCE)
    return STATUS_INVALID_PARAMETER;
  FLT_CBD_WRAPPER *w =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*w), FLT_TAG);
  if (!w)
    return STATUS_INSUFFICIENT_RESOURCES;
  flt_cbd_init_wrapper(w, nullptr);
  w->WrapperFlags = FLT_CBD_FLAG_ALLOCATED;
  if (instance)
    FltObjectReference(instance);
  w->AllocInstance = instance;
  w->Data.Flags = FLTFL_CALLBACK_DATA_IRP_OPERATION |
                  FLTFL_CALLBACK_DATA_GENERATED_IO;
  w->Data.Thread = PsGetCurrentThread();
  w->Data.RequestorMode = KernelMode;
  w->InlineIopb.TargetInstance = instance;
  w->InlineIopb.TargetFileObject = file;
  *out = &w->Data;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltAllocateCallbackDataEx(PFLT_INSTANCE instance,
                                         PFILE_OBJECT file_object, ULONG flags,
                                         PFLT_CALLBACK_DATA *ret_data)
{
  (void)flags;
  if (!ret_data)
    return STATUS_INVALID_PARAMETER;
  *ret_data = nullptr;
  if (!instance)
    return STATUS_INVALID_PARAMETER;
  return flt_new_callback_data(instance, file_object, ret_data);
}

NTSTATUS NTAPI FltAllocateCallbackData(PFLT_INSTANCE instance,
                                       PFILE_OBJECT file_object,
                                       PFLT_CALLBACK_DATA *ret_data)
{
  return FltAllocateCallbackDataEx(instance, file_object, 0, ret_data);
}

void NTAPI FltFreeCallbackData(PFLT_CALLBACK_DATA data)
{
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w || !(w->WrapperFlags & FLT_CBD_FLAG_ALLOCATED))
    return;
  if (w->LockedMdl) {
    if (w->LockedMdl->MdlFlags & MDL_PAGES_LOCKED)
      MmUnlockPages(w->LockedMdl);
    IoFreeMdl(w->LockedMdl);
    w->LockedMdl = nullptr;
  }
  if (w->AllocInstance) {
    FltObjectDereference(w->AllocInstance);
    w->AllocInstance = nullptr;
  }
  w->Magic = 0;
  ExFreePool(w);
}

static NTSTATUS flt_exec_cbd_irp(PFLT_CALLBACK_DATA data)
{
  FLT_IO_PARAMETER_BLOCK *iopb = data->Iopb;
  PFLT_INSTANCE inst = iopb->TargetInstance;
  PFILE_OBJECT file = iopb->TargetFileObject;
  UCHAR *p = iopb->Parameters;
  NTSTATUS st = STATUS_NOT_SUPPORTED;
  ULONG returned = 0;

  switch (iopb->MajorFunction) {
  case IRP_MJ_READ:
  case IRP_MJ_WRITE:
  case IRP_MJ_QUERY_INFORMATION:
    return flt_send_below(data);
  case IRP_MJ_SET_INFORMATION: {
    ULONG len = *(ULONG *)(p + 0x00);
    FILE_INFORMATION_CLASS klass = *(FILE_INFORMATION_CLASS *)(p + 0x08);
    PVOID buf = *(PVOID *)(p + 0x20);
    st = FltSetInformationFile(inst, file, buf, len, klass);
    data->IoStatus.Status = st;
    data->IoStatus.Information = 0;
    return st;
  }
  case IRP_MJ_QUERY_VOLUME_INFORMATION: {
    ULONG len = *(ULONG *)(p + 0x00);
    FS_INFORMATION_CLASS klass = *(FS_INFORMATION_CLASS *)(p + 0x08);
    PVOID buf = *(PVOID *)(p + 0x10);
    if (file) {
      st = FltQueryVolumeInformationFile(inst, file, buf, len, klass,
                                         &returned);
      data->IoStatus.Status = st;
      data->IoStatus.Information = returned;
    }
    else {
      st = FltQueryVolumeInformation(inst, &data->IoStatus, buf, len, klass);
    }
    return st;
  }
  case IRP_MJ_FLUSH_BUFFERS: {
    st = FltFlushBuffers2(inst, file, iopb->OperationFlags, data);
    data->IoStatus.Status = st;
    data->IoStatus.Information = 0;
    return st;
  }
  case IRP_MJ_DIRECTORY_CONTROL: {
    if (iopb->MinorFunction == IRP_MN_QUERY_DIRECTORY) {
      ULONG len = *(ULONG *)(p + 0x00);
      PUNICODE_STRING name = *(PUNICODE_STRING *)(p + 0x08);
      FILE_INFORMATION_CLASS klass = *(FILE_INFORMATION_CLASS *)(p + 0x10);
      PVOID buf = *(PVOID *)(p + 0x20);
      PMDL mdl = *(PMDL *)(p + 0x28);
      if (!buf && mdl)
        buf = flt_mdl_va(mdl);
      st = FltQueryDirectoryFileEx(inst, file, buf, len, klass,
                                   iopb->OperationFlags, name, &returned);
      data->IoStatus.Status = st;
      data->IoStatus.Information = returned;
      return st;
    }
    break;
  }
  case IRP_MJ_FILE_SYSTEM_CONTROL:
  case IRP_MJ_DEVICE_CONTROL:
  case IRP_MJ_INTERNAL_DEVICE_CONTROL: {
    ULONG out_len = *(ULONG *)(p + 0x00);
    ULONG in_len = *(ULONG *)(p + 0x08);
    ULONG code = *(ULONG *)(p + 0x10);
    ULONG method = code & 3u;
    PVOID in_buf = *(PVOID *)(p + 0x18);
    PVOID out_buf = nullptr;
    if (method == METHOD_BUFFERED) {
      out_buf = in_buf;
    }
    else {
      out_buf = *(PVOID *)(p + 0x20);
      PMDL mdl = *(PMDL *)(p + 0x28);
      if (!out_buf && mdl)
        out_buf = flt_mdl_va(mdl);
    }
    if (iopb->MajorFunction == IRP_MJ_FILE_SYSTEM_CONTROL) {
      st = FltFsControlFile(inst, file, code, in_buf, in_len, out_buf, out_len,
                            &returned);
    }
    else {
      st = FltDeviceIoControlFile(inst, file, code, in_buf, in_len, out_buf,
                                  out_len, &returned);
    }
    data->IoStatus.Status = st;
    data->IoStatus.Information = returned;
    return st;
  }
  case IRP_MJ_QUERY_EA: {
    ULONG len = *(ULONG *)(p + 0x00);
    PVOID ea_list = *(PVOID *)(p + 0x08);
    ULONG ea_list_len = *(ULONG *)(p + 0x10);
    ULONG ea_index = *(ULONG *)(p + 0x18);
    PVOID buf = *(PVOID *)(p + 0x20);
    PMDL mdl = *(PMDL *)(p + 0x28);
    if (!buf && mdl)
      buf = flt_mdl_va(mdl);
    BOOLEAN single = (iopb->OperationFlags & SL_RETURN_SINGLE_ENTRY) != 0;
    BOOLEAN restart = (iopb->OperationFlags & SL_RESTART_SCAN) != 0;
    PULONG idx_ptr = (iopb->OperationFlags & SL_INDEX_SPECIFIED) ? &ea_index
                                                                 : nullptr;
    st = FltQueryEaFile(inst, file, buf, len, single, ea_list, ea_list_len,
                        idx_ptr, restart, &returned);
    data->IoStatus.Status = st;
    data->IoStatus.Information = returned;
    return st;
  }
  case IRP_MJ_SET_EA: {
    ULONG len = *(ULONG *)(p + 0x00);
    PVOID buf = *(PVOID *)(p + 0x08);
    PMDL mdl = *(PMDL *)(p + 0x10);
    if (!buf && mdl)
      buf = flt_mdl_va(mdl);
    st = FltSetEaFile(inst, file, buf, len);
    data->IoStatus.Status = st;
    data->IoStatus.Information = 0;
    return st;
  }
  case IRP_MJ_QUERY_SECURITY: {
    SECURITY_INFORMATION si = *(SECURITY_INFORMATION *)(p + 0x00);
    ULONG len = *(ULONG *)(p + 0x08);
    PVOID buf = *(PVOID *)(p + 0x10);
    PMDL mdl = *(PMDL *)(p + 0x18);
    if (!buf && mdl)
      buf = flt_mdl_va(mdl);
    st = FltQuerySecurityObject(inst, file, si, buf, len, &returned);
    data->IoStatus.Status = st;
    data->IoStatus.Information = returned;
    return st;
  }
  case IRP_MJ_SET_SECURITY: {
    SECURITY_INFORMATION si = *(SECURITY_INFORMATION *)(p + 0x00);
    PSECURITY_DESCRIPTOR sd = *(PSECURITY_DESCRIPTOR *)(p + 0x08);
    st = FltSetSecurityObject(inst, file, si, sd);
    data->IoStatus.Status = st;
    data->IoStatus.Information = 0;
    return st;
  }
  default:
    break;
  }

  PDEVICE_OBJECT dev = nullptr;
  if (inst && inst->Hdr.Magic == FLT_MAGIC_INSTANCE && inst->Volume)
    dev = inst->Volume->DeviceObject;
  if (!dev && file)
    dev = file->DeviceObject;
  if (!dev) {
    data->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
    data->IoStatus.Information = 0;
    return STATUS_INVALID_DEVICE_REQUEST;
  }

  PIRP irp = IoAllocateIrp(dev->StackSize, FALSE);
  if (!irp) {
    data->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
    data->IoStatus.Information = 0;
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  KEVENT ev;
  KeInitializeEvent(&ev, NotificationEvent, FALSE);
  IO_STATUS_BLOCK iosb = {};
  irp->UserEvent = &ev;
  irp->UserIosb = &iosb;
  irp->RequestorMode = data->RequestorMode;
  irp->Flags = iopb->IrpFlags | IRP_SYNCHRONOUS_API;
  irp->Tail.Overlay.Thread =
      data->Thread ? data->Thread : PsGetCurrentThread();
  irp->Tail.Overlay.OriginalFileObject = file;
  PIO_STACK_LOCATION stack = IoGetNextIrpStackLocation(irp);
  memset(stack, 0, sizeof(*stack));
  stack->MajorFunction = iopb->MajorFunction;
  stack->MinorFunction = iopb->MinorFunction;
  stack->Flags = iopb->OperationFlags;
  stack->FileObject = file;
  st = IofCallDriver(dev, irp);
  if (st == STATUS_PENDING) {
    KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, nullptr);
    st = iosb.Status;
  }
  data->IoStatus = iosb;
  IoFreeIrp(irp);
  return st;
}

void NTAPI FltPerformSynchronousIo(PFLT_CALLBACK_DATA data)
{
  if (!data || !data->Iopb)
    return;
  flt_exec_cbd_irp(data);
}

typedef struct _FLT_ASYNC_IO_CTX {
  WORK_QUEUE_ITEM WorkItem;
  PFLT_CALLBACK_DATA Data;
  PFLT_COMPLETED_ASYNC_IO_CALLBACK Callback;
  PVOID Context;
} FLT_ASYNC_IO_CTX;

static void NTAPI flt_async_io_worker(PVOID param)
{
  FLT_ASYNC_IO_CTX *ctx = param;
  flt_exec_cbd_irp(ctx->Data);
  if (ctx->Callback)
    ctx->Callback(ctx->Data, ctx->Context);
  ExFreePool(ctx);
}

NTSTATUS NTAPI FltPerformAsynchronousIo(
    PFLT_CALLBACK_DATA data, PFLT_COMPLETED_ASYNC_IO_CALLBACK callback_routine,
    PVOID callback_context)
{
  if (!data || !data->Iopb)
    return STATUS_INVALID_PARAMETER;
  if (KeGetCurrentIrql() >= DISPATCH_LEVEL) {
    FLT_ASYNC_IO_CTX *ctx =
        ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ctx), FLT_TAG);
    if (!ctx)
      return STATUS_INSUFFICIENT_RESOURCES;
    memset(ctx, 0, sizeof(*ctx));
    ctx->Data = data;
    ctx->Callback = callback_routine;
    ctx->Context = callback_context;
    ctx->WorkItem.WorkerRoutine = flt_async_io_worker;
    ctx->WorkItem.Parameter = ctx;
    ExQueueWorkItem(&ctx->WorkItem, 1u);
    return STATUS_PENDING;
  }
  flt_exec_cbd_irp(data);
  if (callback_routine)
    callback_routine(data, callback_context);
  return STATUS_SUCCESS;
}

void NTAPI FltReissueSynchronousIo(PFLT_INSTANCE initiating_instance,
                                   PFLT_CALLBACK_DATA data)
{
  if (!data || !data->Iopb)
    return;
  if (initiating_instance)
    data->Iopb->TargetInstance = initiating_instance;
  data->Flags |= FLTFL_CALLBACK_DATA_REISSUED_IO;
  FltClearCallbackDataDirty(data);
  FltPerformSynchronousIo(data);
}

BOOLEAN NTAPI FltCancelIo(PFLT_CALLBACK_DATA data)
{
  if (!data)
    return FALSE;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w)
    return FALSE;
  w->Canceled = TRUE;

  if (w->Cbdq) {
    PFLT_CALLBACK_DATA_QUEUE cbdq = w->Cbdq;
    KIRQL irql = 0;
    cbdq->Acquire(cbdq, &irql);
    if (w->Cbdq == cbdq) {
      PFLT_CALLBACK_DATA_QUEUE_IO_CONTEXT ctx = w->CbdqContext;
      cbdq->RemoveIo(cbdq, data);
      if (ctx) {
        ctx->Cbd = nullptr;
        ctx->Cbdq = nullptr;
      }
      w->Cbdq = nullptr;
      w->CbdqContext = nullptr;
      cbdq->Release(cbdq, irql);
      cbdq->CompleteCanceledIo(cbdq, data);
      FltObjectDereference(cbdq->Instance);
      return TRUE;
    }
    cbdq->Release(cbdq, irql);
  }

  if (w->Irp)
    return IoCancelIrp(w->Irp);
  return TRUE;
}

BOOLEAN NTAPI FltIsIoCanceled(PFLT_CALLBACK_DATA data)
{
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w)
    return FALSE;
  if (w->Canceled)
    return TRUE;
  if (w->Irp && w->Irp->Cancel)
    return TRUE;
  return FALSE;
}

void NTAPI FltCompletePendedPreOperation(PFLT_CALLBACK_DATA data,
                                         ULONG callback_status, PVOID context)
{
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w)
    return;
  w->PendingStatus = callback_status;
  w->PendingContext = context;
  if (w->PendingInitialized)
    KeSetEvent(&w->PendingEvent, IO_NO_INCREMENT, FALSE);
}

void NTAPI FltCompletePendedPostOperation(PFLT_CALLBACK_DATA data)
{
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w)
    return;
  if (w->PendingInitialized)
    KeSetEvent(&w->PendingEvent, IO_NO_INCREMENT, FALSE);
}

typedef struct _FLT_SAFE_POST_CTX {
  WORK_QUEUE_ITEM WorkItem;
  PFLT_CALLBACK_DATA Data;
  FLT_RELATED_OBJECTS Related;
  PVOID CompletionContext;
  ULONG Flags;
  PFLT_POST_OPERATION_CALLBACK SafeCallback;
} FLT_SAFE_POST_CTX;

static void NTAPI flt_safe_post_worker(PVOID param)
{
  FLT_SAFE_POST_CTX *ctx = param;
  ULONG st = ctx->SafeCallback(ctx->Data, &ctx->Related, ctx->CompletionContext,
                               ctx->Flags);
  if (st != FLT_POSTOP_MORE_PROCESSING_REQUIRED)
    FltCompletePendedPostOperation(ctx->Data);
  ExFreePool(ctx);
}

BOOLEAN NTAPI FltDoCompletionProcessingWhenSafe(
    PFLT_CALLBACK_DATA data, const FLT_RELATED_OBJECTS *related,
    PVOID completion_context, ULONG flags,
    PFLT_POST_OPERATION_CALLBACK safe_post_callback, PULONG ret_post_status)
{
  if (!data || !related || !safe_post_callback || !ret_post_status)
    return FALSE;
  if (KeGetCurrentIrql() < DISPATCH_LEVEL) {
    *ret_post_status =
        safe_post_callback(data, related, completion_context, flags);
    return TRUE;
  }
  if (data->Iopb && (data->Iopb->IrpFlags & IRP_PAGING_IO))
    return FALSE;
  FLT_SAFE_POST_CTX *ctx =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ctx), FLT_TAG);
  if (!ctx)
    return FALSE;
  memset(ctx, 0, sizeof(*ctx));
  ctx->Data = data;
  ctx->Related = *related;
  ctx->CompletionContext = completion_context;
  ctx->Flags = flags;
  ctx->SafeCallback = safe_post_callback;
  ctx->WorkItem.WorkerRoutine = flt_safe_post_worker;
  ctx->WorkItem.Parameter = ctx;
  ExQueueWorkItem(&ctx->WorkItem, 1u);
  *ret_post_status = FLT_POSTOP_MORE_PROCESSING_REQUIRED;
  return TRUE;
}

NTSTATUS NTAPI FltIsIoRedirectionAllowed(PFLT_INSTANCE source_instance,
                                         PFLT_INSTANCE target_instance,
                                         PBOOLEAN redirection_allowed)
{
  if (!source_instance || source_instance->Hdr.Magic != FLT_MAGIC_INSTANCE ||
      !target_instance || target_instance->Hdr.Magic != FLT_MAGIC_INSTANCE ||
      !redirection_allowed)
    return STATUS_INVALID_PARAMETER;
  if (source_instance->Filter != target_instance->Filter ||
      source_instance->Volume == target_instance->Volume)
    return STATUS_NOT_SUPPORTED;
  PDEVICE_OBJECT src_dev =
      source_instance->Volume ? source_instance->Volume->DeviceObject : nullptr;
  PDEVICE_OBJECT dst_dev =
      target_instance->Volume ? target_instance->Volume->DeviceObject : nullptr;
  if (!src_dev || !dst_dev)
    return STATUS_NOT_SUPPORTED;
  *redirection_allowed = src_dev->StackSize >= dst_dev->StackSize;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltIsIoRedirectionAllowedForOperation(
    PFLT_CALLBACK_DATA data, PFLT_INSTANCE target_instance,
    PBOOLEAN redirection_allowed_this_io, PBOOLEAN redirection_allowed_all_io)
{
  if (!data || !data->Iopb || !target_instance ||
      target_instance->Hdr.Magic != FLT_MAGIC_INSTANCE ||
      !redirection_allowed_this_io)
    return STATUS_INVALID_PARAMETER;
  PFLT_INSTANCE src_inst = data->Iopb->TargetInstance;
  if (!src_inst || src_inst->Hdr.Magic != FLT_MAGIC_INSTANCE)
    return STATUS_NOT_SUPPORTED;
  if (src_inst->Filter != target_instance->Filter ||
      src_inst->Volume == target_instance->Volume)
    return STATUS_NOT_SUPPORTED;
  PDEVICE_OBJECT src_dev =
      src_inst->Volume ? src_inst->Volume->DeviceObject : nullptr;
  PDEVICE_OBJECT dst_dev =
      target_instance->Volume ? target_instance->Volume->DeviceObject : nullptr;
  if (!src_dev || !dst_dev)
    return STATUS_NOT_SUPPORTED;

  BOOLEAN all_ok = src_dev->StackSize >= dst_dev->StackSize;
  BOOLEAN this_ok = FALSE;
  if (!(data->Flags & FLTFL_CALLBACK_DATA_DRAINING_IO)) {
    if (data->Flags & FLTFL_CALLBACK_DATA_IRP_OPERATION) {
      FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
      if (w && w->Irp)
        this_ok = w->Irp->CurrentLocation >= dst_dev->StackSize;
      else
        this_ok = all_ok;
    }
    else {
      this_ok = TRUE;
    }
  }
  *redirection_allowed_this_io = this_ok;
  if (redirection_allowed_all_io)
    *redirection_allowed_all_io = all_ok;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltAdjustDeviceStackSizeForIoRedirection(
    PFLT_INSTANCE source_instance, PFLT_INSTANCE target_instance,
    PBOOLEAN source_device_stack_size_modified)
{
  if (source_device_stack_size_modified)
    *source_device_stack_size_modified = FALSE;
  if (!source_instance || source_instance->Hdr.Magic != FLT_MAGIC_INSTANCE ||
      !target_instance || target_instance->Hdr.Magic != FLT_MAGIC_INSTANCE)
    return STATUS_INVALID_PARAMETER;
  if (source_instance->Filter != target_instance->Filter ||
      source_instance->Volume == target_instance->Volume)
    return STATUS_NOT_SUPPORTED;
  PDEVICE_OBJECT src_dev =
      source_instance->Volume ? source_instance->Volume->DeviceObject : nullptr;
  PDEVICE_OBJECT dst_dev =
      target_instance->Volume ? target_instance->Volume->DeviceObject : nullptr;
  if (!src_dev || !dst_dev)
    return STATUS_NOT_SUPPORTED;
  if (src_dev->StackSize < dst_dev->StackSize) {
    src_dev->StackSize = dst_dev->StackSize;
    if (source_device_stack_size_modified)
      *source_device_stack_size_modified = TRUE;
  }
  return STATUS_SUCCESS;
}

/* --------------------------- security descriptors, volume, filter, instance */

NTSTATUS NTAPI FltBuildDefaultSecurityDescriptor(
    PSECURITY_DESCRIPTOR *security_descriptor, ACCESS_MASK desired_access)
{
  if (!security_descriptor)
    return STATUS_INVALID_PARAMETER;
  *security_descriptor = nullptr;
  if (!SeExports || !SeExports->SeLocalSystemSid ||
      !SeExports->SeAliasAdminsSid)
    return STATUS_INSUFFICIENT_RESOURCES;

  ULONG sys_len = RtlLengthSid(SeExports->SeLocalSystemSid);
  ULONG adm_len = RtlLengthSid(SeExports->SeAliasAdminsSid);
  ULONG acl_size = (ULONG)sizeof(ACL) +
                   2u * ((ULONG)sizeof(ACCESS_ALLOWED_ACE) - sizeof(ULONG)) +
                   sys_len + adm_len;
  acl_size = (acl_size + 7u) & ~7u;
  ULONG sd_hdr = ((ULONG)sizeof(SECURITY_DESCRIPTOR) + 7u) & ~7u;
  PUCHAR buf = ExAllocatePool2(POOL_FLAG_PAGED, sd_hdr + acl_size, FLT_SD_TAG);
  if (!buf)
    return STATUS_INSUFFICIENT_RESOURCES;
  memset(buf, 0, sd_hdr + acl_size);

  PSECURITY_DESCRIPTOR sd = (PSECURITY_DESCRIPTOR)buf;
  PACL acl = (PACL)(buf + sd_hdr);
  NTSTATUS st = RtlCreateSecurityDescriptor(sd, SECURITY_DESCRIPTOR_REVISION);
  if (NT_SUCCESS(st))
    st = RtlCreateAcl(acl, acl_size, ACL_REVISION);
  if (NT_SUCCESS(st))
    st = RtlAddAccessAllowedAce(acl, ACL_REVISION, desired_access,
                                SeExports->SeLocalSystemSid);
  if (NT_SUCCESS(st))
    st = RtlAddAccessAllowedAce(acl, ACL_REVISION, desired_access,
                                SeExports->SeAliasAdminsSid);
  if (NT_SUCCESS(st))
    st = RtlSetDaclSecurityDescriptor(sd, TRUE, acl, FALSE);
  if (!NT_SUCCESS(st)) {
    ExFreePool(buf);
    return st;
  }
  *security_descriptor = sd;
  return STATUS_SUCCESS;
}

void NTAPI FltFreeSecurityDescriptor(PSECURITY_DESCRIPTOR security_descriptor)
{
  if (security_descriptor)
    ExFreePool(security_descriptor);
}

NTSTATUS NTAPI FltAttachVolume(PFLT_FILTER filter, PFLT_VOLUME volume,
                               PCUNICODE_STRING instance_name,
                               PFLT_INSTANCE *ret_instance)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER)
    return STATUS_INVALID_PARAMETER;
  ULONG flags = filter->DefaultInstanceFlags;
  if (instance_name && instance_name->Buffer && instance_name->Length) {
    flags = 0;
    PWCHAR key = flt_instance_key(filter, instance_name);
    if (key) {
      flt_read_reg_dword(key, L"Flags", &flags);
      ExFreePool(key);
    }
  }
  if (flags & INSTANCE_FLAG_DISABLE_MANUAL_ATTACHMENT) {
    if (ret_instance)
      *ret_instance = nullptr;
    return STATUS_FLT_DO_NOT_ATTACH;
  }
  return flt_attach_instance_ex(filter, volume, nullptr, instance_name, 0x02u,
                                TRUE, ret_instance);
}

NTSTATUS NTAPI FltAttachVolumeAtAltitude(PFLT_FILTER filter, PFLT_VOLUME volume,
                                         PCUNICODE_STRING altitude,
                                         PCUNICODE_STRING instance_name,
                                         PFLT_INSTANCE *ret_instance)
{
  if (!altitude || !altitude->Buffer || !altitude->Length)
    return STATUS_INVALID_PARAMETER;
  return flt_attach_instance_ex(filter, volume, altitude, instance_name, 0x02u,
                                TRUE, ret_instance);
}

NTSTATUS NTAPI FltDetachVolume(PFLT_FILTER filter, PFLT_VOLUME volume,
                               PCUNICODE_STRING instance_name)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !volume ||
      volume->Hdr.Magic != FLT_MAGIC_VOLUME)
    return STATUS_INVALID_PARAMETER;
  ensure_flt_lock();

  PFLT_INSTANCE target = nullptr;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = filter->Instances.Flink; e != &filter->Instances;
       e = e->Flink) {
    PFLT_INSTANCE inst = CONTAINING_RECORD(e, FLT_INSTANCE, FilterLinks);
    if (inst->Volume != volume || inst->Detached)
      continue;
    if (instance_name && instance_name->Length) {
      if (!inst->InstanceName.Length ||
          !RtlEqualUnicodeString(&inst->InstanceName, instance_name, TRUE))
        continue;
    }
    FltObjectReference(inst);
    target = inst;
    break;
  }
  ExReleaseFastMutex(&g_lock);

  if (!target)
    return STATUS_FLT_INSTANCE_NOT_FOUND;

  FLT_RELATED_OBJECTS related = {
    .Size = sizeof(related),
    .Filter = filter,
    .Volume = volume,
    .Instance = target,
  };
  if (filter->InstanceQueryTeardownCallback) {
    NTSTATUS qst = filter->InstanceQueryTeardownCallback(&related, 0x01u);
    if (!NT_SUCCESS(qst)) {
      FltObjectDereference(target);
      return qst;
    }
  }
  if (filter->InstanceTeardownStartCallback)
    filter->InstanceTeardownStartCallback(&related, 0x01u);

  ExAcquireFastMutex(&g_lock);
  if (!target->Detached) {
    target->Detached = TRUE;
    RemoveEntryList(&target->FilterLinks);
    RemoveEntryList(&target->VolumeLinks);
    if (target->InHash) {
      RemoveEntryList(&target->HashLinks);
      target->InHash = FALSE;
    }
    FltObjectDereference(target);
  }
  ExReleaseFastMutex(&g_lock);

  if (filter->InstanceTeardownCompleteCallback)
    filter->InstanceTeardownCompleteCallback(&related, 0x01u);
  FltObjectDereference(target);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltEnumerateFilterInformation(ULONG index, ULONG info_class,
                                             PVOID buffer, ULONG buffer_size,
                                             PULONG bytes_returned)
{
  if (!bytes_returned)
    return STATUS_INVALID_PARAMETER;
  *bytes_returned = 0;
  ensure_flt_lock();
  PFLT_FILTER target = nullptr;
  ULONG cur = 0;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_filters.Flink; e != &g_filters; e = e->Flink) {
    if (cur == index) {
      target = CONTAINING_RECORD(e, FLT_FILTER, Links);
      FltObjectReference(target);
      break;
    }
    cur++;
  }
  ExReleaseFastMutex(&g_lock);
  if (!target)
    return STATUS_NO_MORE_ENTRIES_;
  NTSTATUS st = FltGetFilterInformation(target, info_class, buffer, buffer_size,
                                        bytes_returned);
  FltObjectDereference(target);
  return st;
}

NTSTATUS NTAPI FltGetDeviceObject(PFLT_VOLUME volume,
                                  PDEVICE_OBJECT *device_object)
{
  if (!volume || volume->Hdr.Magic != FLT_MAGIC_VOLUME || !device_object)
    return STATUS_INVALID_PARAMETER;
  *device_object = nullptr;
  if (!volume->DeviceObject)
    return STATUS_FLT_NO_DEVICE_OBJECT;
  ObReferenceObject(volume->DeviceObject);
  *device_object = volume->DeviceObject;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetFileSystemType(PVOID flt_object, PULONG fs_type)
{
  if (!fs_type)
    return STATUS_INVALID_PARAMETER;
  *fs_type = FLT_FSTYPE_UNKNOWN;
  if (!flt_object)
    return STATUS_INVALID_PARAMETER;
  FLT_OBJ_HDR *hdr = flt_object;
  PFLT_VOLUME vol = nullptr;
  if (hdr->Magic == FLT_MAGIC_VOLUME)
    vol = flt_object;
  else if (hdr->Magic == FLT_MAGIC_INSTANCE)
    vol = ((PFLT_INSTANCE)flt_object)->Volume;
  else
    return STATUS_INVALID_PARAMETER;
  if (!vol)
    return STATUS_INVALID_PARAMETER;
  *fs_type = vol->FsType ? vol->FsType : FLT_FSTYPE_NTFS;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetFilterFromInstance(PFLT_INSTANCE instance,
                                        PFLT_FILTER *ret_filter)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !ret_filter)
    return STATUS_INVALID_PARAMETER;
  *ret_filter = nullptr;
  if (!instance->Filter)
    return STATUS_FLT_FILTER_NOT_FOUND;
  FltObjectReference(instance->Filter);
  *ret_filter = instance->Filter;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetFilterFromName(PCUNICODE_STRING filter_name,
                                    PFLT_FILTER *ret_filter)
{
  if (!filter_name || !filter_name->Buffer || !filter_name->Length ||
      !ret_filter)
    return STATUS_INVALID_PARAMETER;
  *ret_filter = nullptr;
  ensure_flt_lock();
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_filters.Flink; e != &g_filters; e = e->Flink) {
    PFLT_FILTER f = CONTAINING_RECORD(e, FLT_FILTER, Links);
    const WCHAR *leaf = nullptr;
    USHORT leaf_bytes = 0;
    flt_filter_leaf_name(f, &leaf, &leaf_bytes);
    UNICODE_STRING uleaf = {leaf_bytes, leaf_bytes, (PWSTR)leaf};
    if (RtlEqualUnicodeString(&uleaf, filter_name, TRUE) ||
        (f->Driver && f->Driver->DriverName.Length &&
         RtlEqualUnicodeString(&f->Driver->DriverName, filter_name, TRUE))) {
      FltObjectReference(f);
      *ret_filter = f;
      ExReleaseFastMutex(&g_lock);
      return STATUS_SUCCESS;
    }
  }
  ExReleaseFastMutex(&g_lock);
  return STATUS_FLT_FILTER_NOT_FOUND;
}

typedef struct _INSTANCE_BASIC_INFORMATION {
  ULONG NextEntryOffset;
  USHORT InstanceNameLength;
  USHORT InstanceNameBufferOffset;
} INSTANCE_BASIC_INFORMATION;
MIME_STATIC_ASSERT(sizeof(INSTANCE_BASIC_INFORMATION) == 0x08,
                   "INSTANCE_BASIC_INFORMATION");

typedef struct _INSTANCE_PARTIAL_INFORMATION {
  ULONG NextEntryOffset;
  USHORT InstanceNameLength;
  USHORT InstanceNameBufferOffset;
  USHORT AltitudeLength;
  USHORT AltitudeBufferOffset;
} INSTANCE_PARTIAL_INFORMATION;
MIME_STATIC_ASSERT(sizeof(INSTANCE_PARTIAL_INFORMATION) == 0x0C,
                   "INSTANCE_PARTIAL_INFORMATION");

typedef struct _INSTANCE_FULL_INFORMATION {
  ULONG NextEntryOffset;
  USHORT InstanceNameLength;
  USHORT InstanceNameBufferOffset;
  USHORT AltitudeLength;
  USHORT AltitudeBufferOffset;
  USHORT VolumeNameLength;
  USHORT VolumeNameBufferOffset;
  USHORT FilterNameLength;
  USHORT FilterNameBufferOffset;
} INSTANCE_FULL_INFORMATION;
MIME_STATIC_ASSERT(sizeof(INSTANCE_FULL_INFORMATION) == 0x14,
                   "INSTANCE_FULL_INFORMATION");

typedef struct _INSTANCE_AGGREGATE_STANDARD_INFORMATION {
  ULONG NextEntryOffset;
  ULONG Flags;
  ULONG MiniFlags;
  ULONG FrameID;
  ULONG VolumeFileSystemType;
  USHORT InstanceNameLength;
  USHORT InstanceNameBufferOffset;
  USHORT AltitudeLength;
  USHORT AltitudeBufferOffset;
  USHORT VolumeNameLength;
  USHORT VolumeNameBufferOffset;
  USHORT FilterNameLength;
  USHORT FilterNameBufferOffset;
} INSTANCE_AGGREGATE_STANDARD_INFORMATION;
MIME_STATIC_ASSERT(sizeof(INSTANCE_AGGREGATE_STANDARD_INFORMATION) == 0x24,
                   "INSTANCE_AGGREGATE_STANDARD_INFORMATION");

NTSTATUS NTAPI FltGetInstanceInformation(PFLT_INSTANCE instance,
                                         ULONG info_class, PVOID buffer,
                                         ULONG buffer_size,
                                         PULONG bytes_returned)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !bytes_returned)
    return STATUS_INVALID_PARAMETER;
  *bytes_returned = 0;

  const WCHAR *inst_name = instance->InstanceName.Buffer;
  USHORT inst_bytes = instance->InstanceName.Length;
  const WCHAR *alt = instance->Altitude.Buffer;
  USHORT alt_bytes = instance->Altitude.Length;
  const WCHAR *vol_name =
      instance->Volume ? instance->Volume->Name.Buffer : nullptr;
  USHORT vol_bytes = instance->Volume ? instance->Volume->Name.Length : 0;
  const WCHAR *flt_name = nullptr;
  USHORT flt_bytes = 0;
  if (instance->Filter)
    flt_filter_leaf_name(instance->Filter, &flt_name, &flt_bytes);

  if (info_class == 0u) {
    ULONG hdr = sizeof(INSTANCE_BASIC_INFORMATION);
    ULONG need = hdr + inst_bytes;
    *bytes_returned = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    INSTANCE_BASIC_INFORMATION *out = buffer;
    memset(out, 0, need);
    out->InstanceNameLength = inst_bytes;
    out->InstanceNameBufferOffset = (USHORT)hdr;
    if (inst_bytes)
      memcpy((PUCHAR)out + hdr, inst_name, inst_bytes);
    return STATUS_SUCCESS;
  }
  if (info_class == 1u) {
    ULONG hdr = sizeof(INSTANCE_PARTIAL_INFORMATION);
    ULONG need = hdr + inst_bytes + alt_bytes;
    *bytes_returned = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    INSTANCE_PARTIAL_INFORMATION *out = buffer;
    memset(out, 0, need);
    ULONG off = hdr;
    out->InstanceNameLength = inst_bytes;
    out->InstanceNameBufferOffset = (USHORT)off;
    if (inst_bytes)
      memcpy((PUCHAR)out + off, inst_name, inst_bytes);
    off += inst_bytes;
    out->AltitudeLength = alt_bytes;
    out->AltitudeBufferOffset = (USHORT)off;
    if (alt_bytes)
      memcpy((PUCHAR)out + off, alt, alt_bytes);
    return STATUS_SUCCESS;
  }
  if (info_class == 2u) {
    ULONG hdr = sizeof(INSTANCE_FULL_INFORMATION);
    ULONG need = hdr + inst_bytes + alt_bytes + vol_bytes + flt_bytes;
    *bytes_returned = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    INSTANCE_FULL_INFORMATION *out = buffer;
    memset(out, 0, need);
    ULONG off = hdr;
    out->InstanceNameLength = inst_bytes;
    out->InstanceNameBufferOffset = (USHORT)off;
    if (inst_bytes)
      memcpy((PUCHAR)out + off, inst_name, inst_bytes);
    off += inst_bytes;
    out->AltitudeLength = alt_bytes;
    out->AltitudeBufferOffset = (USHORT)off;
    if (alt_bytes)
      memcpy((PUCHAR)out + off, alt, alt_bytes);
    off += alt_bytes;
    out->VolumeNameLength = vol_bytes;
    out->VolumeNameBufferOffset = (USHORT)off;
    if (vol_bytes)
      memcpy((PUCHAR)out + off, vol_name, vol_bytes);
    off += vol_bytes;
    out->FilterNameLength = flt_bytes;
    out->FilterNameBufferOffset = (USHORT)off;
    if (flt_bytes)
      memcpy((PUCHAR)out + off, flt_name, flt_bytes);
    return STATUS_SUCCESS;
  }
  if (info_class == 3u) {
    ULONG hdr = sizeof(INSTANCE_AGGREGATE_STANDARD_INFORMATION);
    ULONG need = hdr + inst_bytes + alt_bytes + vol_bytes + flt_bytes;
    *bytes_returned = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    INSTANCE_AGGREGATE_STANDARD_INFORMATION *out = buffer;
    memset(out, 0, need);
    out->Flags = 1u;
    out->VolumeFileSystemType =
        instance->Volume && instance->Volume->FsType ? instance->Volume->FsType
                                                     : FLT_FSTYPE_NTFS;
    ULONG off = hdr;
    out->InstanceNameLength = inst_bytes;
    out->InstanceNameBufferOffset = (USHORT)off;
    if (inst_bytes)
      memcpy((PUCHAR)out + off, inst_name, inst_bytes);
    off += inst_bytes;
    out->AltitudeLength = alt_bytes;
    out->AltitudeBufferOffset = (USHORT)off;
    if (alt_bytes)
      memcpy((PUCHAR)out + off, alt, alt_bytes);
    off += alt_bytes;
    out->VolumeNameLength = vol_bytes;
    out->VolumeNameBufferOffset = (USHORT)off;
    if (vol_bytes)
      memcpy((PUCHAR)out + off, vol_name, vol_bytes);
    off += vol_bytes;
    out->FilterNameLength = flt_bytes;
    out->FilterNameBufferOffset = (USHORT)off;
    if (flt_bytes)
      memcpy((PUCHAR)out + off, flt_name, flt_bytes);
    return STATUS_SUCCESS;
  }
  return STATUS_INVALID_PARAMETER;
}

static BOOLEAN flt_ustr_eq_trim_slash(PCUNICODE_STRING a, PCUNICODE_STRING b)
{
  if (!a || !b || !a->Buffer || !b->Buffer)
    return FALSE;
  USHORT alen = a->Length;
  USHORT blen = b->Length;
  while (alen >= sizeof(WCHAR) && a->Buffer[alen / sizeof(WCHAR) - 1] == L'\\')
    alen -= sizeof(WCHAR);
  while (blen >= sizeof(WCHAR) && b->Buffer[blen / sizeof(WCHAR) - 1] == L'\\')
    blen -= sizeof(WCHAR);
  if (alen != blen)
    return FALSE;
  UNICODE_STRING ua = {alen, alen, a->Buffer};
  UNICODE_STRING ub = {blen, blen, b->Buffer};
  return RtlEqualUnicodeString(&ua, &ub, TRUE);
}

NTSTATUS NTAPI FltGetVolumeFromName(PFLT_FILTER filter,
                                    PCUNICODE_STRING volume_name,
                                    PFLT_VOLUME *ret_volume)
{
  if (!filter || filter->Hdr.Magic != FLT_MAGIC_FILTER || !volume_name ||
      !volume_name->Buffer || !volume_name->Length || !ret_volume)
    return STATUS_INVALID_PARAMETER;
  *ret_volume = nullptr;
  ensure_flt_lock();
  flt_discover_volumes();

  UNICODE_STRING lookup = *volume_name;
  WCHAR resolved_buf[256];
  UNICODE_STRING resolved = {0, sizeof(resolved_buf), resolved_buf};

  USHORT chars = lookup.Length / sizeof(WCHAR);
  while (chars > 0 && lookup.Buffer[chars - 1] == L'\\')
    chars--;
  UNICODE_STRING trimmed = {(USHORT)(chars * sizeof(WCHAR)),
                            (USHORT)(chars * sizeof(WCHAR)), lookup.Buffer};

  WCHAR dos_buf[16];
  UNICODE_STRING sym_query = trimmed;
  if (chars == 2 && trimmed.Buffer[1] == L':') {
    dos_buf[0] = L'\\';
    dos_buf[1] = L'?';
    dos_buf[2] = L'?';
    dos_buf[3] = L'\\';
    dos_buf[4] = trimmed.Buffer[0];
    dos_buf[5] = L':';
    dos_buf[6] = 0;
    sym_query = (UNICODE_STRING){12, 14, dos_buf};
  }

  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &sym_query,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                             nullptr);
  HANDLE sym = nullptr;
  if (NT_SUCCESS(ZwOpenSymbolicLinkObject(&sym, 0x1u, &oa))) {
    NTSTATUS st = ZwQuerySymbolicLinkObject(sym, &resolved, nullptr);
    ZwClose(sym);
    if (NT_SUCCESS(st) && resolved.Length)
      lookup = resolved;
  }

  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_volumes.Flink; e != &g_volumes; e = e->Flink) {
    PFLT_VOLUME v = CONTAINING_RECORD(e, FLT_VOLUME, Links);
    if (flt_ustr_eq_trim_slash(&v->Name, &lookup) ||
        flt_ustr_eq_trim_slash(&v->Name, volume_name) ||
        (v->GuidName.Length &&
         (flt_ustr_eq_trim_slash(&v->GuidName, &lookup) ||
          flt_ustr_eq_trim_slash(&v->GuidName, volume_name)))) {
      FltObjectReference(v);
      *ret_volume = v;
      ExReleaseFastMutex(&g_lock);
      return STATUS_SUCCESS;
    }
  }
  ExReleaseFastMutex(&g_lock);

  PFILE_OBJECT fo = nullptr;
  PDEVICE_OBJECT dev = nullptr;
  UNICODE_STRING dev_name = lookup;
  if (NT_SUCCESS(IoGetDeviceObjectPointer(&dev_name, FILE_READ_ATTRIBUTES, &fo,
                                          &dev)) &&
      dev) {
    PDEVICE_OBJECT fs_dev = fo ? IoGetRelatedDeviceObject(fo) : dev;
    PFLT_VOLUME v = flt_find_or_create_volume(fs_dev ? fs_dev : dev);
    if (fo)
      ObDereferenceObject(fo);
    if (v) {
      *ret_volume = v;
      return STATUS_SUCCESS;
    }
  }
  return STATUS_FLT_VOLUME_NOT_FOUND;
}

NTSTATUS NTAPI FltGetVolumeGuidName(PFLT_VOLUME volume,
                                    PUNICODE_STRING volume_guid_name,
                                    PULONG buffer_size_needed)
{
  if (!volume || volume->Hdr.Magic != FLT_MAGIC_VOLUME)
    return STATUS_INVALID_PARAMETER;
  if (!volume->GuidName.Length)
    flt_init_volume_guid_name(volume);
  ULONG need = volume->GuidName.Length;
  if (buffer_size_needed)
    *buffer_size_needed = need;
  if (!volume_guid_name)
    return buffer_size_needed ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
  if (!volume_guid_name->Buffer || volume_guid_name->MaximumLength < need)
    return STATUS_BUFFER_TOO_SMALL;
  memcpy(volume_guid_name->Buffer, volume->GuidName.Buffer, need);
  volume_guid_name->Length = (USHORT)need;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetVolumeInstanceFromName(PFLT_FILTER filter,
                                            PFLT_VOLUME volume,
                                            PCUNICODE_STRING instance_name,
                                            PFLT_INSTANCE *ret_instance)
{
  if (!ret_instance || (!filter && !volume))
    return STATUS_INVALID_PARAMETER;
  *ret_instance = nullptr;
  ensure_flt_lock();
  ExAcquireFastMutex(&g_lock);
  PLIST_ENTRY head = nullptr;
  BOOLEAN by_filter = FALSE;
  if (filter && filter->Hdr.Magic == FLT_MAGIC_FILTER) {
    head = &filter->Instances;
    by_filter = TRUE;
  }
  else if (volume && volume->Hdr.Magic == FLT_MAGIC_VOLUME) {
    head = &volume->Instances;
    by_filter = FALSE;
  }
  if (!head) {
    ExReleaseFastMutex(&g_lock);
    return STATUS_INVALID_PARAMETER;
  }
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    PFLT_INSTANCE inst =
        by_filter ? CONTAINING_RECORD(e, FLT_INSTANCE, FilterLinks)
                  : CONTAINING_RECORD(e, FLT_INSTANCE, VolumeLinks);
    if (inst->Detached)
      continue;
    if (volume && inst->Volume != volume)
      continue;
    if (filter && inst->Filter != filter)
      continue;
    if (instance_name && instance_name->Length) {
      if (!inst->InstanceName.Length ||
          !RtlEqualUnicodeString(&inst->InstanceName, instance_name, TRUE))
        continue;
    }
    FltObjectReference(inst);
    *ret_instance = inst;
    ExReleaseFastMutex(&g_lock);
    return STATUS_SUCCESS;
  }
  ExReleaseFastMutex(&g_lock);
  return STATUS_FLT_INSTANCE_NOT_FOUND;
}

NTSTATUS NTAPI FltIsVolumeSnapshot(PVOID flt_object,
                                   PBOOLEAN is_snapshot_volume)
{
  if (!flt_object || !is_snapshot_volume)
    return STATUS_INVALID_PARAMETER;
  FLT_OBJ_HDR *hdr = flt_object;
  PFLT_VOLUME vol = nullptr;
  if (hdr->Magic == FLT_MAGIC_VOLUME)
    vol = flt_object;
  else if (hdr->Magic == FLT_MAGIC_INSTANCE)
    vol = ((PFLT_INSTANCE)flt_object)->Volume;
  else
    return STATUS_INVALID_PARAMETER;
  if (!vol)
    return STATUS_INVALID_PARAMETER;
  *is_snapshot_volume = vol->IsSnapshot;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltIsVolumeWritable(PVOID flt_object, PBOOLEAN is_writable)
{
  if (!flt_object || !is_writable)
    return STATUS_INVALID_PARAMETER;
  FLT_OBJ_HDR *hdr = flt_object;
  PFLT_VOLUME vol = nullptr;
  if (hdr->Magic == FLT_MAGIC_VOLUME)
    vol = flt_object;
  else if (hdr->Magic == FLT_MAGIC_INSTANCE)
    vol = ((PFLT_INSTANCE)flt_object)->Volume;
  else
    return STATUS_INVALID_PARAMETER;
  if (!vol)
    return STATUS_INVALID_PARAMETER;
  *is_writable = vol->IsWritable;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltOpenVolume(PFLT_INSTANCE instance, PHANDLE volume_handle,
                             PFILE_OBJECT *volume_file_object)
{
  if (volume_handle)
    *volume_handle = nullptr;
  if (volume_file_object)
    *volume_file_object = nullptr;
  if (
    !instance ||
    instance->Hdr.Magic != FLT_MAGIC_INSTANCE ||
    !volume_handle ||
      !instance->Volume || !instance->Volume->Name.Length)
    return STATUS_INVALID_PARAMETER;

  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &instance->Volume->Name,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                             nullptr);
  IO_STATUS_BLOCK iosb = {};
  HANDLE h = nullptr;
  NTSTATUS st = ZwCreateFile(&h, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &oa, &iosb,
                             nullptr, 0,
                             FILE_SHARE_READ | FILE_SHARE_WRITE |
                                 FILE_SHARE_DELETE,
                             FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, nullptr,
                             0);
  if (!NT_SUCCESS(st))
    return st;
  if (volume_file_object) {
    st = ObReferenceObjectByHandle(h, FILE_READ_ATTRIBUTES, IoFileObjectType,
                                   KernelMode, (PVOID *)volume_file_object,
                                   nullptr);
    if (!NT_SUCCESS(st)) {
      ZwClose(h);
      return st;
    }
  }
  *volume_handle = h;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltCreateSystemVolumeInformationFolder(PFLT_INSTANCE instance)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE ||
      !instance->Volume || !instance->Volume->Name.Length)
    return STATUS_INVALID_PARAMETER;

  static const WCHAR svi_suffix[] = L"\\System Volume Information";
  USHORT suffix_bytes = (USHORT)(sizeof(svi_suffix) - sizeof(WCHAR));
  USHORT vol_bytes = instance->Volume->Name.Length;
  ULONG total = vol_bytes + suffix_bytes;
  if (total > 0xFFFEu)
    return STATUS_NAME_TOO_LONG;

  PWCHAR path_buf =
      ExAllocatePool2(POOL_FLAG_PAGED, total + sizeof(WCHAR), FLT_TAG);
  if (!path_buf)
    return STATUS_INSUFFICIENT_RESOURCES;
  memcpy(path_buf, instance->Volume->Name.Buffer, vol_bytes);
  memcpy((PUCHAR)path_buf + vol_bytes, svi_suffix, suffix_bytes);
  path_buf[total / sizeof(WCHAR)] = 0;

  UNICODE_STRING path = {(USHORT)total, (USHORT)(total + sizeof(WCHAR)),
                         path_buf};
  PSECURITY_DESCRIPTOR sd = nullptr;
  FltBuildDefaultSecurityDescriptor(&sd, FILE_ALL_ACCESS);
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &path,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                             sd);
  IO_STATUS_BLOCK iosb = {};
  HANDLE h = nullptr;
  NTSTATUS st = ZwCreateFile(
      &h, FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE, &oa,
      &iosb, nullptr, FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN_IF,
      FILE_DIRECTORY_FILE | FILE_OPEN_FOR_BACKUP_INTENT |
          FILE_SYNCHRONOUS_IO_NONALERT,
      nullptr, 0);
  if (NT_SUCCESS(st) && h)
    ZwClose(h);
  if (sd)
    FltFreeSecurityDescriptor(sd);
  ExFreePool(path_buf);
  return st;
}

/* ------------------------------------------- file names & name control */

NTSTATUS NTAPI FltParseFileName(PCUNICODE_STRING file_name,
                                PUNICODE_STRING extension,
                                PUNICODE_STRING stream,
                                PUNICODE_STRING final_component)
{
  if (!file_name)
    return STATUS_INVALID_PARAMETER;
  if (extension)
    *extension = (UNICODE_STRING){0, 0, nullptr};
  if (stream)
    *stream = (UNICODE_STRING){0, 0, nullptr};
  if (final_component)
    *final_component = (UNICODE_STRING){0, 0, nullptr};

  USHORT chars = file_name->Length / sizeof(WCHAR);
  if (!chars || !file_name->Buffer)
    return STATUS_SUCCESS;

  USHORT comp_start = 0;
  for (USHORT i = chars; i > 0; i--) {
    if (file_name->Buffer[i - 1] == L'\\') {
      comp_start = i;
      break;
    }
  }

  USHORT comp_chars = (USHORT)(chars - comp_start);
  if (final_component && comp_chars) {
    final_component->Buffer = file_name->Buffer + comp_start;
    final_component->Length = (USHORT)(comp_chars * sizeof(WCHAR));
    final_component->MaximumLength = final_component->Length;
  }

  USHORT stream_start = chars;
  for (USHORT i = comp_start; i < chars; i++) {
    if (file_name->Buffer[i] == L':') {
      stream_start = i;
      break;
    }
  }
  if (stream && stream_start < chars) {
    USHORT schars = (USHORT)(chars - stream_start);
    stream->Buffer = file_name->Buffer + stream_start;
    stream->Length = (USHORT)(schars * sizeof(WCHAR));
    stream->MaximumLength = stream->Length;
  }

  if (extension && stream_start > comp_start) {
    for (USHORT i = stream_start; i > comp_start; i--) {
      if (file_name->Buffer[i - 1] == L'.') {
        USHORT ext_chars = (USHORT)(stream_start - i);
        if (ext_chars) {
          extension->Buffer = file_name->Buffer + i;
          extension->Length = (USHORT)(ext_chars * sizeof(WCHAR));
          extension->MaximumLength = extension->Length;
        }
        break;
      }
    }
  }
  return STATUS_SUCCESS;
}

typedef struct _FLT_NAME_CONTROL {
  UNICODE_STRING Name;
} FLT_NAME_CONTROL, *PFLT_NAME_CONTROL;

typedef struct _FLT_NAME_BUF_TRACK {
  LIST_ENTRY Links;
  PVOID Buffer;
} FLT_NAME_BUF_TRACK;

static LIST_ENTRY g_name_ctrl_bufs = {&g_name_ctrl_bufs, &g_name_ctrl_bufs};

NTSTATUS NTAPI FltCheckAndGrowNameControl(PFLT_NAME_CONTROL name_ctrl,
                                          USHORT new_size)
{
  if (!name_ctrl)
    return STATUS_INVALID_PARAMETER;
  if (new_size > 0xFFFEu)
    return STATUS_NAME_TOO_LONG;
  if (name_ctrl->Name.MaximumLength >= new_size && name_ctrl->Name.Buffer)
    return STATUS_SUCCESS;

  ULONG alloc_bytes = (ULONG)new_size + 0x200u;
  if (alloc_bytes > 0xFFFEu)
    alloc_bytes = 0xFFFEu;
  PWCHAR new_buf =
      ExAllocatePool2(POOL_FLAG_PAGED, alloc_bytes + sizeof(WCHAR), FLT_TAG);
  if (!new_buf)
    return STATUS_INSUFFICIENT_RESOURCES;
  if (name_ctrl->Name.Buffer && name_ctrl->Name.Length) {
    USHORT copy_bytes = name_ctrl->Name.Length;
    if (copy_bytes > alloc_bytes)
      copy_bytes = (USHORT)alloc_bytes;
    memcpy(new_buf, name_ctrl->Name.Buffer, copy_bytes);
    new_buf[copy_bytes / sizeof(WCHAR)] = 0;
  }
  else {
    new_buf[0] = 0;
  }

  PVOID old_buf = name_ctrl->Name.Buffer;
  FLT_NAME_BUF_TRACK *track =
      ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*track), FLT_TAG);
  ensure_flt_lock();
  ExAcquireFastMutex(&g_lock);
  if (old_buf) {
    for (PLIST_ENTRY e = g_name_ctrl_bufs.Flink; e != &g_name_ctrl_bufs;
         e = e->Flink) {
      FLT_NAME_BUF_TRACK *t = CONTAINING_RECORD(e, FLT_NAME_BUF_TRACK, Links);
      if (t->Buffer == old_buf) {
        RemoveEntryList(&t->Links);
        ExFreePool(t);
        ExFreePool(old_buf);
        break;
      }
    }
  }
  if (track) {
    track->Buffer = new_buf;
    InsertTailList(&g_name_ctrl_bufs, &track->Links);
  }
  ExReleaseFastMutex(&g_lock);

  name_ctrl->Name.Buffer = new_buf;
  name_ctrl->Name.MaximumLength = (USHORT)alloc_bytes;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetTunneledName(PFLT_CALLBACK_DATA data,
                                  PFLT_FILE_NAME_INFORMATION file_name_info,
                                  PFLT_FILE_NAME_INFORMATION *ret_tunneled)
{
  if (!ret_tunneled)
    return STATUS_INVALID_PARAMETER;
  *ret_tunneled = nullptr;
  if (!data || !data->Iopb || !file_name_info)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

/* ------------------------------------------- transactions & enlistments */

typedef struct _FLT_TX_ENLISTMENT {
  LIST_ENTRY Links;
  PFLT_INSTANCE Instance;
  PVOID Transaction;
  PVOID Context;
  ULONG NotificationMask;
} FLT_TX_ENLISTMENT;

static LIST_ENTRY g_tx_enlistments = {&g_tx_enlistments, &g_tx_enlistments};

NTSTATUS NTAPI FltGetTransactionContext(PFLT_INSTANCE instance,
                                        PVOID transaction, PVOID *context)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !transaction)
    return STATUS_INVALID_PARAMETER;
  return flt_get_ctx_common(32u, transaction, instance->Filter, context);
}

NTSTATUS NTAPI FltSetTransactionContext(PFLT_INSTANCE instance,
                                        PVOID transaction, ULONG op,
                                        PVOID new_ctx, PVOID *old_ctx)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !transaction)
    return STATUS_INVALID_PARAMETER;
  return flt_set_ctx_common(32u, transaction, instance->Filter, op, new_ctx,
                            old_ctx);
}

NTSTATUS NTAPI FltEnlistInTransaction(PFLT_INSTANCE instance, PVOID transaction,
                                      PVOID transaction_context,
                                      ULONG notification_mask)
{
  if (notification_mask & 0xBFFFFFF0u)
    return STATUS_INVALID_PARAMETER_4_;
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !transaction ||
      !transaction_context)
    return STATUS_INVALID_PARAMETER;
  ensure_flt_lock();
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_tx_enlistments.Flink; e != &g_tx_enlistments;
       e = e->Flink) {
    FLT_TX_ENLISTMENT *en = CONTAINING_RECORD(e, FLT_TX_ENLISTMENT, Links);
    if (en->Instance == instance && en->Transaction == transaction) {
      if (en->NotificationMask & notification_mask) {
        ExReleaseFastMutex(&g_lock);
        return STATUS_FLT_ALREADY_ENLISTED;
      }
      en->NotificationMask |= notification_mask;
      ExReleaseFastMutex(&g_lock);
      return STATUS_SUCCESS;
    }
  }
  FLT_TX_ENLISTMENT *en =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*en), FLT_TAG);
  if (!en) {
    ExReleaseFastMutex(&g_lock);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  FltReferenceContext(transaction_context);
  en->Instance = instance;
  en->Transaction = transaction;
  en->Context = transaction_context;
  en->NotificationMask = notification_mask;
  InsertTailList(&g_tx_enlistments, &en->Links);
  ExReleaseFastMutex(&g_lock);
  return STATUS_SUCCESS;
}

/* ------ requestor, priority, activity id, irp extension, zeroing, locking */

HANDLE NTAPI FltGetRequestorProcessIdEx(PFLT_CALLBACK_DATA data)
{
  PEPROCESS proc = FltGetRequestorProcess(data);
  return proc ? PsGetProcessId(proc) : nullptr;
}

NTSTATUS NTAPI FltGetRequestorSessionId(PFLT_CALLBACK_DATA data,
                                        PULONG session_id)
{
  if (!session_id)
    return STATUS_INVALID_PARAMETER;
  if (!data || !data->Thread)
    return STATUS_UNSUCCESSFUL;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (w && w->Irp)
    return IoGetRequestorSessionId(w->Irp, session_id);
  PEPROCESS proc = IoThreadToProcess(data->Thread);
  if (!proc)
    return STATUS_UNSUCCESSFUL;
  *session_id = PsGetProcessSessionId(proc);
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI FltIs32bitProcess(PFLT_CALLBACK_DATA data)
{
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (w && w->Irp)
    return IoIs32bitProcess(w->Irp);
  PEPROCESS proc = FltGetRequestorProcess(data);
  return proc ? PsGetProcessWow64Process(proc) != nullptr : FALSE;
}

#define IO_PRIORITY_NORMAL_ 2u
#define IO_PRIORITY_TYPES_ 5u

ULONG NTAPI FltGetIoPriorityHintFromCallbackData(PFLT_CALLBACK_DATA data)
{
  if (!data)
    return IO_PRIORITY_NORMAL_;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (w) {
    if (w->Irp)
      return IoGetIoPriorityHint(w->Irp);
    if (w->HasIoPriority)
      return w->IoPriority;
  }
  return IO_PRIORITY_NORMAL_;
}

ULONG NTAPI FltGetIoPriorityHint(PFLT_CALLBACK_DATA data)
{
  if (!data)
    return IO_PRIORITY_NORMAL_;
  IO_PRIORITY_INFO info = {.Size = sizeof(info)};
  PFILE_OBJECT file = data->Iopb ? data->Iopb->TargetFileObject : nullptr;
  PETHREAD thread = data->Thread ? data->Thread : PsGetCurrentThread();
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (w && !w->Irp && w->HasIoPriority)
    return w->IoPriority;
  IoRetrievePriorityInfo(w ? w->Irp : nullptr, file, thread, &info);
  return info.IoPriority;
}

NTSTATUS NTAPI FltSetIoPriorityHintIntoCallbackData(PFLT_CALLBACK_DATA data,
                                                    ULONG priority_hint)
{
  if (!data || priority_hint >= IO_PRIORITY_TYPES_)
    return STATUS_INVALID_PARAMETER;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w)
    return STATUS_INVALID_PARAMETER;
  w->IoPriority = priority_hint;
  w->HasIoPriority = TRUE;
  if (w->Irp)
    return IoSetIoPriorityHint(w->Irp, priority_hint);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltSetIoPriorityHintIntoFileObject(PFILE_OBJECT file_object,
                                                  ULONG priority_hint)
{
  if (!file_object || priority_hint >= IO_PRIORITY_TYPES_)
    return STATUS_INVALID_PARAMETER;
  return IoSetIoPriorityHintIntoFileObject(file_object, priority_hint);
}

NTSTATUS NTAPI FltSetIoPriorityHintIntoThread(PETHREAD thread,
                                              ULONG priority_hint)
{
  if (!thread || priority_hint >= IO_PRIORITY_TYPES_)
    return STATUS_INVALID_PARAMETER;
  return IoSetIoPriorityHintIntoThread(thread, priority_hint);
}

NTSTATUS NTAPI FltRetrieveIoPriorityInfo(PFLT_CALLBACK_DATA data,
                                         PFILE_OBJECT file_object,
                                         PETHREAD thread,
                                         PIO_PRIORITY_INFO priority_info)
{
  if (!priority_info || priority_info->Size < sizeof(IO_PRIORITY_INFO))
    return STATUS_INVALID_PARAMETER;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  PIRP irp = w ? w->Irp : nullptr;
  PFILE_OBJECT file =
      file_object ? file_object
                  : (data && data->Iopb ? data->Iopb->TargetFileObject
                                        : nullptr);
  PETHREAD th = thread ? thread : (data ? data->Thread : nullptr);
  NTSTATUS st = IoRetrievePriorityInfo(irp, file, th, priority_info);
  if (NT_SUCCESS(st) && w && !w->Irp && w->HasIoPriority)
    priority_info->IoPriority = w->IoPriority;
  return st;
}

NTSTATUS NTAPI FltGetActivityIdCallbackData(PFLT_CALLBACK_DATA data, GUID *guid)
{
  if (!data || !guid)
    return STATUS_INVALID_PARAMETER;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w)
    return STATUS_NOT_FOUND;
  if (w->Irp)
    return IoGetActivityIdIrp(w->Irp, guid);
  if (!w->HasActivityId)
    return STATUS_NOT_FOUND;
  *guid = w->ActivityId;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltPropagateActivityIdToThread(PFLT_CALLBACK_DATA data,
                                              GUID *propagate_id,
                                              const GUID **original_id)
{
  if (!data || !propagate_id || !original_id)
    return STATUS_INVALID_PARAMETER;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w)
    return STATUS_NOT_FOUND;
  if (w->Irp)
    return IoPropagateActivityIdToThread(w->Irp, propagate_id, original_id);
  if (!w->HasActivityId)
    return STATUS_NOT_FOUND;
  *propagate_id = w->ActivityId;
  *original_id = IoSetActivityIdThread(propagate_id);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltPropagateIrpExtension(PFLT_CALLBACK_DATA source_data,
                                        PFLT_CALLBACK_DATA target_data,
                                        ULONG flags)
{
  if (!source_data || !target_data)
    return STATUS_INVALID_PARAMETER;
  FLT_CBD_WRAPPER *sw = flt_cbd_wrap(source_data);
  FLT_CBD_WRAPPER *tw = flt_cbd_wrap(target_data);
  if (!sw || !tw)
    return STATUS_INVALID_PARAMETER;
  if (sw->Irp && tw->Irp) {
    IoPropagateIrpExtension(sw->Irp, tw->Irp, flags);
    return STATUS_SUCCESS;
  }
  if (sw->Irp) {
    GUID id;
    if (NT_SUCCESS(IoGetActivityIdIrp(sw->Irp, &id))) {
      tw->ActivityId = id;
      tw->HasActivityId = TRUE;
    }
    ULONG zoff = 0;
    if (NT_SUCCESS(IoGetFsZeroingOffset(sw->Irp, &zoff))) {
      tw->ZeroingOffset = zoff;
      tw->HasZeroingOffset = TRUE;
    }
  }
  else {
    if (sw->HasActivityId) {
      tw->ActivityId = sw->ActivityId;
      tw->HasActivityId = TRUE;
      if (tw->Irp)
        IoSetActivityIdIrp(tw->Irp, &sw->ActivityId);
    }
    if (sw->HasZeroingOffset) {
      tw->ZeroingOffset = sw->ZeroingOffset;
      tw->HasZeroingOffset = TRUE;
    }
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetFsZeroingOffset(PFLT_CALLBACK_DATA data,
                                     PULONG zeroing_offset)
{
  if (!data || !zeroing_offset)
    return STATUS_INVALID_PARAMETER;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w)
    return STATUS_NOT_FOUND;
  if (w->Irp)
    return IoGetFsZeroingOffset(w->Irp, zeroing_offset);
  if (!w->HasZeroingOffset)
    return STATUS_NOT_FOUND;
  *zeroing_offset = w->ZeroingOffset;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltSetFsZeroingOffsetRequired(PFLT_CALLBACK_DATA data)
{
  if (!data)
    return STATUS_INVALID_PARAMETER;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w)
    return STATUS_INVALID_PARAMETER;
  if (w->Irp)
    return IoSetFsZeroingOffsetRequired(w->Irp);
  w->HasZeroingOffset = TRUE;
  w->ZeroingOffset = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltLockUserBuffer(PFLT_CALLBACK_DATA data)
{
  if (!data || !data->Iopb)
    return STATUS_INVALID_PARAMETER;
  FLT_IO_PARAMETER_BLOCK *iopb = data->Iopb;
  UCHAR *p = iopb->Parameters;
  PVOID buf = nullptr;
  ULONG len = 0;
  PMDL *mdl_slot = nullptr;
  LOCK_OPERATION op = IoModifyAccess;

  switch (iopb->MajorFunction) {
  case IRP_MJ_READ:
    len = *(ULONG *)(p + 0x00);
    buf = *(PVOID *)(p + 0x18);
    mdl_slot = (PMDL *)(p + 0x20);
    op = IoWriteAccess;
    break;
  case IRP_MJ_WRITE:
    len = *(ULONG *)(p + 0x00);
    buf = *(PVOID *)(p + 0x18);
    mdl_slot = (PMDL *)(p + 0x20);
    op = IoReadAccess;
    break;
  case IRP_MJ_DIRECTORY_CONTROL:
    if (iopb->MinorFunction != IRP_MN_QUERY_DIRECTORY)
      return STATUS_INVALID_PARAMETER;
    len = *(ULONG *)(p + 0x00);
    buf = *(PVOID *)(p + 0x20);
    mdl_slot = (PMDL *)(p + 0x28);
    op = IoWriteAccess;
    break;
  case IRP_MJ_QUERY_EA:
    len = *(ULONG *)(p + 0x00);
    buf = *(PVOID *)(p + 0x20);
    mdl_slot = (PMDL *)(p + 0x28);
    op = IoWriteAccess;
    break;
  case IRP_MJ_SET_EA:
    len = *(ULONG *)(p + 0x00);
    buf = *(PVOID *)(p + 0x08);
    mdl_slot = (PMDL *)(p + 0x10);
    op = IoReadAccess;
    break;
  case IRP_MJ_QUERY_SECURITY:
    len = *(ULONG *)(p + 0x08);
    buf = *(PVOID *)(p + 0x10);
    mdl_slot = (PMDL *)(p + 0x18);
    op = IoWriteAccess;
    break;
  case IRP_MJ_FILE_SYSTEM_CONTROL:
  case IRP_MJ_DEVICE_CONTROL:
  case IRP_MJ_INTERNAL_DEVICE_CONTROL: {
    ULONG code = *(ULONG *)(p + 0x10);
    ULONG method = code & 3u;
    if (method == METHOD_BUFFERED)
      return STATUS_SUCCESS;
    len = *(ULONG *)(p + 0x00);
    buf = *(PVOID *)(p + 0x20);
    mdl_slot = (PMDL *)(p + 0x28);
    op = (method == METHOD_IN_DIRECT) ? IoReadAccess : IoWriteAccess;
    break;
  }
  default:
    return STATUS_INVALID_PARAMETER;
  }

  if (!mdl_slot)
    return STATUS_INVALID_PARAMETER;
  if (*mdl_slot || !buf || !len)
    return STATUS_SUCCESS;

  PMDL mdl = IoAllocateMdl(buf, len, FALSE, FALSE, nullptr);
  if (!mdl)
    return STATUS_INSUFFICIENT_RESOURCES;
  if ((ULONG_PTR)buf >= MmUserProbeAddress)
    MmBuildMdlForNonPagedPool(mdl);
  else
    MmProbeAndLockPages(mdl, data->RequestorMode, op);

  *mdl_slot = mdl;
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (w) {
    if (w->Irp && !w->Irp->MdlAddress)
      w->Irp->MdlAddress = mdl;
    else if (w->WrapperFlags & FLT_CBD_FLAG_ALLOCATED)
      w->LockedMdl = mdl;
  }
  return STATUS_SUCCESS;
}

void NTAPI FltCbdqEnable(PFLT_CALLBACK_DATA_QUEUE cbdq)
{
  if (!cbdq) {
    return;
  }
  KIRQL irql = 0;
  cbdq->Acquire(cbdq, &irql);
  cbdq->Flags &= ~FLT_CBDQ_FLAG_DISABLED;
  cbdq->Release(cbdq, irql);
}

PCSTR NTAPI FltGetIrpName(UCHAR irp_major_function)
{
  static const char *const names[] = {
    "IRP_MJ_CREATE",
    "IRP_MJ_CREATE_NAMED_PIPE",
    "IRP_MJ_CLOSE",
    "IRP_MJ_READ",
    "IRP_MJ_WRITE",
    "IRP_MJ_QUERY_INFORMATION",
    "IRP_MJ_SET_INFORMATION",
    "IRP_MJ_QUERY_EA",
    "IRP_MJ_SET_EA",
    "IRP_MJ_FLUSH_BUFFERS",
    "IRP_MJ_QUERY_VOLUME_INFORMATION",
    "IRP_MJ_SET_VOLUME_INFORMATION",
    "IRP_MJ_DIRECTORY_CONTROL",
    "IRP_MJ_FILE_SYSTEM_CONTROL",
    "IRP_MJ_DEVICE_CONTROL",
    "IRP_MJ_INTERNAL_DEVICE_CONTROL",
    "IRP_MJ_SHUTDOWN",
    "IRP_MJ_LOCK_CONTROL",
    "IRP_MJ_CLEANUP",
    "IRP_MJ_CREATE_MAILSLOT",
    "IRP_MJ_QUERY_SECURITY",
    "IRP_MJ_SET_SECURITY",
    "IRP_MJ_POWER",
    "IRP_MJ_SYSTEM_CONTROL",
    "IRP_MJ_DEVICE_CHANGE",
    "IRP_MJ_QUERY_QUOTA",
    "IRP_MJ_SET_QUOTA",
    "IRP_MJ_PNP",
  };
  if (irp_major_function < RTL_NUMBER_OF(names)) {
    return names[irp_major_function];
  }
  switch (irp_major_function) {
    case IRP_MJ_ACQUIRE_FOR_SECTION_SYNCHRONIZATION:
      return "IRP_MJ_ACQUIRE_FOR_SECTION_SYNCHRONIZATION";
    case IRP_MJ_RELEASE_FOR_SECTION_SYNCHRONIZATION:
      return "IRP_MJ_RELEASE_FOR_SECTION_SYNCHRONIZATION";
    case 0xFDu:
      return "IRP_MJ_ACQUIRE_FOR_MOD_WRITE";
    case 0xFCu:
      return "IRP_MJ_RELEASE_FOR_MOD_WRITE";
    case 0xFBu:
      return "IRP_MJ_ACQUIRE_FOR_CC_FLUSH";
    case 0xFAu:
      return "IRP_MJ_RELEASE_FOR_CC_FLUSH";
    default:
      return "<Invalid IRP>";
  }
}

static LONG flt_parse_alt_part(
  const WCHAR *buf,
  ULONG chars,
  ULONG *pos_io
)
{
  ULONG i = *pos_io;
  while (i < chars && buf[i] == L' ') {
    i++;
  }
  LONG val = 0;
  while (i < chars && buf[i] >= L'0' && buf[i] <= L'9') {
    val = val * 10 + (LONG)(buf[i] - L'0');
    i++;
  }
  *pos_io = i;
  return val;
}

LONG NTAPI FltCompareInstanceAltitudes(
  PCUNICODE_STRING altitude1,
  PCUNICODE_STRING altitude2
)
{
  if (!altitude1 || !altitude2) {
    return altitude1 ? 1 : (altitude2 ? -1 : 0);
  }
  ULONG len1 = altitude1->Length / sizeof(WCHAR);
  ULONG len2 = altitude2->Length / sizeof(WCHAR);
  ULONG p1 = 0;
  ULONG p2 = 0;
  LONG i1 = flt_parse_alt_part(altitude1->Buffer, len1, &p1);
  LONG i2 = flt_parse_alt_part(altitude2->Buffer, len2, &p2);
  if (i1 != i2) {
    return i1 < i2 ? -1 : 1;
  }
  if (p1 < len1 && altitude1->Buffer[p1] == L'.') {
    p1++;
  }
  if (p2 < len2 && altitude2->Buffer[p2] == L'.') {
    p2++;
  }
  while (p1 < len1 || p2 < len2) {
    WCHAR c1 = (p1 < len1 && altitude1->Buffer[p1] >= L'0' &&
                altitude1->Buffer[p1] <= L'9')
      ? altitude1->Buffer[p1++]
      : L'0';
    WCHAR c2 = (p2 < len2 && altitude2->Buffer[p2] >= L'0' &&
                altitude2->Buffer[p2] <= L'9')
      ? altitude2->Buffer[p2++]
      : L'0';
    if (c1 != c2) {
      return c1 < c2 ? -1 : 1;
    }
    if (p1 >= len1 && p2 >= len2) {
      break;
    }
  }
  return 0;
}

NTSTATUS NTAPI FltGetTopInstance(
  PFLT_VOLUME volume,
  PFLT_INSTANCE *instance_out
)
{
  if (!volume || volume->Hdr.Magic != FLT_MAGIC_VOLUME || !instance_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *instance_out = nullptr;
  ensure_flt_lock();
  PFLT_INSTANCE best = nullptr;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = volume->Instances.Flink; e != &volume->Instances;
       e = e->Flink) {
    PFLT_INSTANCE cur = CONTAINING_RECORD(e, FLT_INSTANCE, VolumeLinks);
    if (cur->Detached) {
      continue;
    }
    if (!best ||
        FltCompareInstanceAltitudes(&cur->Altitude, &best->Altitude) > 0) {
      best = cur;
    }
  }
  if (best) {
    FltObjectReference(best);
  }
  ExReleaseFastMutex(&g_lock);
  *instance_out = best;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetBottomInstance(
  PFLT_VOLUME volume,
  PFLT_INSTANCE *instance_out
)
{
  if (!volume || volume->Hdr.Magic != FLT_MAGIC_VOLUME || !instance_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *instance_out = nullptr;
  ensure_flt_lock();
  PFLT_INSTANCE best = nullptr;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = volume->Instances.Flink; e != &volume->Instances;
       e = e->Flink) {
    PFLT_INSTANCE cur = CONTAINING_RECORD(e, FLT_INSTANCE, VolumeLinks);
    if (cur->Detached) {
      continue;
    }
    if (!best ||
        FltCompareInstanceAltitudes(&cur->Altitude, &best->Altitude) < 0) {
      best = cur;
    }
  }
  if (best) {
    FltObjectReference(best);
  }
  ExReleaseFastMutex(&g_lock);
  *instance_out = best;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltGetUpperInstance(
  PFLT_INSTANCE current_instance,
  PFLT_INSTANCE *upper_out
)
{
  if (!current_instance || current_instance->Hdr.Magic != FLT_MAGIC_INSTANCE ||
      !upper_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *upper_out = nullptr;
  PFLT_VOLUME vol = current_instance->Volume;
  if (!vol) {
    return STATUS_NOT_FOUND;
  }
  ensure_flt_lock();
  PFLT_INSTANCE best = nullptr;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = vol->Instances.Flink; e != &vol->Instances;
       e = e->Flink) {
    PFLT_INSTANCE cur = CONTAINING_RECORD(e, FLT_INSTANCE, VolumeLinks);
    if (cur == current_instance || cur->Detached) {
      continue;
    }
    if (FltCompareInstanceAltitudes(
          &cur->Altitude, &current_instance->Altitude
        ) > 0) {
      if (!best ||
          FltCompareInstanceAltitudes(&cur->Altitude, &best->Altitude) < 0) {
        best = cur;
      }
    }
  }
  if (best) {
    FltObjectReference(best);
  }
  ExReleaseFastMutex(&g_lock);
  *upper_out = best;
  return best ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

NTSTATUS NTAPI FltGetLowerInstance(
  PFLT_INSTANCE current_instance,
  PFLT_INSTANCE *lower_out
)
{
  if (!current_instance || current_instance->Hdr.Magic != FLT_MAGIC_INSTANCE ||
      !lower_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *lower_out = nullptr;
  PFLT_VOLUME vol = current_instance->Volume;
  if (!vol) {
    return STATUS_NOT_FOUND;
  }
  ensure_flt_lock();
  PFLT_INSTANCE best = nullptr;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = vol->Instances.Flink; e != &vol->Instances;
       e = e->Flink) {
    PFLT_INSTANCE cur = CONTAINING_RECORD(e, FLT_INSTANCE, VolumeLinks);
    if (cur == current_instance || cur->Detached) {
      continue;
    }
    if (FltCompareInstanceAltitudes(
          &cur->Altitude, &current_instance->Altitude
        ) < 0) {
      if (!best ||
          FltCompareInstanceAltitudes(&cur->Altitude, &best->Altitude) > 0) {
        best = cur;
      }
    }
  }
  if (best) {
    FltObjectReference(best);
  }
  ExReleaseFastMutex(&g_lock);
  *lower_out = best;
  return best ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

typedef struct _FLT_RELATED_CONTEXTS {
  PVOID VolumeContext;
  PVOID InstanceContext;
  PVOID FileContext;
  PVOID StreamContext;
  PVOID StreamHandleContext;
  PVOID TransactionContext;
} FLT_RELATED_CONTEXTS, *PFLT_RELATED_CONTEXTS;

typedef struct _FLT_RELATED_CONTEXTS_EX {
  PVOID VolumeContext;
  PVOID InstanceContext;
  PVOID FileContext;
  PVOID StreamContext;
  PVOID StreamHandleContext;
  PVOID TransactionContext;
  PVOID SectionContext;
} FLT_RELATED_CONTEXTS_EX, *PFLT_RELATED_CONTEXTS_EX;

void NTAPI FltGetContexts(
  const FLT_RELATED_OBJECTS *flt_objects,
  USHORT desired_contexts,
  PFLT_RELATED_CONTEXTS contexts
)
{
  if (!contexts) {
    return;
  }
  memset(contexts, 0, sizeof(*contexts));
  if (!flt_objects || !flt_objects->Filter) {
    return;
  }
  if ((desired_contexts & 0x01u) && flt_objects->Volume) {
    FltGetVolumeContext(
      flt_objects->Filter, flt_objects->Volume, &contexts->VolumeContext
    );
  }
  if ((desired_contexts & 0x02u) && flt_objects->Instance) {
    FltGetInstanceContext(flt_objects->Instance, &contexts->InstanceContext);
  }
  if ((desired_contexts & 0x04u) && flt_objects->Instance &&
      flt_objects->FileObject) {
    FltGetFileContext(
      flt_objects->Instance, flt_objects->FileObject, &contexts->FileContext
    );
  }
  if ((desired_contexts & 0x08u) && flt_objects->Instance &&
      flt_objects->FileObject) {
    FltGetStreamContext(
      flt_objects->Instance, flt_objects->FileObject, &contexts->StreamContext
    );
  }
  if ((desired_contexts & 0x10u) && flt_objects->Instance &&
      flt_objects->FileObject) {
    FltGetStreamHandleContext(
      flt_objects->Instance,
      flt_objects->FileObject,
      &contexts->StreamHandleContext
    );
  }
  if ((desired_contexts & 0x20u) && flt_objects->Instance &&
      flt_objects->Transaction) {
    FltGetTransactionContext(
      flt_objects->Instance,
      flt_objects->Transaction,
      &contexts->TransactionContext
    );
  }
}

void NTAPI FltGetContextsEx(
  const FLT_RELATED_OBJECTS *flt_objects,
  USHORT desired_contexts,
  SIZE_T contexts_size,
  PFLT_RELATED_CONTEXTS_EX contexts
)
{
  if (!contexts || contexts_size < sizeof(FLT_RELATED_CONTEXTS)) {
    return;
  }
  memset(contexts, 0, contexts_size);
  FltGetContexts(
    flt_objects, desired_contexts, (PFLT_RELATED_CONTEXTS)contexts
  );
  if (contexts_size >= sizeof(FLT_RELATED_CONTEXTS_EX) &&
      (desired_contexts & 0x40u) && flt_objects && flt_objects->Filter &&
      flt_objects->FileObject) {
    flt_get_ctx_common(
      0x40u, flt_objects->FileObject, flt_objects->Filter,
      &contexts->SectionContext
    );
  }
}

void NTAPI FltReleaseContexts(PFLT_RELATED_CONTEXTS contexts)
{
  if (!contexts) {
    return;
  }
  if (contexts->VolumeContext) {
    FltReleaseContext(contexts->VolumeContext);
  }
  if (contexts->InstanceContext) {
    FltReleaseContext(contexts->InstanceContext);
  }
  if (contexts->FileContext) {
    FltReleaseContext(contexts->FileContext);
  }
  if (contexts->StreamContext) {
    FltReleaseContext(contexts->StreamContext);
  }
  if (contexts->StreamHandleContext) {
    FltReleaseContext(contexts->StreamHandleContext);
  }
  if (contexts->TransactionContext) {
    FltReleaseContext(contexts->TransactionContext);
  }
  memset(contexts, 0, sizeof(*contexts));
}

void NTAPI FltReleaseContextsEx(
  SIZE_T contexts_size,
  PFLT_RELATED_CONTEXTS_EX contexts
)
{
  if (!contexts || contexts_size < sizeof(FLT_RELATED_CONTEXTS)) {
    return;
  }
  if (contexts_size >= sizeof(FLT_RELATED_CONTEXTS_EX) &&
      contexts->SectionContext) {
    FltReleaseContext(contexts->SectionContext);
    contexts->SectionContext = nullptr;
  }
  FltReleaseContexts((PFLT_RELATED_CONTEXTS)contexts);
}

BOOLEAN NTAPI FltIsFltMgrVolumeDeviceObject(PDEVICE_OBJECT device)
{
  if (!device) {
    return FALSE;
  }
  ensure_flt_lock();
  ULONG b = flt_vol_bucket(device);
  BOOLEAN found = FALSE;
  ExAcquireFastMutex(&g_lock);
  PLIST_ENTRY head = &g_volume_buckets[b];
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    PFLT_VOLUME v = CONTAINING_RECORD(e, FLT_VOLUME, HashLinks);
    if (v->DeviceObject == device) {
      found = TRUE;
      break;
    }
  }
  ExReleaseFastMutex(&g_lock);
  return found;
}

void NTAPI FltPurgeFileNameInformationCache(
  PFLT_INSTANCE instance,
  PFILE_OBJECT file_object
)
{
  (void)instance;
  (void)file_object;
  ensure_flt_lock();
  ExAcquireFastMutex(&g_lock);
  ExReleaseFastMutex(&g_lock);
}

NTSTATUS NTAPI FltSetCancelCompletion(
  PFLT_CALLBACK_DATA data,
  PVOID cancel_callback
)
{
  if (!data || !cancel_callback) {
    return STATUS_INVALID_PARAMETER;
  }
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w) {
    return STATUS_INVALID_PARAMETER;
  }
  if (w->Canceled || (w->Irp && w->Irp->Cancel)) {
    return STATUS_CANCELLED;
  }
  w->CancelRoutine = cancel_callback;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltClearCancelCompletion(PFLT_CALLBACK_DATA data)
{
  if (!data) {
    return STATUS_INVALID_PARAMETER;
  }
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w || !w->CancelRoutine) {
    return STATUS_CANCELLED;
  }
  w->CancelRoutine = nullptr;
  return STATUS_SUCCESS;
}

void NTAPI FltReuseCallbackData(PFLT_CALLBACK_DATA data)
{
  if (!data) {
    return;
  }
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w) {
    return;
  }
  PFLT_INSTANCE inst = data->Iopb ? data->Iopb->TargetInstance : nullptr;
  memset(&w->InlineIopb, 0, sizeof(w->InlineIopb));
  w->InlineIopb.TargetInstance = inst;
  data->Iopb = &w->InlineIopb;
  data->IoStatus.Status = STATUS_SUCCESS;
  data->IoStatus.Information = 0;
  data->Flags &= ~FLTFL_CALLBACK_DATA_DIRTY;
  w->Canceled = FALSE;
  w->CancelRoutine = nullptr;
}

NTSTATUS NTAPI FltSetActivityIdCallbackData(
  PFLT_CALLBACK_DATA data,
  const GUID *guid
)
{
  if (!data) {
    return STATUS_INVALID_PARAMETER;
  }
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w) {
    return STATUS_INVALID_PARAMETER;
  }
  if (w->Irp) {
    return IoSetActivityIdIrp(w->Irp, guid);
  }
  if (guid) {
    w->ActivityId = *guid;
    w->HasActivityId = TRUE;
  }
  else {
    memset(&w->ActivityId, 0, sizeof(w->ActivityId));
    w->HasActivityId = FALSE;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltSetFsZeroingOffset(
  PFLT_CALLBACK_DATA data,
  ULONG zeroing_offset
)
{
  if (!data) {
    return STATUS_INVALID_PARAMETER;
  }
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w) {
    return STATUS_INVALID_PARAMETER;
  }
  w->ZeroingOffset = zeroing_offset;
  w->HasZeroingOffset = TRUE;
  return STATUS_SUCCESS;
}

ULONG NTAPI FltGetIoPriorityHintFromFileObject(PFILE_OBJECT file_object)
{
  if (!file_object) {
    return 2;
  }
  IO_PRIORITY_INFO info = {};
  info.Size = sizeof(info);
  if (NT_SUCCESS(
        IoRetrievePriorityInfo(nullptr, file_object, nullptr, &info)
      ) &&
      info.IoPriority != 0) {
    return info.IoPriority;
  }
  return 2;
}

ULONG NTAPI FltGetIoPriorityHintFromThread(PETHREAD thread)
{
  IO_PRIORITY_INFO info = {};
  info.Size = sizeof(info);
  if (NT_SUCCESS(IoRetrievePriorityInfo(
        nullptr, nullptr, thread ? thread : PsGetCurrentThread(), &info
      )) && info.IoPriority != 0) {
    return info.IoPriority;
  }
  return 2;
}

NTSTATUS NTAPI FltApplyPriorityInfoThread(
  const IO_PRIORITY_INFO *input_info,
  PIO_PRIORITY_INFO output_info,
  PETHREAD thread
)
{
  if (!input_info || input_info->Size < sizeof(IO_PRIORITY_INFO)) {
    return STATUS_INVALID_PARAMETER;
  }
  if (output_info && output_info->Size >= sizeof(IO_PRIORITY_INFO)) {
    IoRetrievePriorityInfo(
      nullptr, nullptr, thread ? thread : PsGetCurrentThread(), output_info
    );
  }
  return STATUS_SUCCESS;
}

PVOID NTAPI FltGetNewSystemBufferAddress(PFLT_CALLBACK_DATA data)
{
  if (!data || !data->Iopb) {
    return nullptr;
  }
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (w && w->Irp) {
    return w->Irp->AssociatedIrp.SystemBuffer;
  }
  return *(PVOID *)(data->Iopb->Parameters + 0x18);
}

PMDL NTAPI FltGetSwappedBufferMdlAddress(PFLT_CALLBACK_DATA data)
{
  if (!data) {
    return nullptr;
  }
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (!w) {
    return nullptr;
  }
  if (w->LockedMdl) {
    return w->LockedMdl;
  }
  return w->Irp ? w->Irp->MdlAddress : nullptr;
}

void NTAPI FltRetainSwappedBufferMdlAddress(PFLT_CALLBACK_DATA data)
{
  FLT_CBD_WRAPPER *w = flt_cbd_wrap(data);
  if (w) {
    w->LockedMdl = nullptr;
  }
}

NTSTATUS NTAPI FltDecodeParameters(
  PFLT_CALLBACK_DATA data,
  PMDL **mdl_ptr,
  PVOID **buf_ptr,
  PULONG *len_ptr,
  ULONG *lock_op
)
{
  if (!data || !data->Iopb) {
    return STATUS_INVALID_PARAMETER;
  }
  UCHAR *p = data->Iopb->Parameters;
  UCHAR major = data->Iopb->MajorFunction;
  if (major == IRP_MJ_READ || major == IRP_MJ_WRITE) {
    if (len_ptr) {
      *len_ptr = (PULONG)(p + 0x00);
    }
    if (buf_ptr) {
      *buf_ptr = (PVOID *)(p + 0x18);
    }
    if (mdl_ptr) {
      *mdl_ptr = (PMDL *)(p + 0x20);
    }
    if (lock_op) {
      *lock_op = (major == IRP_MJ_READ) ? IoWriteAccess : IoReadAccess;
    }
    return STATUS_SUCCESS;
  }
  if (major == IRP_MJ_DIRECTORY_CONTROL) {
    if (len_ptr) {
      *len_ptr = (PULONG)(p + 0x00);
    }
    if (buf_ptr) {
      *buf_ptr = (PVOID *)(p + 0x20);
    }
    if (mdl_ptr) {
      *mdl_ptr = (PMDL *)(p + 0x28);
    }
    if (lock_op) {
      *lock_op = IoWriteAccess;
    }
    return STATUS_SUCCESS;
  }
  return STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI FltDeleteTransactionContext(
  PFLT_INSTANCE instance,
  PVOID transaction,
  PVOID *old_context
)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !transaction) {
    return STATUS_INVALID_PARAMETER;
  }
  return flt_del_ctx_common(0x20u, transaction, instance->Filter, old_context);
}

static NTSTATUS flt_tx_complete_common(
  PFLT_INSTANCE instance,
  PVOID transaction,
  ULONG clear_bit,
  BOOLEAN finish_enlistment
)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !transaction) {
    return STATUS_INVALID_PARAMETER;
  }
  ensure_flt_lock();
  FLT_TX_ENLISTMENT *removed = nullptr;
  ExAcquireFastMutex(&g_lock);
  for (PLIST_ENTRY e = g_tx_enlistments.Flink; e != &g_tx_enlistments;
       e = e->Flink) {
    FLT_TX_ENLISTMENT *en = CONTAINING_RECORD(e, FLT_TX_ENLISTMENT, Links);
    if (en->Instance == instance && en->Transaction == transaction) {
      en->NotificationMask &= ~clear_bit;
      if (finish_enlistment) {
        RemoveEntryList(&en->Links);
        removed = en;
      }
      break;
    }
  }
  ExReleaseFastMutex(&g_lock);
  if (removed) {
    if (removed->Context) {
      FltReleaseContext(removed->Context);
    }
    ExFreePool(removed);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FltPrePrepareComplete(
  PFLT_INSTANCE instance,
  PVOID transaction,
  PVOID context
)
{
  (void)context;
  return flt_tx_complete_common(instance, transaction, 0x01u, FALSE);
}

NTSTATUS NTAPI FltPrepareComplete(
  PFLT_INSTANCE instance,
  PVOID transaction,
  PVOID context
)
{
  (void)context;
  return flt_tx_complete_common(instance, transaction, 0x02u, FALSE);
}

NTSTATUS NTAPI FltCommitComplete(
  PFLT_INSTANCE instance,
  PVOID transaction,
  PVOID context
)
{
  (void)context;
  return flt_tx_complete_common(instance, transaction, 0x04u, FALSE);
}

NTSTATUS NTAPI FltCommitFinalizeComplete(
  PFLT_INSTANCE instance,
  PVOID transaction,
  PVOID context
)
{
  (void)context;
  return flt_tx_complete_common(instance, transaction, 0x40000000u, TRUE);
}

NTSTATUS NTAPI FltRollbackComplete(
  PFLT_INSTANCE instance,
  PVOID transaction,
  PVOID context
)
{
  (void)context;
  return flt_tx_complete_common(instance, transaction, 0x08u, TRUE);
}

NTSTATUS NTAPI FltRollbackEnlistment(
  PFLT_INSTANCE instance,
  PVOID transaction,
  PVOID context
)
{
  (void)context;
  return flt_tx_complete_common(instance, transaction, 0x0Fu, TRUE);
}

BOOLEAN NTAPI FltSupportsFileContextsEx(
  PFILE_OBJECT file_object,
  PFLT_INSTANCE instance
)
{
  (void)instance;
  return FltSupportsFileContexts(file_object);
}

void NTAPI FltInitializeFileLock(PFILE_LOCK file_lock)
{
  if (file_lock) {
    FsRtlInitializeFileLock(file_lock, nullptr, nullptr);
  }
}

void NTAPI FltUninitializeFileLock(PFILE_LOCK file_lock)
{
  if (file_lock) {
    FsRtlUninitializeFileLock(file_lock);
  }
}

BOOLEAN NTAPI FltCheckLockForWriteAccess(
  PFILE_LOCK file_lock,
  PFLT_CALLBACK_DATA data
)
{
  if (!file_lock || !data || !data->Iopb) {
    return TRUE;
  }
  UCHAR *p = data->Iopb->Parameters;
  LARGE_INTEGER len = {.QuadPart = (LONGLONG)(*(ULONG *)(p + 0x00))};
  ULONG key = *(ULONG *)(p + 0x08);
  LARGE_INTEGER off = *(LARGE_INTEGER *)(p + 0x10);
  PEPROCESS proc = FltGetRequestorProcess(data);
  return FsRtlFastCheckLockForWrite(
    file_lock, &off, &len, key, data->Iopb->TargetFileObject, proc
  );
}

void NTAPI FltInitializeOplock(PVOID *oplock)
{
  if (oplock) {
    *oplock = nullptr;
  }
}

void NTAPI FltUninitializeOplock(PVOID *oplock)
{
  if (oplock) {
    *oplock = nullptr;
  }
}

BOOLEAN NTAPI FltCurrentOplock(const PVOID *oplock)
{
  return (BOOLEAN)(oplock && *oplock != nullptr);
}

BOOLEAN NTAPI FltCurrentOplockH(const PVOID *oplock)
{
  return (BOOLEAN)(oplock && *oplock != nullptr);
}

BOOLEAN NTAPI FltCurrentBatchOplock(const PVOID *oplock)
{
  return (BOOLEAN)(oplock && *oplock != nullptr);
}

BOOLEAN NTAPI FltOplockIsFastIoPossible(const PVOID *oplock)
{
  return (BOOLEAN)(!oplock || *oplock == nullptr);
}

BOOLEAN NTAPI FltOplockKeysEqual(
  PFILE_OBJECT fo1,
  PFILE_OBJECT fo2
)
{
  if (!fo1 || !fo2) {
    return FALSE;
  }
  return (BOOLEAN)(fo1 == fo2);
}

NTSTATUS NTAPI FltGetSectionContext(
  PFLT_INSTANCE instance,
  PFILE_OBJECT file_object,
  PVOID *context_out
)
{
  if (!instance || instance->Hdr.Magic != FLT_MAGIC_INSTANCE || !file_object) {
    return STATUS_INVALID_PARAMETER;
  }
  return flt_get_ctx_common(0x40u, file_object, instance->Filter, context_out);
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
  (void)registry;
  ensure_flt_lock();
  register_fltmgr_calls();
  flt_ensure_port_driver();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
  KIRQL irql;
  FLT_POST_LIST *head = nullptr;
  if (__atomic_load_n(&g_lock_state, __ATOMIC_ACQUIRE) == 2) {
    KeAcquireSpinLock(&g_post_free_lock, &irql);
    head = g_post_free_head;
    g_post_free_head = nullptr;
    g_post_free_count = 0;
    KeReleaseSpinLock(&g_post_free_lock, irql);
  }
  while (head) {
    FLT_POST_LIST *next = head->NextFree;
    ExFreePool(head);
    head = next;
  }
  g_calls_registered = FALSE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
  (void)driver;
  return DllInitialize(registry);
}
