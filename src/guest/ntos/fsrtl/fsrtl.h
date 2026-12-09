#ifndef MIME_FSRTL_H
#define MIME_FSRTL_H

#include "../ntos.h"

/* the structures of the file system run time library and the cache manager that drivers embed, in windows' layout. */
#define FSRTL_COMMON_FCB_HEADER_LAYOUT                                                                                 \
    CSHORT NodeTypeCode;                                                                                               \
    CSHORT NodeByteSize;                                                                                               \
    UCHAR Flags;                                                                                                       \
    UCHAR IsFastIoPossible;                                                                                            \
    UCHAR Flags2;                                                                                                      \
    UCHAR Reserved : 4;                                                                                                \
    UCHAR Version : 4;                                                                                                 \
    PERESOURCE Resource;                                                                                               \
    PERESOURCE PagingIoResource;                                                                                       \
    LARGE_INTEGER AllocationSize;                                                                                      \
    LARGE_INTEGER FileSize;                                                                                            \
    LARGE_INTEGER ValidDataLength;

typedef struct _FSRTL_COMMON_FCB_HEADER {
    FSRTL_COMMON_FCB_HEADER_LAYOUT
} FSRTL_COMMON_FCB_HEADER, *PFSRTL_COMMON_FCB_HEADER;
MIME_STATIC_ASSERT(sizeof(FSRTL_COMMON_FCB_HEADER) == 0x30, "FSRTL_COMMON_FCB_HEADER");

struct _FSRTL_PER_STREAM_CONTEXT;

/* the common header's fields come first, so that a pointer to either reads them the same. */
typedef struct _FSRTL_ADVANCED_FCB_HEADER {
    FSRTL_COMMON_FCB_HEADER_LAYOUT
    PFAST_MUTEX FastMutex;
    LIST_ENTRY FilterContexts;
    EX_PUSH_LOCK PushLock;           /* FSRTL_FCB_HEADER_V1 */
    PVOID *FileContextSupportPointer; /* FSRTL_FCB_HEADER_V1 */
    union {                          /* FSRTL_FCB_HEADER_V2 */
        PVOID Oplock;
        PVOID ReservedForRemote;
    };
    PVOID AePushLock;                /* FSRTL_FCB_HEADER_V3 */
    ULONG BypassIoOpenCount;         /* FSRTL_FCB_HEADER_V4 */
    struct _FSRTL_PER_STREAM_CONTEXT *ReservedContext;
} FSRTL_ADVANCED_FCB_HEADER, *PFSRTL_ADVANCED_FCB_HEADER;
MIME_FIELD_AT(FSRTL_ADVANCED_FCB_HEADER, FilterContexts, 0x38);
MIME_FIELD_AT(FSRTL_ADVANCED_FCB_HEADER, Oplock, 0x58);
MIME_STATIC_ASSERT(sizeof(FSRTL_ADVANCED_FCB_HEADER) == 0x78, "FSRTL_ADVANCED_FCB_HEADER");

#define FSRTL_FCB_HEADER_V0 0x00
#define FSRTL_FCB_HEADER_V1 0x01
#define FSRTL_FCB_HEADER_V2 0x02
#define FSRTL_FCB_HEADER_V3 0x03
#define FSRTL_FCB_HEADER_V4 0x04

#define FSRTL_FLAG_FILE_MODIFIED 0x01
#define FSRTL_FLAG_FILE_LENGTH_CHANGED 0x02
#define FSRTL_FLAG_LIMIT_MODIFIED_PAGES 0x04
#define FSRTL_FLAG_ACQUIRE_MAIN_RSRC_EX 0x08
#define FSRTL_FLAG_ACQUIRE_MAIN_RSRC_SH 0x10
#define FSRTL_FLAG_USER_MAPPED_FILE 0x20
#define FSRTL_FLAG_ADVANCED_HEADER 0x40
#define FSRTL_FLAG_EOF_ADVANCE_ACTIVE 0x80

#define FSRTL_FLAG2_DO_MODIFIED_WRITE 0x01
#define FSRTL_FLAG2_SUPPORTS_FILTER_CONTEXTS 0x02
#define FSRTL_FLAG2_PURGE_WHEN_MAPPED 0x04
#define FSRTL_FLAG2_IS_PAGING_FILE 0x08

#define FSRTL_FSP_TOP_LEVEL_IRP 0x01
#define FSRTL_CACHE_TOP_LEVEL_IRP 0x02
#define FSRTL_MOD_WRITE_TOP_LEVEL_IRP 0x03
#define FSRTL_FAST_IO_TOP_LEVEL_IRP 0x04
#define FSRTL_NETWORK1_TOP_LEVEL_IRP 0x05
#define FSRTL_NETWORK2_TOP_LEVEL_IRP 0x06
#define FSRTL_MAX_TOP_LEVEL_IRP_FLAG 0xFFFF

typedef enum _FAST_IO_POSSIBLE { FastIoIsNotPossible, FastIoIsPossible, FastIoIsQuestionable } FAST_IO_POSSIBLE;

typedef void(NTAPI *PFREE_FUNCTION)(PVOID buffer);

typedef struct _FSRTL_PER_STREAM_CONTEXT {
    LIST_ENTRY Links;
    PVOID OwnerId;
    PVOID InstanceId;
    PFREE_FUNCTION FreeCallback;
} FSRTL_PER_STREAM_CONTEXT, *PFSRTL_PER_STREAM_CONTEXT;

typedef struct _FSRTL_PER_FILE_CONTEXT {
    LIST_ENTRY Links;
    PVOID OwnerId;
    PVOID InstanceId;
    PFREE_FUNCTION FreeCallback;
} FSRTL_PER_FILE_CONTEXT, *PFSRTL_PER_FILE_CONTEXT;

typedef struct _FSRTL_PER_FILEOBJECT_CONTEXT {
    LIST_ENTRY Links;
    PVOID OwnerId;
    PVOID InstanceId;
} FSRTL_PER_FILEOBJECT_CONTEXT, *PFSRTL_PER_FILEOBJECT_CONTEXT;

/* the byte range lock package. */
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
MIME_FIELD_AT(FILE_LOCK, LastReturnedLock, 0x50);
MIME_STATIC_ASSERT(sizeof(FILE_LOCK) == 0x60, "FILE_LOCK");

/* mapping control blocks. */
typedef struct _BASE_MCB {
    ULONG MaximumPairCount;
    ULONG PairCount;
    USHORT PoolType;
    USHORT Flags;
    PVOID Mapping;
} BASE_MCB, *PBASE_MCB;
MIME_STATIC_ASSERT(sizeof(BASE_MCB) == 0x18, "BASE_MCB");

typedef struct _LARGE_MCB {
    PKGUARDED_MUTEX GuardedMutex;
    BASE_MCB BaseMcb;
} LARGE_MCB, *PLARGE_MCB;

typedef struct _MCB {
    LARGE_MCB DummyFieldThatSizesThisStructureCorrectly;
} MCB, *PMCB;

#define MCB_FLAG_RAISE_ON_ALLOCATION_FAILURE 1

/* the tunnel cache of short and long names a volume keeps for a while after a delete or a rename. */
typedef struct _TUNNEL {
    FAST_MUTEX Mutex;
    PVOID Cache; /* PRTL_SPLAY_LINKS */
    LIST_ENTRY TimerQueue;
    USHORT NumEntries;
} TUNNEL, *PTUNNEL;
MIME_FIELD_AT(TUNNEL, Cache, 0x38);
MIME_STATIC_ASSERT(sizeof(TUNNEL) == 0x58, "TUNNEL");

/* extra create parameters. */
typedef struct _ECP_LIST {
    ULONG Signature;
    ULONG Flags;
    LIST_ENTRY EcpList;
} ECP_LIST, *PECP_LIST;
MIME_STATIC_ASSERT(sizeof(ECP_LIST) == 0x18, "ECP_LIST");

typedef void(NTAPI *PFSRTL_EXTRA_CREATE_PARAMETER_CLEANUP_CALLBACK)(PVOID context, const GUID *type);

/* the cache manager. */
typedef struct _CC_FILE_SIZES {
    LARGE_INTEGER AllocationSize;
    LARGE_INTEGER FileSize;
    LARGE_INTEGER ValidDataLength;
} CC_FILE_SIZES, *PCC_FILE_SIZES;

typedef BOOLEAN(NTAPI *PACQUIRE_FOR_LAZY_WRITE)(PVOID context, BOOLEAN wait);
typedef void(NTAPI *PRELEASE_FROM_LAZY_WRITE)(PVOID context);
typedef BOOLEAN(NTAPI *PACQUIRE_FOR_READ_AHEAD)(PVOID context, BOOLEAN wait);
typedef void(NTAPI *PRELEASE_FROM_READ_AHEAD)(PVOID context);

typedef struct _CACHE_MANAGER_CALLBACKS {
    PACQUIRE_FOR_LAZY_WRITE AcquireForLazyWrite;
    PRELEASE_FROM_LAZY_WRITE ReleaseFromLazyWrite;
    PACQUIRE_FOR_READ_AHEAD AcquireForReadAhead;
    PRELEASE_FROM_READ_AHEAD ReleaseFromReadAhead;
} CACHE_MANAGER_CALLBACKS, *PCACHE_MANAGER_CALLBACKS;

typedef struct _PUBLIC_BCB {
    CSHORT NodeTypeCode;
    CSHORT NodeByteSize;
    ULONG MappedLength;
    LARGE_INTEGER MappedFileOffset;
} PUBLIC_BCB, *PPUBLIC_BCB;

typedef struct _CACHE_UNINITIALIZE_EVENT {
    struct _CACHE_UNINITIALIZE_EVENT *Next;
    KEVENT Event;
} CACHE_UNINITIALIZE_EVENT, *PCACHE_UNINITIALIZE_EVENT;

typedef void(NTAPI *PDIRTY_PAGE_ROUTINE)(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length,
                                         PLARGE_INTEGER oldest_lsn, PLARGE_INTEGER newest_lsn, PVOID context1,
                                         PVOID context2);
typedef void(NTAPI *PFLUSH_TO_LSN)(PVOID log_handle, LARGE_INTEGER lsn);
typedef void(NTAPI *PCC_POST_DEFERRED_WRITE)(PVOID context1, PVOID context2);

#define PIN_WAIT 0x01
#define PIN_EXCLUSIVE 0x02
#define PIN_NO_READ 0x04
#define PIN_IF_BCB 0x08
#define PIN_CALLER_TRACKS_DIRTY_DATA 0x20
#define PIN_HIGH_PRIORITY 0x40
#define PIN_VERIFY_REQUIRED 0x80
#define MAP_WAIT 0x01
#define MAP_NO_READ 0x10
#define MAP_HIGH_PRIORITY 0x40

#define UNINITIALIZE_CACHE_MAP_FLAG_PERSISTENT 0x1 /* mime private, never asked for by drivers. */

/* the fast i/o entries a file system gives in its driver object. */
typedef struct _FAST_IO_DISPATCH {
    ULONG SizeOfFastIoDispatch;
    PVOID FastIoCheckIfPossible;
    PVOID FastIoRead;
    PVOID FastIoWrite;
    PVOID FastIoQueryBasicInfo;
    PVOID FastIoQueryStandardInfo;
    PVOID FastIoLock;
    PVOID FastIoUnlockSingle;
    PVOID FastIoUnlockAll;
    PVOID FastIoUnlockAllByKey;
    PVOID FastIoDeviceControl;
    PVOID AcquireFileForNtCreateSection;
    PVOID ReleaseFileForNtCreateSection;
    PVOID FastIoDetachDevice;
    PVOID FastIoQueryNetworkOpenInfo;
    PVOID AcquireForModWrite;
    PVOID MdlRead;
    PVOID MdlReadComplete;
    PVOID PrepareMdlWrite;
    PVOID MdlWriteComplete;
    PVOID FastIoReadCompressed;
    PVOID FastIoWriteCompressed;
    PVOID MdlReadCompleteCompressed;
    PVOID MdlWriteCompleteCompressed;
    PVOID FastIoQueryOpen;
    PVOID ReleaseForModWrite;
    PVOID AcquireForCcFlush;
    PVOID ReleaseForCcFlush;
} FAST_IO_DISPATCH, *PFAST_IO_DISPATCH;
MIME_STATIC_ASSERT(sizeof(FAST_IO_DISPATCH) == 0xE0, "FAST_IO_DISPATCH");

typedef BOOLEAN(NTAPI *PFAST_IO_CHECK_IF_POSSIBLE)(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length,
                                                  BOOLEAN wait, ULONG key, BOOLEAN check_for_read,
                                                  PIO_STATUS_BLOCK iosb, PDEVICE_OBJECT device);
typedef NTSTATUS(NTAPI *PFAST_IO_ACQUIRE_FOR_CCFLUSH)(PFILE_OBJECT file, PDEVICE_OBJECT device);
typedef NTSTATUS(NTAPI *PFAST_IO_ACQUIRE_FOR_MOD_WRITE)(PFILE_OBJECT file, PLARGE_INTEGER end, PERESOURCE *resource,
                                                       PDEVICE_OBJECT device);
typedef NTSTATUS(NTAPI *PFAST_IO_RELEASE_FOR_MOD_WRITE)(PFILE_OBJECT file, PERESOURCE resource, PDEVICE_OBJECT device);
typedef void(NTAPI *PFAST_IO_ACQUIRE_FILE)(PFILE_OBJECT file);
typedef BOOLEAN(NTAPI *PFAST_IO_MDL_READ_COMPLETE)(PFILE_OBJECT file, PMDL chain, PDEVICE_OBJECT device);
typedef BOOLEAN(NTAPI *PFAST_IO_MDL_WRITE_COMPLETE)(PFILE_OBJECT file, PLARGE_INTEGER offset, PMDL chain,
                                                   PDEVICE_OBJECT device);

/* the callbacks a filter registers with FsRtlRegisterFileSystemFilterCallbacks. */
#define FS_FILTER_ACQUIRE_FOR_SECTION_SYNCHRONIZATION ((UCHAR)-1)
#define FS_FILTER_RELEASE_FOR_SECTION_SYNCHRONIZATION ((UCHAR)-2)
#define FS_FILTER_ACQUIRE_FOR_MOD_WRITE ((UCHAR)-3)
#define FS_FILTER_RELEASE_FOR_MOD_WRITE ((UCHAR)-4)
#define FS_FILTER_ACQUIRE_FOR_CC_FLUSH ((UCHAR)-5)
#define FS_FILTER_RELEASE_FOR_CC_FLUSH ((UCHAR)-6)
#define FS_FILTER_QUERY_OPEN ((UCHAR)-7)

typedef union _FS_FILTER_PARAMETERS {
    struct {
        PLARGE_INTEGER EndingOffset;
        PERESOURCE *ResourceToRelease;
    } AcquireForModifiedPageWriter;
    struct {
        PERESOURCE ResourceToRelease;
    } ReleaseForModifiedPageWriter;
    struct {
        ULONG SyncType;
        ULONG PageProtection;
        PVOID OutputInformation;
        ULONG Flags;
        ULONG AllocationAttributes;
    } AcquireForSectionSynchronization;
    struct {
        PIRP Irp;
        PVOID FileInformation;
        PULONG Length;
        FILE_INFORMATION_CLASS FileInformationClass;
        NTSTATUS CompletionStatus;
    } QueryOpen;
    struct {
        PVOID Argument1;
        PVOID Argument2;
        PVOID Argument3;
        PVOID Argument4;
        PVOID Argument5;
    } Others;
} FS_FILTER_PARAMETERS, *PFS_FILTER_PARAMETERS;
MIME_STATIC_ASSERT(sizeof(FS_FILTER_PARAMETERS) == 0x28, "FS_FILTER_PARAMETERS");

typedef struct _FS_FILTER_CALLBACK_DATA {
    ULONG SizeOfFsFilterCallbackData;
    UCHAR Operation;
    UCHAR Reserved;
    PDEVICE_OBJECT DeviceObject;
    PFILE_OBJECT FileObject;
    FS_FILTER_PARAMETERS Parameters;
} FS_FILTER_CALLBACK_DATA, *PFS_FILTER_CALLBACK_DATA;
MIME_STATIC_ASSERT(sizeof(FS_FILTER_CALLBACK_DATA) == 0x40, "FS_FILTER_CALLBACK_DATA");

typedef NTSTATUS(NTAPI *PFS_FILTER_CALLBACK)(PFS_FILTER_CALLBACK_DATA data, PVOID *context);
typedef void(NTAPI *PFS_FILTER_COMPLETION_CALLBACK)(PFS_FILTER_CALLBACK_DATA data, NTSTATUS status, PVOID context);

typedef struct _FS_FILTER_CALLBACKS {
    ULONG SizeOfFsFilterCallbacks;
    ULONG Reserved;
    PFS_FILTER_CALLBACK PreAcquireForSectionSynchronization;
    PFS_FILTER_COMPLETION_CALLBACK PostAcquireForSectionSynchronization;
    PFS_FILTER_CALLBACK PreReleaseForSectionSynchronization;
    PFS_FILTER_COMPLETION_CALLBACK PostReleaseForSectionSynchronization;
    PFS_FILTER_CALLBACK PreAcquireForCcFlush;
    PFS_FILTER_COMPLETION_CALLBACK PostAcquireForCcFlush;
    PFS_FILTER_CALLBACK PreReleaseForCcFlush;
    PFS_FILTER_COMPLETION_CALLBACK PostReleaseForCcFlush;
    PFS_FILTER_CALLBACK PreAcquireForModifiedPageWriter;
    PFS_FILTER_COMPLETION_CALLBACK PostAcquireForModifiedPageWriter;
    PFS_FILTER_CALLBACK PreReleaseForModifiedPageWriter;
    PFS_FILTER_COMPLETION_CALLBACK PostReleaseForModifiedPageWriter;
    PFS_FILTER_CALLBACK PreQueryOpen;
    PFS_FILTER_COMPLETION_CALLBACK PostQueryOpen;
} FS_FILTER_CALLBACKS, *PFS_FILTER_CALLBACKS;
MIME_STATIC_ASSERT(sizeof(FS_FILTER_CALLBACKS) == 0x78, "FS_FILTER_CALLBACKS");

/*
 * the parameters of a stack location as windows lays them out, where every member after the first of a request is
 * pointer aligned. read through this rather than the packed IO_STACK_LOCATION of ddk.h.
 */
typedef union _FSRTL_STACK_PARAMETERS {
    struct {
        ULONG Length;
        alignas(8) ULONG Key;
        ULONG Flags;
        LARGE_INTEGER ByteOffset;
    } Read, Write;
    struct {
        PLARGE_INTEGER Length;
        alignas(8) ULONG Key;
        LARGE_INTEGER ByteOffset;
    } LockControl;
    struct {
        ULONG OutputBufferLength;
        alignas(8) ULONG InputBufferLength;
        alignas(8) ULONG FsControlCode;
        PVOID Type3InputBuffer;
    } FileSystemControl;
    struct {
        ULONG Length;
        alignas(8) ULONG CompletionFilter;
        alignas(8) ULONG DirectoryNotifyInformationClass;
    } NotifyDirectory;
    struct {
        PVOID SecurityContext;
        ULONG Options;
        alignas(8) USHORT FileAttributes;
        USHORT ShareAccess;
        alignas(8) ULONG EaLength;
    } Create;
    struct {
        ULONG Length;
        alignas(8) ULONG FileInformationClass;
        PFILE_OBJECT FileObject;
        union {
            struct {
                BOOLEAN ReplaceIfExists;
                BOOLEAN AdvanceOnly;
            };
            ULONG ClusterCount;
            HANDLE DeleteHandle;
        };
    } SetFile;
    struct {
        PVOID Argument1;
        PVOID Argument2;
        PVOID Argument3;
        PVOID Argument4;
    } Others;
} FSRTL_STACK_PARAMETERS;
MIME_STATIC_ASSERT(sizeof(FSRTL_STACK_PARAMETERS) == 0x20, "FSRTL_STACK_PARAMETERS");

FORCEINLINE FSRTL_STACK_PARAMETERS *FsRtlpParameters(PIO_STACK_LOCATION stack)
{
    return (FSRTL_STACK_PARAMETERS *)&stack->Parameters;
}

/* the wdk's inline routine: the cancel routine before, null when the i/o manager already took it to cancel. */
FORCEINLINE PDRIVER_CANCEL FsRtlpSetCancelRoutine(PIRP irp, PDRIVER_CANCEL routine)
{
    return __atomic_exchange_n(&irp->CancelRoutine, routine, __ATOMIC_ACQ_REL);
}
#ifndef IoSetCancelRoutine
#define IoSetCancelRoutine FsRtlpSetCancelRoutine
#endif

#ifndef IRP_ASSOCIATED_IRP
#define IRP_ASSOCIATED_IRP 0x00000008
#endif
#ifndef IRP_SYNCHRONOUS_PAGING_IO
#define IRP_SYNCHRONOUS_PAGING_IO 0x00000040
#endif
#ifndef IRP_DEFER_IO_COMPLETION
#define IRP_DEFER_IO_COMPLETION 0x00000800
#endif

#ifndef IRP_MN_LOCK
#define IRP_MN_LOCK 0x01
#define IRP_MN_UNLOCK_SINGLE 0x02
#define IRP_MN_UNLOCK_ALL 0x03
#define IRP_MN_UNLOCK_ALL_BY_KEY 0x04
#endif
#ifndef IRP_MN_NOTIFY_CHANGE_DIRECTORY
#define IRP_MN_NOTIFY_CHANGE_DIRECTORY 0x02
#define IRP_MN_NOTIFY_CHANGE_DIRECTORY_EX 0x03
#endif
#ifndef IRP_MN_USER_FS_REQUEST
#define IRP_MN_USER_FS_REQUEST 0x00
#define IRP_MN_MOUNT_VOLUME 0x01
#define IRP_MN_VERIFY_VOLUME 0x02
#define IRP_MN_LOAD_FILE_SYSTEM 0x03
#define IRP_MN_KERNEL_CALL 0x04
#endif
#ifndef IRP_MN_DPC
#define IRP_MN_NORMAL 0x00
#define IRP_MN_DPC 0x01
#define IRP_MN_MDL 0x02
#define IRP_MN_COMPLETE 0x04
#define IRP_MN_COMPRESSED 0x08
#define IRP_MN_MDL_DPC (IRP_MN_MDL | IRP_MN_DPC)
#define IRP_MN_COMPLETE_MDL (IRP_MN_COMPLETE | IRP_MN_MDL)
#define IRP_MN_COMPLETE_MDL_DPC (IRP_MN_COMPLETE_MDL | IRP_MN_DPC)
#endif
#ifndef SL_FAIL_IMMEDIATELY
#define SL_FAIL_IMMEDIATELY 0x01
#define SL_EXCLUSIVE_LOCK 0x02
#endif

/*
 * a routine of another part of the kernel, called under a local name and prototype: the part that defines it may
 * declare it with its own types, which a second declaration here would contradict.
 */
#define FSRTL_IMPORT(name) __asm__(#name)

/*
 * fsrtl/worker.c: work the run time library posts to a thread of its own, as windows posts to its stack overflow and
 * delayed worker threads. the item is the caller's memory until its routine runs.
 */
typedef struct _FSRTL_WORK_ITEM {
    LIST_ENTRY Links;
    void(NTAPI *Routine)(PVOID context);
    PVOID Context;
} FSRTL_WORK_ITEM, *PFSRTL_WORK_ITEM;
void FsRtlpQueueWork(PFSRTL_WORK_ITEM item, void(NTAPI *routine)(PVOID context), PVOID context);

/* routines of the i/o manager no header declares. */
NTKERNELAPI PEPROCESS NTAPI IoGetRequestorProcess(PIRP irp);
NTKERNELAPI void NTAPI IoAcquireCancelSpinLock(PKIRQL irql);
NTKERNELAPI void NTAPI IoReleaseCancelSpinLock(KIRQL irql);
NTKERNELAPI PIRP NTAPI IoGetTopLevelIrp(void);
NTKERNELAPI void NTAPI IoSetTopLevelIrp(PIRP irp);

/* exports one part of the package calls in another. */
NTKERNELAPI BOOLEAN NTAPI FsRtlCheckLockForOplockRequest(PFILE_LOCK lock, PLARGE_INTEGER allocation_size);
NTKERNELAPI BOOLEAN NTAPI FsRtlAreThereCurrentOrInProgressFileLocks(PFILE_LOCK lock);
NTKERNELAPI BOOLEAN NTAPI FsRtlIsNameInExpression(PUNICODE_STRING expression, PUNICODE_STRING name, BOOLEAN ignore_case,
                                                  PWCH upcase_table);
NTKERNELAPI BOOLEAN NTAPI FsRtlDoesNameContainWildCards(PUNICODE_STRING name);
NTKERNELAPI NTSTATUS NTAPI FsRtlFindExtraCreateParameter(PECP_LIST list, const GUID *type, PVOID *context,
                                                         ULONG *size);
NTKERNELAPI BOOLEAN NTAPI FsRtlIsEcpAcknowledged(PVOID context);
NTKERNELAPI BOOLEAN NTAPI FsRtlIsEcpFromUserMode(PVOID context);
NTKERNELAPI NTSTATUS NTAPI FsRtlGetEcpListFromIrp(PIRP irp, PECP_LIST *list);
NTKERNELAPI LOGICAL NTAPI FsRtlIsPagingFile(PFILE_OBJECT file);
NTKERNELAPI void NTAPI FsRtlTeardownPerStreamContexts(PFSRTL_ADVANCED_FCB_HEADER header);
NTKERNELAPI NTSTATUS NTAPI FsRtlNormalizeNtstatus(NTSTATUS exception, NTSTATUS generic);
NTKERNELAPI BOOLEAN NTAPI FsRtlIsNtstatusExpected(NTSTATUS status);
NTKERNELAPI NTSTATUS NTAPI FsRtlGetFileSize(PFILE_OBJECT file, PLARGE_INTEGER size);

NTKERNELAPI void NTAPI CcSetFileSizes(PFILE_OBJECT file, PCC_FILE_SIZES sizes);
NTKERNELAPI void NTAPI CcInitializeCacheMap(PFILE_OBJECT file, PCC_FILE_SIZES sizes, BOOLEAN pin_access,
                                            PCACHE_MANAGER_CALLBACKS callbacks, PVOID context);
NTKERNELAPI BOOLEAN NTAPI CcUninitializeCacheMap(PFILE_OBJECT file, PLARGE_INTEGER truncate,
                                                 PCACHE_UNINITIALIZE_EVENT event);
NTKERNELAPI BOOLEAN NTAPI CcCopyRead(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, BOOLEAN wait,
                                     PVOID buffer, PIO_STATUS_BLOCK iosb);
NTKERNELAPI BOOLEAN NTAPI CcCopyWrite(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, BOOLEAN wait,
                                      PVOID buffer);
NTKERNELAPI BOOLEAN NTAPI CcCanIWrite(PFILE_OBJECT file, ULONG bytes, BOOLEAN wait, UCHAR retrying);
NTKERNELAPI void NTAPI CcFlushCache(PSECTION_OBJECT_POINTERS pointers, PLARGE_INTEGER offset, ULONG length,
                                    PIO_STATUS_BLOCK iosb);
NTKERNELAPI BOOLEAN NTAPI CcPurgeCacheSection(PSECTION_OBJECT_POINTERS pointers, PLARGE_INTEGER offset, ULONG length,
                                              ULONG flags);
NTKERNELAPI void NTAPI CcMdlRead(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, PMDL *chain,
                                 PIO_STATUS_BLOCK iosb);
NTKERNELAPI void NTAPI CcMdlReadComplete(PFILE_OBJECT file, PMDL chain);
NTKERNELAPI void NTAPI CcPrepareMdlWrite(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, PMDL *chain,
                                         PIO_STATUS_BLOCK iosb);
NTKERNELAPI void NTAPI CcMdlWriteComplete(PFILE_OBJECT file, PLARGE_INTEGER offset, PMDL chain);
NTKERNELAPI void NTAPI CcMdlWriteAbort(PFILE_OBJECT file, PMDL chain);
NTKERNELAPI PFILE_OBJECT NTAPI CcGetFileObjectFromSectionPtrs(PSECTION_OBJECT_POINTERS pointers);
NTKERNELAPI BOOLEAN NTAPI CcIsThereDirtyData(PVPB vpb);

#endif
