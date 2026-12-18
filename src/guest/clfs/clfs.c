#include <mime/ddk.h>
#include "rtl.h"

#define STATUS_LOG_READ_CONTEXT_INVALID ((NTSTATUS)0xC01A0007L)
#define STATUS_LOG_BLOCKS_EXHAUSTED ((NTSTATUS)0xC01A0006L)
#define STATUS_LOG_RESTART_INVALID ((NTSTATUS)0xC01A0008L)
#define STATUS_LOG_BLOCK_INVALID ((NTSTATUS)0xC01A000AL)
#define STATUS_LOG_NO_RESTART ((NTSTATUS)0x401A000CL)
#define STATUS_LOG_METADATA_CORRUPT ((NTSTATUS)0xC01A000DL)
#define STATUS_LOG_RESERVATION_INVALID ((NTSTATUS)0xC01A0010L)
#define STATUS_LOG_CONTAINER_LIMIT_EXCEEDED ((NTSTATUS)0xC01A0012L)
#define STATUS_LOG_START_OF_LOG ((NTSTATUS)0xC01A0013L)
#define STATUS_LOG_POLICY_ALREADY_INSTALLED ((NTSTATUS)0xC01A0014L)
#define STATUS_LOG_POLICY_NOT_INSTALLED ((NTSTATUS)0xC01A0015L)
#define STATUS_LOG_POLICY_INVALID ((NTSTATUS)0xC01A0016L)
#define STATUS_LOG_POLICY_CONFLICT ((NTSTATUS)0xC01A0017L)
#define STATUS_LOG_RECORDS_RESERVED_INVALID ((NTSTATUS)0xC01A001AL)
#define STATUS_LOG_SPACE_RESERVED_INVALID ((NTSTATUS)0xC01A001BL)
#define STATUS_LOG_TAIL_INVALID ((NTSTATUS)0xC01A001CL)
#define STATUS_LOG_FULL ((NTSTATUS)0xC01A001DL)
#define STATUS_LOG_CANT_DELETE ((NTSTATUS)0xC01A001EL)
#define STATUS_LOG_NOT_ENOUGH_CONTAINERS ((NTSTATUS)0xC01A0023L)
#define STATUS_LOG_FULL_HANDLER_IN_PROGRESS ((NTSTATUS)0xC01A0026L)
#define STATUS_LOG_STATE_INVALID ((NTSTATUS)0xC01A002BL)
#define STATUS_LOG_SHRINK_INCOMPLETE ((NTSTATUS)0x80190009L)

typedef struct _WORK_QUEUE_ITEM {
  LIST_ENTRY List;
  void(NTAPI *WorkerRoutine)(PVOID);
  PVOID Parameter;
} WORK_QUEUE_ITEM, *PWORK_QUEUE_ITEM;

NTKERNELAPI void NTAPI ExQueueWorkItem(PWORK_QUEUE_ITEM item, ULONG queue);
NTKERNELAPI NTSTATUS NTAPI ZwSetInformationFile(HANDLE handle, PIO_STATUS_BLOCK iosb, PVOID info, ULONG length,
                                                FILE_INFORMATION_CLASS klass);
NTKERNELAPI NTSTATUS NTAPI ZwFlushBuffersFile(HANDLE handle, PIO_STATUS_BLOCK iosb);

#define CLFS_TAG 'sflC'

/* ------------------------------------------------------------------ log sequence numbers */

/* a container in the high half, below it the offset of a block in sectors of 512 bytes and the record in that block. */
typedef struct _CLFS_LSN {
    ULONGLONG Value;
} CLFS_LSN, *PCLFS_LSN;

#define LSN_INVALID 0xFFFFFFFF00000000ull
#define LSN_RECORD_MASK 0x1FFu
#define LSN_BLOCK_MASK 0xFFFFFE00u

const CLFS_LSN CLFS_LSN_INVALID = {LSN_INVALID};
const CLFS_LSN CLFS_LSN_NULL = {0};

CLFS_LSN NTAPI ClfsLsnCreate(ULONG container, ULONG block, ULONG record)
{
    CLFS_LSN lsn = {LSN_INVALID};
    if (container != 0xFFFFFFFF && !(block & LSN_RECORD_MASK) && !(record & LSN_BLOCK_MASK))
        lsn.Value = record | block | ((ULONGLONG)container << 32);
    return lsn;
}

ULONG NTAPI ClfsLsnContainer(const CLFS_LSN *lsn)
{
    return lsn ? (ULONG)(lsn->Value >> 32) : 0xFFFFFFFF;
}

ULONG NTAPI ClfsLsnBlockOffset(const CLFS_LSN *lsn)
{
    return lsn ? (ULONG)lsn->Value & LSN_BLOCK_MASK : 0xFFFFFFFF;
}

ULONG NTAPI ClfsLsnRecordSequence(const CLFS_LSN *lsn)
{
    return lsn ? (ULONG)lsn->Value & LSN_RECORD_MASK : 0xFFFFFFFF;
}

BOOLEAN NTAPI ClfsLsnNull(const CLFS_LSN *lsn)
{
    return lsn && lsn->Value == 0;
}

BOOLEAN NTAPI ClfsLsnInvalid(const CLFS_LSN *lsn)
{
    return lsn && lsn->Value == LSN_INVALID;
}

BOOLEAN NTAPI ClfsLsnEqual(const CLFS_LSN *a, const CLFS_LSN *b)
{
    return a && b && a->Value == b->Value;
}

BOOLEAN NTAPI ClfsLsnLess(const CLFS_LSN *a, const CLFS_LSN *b)
{
    return a && b && a->Value < b->Value;
}

BOOLEAN NTAPI ClfsLsnGreater(const CLFS_LSN *a, const CLFS_LSN *b)
{
    return a && b && a->Value > b->Value;
}

CLFS_LSN NTAPI ClfsEarlierLsn(const CLFS_LSN *lsn)
{
  if (!lsn || lsn->Value == 0 || lsn->Value == LSN_INVALID) {
    return CLFS_LSN_INVALID;
  }

  ULONG low = (ULONG)lsn->Value;
  ULONG high = (ULONG)(lsn->Value >> 32);

  low--;
  if (low == 0xFFFFFFFFu) {
    if (high == 0) {
      return CLFS_LSN_INVALID;
    }

    high--;
  }

  return (CLFS_LSN){((ULONGLONG)high << 32) | low};
}

CLFS_LSN NTAPI ClfsLaterLsn(const CLFS_LSN *lsn)
{
  if (!lsn || lsn->Value == 0 || lsn->Value == LSN_INVALID) {
    return CLFS_LSN_INVALID;
  }

  ULONG low = (ULONG)lsn->Value;
  ULONG high = (ULONG)(lsn->Value >> 32);

  low++;
  if (low == 0) {
    if (high == 0xFFFFFFFFu) {
      return CLFS_LSN_INVALID;
    }

    high++;
  }

  return (CLFS_LSN){((ULONGLONG)high << 32) | low};
}

/* the bytes between the blocks of two records, plus one block: zero only for one and the same record. */
NTSTATUS NTAPI ClfsLsnDifference(PCLFS_LSN start, PCLFS_LSN finish, ULONG container_size, ULONG max_block,
                                 PLONGLONG difference)
{
    if (!start || !finish || !difference || !max_block || !container_size)
        return STATUS_INVALID_PARAMETER;
    *difference = 0;
    if (start->Value == finish->Value)
        return STATUS_SUCCESS;
    LONGLONG from = (LONGLONG)((start->Value & LSN_BLOCK_MASK) + (start->Value >> 32) * container_size);
    LONGLONG to = (LONGLONG)((finish->Value & LSN_BLOCK_MASK) + (finish->Value >> 32) * container_size);
    *difference = (to > from ? to - from : from - to) + max_block;
    return STATUS_SUCCESS;
}

static inline ULONG lsn_container(ULONGLONG lsn)
{
    return (ULONG)(lsn >> 32);
}

static inline ULONG lsn_offset(ULONGLONG lsn)
{
    return (ULONG)lsn & LSN_BLOCK_MASK;
}

static inline ULONG lsn_record(ULONGLONG lsn)
{
    return (ULONG)lsn & LSN_RECORD_MASK;
}

static inline ULONGLONG lsn_block(ULONGLONG lsn)
{
    return lsn & ~(ULONGLONG)LSN_RECORD_MASK;
}

static inline ULONGLONG lsn_make(ULONG container, ULONG offset)
{
    return ((ULONGLONG)container << 32) | offset;
}

/* ------------------------------------------------------------------ the format on disk */

/*
 * mime's own format, not the one of Windows. the base file holds the description of the log twice, in two slots
 * written in turn, so the one a crash tears leaves the other. each container starts with a sector that names its log.
 * the rest holds blocks: a header, then records at eight byte boundaries, the whole padded to a sector. a block never
 * crosses its container.
 */
#define SECTOR 512u
#define BASE_SIGNATURE 0x424C464D      /* "MFLB" */
#define CONTAINER_SIGNATURE 0x434C464D /* "MFLC" */
#define BLOCK_SIGNATURE 0x4B4C464D     /* "MFLK" */
#define FORMAT_VERSION 1
#define BASE_SLOT_SIZE 0x40000u
#define MAX_CONTAINERS 1023u
#define CONTAINER_UNUSED 0xFFFFFFFFu
#define FIRST_BLOCK SECTOR
#define BLOCK_RECORDS_MAX 0x1FFu

typedef struct BASE_RECORD {
    ULONG Signature;
    ULONG Version;
    ULONG Length;
    ULONG Checksum;
    ULONGLONG Sequence;
    GUID Identity;
    ULONGLONG ContainerSize;
    ULONG ContainerCount;
    ULONG Reserved;
    ULONGLONG BaseLsn;
    ULONGLONG RestartLsn;
    /* where the search for the end of the log starts, and the serial number the block there has. */
    ULONGLONG Checkpoint;
    ULONGLONG CheckpointSequence;
} BASE_RECORD;

/* follows the record once per container, each padded to eight bytes. */
typedef struct BASE_CONTAINER {
    ULONG LogicalId;
    USHORT NameLength;
    USHORT Reserved;
} BASE_CONTAINER;

typedef struct CONTAINER_HEADER {
    ULONG Signature;
    ULONG Version;
    GUID Identity;
    ULONGLONG ContainerSize;
} CONTAINER_HEADER;

typedef struct BLOCK_HEADER {
    ULONG Signature;
    ULONG Checksum;
    ULONGLONG Lsn;
    ULONGLONG Sequence;
    ULONG Length;
    ULONG Records;
    GUID Identity;
    ULONGLONG Reserved[2];
} BLOCK_HEADER;
MIME_STATIC_ASSERT(sizeof(BLOCK_HEADER) == 64, "BLOCK_HEADER");

#define CLFS_RECORD_DATA 1
#define CLFS_RECORD_RESTART 2

typedef struct RECORD_HEADER {
    ULONGLONG Lsn;
    ULONGLONG UndoNext;
    ULONGLONG Previous;
    ULONG Length;
    ULONG DataLength;
    UCHAR Type;
    UCHAR Reserved[7];
} RECORD_HEADER;
MIME_STATIC_ASSERT(sizeof(RECORD_HEADER) == 40, "RECORD_HEADER");

static ULONG g_crc_table[256];
static BOOLEAN g_crc_ready;

static ULONG crc32(ULONG crc, const void *data, SIZE_T size)
{
    if (!g_crc_ready) {
        for (ULONG i = 0; i < 256; i++) {
            ULONG c = i;
            for (ULONG k = 0; k < 8; k++)
                c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            g_crc_table[i] = c;
        }
        g_crc_ready = TRUE;
    }
    const UCHAR *p = data;
    crc = ~crc;
    while (size--)
        crc = g_crc_table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

/* ------------------------------------------------------------------ files */

static void *clfs_alloc(SIZE_T size)
{
    return ExAllocatePool2(POOL_FLAG_PAGED, size ? size : 1, CLFS_TAG);
}

static void clfs_free(void *p)
{
    if (p)
        ExFreePoolWithTag(p, CLFS_TAG);
}

static NTSTATUS file_open(PUNICODE_STRING name, ULONG disposition, HANDLE *file, BOOLEAN *created)
{
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb = {};
    InitializeObjectAttributes(&attributes, name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    NTSTATUS status = ZwCreateFile(file, GENERIC_READ | GENERIC_WRITE | DELETE | SYNCHRONIZE, &attributes, &iosb,
                                   nullptr, FILE_ATTRIBUTE_NORMAL, 0, disposition,
                                   FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
    if (NT_SUCCESS(status) && created)
        *created = iosb.Information == FILE_CREATED;
    return status;
}

static NTSTATUS file_read(HANDLE file, ULONGLONG offset, void *buffer, ULONG length)
{
    IO_STATUS_BLOCK iosb = {};
    LARGE_INTEGER at;
    at.QuadPart = (LONGLONG)offset;
    NTSTATUS status = ZwReadFile(file, nullptr, nullptr, nullptr, &iosb, buffer, length, &at, nullptr);
    if (NT_SUCCESS(status) && iosb.Information != length)
        status = STATUS_END_OF_FILE;
    return status;
}

static NTSTATUS file_write(HANDLE file, ULONGLONG offset, const void *buffer, ULONG length)
{
    IO_STATUS_BLOCK iosb = {};
    LARGE_INTEGER at;
    at.QuadPart = (LONGLONG)offset;
    return ZwWriteFile(file, nullptr, nullptr, nullptr, &iosb, (PVOID)buffer, length, &at, nullptr);
}

static NTSTATUS file_flush(HANDLE file)
{
    IO_STATUS_BLOCK iosb = {};
    return ZwFlushBuffersFile(file, &iosb);
}

static NTSTATUS file_size(HANDLE file, ULONGLONG *size)
{
    IO_STATUS_BLOCK iosb = {};
    FILE_STANDARD_INFORMATION info = {};
    NTSTATUS status = ZwQueryInformationFile(file, &iosb, &info, sizeof(info), FileStandardInformation);
    if (NT_SUCCESS(status))
        *size = (ULONGLONG)info.EndOfFile.QuadPart;
    return status;
}

static NTSTATUS file_set_size(HANDLE file, ULONGLONG size)
{
    IO_STATUS_BLOCK iosb = {};
    FILE_END_OF_FILE_INFORMATION info;
    info.EndOfFile.QuadPart = (LONGLONG)size;
    return ZwSetInformationFile(file, &iosb, &info, sizeof(info), FileEndOfFileInformation);
}

static void file_delete(HANDLE file)
{
    IO_STATUS_BLOCK iosb = {};
    FILE_DISPOSITION_INFORMATION info = {};
    info.DeleteFile = TRUE;
    ZwSetInformationFile(file, &iosb, &info, sizeof(info), FileDispositionInformation);
}

/* ------------------------------------------------------------------ the log in memory */

typedef struct CONTAINER {
    HANDLE File;
    ULONG LogicalId;
    BOOLEAN Dirty;
    UNICODE_STRING Name;
} CONTAINER;

#define CLFS_POLICY_COUNT 10

typedef struct _CLFS_MGMT_POLICY {
    ULONG Version;
    ULONG LengthInBytes;
    ULONG PolicyFlags;
    ULONG PolicyType;
    union {
        struct {
            ULONG First;
            ULONG Second;
        } Numbers;
        struct {
            USHORT LengthInBytes;
            WCHAR String[1];
        } Text;
    } Parameters;
} CLFS_MGMT_POLICY, *PCLFS_MGMT_POLICY;
MIME_STATIC_ASSERT(sizeof(CLFS_MGMT_POLICY) == 24, "CLFS_MGMT_POLICY");

typedef struct LOG {
    LIST_ENTRY Link;
    LONG References;
    ERESOURCE Lock;
    UNICODE_STRING Name;
    HANDLE Base;
    PFILE_OBJECT BaseFileObject;
    BOOLEAN Deleted;
    GUID Identity;
    ULONGLONG MetaSequence;
    ULONGLONG ContainerSize;
    ULONG ContainerCount;
    ULONG ContainerCapacity;
    CONTAINER *Containers;
    ULONGLONG BaseLsn;
    ULONGLONG RestartLsn;
    ULONGLONG ArchiveTailLsn;
    /* everything below is in its container for good, with the serial number the block there has or will have. */
    ULONGLONG FlushedLsn;
    ULONGLONG FlushedSequence;
    /* where the next block starts, or where the open one does. */
    ULONGLONG NextBlock;
    ULONGLONG NextSequence;
    /* the block records are appended to until it is full or flushed. */
    UCHAR *Block;
    ULONG BlockCapacity;
    ULONG BlockLimit;
    ULONG BlockUsed;
    ULONG BlockRecords;
    BOOLEAN BlockOpen;
    /* the bytes the marshalling areas hold back for records they announced. */
    LONGLONG Reserved;
    LIST_ENTRY Clients;
    CLFS_MGMT_POLICY *Policies[CLFS_POLICY_COUNT];
    ULONG MgmtState;
    NTSTATUS MgmtPinStatus;
    ULONGLONG NextContainerSuffix;
    BOOLEAN AutoGrowInitialized;
    ULONG ErrorState[6];
} LOG;

#define CCB_SIGNATURE 0xC1FDF009

typedef struct CCB {
    ULONG Signature;
    LOG *Log;
    HANDLE Handle;
    BOOLEAN CanRead, CanWrite, CanDelete;
} CCB;

static LIST_ENTRY g_logs;
static ERESOURCE g_lock;
static LONG g_initialized;
static PDEVICE_OBJECT g_device;
static ULONG g_error_state[6];

static void log_record_error(LOG *log, NTSTATUS status, ULONG kind)
{
  if (NT_SUCCESS(status)) {
    return;
  }

  ULONG slot = kind < 2 ? kind * 2 : 4;
  if (log) {
    log->ErrorState[slot] = (ULONG)status;
    log->ErrorState[slot + 1]++;
  }

  g_error_state[slot] = (ULONG)status;
  g_error_state[slot + 1]++;
}

static void clfs_initialize(void)
{
    LONG expected = 0;
    if (!__atomic_compare_exchange_n(&g_initialized, &expected, 1, FALSE, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
        return;
    InitializeListHead(&g_logs);
    ExInitializeResourceLite(&g_lock);
}

static void log_lock(LOG *log)
{
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&log->Lock, TRUE);
}

static void log_unlock(LOG *log)
{
    ExReleaseResourceLite(&log->Lock);
    KeLeaveCriticalRegion();
}

static CONTAINER *container_by_id(LOG *log, ULONG id)
{
    for (ULONG i = 0; i < log->ContainerCount; i++)
        if (log->Containers[i].LogicalId == id)
            return &log->Containers[i];
    return nullptr;
}

/*
 * where blocks end in a container. an lsn has 32 bits for the offset, so the last sector of a container of 4 GB stays
 * empty and the end of a block is always an offset an lsn can hold.
 */
static ULONGLONG container_end(const LOG *log)
{
    return log->ContainerSize > LSN_BLOCK_MASK ? LSN_BLOCK_MASK : log->ContainerSize;
}

/* a container nothing live is in: never written, or wholly below the base of the log. */
static BOOLEAN container_is_free(const LOG *log, const CONTAINER *c)
{
    return c->LogicalId == CONTAINER_UNUSED || c->LogicalId < lsn_container(log->BaseLsn);
}

static ULONGLONG log_last_lsn(const LOG *log)
{
    return log->BlockOpen ? log->NextBlock | log->BlockRecords : log->NextBlock;
}

/* the bytes records can still take: the rest of the container being written and every free one. */
static LONGLONG log_available(LOG *log)
{
    LONGLONG available = 0;
    if (container_by_id(log, lsn_container(log->NextBlock))) {
        available = (LONGLONG)container_end(log) - lsn_offset(log->NextBlock);
        if (log->BlockOpen)
            available -= log->BlockUsed;
    }
    for (ULONG i = 0; i < log->ContainerCount; i++)
        if (container_is_free(log, &log->Containers[i]))
            available += (LONGLONG)container_end(log) - FIRST_BLOCK;
    return available;
}

/* ------------------------------------------------------------------ the base file */

static ULONG base_record_size(const LOG *log)
{
    ULONG size = sizeof(BASE_RECORD);
    for (ULONG i = 0; i < log->ContainerCount; i++)
        size += (sizeof(BASE_CONTAINER) + log->Containers[i].Name.Length + 7) & ~7u;
    return size;
}

static NTSTATUS base_write(LOG *log)
{
    ULONG size = base_record_size(log);
    ULONG padded = (size + SECTOR - 1) & ~(SECTOR - 1);
    if (padded > BASE_SLOT_SIZE)
        return STATUS_LOG_CONTAINER_LIMIT_EXCEEDED;
    BASE_RECORD *record = clfs_alloc(padded);
    if (!record)
        return STATUS_INSUFFICIENT_RESOURCES;
    record->Signature = BASE_SIGNATURE;
    record->Version = FORMAT_VERSION;
    record->Length = size;
    record->Sequence = log->MetaSequence + 1;
    record->Identity = log->Identity;
    record->ContainerSize = log->ContainerSize;
    record->ContainerCount = log->ContainerCount;
    record->BaseLsn = log->BaseLsn;
    record->RestartLsn = log->RestartLsn;
    record->Checkpoint = log->FlushedLsn;
    record->CheckpointSequence = log->FlushedSequence;
    UCHAR *at = (UCHAR *)(record + 1);
    for (ULONG i = 0; i < log->ContainerCount; i++) {
        const CONTAINER *c = &log->Containers[i];
        BASE_CONTAINER *entry = (BASE_CONTAINER *)at;
        entry->LogicalId = c->LogicalId;
        entry->NameLength = c->Name.Length;
        memcpy(entry + 1, c->Name.Buffer, c->Name.Length);
        at += (sizeof(*entry) + c->Name.Length + 7) & ~7u;
    }
    record->Checksum = crc32(0, record, size);
    NTSTATUS status = file_write(log->Base, (record->Sequence & 1) * BASE_SLOT_SIZE, record, padded);
    if (NT_SUCCESS(status))
        status = file_flush(log->Base);
    if (NT_SUCCESS(status))
        log->MetaSequence = record->Sequence;
    else
        log_record_error(log, status, 2);
    clfs_free(record);
    return status;
}

/* one slot, when it holds a whole record that checks out. */
static BASE_RECORD *base_read_slot(HANDLE file, ULONG slot)
{
    BASE_RECORD head;
    if (!NT_SUCCESS(file_read(file, (ULONGLONG)slot * BASE_SLOT_SIZE, &head, sizeof(head))))
        return nullptr;
    if (head.Signature != BASE_SIGNATURE || head.Version != FORMAT_VERSION || head.Length < sizeof(head) ||
        head.Length > BASE_SLOT_SIZE || head.ContainerCount > MAX_CONTAINERS || (head.Sequence & 1) != slot)
        return nullptr;
    BASE_RECORD *record = clfs_alloc(head.Length);
    if (!record)
        return nullptr;
    ULONG checksum = head.Checksum;
    if (NT_SUCCESS(file_read(file, (ULONGLONG)slot * BASE_SLOT_SIZE, record, head.Length))) {
        record->Checksum = 0;
        if (crc32(0, record, head.Length) == checksum)
            return record;
    }
    clfs_free(record);
    return nullptr;
}

static void log_free_containers(LOG *log)
{
    for (ULONG i = 0; i < log->ContainerCount; i++) {
        if (log->Containers[i].File)
            ZwClose(log->Containers[i].File);
        clfs_free(log->Containers[i].Name.Buffer);
    }
    clfs_free(log->Containers);
    log->Containers = nullptr;
    log->ContainerCount = log->ContainerCapacity = 0;
}

static NTSTATUS log_reserve_containers(LOG *log, ULONG count)
{
    if (count <= log->ContainerCapacity)
        return STATUS_SUCCESS;
    ULONG capacity = log->ContainerCapacity ? log->ContainerCapacity * 2 : 8;
    if (capacity < count)
        capacity = count;
    CONTAINER *grown = clfs_alloc(capacity * sizeof(*grown));
    if (!grown)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (log->ContainerCount)
        memcpy(grown, log->Containers, log->ContainerCount * sizeof(*grown));
    clfs_free(log->Containers);
    log->Containers = grown;
    log->ContainerCapacity = capacity;
    return STATUS_SUCCESS;
}

static NTSTATUS base_load(LOG *log, const BASE_RECORD *record)
{
    /* the sizes a log is made with, and a place a block can start at. */
    if (record->ContainerSize > 0x100000000ull || (record->ContainerSize & 0x7FFFF) ||
        (record->ContainerCount && !record->ContainerSize) || lsn_record(record->Checkpoint) ||
        lsn_offset(record->Checkpoint) < FIRST_BLOCK)
        return STATUS_LOG_METADATA_CORRUPT;
    log->MetaSequence = record->Sequence;
    log->Identity = record->Identity;
    log->ContainerSize = record->ContainerSize;
    log->BaseLsn = record->BaseLsn;
    log->RestartLsn = record->RestartLsn;
    log->FlushedLsn = log->NextBlock = record->Checkpoint;
    log->FlushedSequence = log->NextSequence = record->CheckpointSequence;
    NTSTATUS status = log_reserve_containers(log, record->ContainerCount);
    if (!NT_SUCCESS(status))
        return status;
    const UCHAR *at = (const UCHAR *)(record + 1), *end = (const UCHAR *)record + record->Length;
    for (ULONG i = 0; i < record->ContainerCount; i++) {
        const BASE_CONTAINER *entry = (const BASE_CONTAINER *)at;
        if (at > end || (SIZE_T)(end - at) < sizeof(*entry) ||
            (SIZE_T)(end - at) < sizeof(*entry) + entry->NameLength || (entry->NameLength & 1))
            return STATUS_LOG_METADATA_CORRUPT;
        CONTAINER *c = &log->Containers[log->ContainerCount];
        c->Name.Buffer = clfs_alloc(entry->NameLength + sizeof(WCHAR));
        if (!c->Name.Buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
        memcpy(c->Name.Buffer, entry + 1, entry->NameLength);
        c->Name.Length = entry->NameLength;
        c->Name.MaximumLength = (USHORT)(entry->NameLength + sizeof(WCHAR));
        c->LogicalId = entry->LogicalId;
        log->ContainerCount++;
        status = file_open(&c->Name, FILE_OPEN, &c->File, nullptr);
        if (!NT_SUCCESS(status))
            return status;
        at += (sizeof(*entry) + entry->NameLength + 7) & ~7u;
    }
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ blocks */

static BOOLEAN block_is_valid(const LOG *log, const BLOCK_HEADER *header, ULONGLONG lsn, ULONGLONG room)
{
    return header->Signature == BLOCK_SIGNATURE && header->Lsn == lsn && header->Length >= sizeof(*header) &&
           header->Length <= room && header->Records && header->Records <= BLOCK_RECORDS_MAX &&
           !memcmp(&header->Identity, &log->Identity, sizeof(GUID));
}

/* a block a container holds, in memory of the caller's allocator, checked whole. */
static NTSTATUS block_read(LOG *log, ULONGLONG lsn, void *(*allocate)(void *, SIZE_T), void (*release)(void *, void *),
                           void *context, UCHAR **out, ULONG *length)
{
    CONTAINER *c = container_by_id(log, lsn_container(lsn));
    ULONG offset = lsn_offset(lsn);
    if (!c || offset < FIRST_BLOCK || (ULONGLONG)offset + SECTOR > container_end(log))
        return STATUS_LOG_BLOCK_INVALID;
    UCHAR sector[SECTOR];
    NTSTATUS status = file_read(c->File, offset, sector, sizeof(sector));
    if (!NT_SUCCESS(status))
        return status == STATUS_END_OF_FILE ? STATUS_LOG_BLOCK_INVALID : status;
    BLOCK_HEADER *header = (BLOCK_HEADER *)sector;
    if (!block_is_valid(log, header, lsn, container_end(log) - offset))
        return STATUS_LOG_BLOCK_INVALID;
    ULONG size = header->Length;
    UCHAR *block = allocate(context, size);
    if (!block)
        return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(block, sector, size < SECTOR ? size : SECTOR);
    if (size > SECTOR)
        status = file_read(c->File, (ULONGLONG)offset + SECTOR, block + SECTOR, size - SECTOR);
    if (NT_SUCCESS(status)) {
        header = (BLOCK_HEADER *)block;
        ULONG checksum = header->Checksum;
        header->Checksum = 0;
        if (crc32(0, block, size) != checksum)
            status = STATUS_LOG_BLOCK_INVALID;
        header->Checksum = checksum;
    } else if (status == STATUS_END_OF_FILE) {
        status = STATUS_LOG_BLOCK_INVALID;
    }
    if (!NT_SUCCESS(status)) {
        release(context, block);
        return status;
    }
    *out = block;
    *length = size;
    return STATUS_SUCCESS;
}

/* the record with an index in a block, nullptr when the block has none or is not sound there. */
static RECORD_HEADER *block_record(UCHAR *block, ULONG length, ULONG index)
{
    const BLOCK_HEADER *header = (const BLOCK_HEADER *)block;
    ULONG at = sizeof(*header);
    for (ULONG i = 0; i < header->Records; i++) {
        if (at > length || length - at < sizeof(RECORD_HEADER))
            return nullptr;
        RECORD_HEADER *record = (RECORD_HEADER *)(block + at);
        if (record->Length < sizeof(*record) || record->Length > length - at ||
            record->DataLength > record->Length - sizeof(*record))
            return nullptr;
        if (i == index)
            return record;
        at += (record->Length + 7) & ~7u;
    }
    return nullptr;
}

static void *pool_allocate(void *context, SIZE_T size)
{
    (void)context;
    return clfs_alloc(size);
}

static void pool_release(void *context, void *p)
{
    (void)context;
    clfs_free(p);
}

/* writes the open block where it belongs and starts the next one after it. */
static NTSTATUS block_close(LOG *log)
{
    if (!log->BlockOpen)
        return STATUS_SUCCESS;
    CONTAINER *c = container_by_id(log, lsn_container(log->NextBlock));
    if (!c)
        return STATUS_LOG_STATE_INVALID;
    ULONG padded = (log->BlockUsed + SECTOR - 1) & ~(SECTOR - 1);
    BLOCK_HEADER *header = (BLOCK_HEADER *)log->Block;
    memset(header, 0, sizeof(*header));
    header->Signature = BLOCK_SIGNATURE;
    header->Lsn = log->NextBlock;
    header->Sequence = log->NextSequence;
    header->Length = log->BlockUsed;
    header->Records = log->BlockRecords;
    header->Identity = log->Identity;
    header->Checksum = crc32(0, log->Block, log->BlockUsed);
    memset(log->Block + log->BlockUsed, 0, padded - log->BlockUsed);
    NTSTATUS status = file_write(c->File, lsn_offset(log->NextBlock), log->Block, padded);
    if (!NT_SUCCESS(status)) {
        log_record_error(log, status, 1);
        return status;
    }
    c->Dirty = TRUE;
    log->NextSequence++;
    log->NextBlock = lsn_make(lsn_container(log->NextBlock), lsn_offset(log->NextBlock) + padded);
    log->BlockOpen = FALSE;
    return STATUS_SUCCESS;
}

/* everything appended so far reaches the disk. */
static NTSTATUS log_flush(LOG *log)
{
    NTSTATUS status = block_close(log);
    if (!NT_SUCCESS(status))
        return status;
    for (ULONG i = 0; i < log->ContainerCount; i++) {
        CONTAINER *c = &log->Containers[i];
        if (!c->Dirty)
            continue;
        status = file_flush(c->File);
        if (!NT_SUCCESS(status)) {
            log_record_error(log, status, 0);
            return status;
        }
        c->Dirty = FALSE;
    }
    log->FlushedLsn = log->NextBlock;
    log->FlushedSequence = log->NextSequence;
    return STATUS_SUCCESS;
}

/*
 * the log goes on in a free container, which becomes the next one in the order of the log. the base file says so
 * before anything is written there, and a log with no free container is full.
 */
static NTSTATUS log_next_container(LOG *log)
{
    CONTAINER *next = nullptr;
    for (ULONG i = 0; i < log->ContainerCount; i++) {
        CONTAINER *c = &log->Containers[i];
        if (!container_is_free(log, c))
            continue;
        if (!next || (next->LogicalId != CONTAINER_UNUSED && (c->LogicalId == CONTAINER_UNUSED ||
                                                               c->LogicalId < next->LogicalId)))
            next = c;
    }
    if (!next)
        return STATUS_LOG_FULL;
    NTSTATUS status = log_flush(log);
    if (!NT_SUCCESS(status))
        return status;
    ULONG previous = next->LogicalId;
    ULONGLONG position = log->NextBlock;
    next->LogicalId = lsn_container(position) + 1;
    log->NextBlock = log->FlushedLsn = lsn_make(next->LogicalId, FIRST_BLOCK);
    status = base_write(log);
    if (!NT_SUCCESS(status)) {
        next->LogicalId = previous;
        log->NextBlock = log->FlushedLsn = position;
    }
    return status;
}

/* a block is opened for a first record of the given size, in a buffer as large as the area that appends asks. */
static NTSTATUS block_open(LOG *log, ULONG capacity, ULONG first)
{
    ULONGLONG whole = ((ULONGLONG)first + SECTOR - 1) & ~(ULONGLONG)(SECTOR - 1);
    if (!log->ContainerCount)
        return STATUS_LOG_FULL;
    if (FIRST_BLOCK + whole > container_end(log))
        return STATUS_BUFFER_TOO_SMALL;
    if (!container_by_id(log, lsn_container(log->NextBlock)) ||
        lsn_offset(log->NextBlock) + whole > container_end(log)) {
        NTSTATUS status = log_next_container(log);
        if (!NT_SUCCESS(status))
            return status;
    }
    ULONGLONG room = container_end(log) - lsn_offset(log->NextBlock);
    ULONG limit = capacity < room ? capacity : (ULONG)room;
    if (limit > log->BlockCapacity) {
        UCHAR *block = clfs_alloc(limit);
        if (!block)
            return STATUS_INSUFFICIENT_RESOURCES;
        clfs_free(log->Block);
        log->Block = block;
        log->BlockCapacity = limit;
    }
    log->BlockLimit = limit;
    log->BlockUsed = sizeof(BLOCK_HEADER);
    log->BlockRecords = 0;
    log->BlockOpen = TRUE;
    return STATUS_SUCCESS;
}

typedef struct _CLFS_WRITE_ENTRY {
    PVOID Buffer;
    ULONG ByteLength;
} CLFS_WRITE_ENTRY, *PCLFS_WRITE_ENTRY;

/* one record of the entries, each padded to the alignment, in the open block or a new one. */
static NTSTATUS log_append(LOG *log, ULONG capacity, const CLFS_WRITE_ENTRY *entries, ULONG count, ULONG alignment,
                           ULONG payload, UCHAR type, ULONGLONG undo_next, ULONGLONG previous, ULONGLONG *lsn)
{
    ULONG size = (ULONG)sizeof(RECORD_HEADER) + payload;
    ULONG padded = (size + 7) & ~7u;
    if (log->BlockOpen && (log->BlockRecords >= BLOCK_RECORDS_MAX || padded > log->BlockLimit - log->BlockUsed)) {
        NTSTATUS status = block_close(log);
        if (!NT_SUCCESS(status))
            return status;
    }
    if (!log->BlockOpen) {
        NTSTATUS status = block_open(log, capacity, (ULONG)sizeof(BLOCK_HEADER) + padded);
        if (!NT_SUCCESS(status))
            return status;
    }
    RECORD_HEADER *record = (RECORD_HEADER *)(log->Block + log->BlockUsed);
    memset(record, 0, sizeof(*record));
    record->Lsn = log->NextBlock | log->BlockRecords;
    record->UndoNext = undo_next;
    record->Previous = previous;
    record->Length = size;
    record->DataLength = payload;
    record->Type = type;
    UCHAR *at = (UCHAR *)(record + 1);
    for (ULONG i = 0; i < count; i++) {
        ULONG length = entries[i].ByteLength;
        ULONG aligned = (ULONG)(((ULONGLONG)length + alignment - 1) / alignment * alignment);
        if (length)
            memcpy(at, entries[i].Buffer, length);
        memset(at + length, 0, aligned - length);
        at += aligned;
    }
    memset(at, 0, padded - size);
    log->BlockUsed += padded;
    log->BlockRecords++;
    *lsn = record->Lsn;
    return STATUS_SUCCESS;
}

/*
 * the end of a log that was not closed in order: blocks are followed from the last position the base file knows for
 * as long as each is the one expected there, by its place, its serial number and its checksum. where a container has
 * no further block the search goes on in the one after it.
 */
static NTSTATUS log_recover(LOG *log)
{
    ULONGLONG at = log->NextBlock, sequence = log->NextSequence;
    for (;;) {
        UCHAR *block = nullptr;
        ULONG length = 0;
        NTSTATUS status = block_read(log, at, pool_allocate, pool_release, nullptr, &block, &length);
        if (NT_SUCCESS(status) && ((BLOCK_HEADER *)block)->Sequence != sequence) {
            clfs_free(block);
            status = STATUS_LOG_BLOCK_INVALID;
        }
        if (status == STATUS_LOG_BLOCK_INVALID) {
            ULONGLONG after = lsn_make(lsn_container(at) + 1, FIRST_BLOCK);
            if (lsn_offset(at) == FIRST_BLOCK || !container_by_id(log, lsn_container(after)))
                break;
            at = after;
            continue;
        }
        if (!NT_SUCCESS(status))
            return status;
        const BLOCK_HEADER *header = (const BLOCK_HEADER *)block;
        for (ULONG i = 0; i < header->Records; i++) {
            const RECORD_HEADER *record = block_record(block, length, i);
            if (record && record->Type == CLFS_RECORD_RESTART)
                log->RestartLsn = record->Lsn;
        }
        clfs_free(block);
        at = lsn_make(lsn_container(at), lsn_offset(at) + ((length + SECTOR - 1) & ~(SECTOR - 1)));
        sequence++;
    }
    log->NextBlock = log->FlushedLsn = at;
    log->NextSequence = log->FlushedSequence = sequence;
    return STATUS_SUCCESS;
}

static void log_destroy(LOG *log)
{
    log_free_containers(log);
    if (log->BaseFileObject) {
        ObfDereferenceObject(log->BaseFileObject);
        log->BaseFileObject = nullptr;
    }
    if (log->Base)
        ZwClose(log->Base);
    for (ULONG i = 0; i < CLFS_POLICY_COUNT; i++)
        clfs_free(log->Policies[i]);
    clfs_free(log->Block);
    clfs_free(log->Name.Buffer);
    ExDeleteResourceLite(&log->Lock);
    clfs_free(log);
}

/* opens or creates the log of a base file. the caller holds the lock of the list. */
static NTSTATUS log_open(PUNICODE_STRING name, ULONG disposition, LOG **out, BOOLEAN *created)
{
    LOG *log = clfs_alloc(sizeof(*log));
    if (!log)
        return STATUS_INSUFFICIENT_RESOURCES;
    ExInitializeResourceLite(&log->Lock);
    InitializeListHead(&log->Clients);
    log->ArchiveTailLsn = LSN_INVALID;
    log->Name.Buffer = clfs_alloc(name->Length + sizeof(WCHAR));
    NTSTATUS status = log->Name.Buffer ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    if (NT_SUCCESS(status)) {
        memcpy(log->Name.Buffer, name->Buffer, name->Length);
        log->Name.Length = name->Length;
        log->Name.MaximumLength = (USHORT)(name->Length + sizeof(WCHAR));
        status = file_open(&log->Name, disposition, &log->Base, created);
    }
    if (NT_SUCCESS(status)) {
      status = ObReferenceObjectByHandle(
        log->Base,
        0,
        nullptr,
        KernelMode,
        (PVOID *)&log->BaseFileObject,
        nullptr
      );
    }
    /* a base file with nothing in it is what a creation that never got to write leaves: the log is new. */
    ULONGLONG size = 0;
    if (NT_SUCCESS(status) && !*created && NT_SUCCESS(file_size(log->Base, &size)) && !size)
        *created = TRUE;
    if (NT_SUCCESS(status) && *created) {
        MimeRandomBytes(&log->Identity, sizeof(log->Identity));
        log->BaseLsn = log->FlushedLsn = log->NextBlock = lsn_make(0, FIRST_BLOCK);
        log->RestartLsn = LSN_INVALID;
        status = base_write(log);
        if (!NT_SUCCESS(status))
            file_delete(log->Base);
    } else if (NT_SUCCESS(status)) {
        BASE_RECORD *first = base_read_slot(log->Base, 0), *second = base_read_slot(log->Base, 1);
        BASE_RECORD *record = first && (!second || first->Sequence > second->Sequence) ? first : second;
        status = record ? base_load(log, record) : STATUS_LOG_METADATA_CORRUPT;
        clfs_free(first);
        clfs_free(second);
        if (NT_SUCCESS(status))
            status = log_recover(log);
    }
    if (!NT_SUCCESS(status)) {
        log_destroy(log);
        return status;
    }
    *out = log;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ the device */

static NTSTATUS complete(PIRP irp, NTSTATUS status, ULONG_PTR information)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static CCB *ccb_of(PFILE_OBJECT file)
{
    if (!file || !g_device || file->DeviceObject != g_device)
        return nullptr;
    CCB *ccb = file->FsContext2;
    return ccb && ccb->Signature == CCB_SIGNATURE ? ccb : nullptr;
}

/* the path of the base file of a log: its name, in the object namespace, with the extension of base files. */
static NTSTATUS base_file_name(PCUNICODE_STRING name, PUNICODE_STRING path)
{
    static const WCHAR prefix[] = L"\\??\\", extension[] = L".blf";
    BOOLEAN rooted = name->Length >= sizeof(WCHAR) && name->Buffer[0] == L'\\';
    ULONG length = name->Length + sizeof(extension) - sizeof(WCHAR) + (rooted ? 0 : sizeof(prefix) - sizeof(WCHAR));
    if (!name->Length || length + sizeof(WCHAR) > 0xFFFF)
        return STATUS_OBJECT_NAME_INVALID;
    path->Buffer = clfs_alloc(length + sizeof(WCHAR));
    if (!path->Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    path->Length = 0;
    path->MaximumLength = (USHORT)(length + sizeof(WCHAR));
    if (!rooted)
        RtlAppendUnicodeToString(path, prefix);
    RtlAppendUnicodeStringToString(path, name);
    RtlAppendUnicodeToString(path, extension);
    return STATUS_SUCCESS;
}

static NTSTATUS clfs_create(PIRP irp, PIO_STACK_LOCATION stack)
{
    PFILE_OBJECT file = stack->FileObject;
    ULONG disposition = stack->Parameters.Create.Options >> 24;
    ACCESS_MASK access = stack->Parameters.Create.SecurityContext
                             ? stack->Parameters.Create.SecurityContext->DesiredAccess
                             : 0;
    /*
     * the files of a log are opened with the rights of the kernel, since nothing here opens a file with the rights
     * of its caller yet. a program would reach any directory through that, so only the kernel opens logs.
     */
    if (irp->RequestorMode != KernelMode)
        return complete(irp, STATUS_ACCESS_DENIED, 0);
    if (file->RelatedFileObject || (stack->Parameters.Create.Options & FILE_DIRECTORY_FILE))
        return complete(irp, STATUS_INVALID_PARAMETER, 0);
    if (disposition != FILE_OPEN && disposition != FILE_CREATE && disposition != FILE_OPEN_IF)
        return complete(irp, STATUS_INVALID_PARAMETER, 0);
    UNICODE_STRING path;
    NTSTATUS status = base_file_name(&file->FileName, &path);
    if (!NT_SUCCESS(status))
        return complete(irp, status, 0);
    CCB *ccb = clfs_alloc(sizeof(*ccb));
    if (!ccb) {
        clfs_free(path.Buffer);
        return complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    }
    LOG *log = nullptr;
    BOOLEAN created = FALSE;
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&g_lock, TRUE);
    for (PLIST_ENTRY e = g_logs.Flink; e != &g_logs; e = e->Flink) {
        LOG *known = CONTAINING_RECORD(e, LOG, Link);
        if (!known->Deleted && RtlEqualUnicodeString(&known->Name, &path, TRUE)) {
            log = known;
            break;
        }
    }
    if (log && disposition == FILE_CREATE) {
        status = STATUS_OBJECT_NAME_COLLISION;
    } else if (!log) {
        status = log_open(&path, disposition, &log, &created);
        if (NT_SUCCESS(status))
            InsertTailList(&g_logs, &log->Link);
    }
    if (NT_SUCCESS(status))
        log->References++;
    ExReleaseResourceLite(&g_lock);
    KeLeaveCriticalRegion();
    clfs_free(path.Buffer);
    if (!NT_SUCCESS(status)) {
        clfs_free(ccb);
        return complete(irp, status, 0);
    }
    ccb->Signature = CCB_SIGNATURE;
    ccb->Log = log;
    ACCESS_MASK all = GENERIC_ALL | MAXIMUM_ALLOWED;
    ccb->CanRead = (access & (all | GENERIC_READ | FILE_READ_DATA | FILE_READ_ATTRIBUTES)) != 0;
    ccb->CanWrite = (access & (all | GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA)) != 0;
    ccb->CanDelete = (access & (all | DELETE)) != 0;
    file->FsContext = log;
    file->FsContext2 = ccb;
    return complete(irp, STATUS_SUCCESS, created ? FILE_CREATED : FILE_OPENED);
}

static void clfs_close(PFILE_OBJECT file)
{
    CCB *ccb = ccb_of(file);
    if (!ccb)
        return;
    LOG *log = ccb->Log;
    file->FsContext = file->FsContext2 = nullptr;
    ccb->Signature = 0;
    clfs_free(ccb);
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(&g_lock, TRUE);
    BOOLEAN last = --log->References == 0;
    if (last)
        RemoveEntryList(&log->Link);
    ExReleaseResourceLite(&g_lock);
    KeLeaveCriticalRegion();
    if (!last)
        return;
    if (!log->Deleted && NT_SUCCESS(log_flush(log)))
        base_write(log);
    log_destroy(log);
}

static NTSTATUS NTAPI clfs_dispatch(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    switch (stack->MajorFunction) {
    case IRP_MJ_CREATE:
        return clfs_create(irp, stack);
    case IRP_MJ_CLEANUP: {
        CCB *ccb = ccb_of(stack->FileObject);
        if (ccb && !ccb->Log->Deleted) {
            log_lock(ccb->Log);
            log_flush(ccb->Log);
            log_unlock(ccb->Log);
        }
        return complete(irp, STATUS_SUCCESS, 0);
    }
    case IRP_MJ_CLOSE:
        clfs_close(stack->FileObject);
        return complete(irp, STATUS_SUCCESS, 0);
    default:
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    }
}

/* ------------------------------------------------------------------ log files */

/* splits a log name at the two colons that start the name of a stream. FALSE for a name with nothing before them. */
static BOOLEAN split_stream(PCUNICODE_STRING name, PUNICODE_STRING log, PUNICODE_STRING stream)
{
    ULONG count = name->Length / sizeof(WCHAR);
    *log = *name;
    stream->Buffer = nullptr;
    stream->Length = stream->MaximumLength = 0;
    for (ULONG i = 0; i + 1 < count; i++) {
        if (name->Buffer[i] != L':' || name->Buffer[i + 1] != L':')
            continue;
        log->Length = log->MaximumLength = (USHORT)(i * sizeof(WCHAR));
        stream->Buffer = name->Buffer + i + 2;
        stream->Length = stream->MaximumLength = (USHORT)((count - i - 2) * sizeof(WCHAR));
        break;
    }
    return log->Length != 0;
}

/*
 * a log is opened through the device the prefix LOG: names, as Windows does it, and the file object that results is
 * the log file object. the handle that keeps it stays with the object until ClfsCloseLogFileObject. logs of several
 * streams, named log::stream, are not there yet.
 */
NTSTATUS NTAPI ClfsCreateLogFile(PFILE_OBJECT *log_file, PUNICODE_STRING name, ACCESS_MASK access, ULONG share,
                                 PVOID security, ULONG disposition, ULONG options, ULONG attributes,
                                 ULONG log_options, PVOID context, ULONG context_size)
{
    static const WCHAR link[] = L"\\GLOBAL??\\LOG:";
    if (!name || !log_file || (context != nullptr) != (context_size != 0))
        return STATUS_INVALID_PARAMETER;
    ULONG flags = log_options & ~0x40u;
    if (flags & 0x20)
        return STATUS_NOT_SUPPORTED;
    if ((flags && !(flags & 0x1000318)) || ((flags & 0x10) && (flags & 0x100)) ||
        ((flags & 0x100) && (!context || context_size < 0x18)))
        return STATUS_INVALID_PARAMETER;
    *log_file = nullptr;
    UNICODE_STRING log, stream, prefix, long_prefix, device;
    if (!split_stream(name, &log, &stream))
        return STATUS_OBJECT_NAME_INVALID;
    if (stream.Length)
        return STATUS_NOT_SUPPORTED;
    RtlInitUnicodeString(&prefix, L"LOG:");
    RtlInitUnicodeString(&long_prefix, L"\\??\\LOG:");
    RtlInitUnicodeString(&device, L"\\CLFS");
    USHORT skip = RtlPrefixUnicodeString(&long_prefix, &log, TRUE) ? long_prefix.Length
                  : RtlPrefixUnicodeString(&prefix, &log, TRUE) ? prefix.Length
                                                                : 0;
    /* a name that starts at the device is opened as it is. any other is not the name of a log. */
    BOOLEAN direct = !skip && RtlPrefixUnicodeString(&device, &log, TRUE);
    if (!skip && !direct)
        return STATUS_OBJECT_NAME_INVALID;
    clfs_initialize();
    UNICODE_STRING path;
    ULONG length = (direct ? 0 : sizeof(link) - sizeof(WCHAR)) + log.Length - skip;
    if (length + sizeof(WCHAR) > 0xFFFF)
        return STATUS_OBJECT_NAME_INVALID;
    path.Buffer = clfs_alloc(length + sizeof(WCHAR));
    if (!path.Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    path.Length = 0;
    path.MaximumLength = (USHORT)(length + sizeof(WCHAR));
    if (!direct)
        RtlAppendUnicodeToString(&path, link);
    UNICODE_STRING rest = {(USHORT)(log.Length - skip), (USHORT)(log.Length - skip), log.Buffer + skip / sizeof(WCHAR)};
    RtlAppendUnicodeStringToString(&path, &rest);

    OBJECT_ATTRIBUTES object;
    IO_STATUS_BLOCK iosb = {};
    HANDLE handle = nullptr;
    InitializeObjectAttributes(&object, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, security);
    /*
     * Windows opens the log with IO_NO_PARAMETER_CHECKING, a request of the kernel whatever thread asks, and with
     * IO_IGNORE_SHARE_ACCESS_CHECK for the flag 0x40 of the log. the first is what a Zw call is, and the device
     * keeps no share modes to ignore.
     */
    NTSTATUS status = ZwCreateFile(&handle, access, &object, &iosb, nullptr, attributes | 0x180, share, disposition,
                                   options | FILE_NON_DIRECTORY_FILE | 0x8000, nullptr, 0);
    clfs_free(path.Buffer);
    if (!NT_SUCCESS(status))
        return status;
    PFILE_OBJECT file = nullptr;
    status = ObReferenceObjectByHandle(handle, access, nullptr, KernelMode, (PVOID *)&file, nullptr);
    if (!NT_SUCCESS(status)) {
        ZwClose(handle);
        return status;
    }
    ObfDereferenceObject(file);
    CCB *ccb = ccb_of(file);
    if (!ccb) {
        ZwClose(handle);
        return STATUS_OBJECT_NAME_INVALID;
    }
    ccb->Handle = handle;
    *log_file = file;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsCloseLogFileObject(PFILE_OBJECT log_file)
{
    CCB *ccb = ccb_of(log_file);
    if (!ccb)
        return STATUS_INVALID_PARAMETER;
    KeEnterCriticalRegion();
    HANDLE handle = __atomic_exchange_n(&ccb->Handle, nullptr, __ATOMIC_SEQ_CST);
    if (handle)
        ZwClose(handle);
    KeLeaveCriticalRegion();
    return STATUS_SUCCESS;
}

/* the base file and the containers go away with their last handles. the log takes no further work. */
NTSTATUS NTAPI ClfsDeleteLogByPointer(PFILE_OBJECT log_file)
{
    if (!log_file)
        return STATUS_INVALID_PARAMETER;
    CCB *ccb = ccb_of(log_file);
    if (!ccb)
        return STATUS_INVALID_PARAMETER;
    if (!ccb->CanDelete)
        return STATUS_ACCESS_DENIED;
    LOG *log = ccb->Log;
    log_lock(log);
    if (!log->Deleted) {
        for (ULONG i = 0; i < log->ContainerCount; i++)
            file_delete(log->Containers[i].File);
        file_delete(log->Base);
        log->BlockOpen = FALSE;
        log->Deleted = TRUE;
    }
    log_unlock(log);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsDeleteLogFile(
  PUNICODE_STRING name,
  PVOID reserved,
  ULONG log_options,
  PVOID context,
  ULONG context_size
)
{
  (void)reserved;

  if (!name) {
    return STATUS_INVALID_PARAMETER;
  }

  PFILE_OBJECT log_file = nullptr;
  ULONG share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
  NTSTATUS status = ClfsCreateLogFile(
    &log_file,
    name,
    DELETE,
    share,
    nullptr,
    FILE_OPEN,
    0,
    0,
    log_options,
    context,
    context_size
  );

  if (!NT_SUCCESS(status)) {
    return status;
  }

  status = ClfsDeleteLogByPointer(log_file);
  ClfsCloseLogFileObject(log_file);
  return status;
}

void NTAPI ClfsPrivGetBaseLogFileFromFileObjectPointer(
  PFILE_OBJECT log_file,
  PFILE_OBJECT *base_file
)
{
  if (!base_file) {
    return;
  }

  *base_file = nullptr;
  if (!log_file) {
    return;
  }

  if (log_file->RelatedFileObject) {
    log_file = log_file->RelatedFileObject;
  }

  CCB *ccb = ccb_of(log_file);
  if (!ccb) {
    return;
  }

  *base_file = ccb->Log->BaseFileObject;
}

/* a container name is a path of its own, or one in the directory of the base file when it starts with %BLF%. */
static NTSTATUS container_path(const LOG *log, PCUNICODE_STRING name, PUNICODE_STRING path)
{
    static const WCHAR token[] = L"%BLF%", dos[] = L"\\??\\";
    UNICODE_STRING marker, rest = *name, front = {};
    RtlInitUnicodeString(&marker, token);
    if (RtlPrefixUnicodeString(&marker, name, TRUE)) {
        ULONG directory = log->Name.Length / sizeof(WCHAR);
        while (directory && log->Name.Buffer[directory - 1] != L'\\')
            directory--;
        front.Buffer = log->Name.Buffer;
        front.Length = front.MaximumLength = (USHORT)(directory * sizeof(WCHAR));
        rest.Buffer += marker.Length / sizeof(WCHAR);
        rest.Length -= marker.Length;
        while (rest.Length && rest.Buffer[0] == L'\\') {
            rest.Buffer++;
            rest.Length -= sizeof(WCHAR);
        }
    } else if (name->Length && name->Buffer[0] != L'\\') {
        RtlInitUnicodeString(&front, dos);
    }
    ULONG length = front.Length + rest.Length;
    if (!rest.Length || length + sizeof(WCHAR) > 0xFFFF)
        return STATUS_OBJECT_NAME_INVALID;
    path->Buffer = clfs_alloc(length + sizeof(WCHAR));
    if (!path->Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    path->Length = 0;
    path->MaximumLength = (USHORT)(length + sizeof(WCHAR));
    RtlAppendUnicodeStringToString(path, &front);
    RtlAppendUnicodeStringToString(path, &rest);
    return STATUS_SUCCESS;
}

/*
 * the first container sets the size of all, rounded up to 512 KB and at most 4 GB. a later one may name no size, or
 * that size or a larger one, and is told the size it got, which is that of the first.
 */
static NTSTATUS log_add_container(LOG *log, PULONGLONG size, PCUNICODE_STRING name)
{
    if (log->Deleted)
        return STATUS_LOG_STATE_INVALID;
    ULONGLONG rounded = size ? (*size + 0x7FFFF) & ~0x7FFFFull : 0;
    ULONGLONG container_size = log->ContainerSize;
    if (container_size) {
        if (size && container_size > rounded)
            return STATUS_INVALID_PARAMETER;
    } else {
        if (!size || !*size || rounded > 0x100000000ull || rounded < *size)
            return STATUS_INVALID_PARAMETER;
        container_size = rounded;
    }
    if (log->ContainerCount >= MAX_CONTAINERS)
        return STATUS_LOG_CONTAINER_LIMIT_EXCEEDED;
    UNICODE_STRING path;
    NTSTATUS status = container_path(log, name, &path);
    if (!NT_SUCCESS(status))
        return status;
    for (ULONG i = 0; i < log->ContainerCount; i++) {
        if (RtlEqualUnicodeString(&log->Containers[i].Name, &path, TRUE)) {
            clfs_free(path.Buffer);
            return STATUS_OBJECT_NAME_COLLISION;
        }
    }
    status = log_reserve_containers(log, log->ContainerCount + 1);
    HANDLE file = nullptr;
    /* a container is a new file: Windows creates it and fails on a name that is taken, whatever the file is. */
    if (NT_SUCCESS(status))
        status = file_open(&path, FILE_CREATE, &file, nullptr);
    if (!NT_SUCCESS(status)) {
        clfs_free(path.Buffer);
        return status;
    }
    CONTAINER_HEADER header = {};
    UCHAR sector[SECTOR] = {};
    header.Signature = CONTAINER_SIGNATURE;
    header.Version = FORMAT_VERSION;
    header.Identity = log->Identity;
    header.ContainerSize = container_size;
    memcpy(sector, &header, sizeof(header));
    status = file_set_size(file, container_size);
    if (NT_SUCCESS(status))
        status = file_write(file, 0, sector, sizeof(sector));
    if (NT_SUCCESS(status))
        status = file_flush(file);
    if (NT_SUCCESS(status)) {
        ULONGLONG previous = log->ContainerSize;
        CONTAINER *c = &log->Containers[log->ContainerCount++];
        memset(c, 0, sizeof(*c));
        c->File = file;
        c->Name = path;
        /* the first container is the one the log starts in. */
        c->LogicalId = log->ContainerCount == 1 ? lsn_container(log->NextBlock) : CONTAINER_UNUSED;
        log->ContainerSize = container_size;
        status = base_write(log);
        if (!NT_SUCCESS(status)) {
            log->ContainerCount--;
            log->ContainerSize = previous;
        }
    }
    if (!NT_SUCCESS(status)) {
        file_delete(file);
        ZwClose(file);
        clfs_free(path.Buffer);
        return status;
    }
    if (size)
        *size = container_size;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsAddLogContainer(PFILE_OBJECT log_file, PULONGLONG size, PUNICODE_STRING name)
{
    if (!log_file || !name)
        return STATUS_INVALID_PARAMETER;
    CCB *ccb = ccb_of(log_file);
    if (!ccb)
        return STATUS_INVALID_PARAMETER;
    if (!ccb->CanWrite)
        return STATUS_ACCESS_DENIED;
    log_lock(ccb->Log);
    NTSTATUS status = log_add_container(ccb->Log, size, name);
    log_unlock(ccb->Log);
    return status;
}

static NTSTATUS log_remove_container_at(LOG *log, ULONG index)
{
  CONTAINER removed = log->Containers[index];
  ULONG tail = log->ContainerCount - index - 1;

  if (tail) {
    memmove(
      &log->Containers[index],
      &log->Containers[index + 1],
      tail * sizeof(CONTAINER)
    );
  }

  log->ContainerCount--;
  NTSTATUS status = base_write(log);
  if (!NT_SUCCESS(status)) {
    if (tail) {
      memmove(
        &log->Containers[index + 1],
        &log->Containers[index],
        tail * sizeof(CONTAINER)
      );
    }

    log->Containers[index] = removed;
    log->ContainerCount++;
    return status;
  }

  file_delete(removed.File);
  ZwClose(removed.File);
  clfs_free(removed.Name.Buffer);
  return STATUS_SUCCESS;
}

static NTSTATUS log_remove_container(
  LOG *log,
  PCUNICODE_STRING name,
  BOOLEAN force
)
{
  if (log->Deleted) {
    return STATUS_LOG_STATE_INVALID;
  }

  UNICODE_STRING path;
  NTSTATUS status = container_path(log, name, &path);
  if (!NT_SUCCESS(status)) {
    return status;
  }

  ULONG found = log->ContainerCount;
  for (ULONG i = 0; i < log->ContainerCount; i++) {
    if (RtlEqualUnicodeString(&log->Containers[i].Name, &path, TRUE)) {
      found = i;
      break;
    }
  }

  clfs_free(path.Buffer);
  if (found >= log->ContainerCount) {
    return STATUS_NO_SUCH_FILE;
  }

  CONTAINER *c = &log->Containers[found];
  if (!container_is_free(log, c) ||
      c->LogicalId == lsn_container(log->NextBlock)) {
    (void)force;
    return STATUS_LOG_CANT_DELETE;
  }

  if (log->ContainerCount <= 2) {
    return STATUS_LOG_NOT_ENOUGH_CONTAINERS;
  }

  return log_remove_container_at(log, found);
}

NTSTATUS NTAPI ClfsAddLogContainerSet(
  PFILE_OBJECT log_file,
  USHORT count,
  PULONGLONG size,
  PUNICODE_STRING names,
  PVOID reserved
)
{
  (void)reserved;

  if (!log_file || !count || !names) {
    return STATUS_INVALID_PARAMETER;
  }

  CCB *ccb = ccb_of(log_file);
  if (!ccb) {
    return STATUS_INVALID_PARAMETER;
  }

  if (!ccb->CanWrite) {
    return STATUS_ACCESS_DENIED;
  }

  LOG *log = ccb->Log;
  log_lock(log);

  ULONG added = 0;
  NTSTATUS status = STATUS_SUCCESS;
  for (USHORT i = 0; i < count; i++) {
    status = log_add_container(log, size, &names[i]);
    if (!NT_SUCCESS(status)) {
      break;
    }

    added++;
  }

  if (!NT_SUCCESS(status)) {
    while (added > 0 && log->ContainerCount > 0) {
      log_remove_container_at(log, log->ContainerCount - 1);
      added--;
    }
  }

  log_unlock(log);
  return status;
}

NTSTATUS NTAPI ClfsRemoveLogContainer(
  PFILE_OBJECT log_file,
  PUNICODE_STRING name,
  BOOLEAN force
)
{
  if (!log_file || !name) {
    return STATUS_INVALID_PARAMETER;
  }

  CCB *ccb = ccb_of(log_file);
  if (!ccb) {
    return STATUS_INVALID_PARAMETER;
  }

  if (!ccb->CanWrite) {
    return STATUS_ACCESS_DENIED;
  }

  log_lock(ccb->Log);
  NTSTATUS status = log_remove_container(ccb->Log, name, force);
  log_unlock(ccb->Log);
  return status;
}

NTSTATUS NTAPI ClfsRemoveLogContainerSet(
  PFILE_OBJECT log_file,
  USHORT count,
  PUNICODE_STRING names,
  BOOLEAN force
)
{
  if (!log_file || !count) {
    return STATUS_INVALID_PARAMETER;
  }

  if (!names) {
    return STATUS_BUFFER_TOO_SMALL;
  }

  CCB *ccb = ccb_of(log_file);
  if (!ccb) {
    return STATUS_INVALID_PARAMETER;
  }

  if (!ccb->CanWrite) {
    return STATUS_ACCESS_DENIED;
  }

  LOG *log = ccb->Log;
  log_lock(log);

  NTSTATUS status = STATUS_SUCCESS;
  for (USHORT i = 0; i < count; i++) {
    status = log_remove_container(log, &names[i], force);
    if (!NT_SUCCESS(status)) {
      break;
    }
  }

  log_unlock(log);
  return status;
}

NTSTATUS NTAPI ClfsGetContainerName(
  PFILE_OBJECT log_file,
  ULONG container_id,
  PUNICODE_STRING name,
  PULONG actual_length
)
{
  if (actual_length) {
    *actual_length = 0;
  }

  if (!log_file || container_id == CONTAINER_UNUSED || !name) {
    return STATUS_INVALID_PARAMETER;
  }

  CCB *ccb = ccb_of(log_file);
  if (!ccb) {
    return STATUS_INVALID_PARAMETER;
  }

  if (!ccb->CanRead) {
    return STATUS_ACCESS_DENIED;
  }

  LOG *log = ccb->Log;
  log_lock(log);

  NTSTATUS status = STATUS_SUCCESS;
  CONTAINER *c = nullptr;
  if (log->Deleted) {
    status = STATUS_LOG_STATE_INVALID;
  }
  else {
    c = container_by_id(log, container_id);
    if (!c && container_id < log->ContainerCount) {
      c = &log->Containers[container_id];
    }

    if (!c) {
      status = STATUS_NO_SUCH_FILE;
    }
  }

  if (NT_SUCCESS(status)) {
    if (actual_length) {
      *actual_length = c->Name.Length;
    }

    if (c->Name.Length > name->MaximumLength) {
      status = STATUS_BUFFER_OVERFLOW;
    }
    else {
      RtlCopyUnicodeString(name, &c->Name);
    }
  }

  log_unlock(log);
  return status;
}

NTSTATUS NTAPI ClfsSetArchiveTail(PFILE_OBJECT log_file, PCLFS_LSN tail)
{
  if (!log_file || !tail || tail->Value == LSN_INVALID) {
    return STATUS_INVALID_PARAMETER;
  }

  CCB *ccb = ccb_of(log_file);
  if (!ccb) {
    return STATUS_INVALID_PARAMETER;
  }

  if (!ccb->CanWrite) {
    return STATUS_ACCESS_DENIED;
  }

  LOG *log = ccb->Log;
  log_lock(log);

  NTSTATUS status = STATUS_SUCCESS;
  if (log->Deleted) {
    status = STATUS_LOG_STATE_INVALID;
  }
  else if (tail->Value > log_last_lsn(log)) {
    status = STATUS_LOG_TAIL_INVALID;
  }
  else {
    log->ArchiveTailLsn = tail->Value;
  }

  log_unlock(log);
  return status;
}

NTSTATUS NTAPI ClfsSetEndOfLog(PFILE_OBJECT log_file, PCLFS_LSN end_lsn)
{
  if (!log_file || !end_lsn) {
    return STATUS_INVALID_PARAMETER;
  }
  CCB *ccb = ccb_of(log_file);
  if (!ccb || !ccb->Log) {
    return STATUS_INVALID_HANDLE;
  }
  log_record_error(ccb->Log, STATUS_NOT_SUPPORTED, 0);
  return STATUS_NOT_SUPPORTED;
}

typedef struct _CLFS_INFORMATION {
    LONGLONG TotalAvailable;
    LONGLONG CurrentAvailable;
    LONGLONG TotalReservation;
    ULONGLONG BaseFileSize;
    ULONGLONG ContainerSize;
    ULONG TotalContainers;
    ULONG FreeContainers;
    ULONG TotalClients;
    ULONG Attributes;
    ULONG FlushThreshold;
    ULONG SectorSize;
    CLFS_LSN MinArchiveTailLsn;
    CLFS_LSN BaseLsn;
    CLFS_LSN LastFlushedLsn;
    CLFS_LSN LastLsn;
    CLFS_LSN RestartLsn;
    GUID Identity;
} CLFS_INFORMATION, *PCLFS_INFORMATION;
MIME_STATIC_ASSERT(sizeof(CLFS_INFORMATION) == 0x78, "CLFS_INFORMATION");

static void log_information(LOG *log, PCLFS_INFORMATION info)
{
    LONGLONG available = log_available(log) - log->Reserved;
    ULONGLONG base_size = 0;
    memset(info, 0, sizeof(*info));
    if (!log->Deleted)
        file_size(log->Base, &base_size);
    info->TotalAvailable = (LONGLONG)(log->ContainerCount * log->ContainerSize);
    info->CurrentAvailable = available > 0 ? available : 0;
    info->TotalReservation = log->Reserved;
    info->BaseFileSize = base_size;
    info->ContainerSize = log->ContainerSize;
    info->TotalContainers = log->ContainerCount;
    for (ULONG i = 0; i < log->ContainerCount; i++)
        info->FreeContainers += container_is_free(log, &log->Containers[i]);
    info->TotalClients = 1;
    info->Attributes = FILE_ATTRIBUTE_NORMAL;
    info->SectorSize = SECTOR;
    info->MinArchiveTailLsn.Value = log->ArchiveTailLsn;
    info->BaseLsn.Value = log->BaseLsn;
    info->LastFlushedLsn.Value = log->FlushedLsn;
    info->LastLsn.Value = log_last_lsn(log);
    info->RestartLsn.Value = log->RestartLsn;
    info->Identity = log->Identity;
}

NTSTATUS NTAPI ClfsGetLogFileInformation(PFILE_OBJECT log_file, PCLFS_INFORMATION info, PULONG size)
{
    if (!log_file || !size)
        return STATUS_INVALID_PARAMETER;
    if (!*size)
        return STATUS_INVALID_BUFFER_SIZE;
    if (!info)
        return STATUS_INVALID_USER_BUFFER;
    CCB *ccb = ccb_of(log_file);
    if (!ccb)
        return STATUS_INVALID_PARAMETER;
    if (!ccb->CanRead)
        return STATUS_ACCESS_DENIED;
    if (*size < sizeof(*info)) {
        *size = sizeof(*info);
        return STATUS_BUFFER_OVERFLOW;
    }
    log_lock(ccb->Log);
    memset(info, 0, *size);
    log_information(ccb->Log, info);
    log_unlock(ccb->Log);
    *size = sizeof(*info);
    return STATUS_SUCCESS;
}

enum {
  CLFS_LOG_BASIC_INFO = 0,
  CLFS_LOG_BASIC_INFO_PHYSICAL = 1,
  CLFS_LOG_PHYSICAL_NAME_INFO = 2,
  CLFS_LOG_STREAM_ID_INFO = 3,
};

NTSTATUS NTAPI ClfsQueryLogFileInformation(
  PFILE_OBJECT log_file,
  ULONG info_class,
  PVOID input_buffer,
  ULONG input_length,
  PVOID output_buffer,
  PULONG output_length
)
{
  (void)input_buffer;
  (void)input_length;

  if (!log_file || !output_length) {
    return STATUS_INVALID_PARAMETER;
  }

  if (!output_buffer) {
    return STATUS_INVALID_USER_BUFFER;
  }

  CCB *ccb = ccb_of(log_file);
  if (!ccb) {
    return STATUS_INVALID_PARAMETER;
  }

  if (!ccb->CanRead) {
    return STATUS_ACCESS_DENIED;
  }

  LOG *log = ccb->Log;
  NTSTATUS status = STATUS_SUCCESS;
  log_lock(log);

  if (log->Deleted) {
    status = STATUS_LOG_STATE_INVALID;
  }
  else {
    switch (info_class) {
      case CLFS_LOG_BASIC_INFO:
      case CLFS_LOG_BASIC_INFO_PHYSICAL:
        if (*output_length < sizeof(CLFS_INFORMATION)) {
          *output_length = sizeof(CLFS_INFORMATION);
          status = STATUS_BUFFER_TOO_SMALL;
        }
        else {
          log_information(log, output_buffer);
          *output_length = sizeof(CLFS_INFORMATION);
        }
        break;

      case CLFS_LOG_PHYSICAL_NAME_INFO: {
        ULONG needed = sizeof(ULONG) + log->Name.Length;
        if (*output_length < needed) {
          *output_length = needed;
          status = STATUS_BUFFER_TOO_SMALL;
        }
        else {
          ULONG *len_out = output_buffer;
          *len_out = log->Name.Length;
          memcpy(len_out + 1, log->Name.Buffer, log->Name.Length);
          *output_length = needed;
        }
        break;
      }

      case CLFS_LOG_STREAM_ID_INFO:
        if (*output_length < 1) {
          *output_length = 1;
          status = STATUS_BUFFER_TOO_SMALL;
        }
        else {
          *(UCHAR *)output_buffer = 0;
          *output_length = 1;
        }
        break;

      default:
        status = STATUS_INVALID_PARAMETER;
        break;
    }
  }

  log_unlock(log);
  return status;
}

/* ------------------------------------------------------------------ marshalling areas */

typedef PVOID(NTAPI *CLFS_ALLOCATE)(POOL_TYPE type, SIZE_T size, ULONG tag);
typedef void(NTAPI *CLFS_FREE)(PVOID buffer);

#define AREA_SIGNATURE 0xC1FDF00A
#define CURSOR_SIGNATURE 0xC1FDF011
#define NON_PAGED_POOL_NX 512

typedef struct AREA {
    ULONG Signature;
    ULONG Size;
    LONG References;
    PFILE_OBJECT File;
    LOG *Log;
    POOL_TYPE PoolType;
    CLFS_ALLOCATE Allocate;
    CLFS_FREE Free;
    /* the longest record, and the block that takes it with the overhead of Windows around it. */
    ULONG BufferSize;
    ULONG BlockSize;
    ULONG MaxWrite;
    ULONG MaxRead;
    LONG Readers;
    BOOLEAN Deleted;
    /* the log file object was opened to write. */
    BOOLEAN CanWrite;
    /* what the area holds back in the log: records it announced, and one block for a restart area. */
    ULONG ReservedRecords;
    LONGLONG ReservedBytes;
    LONGLONG RestartReserve;
} AREA;

typedef struct CURSOR {
    ULONG Signature;
    ULONG Size;
    AREA *Area;
    ULONG Mode;
    BOOLEAN Restart;
    BOOLEAN Failed;
    UCHAR *Block;
    ULONG BlockLength;
    /* the block was still open when it was copied: it may have more records by now. */
    BOOLEAN Partial;
    RECORD_HEADER *Record;
} CURSOR;

enum { CONTEXT_UNDO_NEXT = 1, CONTEXT_PREVIOUS = 2, CONTEXT_FORWARD = 3 };

static AREA *area_of(PVOID context)
{
    AREA *area = context;
    return area->Signature == AREA_SIGNATURE && area->Size == sizeof(*area) ? area : nullptr;
}

static void *area_allocate(void *context, SIZE_T size)
{
    AREA *area = context;
    return area->Allocate ? area->Allocate(area->PoolType, size, CLFS_TAG) : clfs_alloc(size);
}

static void area_release(void *context, void *p)
{
    AREA *area = context;
    if (!p)
        return;
    if (area->Free)
        area->Free(p);
    else
        clfs_free(p);
}

static void area_dereference(AREA *area)
{
    if (__atomic_sub_fetch(&area->References, 1, __ATOMIC_SEQ_CST))
        return;
    PFILE_OBJECT file = area->File;
    area->Signature = 0;
    clfs_free(area);
    ObfDereferenceObject(file);
}

/*
 * what a record of a size takes of a log on Windows: its header and that of a block, the two bytes each sector gives
 * up for its signature, rounded to sectors. reservations are counted in these. CalculateReservationForRecord of
 * CLFS.
 */
static NTSTATUS record_reservation(const AREA *area, ULONGLONG size, ULONGLONG *reservation)
{
    ULONGLONG padded = (size + 7) & ~7ull;
    if (padded >= 0xFFFFFFFFFFFFFF68ull)
        return STATUS_INTEGER_OVERFLOW;
    ULONGLONG bytes = padded + 152;
    if (bytes >> 32)
        return STATUS_LOG_RESERVATION_INVALID;
    ULONG sectors = (ULONG)bytes / 510 + ((ULONG)bytes % 510 != 0);
    ULONGLONG with_fixups = bytes + ((2 * sectors + 7) & ~7u);
    ULONGLONG rounded = (with_fixups + SECTOR - 1) & ~(ULONGLONG)(SECTOR - 1);
    if (rounded >> 32 || rounded > area->BlockSize)
        return STATUS_LOG_RESERVATION_INVALID;
    *reservation = rounded;
    return STATUS_SUCCESS;
}

/* the bytes an announcement names: a negative one gives them up. */
static ULONGLONG reservation_size(LONGLONG size)
{
    return size > 0 ? (ULONGLONG)size : 0 - (ULONGLONG)size;
}

static NTSTATUS create_marshalling_area(PFILE_OBJECT log_file, POOL_TYPE pool_type, CLFS_ALLOCATE allocate,
                                        CLFS_FREE release, ULONG buffer_size, ULONG max_write, ULONG max_read,
                                        PVOID *context)
{
    if ((!max_read && !max_write) || !context)
        return STATUS_INVALID_PARAMETER;
    *context = nullptr;
    if ((allocate != nullptr) != (release != nullptr))
        return STATUS_INVALID_PARAMETER;
    if (buffer_size < SECTOR)
        return STATUS_BUFFER_TOO_SMALL;
    if (buffer_size & (SECTOR - 1))
        return STATUS_INVALID_USER_BUFFER;
    CCB *ccb = ccb_of(log_file);
    if (!ccb)
        return STATUS_INVALID_PARAMETER;
    if (!ccb->CanRead)
        return STATUS_ACCESS_DENIED;
    AREA *area = clfs_alloc(sizeof(*area));
    if (!area)
        return STATUS_INSUFFICIENT_RESOURCES;
    LOG *log = ccb->Log;
    /* the block of Windows for this buffer: 152 bytes of headers, the sector signatures, whole sectors. */
    ULONGLONG block = (ULONGLONG)buffer_size + 152;
    block = (block + SECTOR - 1) & ~(ULONGLONG)(SECTOR - 1);
    block = (ULONGLONG)buffer_size + 2 * ((block >> 9) + 76);
    block = (block + SECTOR - 1) & ~(ULONGLONG)(SECTOR - 1);
    NTSTATUS status = STATUS_SUCCESS;
    log_lock(log);
    if (log->Deleted)
        status = STATUS_LOG_STATE_INVALID;
    else if (!log->ContainerCount)
        status = STATUS_LOG_NOT_ENOUGH_CONTAINERS;
    else if (block + 40 > 0xFFFFFFFFull)
        status = STATUS_INVALID_BUFFER_SIZE;
    else if (pool_type != NonPagedPool && pool_type != PagedPool && pool_type != NON_PAGED_POOL_NX)
        status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status)) {
        area->Signature = AREA_SIGNATURE;
        area->Size = sizeof(*area);
        area->References = 1;
        area->File = log_file;
        area->Log = log;
        area->PoolType = pool_type == NonPagedPool ? NON_PAGED_POOL_NX : pool_type;
        area->Allocate = allocate;
        area->Free = release;
        area->BufferSize = buffer_size;
        area->BlockSize = (ULONG)block;
        area->MaxWrite = max_write;
        area->MaxRead = max_read;
        area->CanWrite = ccb->CanWrite;
        /*
         * an area that writes holds room back so that a restart area always fits: the buffer, the 152 bytes of
         * headers and 983 more, in whole sectors. a full log gives none, nor does one that may not be written.
         */
        LONGLONG restart = (LONGLONG)(((ULONGLONG)buffer_size + 152 + 983 + SECTOR - 1) & ~(ULONGLONG)(SECTOR - 1));
        if (max_write && ccb->CanWrite && log_available(log) - log->Reserved >= restart) {
            area->RestartReserve = restart;
            log->Reserved += restart;
        }
        ObfReferenceObject(log_file);
    }
    log_unlock(log);
    if (!NT_SUCCESS(status)) {
        clfs_free(area);
        return status;
    }
    *context = area;
    return STATUS_SUCCESS;
}

static void mgmt_on_base_advanced(LOG *log);

NTSTATUS NTAPI ClfsCreateMarshallingArea(PFILE_OBJECT log_file, POOL_TYPE pool_type, CLFS_ALLOCATE allocate,
                                         CLFS_FREE release, ULONG buffer_size, ULONG max_write, ULONG max_read,
                                         PVOID *context)
{
    return create_marshalling_area(log_file, pool_type, allocate, release, buffer_size, max_write, max_read, context);
}

NTSTATUS NTAPI ClfsCreateMarshallingAreaEx(
  PFILE_OBJECT log_file,
  POOL_TYPE pool_type,
  CLFS_ALLOCATE allocate,
  CLFS_FREE release,
  ULONG buffer_size,
  ULONG max_write,
  ULONG max_read,
  ULONG flags,
  PVOID client_context,
  PVOID *context
)
{
  (void)flags;
  (void)client_context;
  return create_marshalling_area(
    log_file,
    pool_type,
    allocate,
    release,
    buffer_size,
    max_write,
    max_read,
    context
  );
}

NTSTATUS NTAPI ClfsAlignReservedLog(
  PVOID context,
  ULONG count,
  PLONGLONG sizes,
  PLONGLONG aligned_size
)
{
  if (!context || !sizes || !aligned_size) {
    return STATUS_INVALID_PARAMETER;
  }

  *aligned_size = 0;
  if (!count) {
    return STATUS_INVALID_PARAMETER;
  }

  AREA *area = area_of(context);
  if (!area) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONGLONG total = 0;
  for (ULONG i = 0; i < count; i++) {
    if (sizes[i] <= 0) {
      return STATUS_INVALID_PARAMETER;
    }

    ULONGLONG rounded = 0;
    NTSTATUS status = record_reservation(area, (ULONGLONG)sizes[i], &rounded);
    if (!NT_SUCCESS(status)) {
      return status;
    }

    if (total > 0x7FFFFFFFFFFFFFFFull - rounded) {
      return STATUS_INTEGER_OVERFLOW;
    }

    total += rounded;
  }

  *aligned_size = (LONGLONG)total;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsAllocReservedLog(
  PVOID context,
  ULONG count,
  PLONGLONG adjustment
)
{
  if (!context || !adjustment || !count || *adjustment <= 0) {
    return STATUS_INVALID_PARAMETER;
  }

  AREA *area = area_of(context);
  if (!area) {
    return STATUS_INVALID_PARAMETER;
  }

  LONGLONG amount = *adjustment;
  if ((amount & (SECTOR - 1)) != 0) {
    return STATUS_INVALID_PARAMETER;
  }

  if (!area->MaxWrite) {
    return STATUS_LOG_BLOCKS_EXHAUSTED;
  }

  LOG *log = area->Log;
  NTSTATUS status = STATUS_SUCCESS;
  log_lock(log);

  if (log->Deleted || area->Deleted) {
    status = STATUS_LOG_STATE_INVALID;
  }
  else if (!area->CanWrite) {
    status = STATUS_ACCESS_DENIED;
  }
  else if ((ULONGLONG)amount > (ULONGLONG)count * area->BlockSize ||
           count > 0xFFFFFFFFu - area->ReservedRecords) {
    status = STATUS_LOG_RESERVATION_INVALID;
  }
  else if (log_available(log) - log->Reserved < amount) {
    status = STATUS_LOG_FULL;
  }
  else {
    area->ReservedRecords += count;
    area->ReservedBytes += amount;
    log->Reserved += amount;
  }

  log_unlock(log);
  return status;
}

NTSTATUS NTAPI ClfsFreeReservedLog(
  PVOID context,
  ULONG count,
  PLONGLONG adjustment
)
{
  if (!context || !adjustment) {
    return STATUS_INVALID_PARAMETER;
  }

  AREA *area = area_of(context);
  if (!area) {
    return STATUS_INVALID_PARAMETER;
  }

  LONGLONG value = *adjustment;
  if (value == 0) {
    return STATUS_SUCCESS;
  }

  if (!area->MaxWrite) {
    return STATUS_LOG_RESERVATION_INVALID;
  }

  LOG *log = area->Log;
  NTSTATUS status = STATUS_SUCCESS;
  log_lock(log);

  if (log->Deleted || area->Deleted) {
    status = STATUS_LOG_STATE_INVALID;
  }
  else if (value < 0) {
    ULONGLONG mag = (ULONGLONG)(-(value + 1)) + 1;
    if ((mag & (SECTOR - 1)) != 0) {
      status = STATUS_LOG_RESERVATION_INVALID;
    }
    else if (count > area->ReservedRecords) {
      status = STATUS_LOG_RECORDS_RESERVED_INVALID;
    }
    else if (mag > (ULONGLONG)area->ReservedBytes) {
      status = STATUS_LOG_SPACE_RESERVED_INVALID;
    }
    else {
      ULONG rem_records = area->ReservedRecords - count;
      ULONGLONG rem_bytes = (ULONGLONG)area->ReservedBytes - mag;
      if (rem_bytes > (ULONGLONG)rem_records * area->BlockSize) {
        status = STATUS_LOG_RESERVATION_INVALID;
      }
      else {
        area->ReservedRecords = rem_records;
        area->ReservedBytes = (LONGLONG)rem_bytes;
        log->Reserved -= (LONGLONG)mag;
      }
    }
  }
  else {
    ULONGLONG target = (ULONGLONG)value;
    if ((target & (SECTOR - 1)) != 0 ||
        target > (ULONGLONG)count * area->BlockSize) {
      status = STATUS_LOG_RESERVATION_INVALID;
    }
    else if (count > area->ReservedRecords) {
      status = STATUS_LOG_RECORDS_RESERVED_INVALID;
    }
    else if (target > (ULONGLONG)area->ReservedBytes) {
      status = STATUS_LOG_SPACE_RESERVED_INVALID;
    }
    else {
      LONGLONG freed = area->ReservedBytes - (LONGLONG)target;
      area->ReservedRecords = count;
      area->ReservedBytes = (LONGLONG)target;
      log->Reserved -= freed;
    }
  }

  log_unlock(log);
  return status;
}

NTSTATUS NTAPI ClfsGetReservationInfo(
  PVOID context,
  PULONG reserved_records,
  PLONGLONG reserved_bytes,
  PLONGLONG total_reserved_bytes
)
{
  if (!reserved_records || !reserved_bytes || !total_reserved_bytes) {
    return STATUS_INVALID_PARAMETER;
  }

  *reserved_records = 0xFFFFFFFFu;
  *reserved_bytes = -1;
  *total_reserved_bytes = -1;

  if (!context) {
    return STATUS_INVALID_PARAMETER;
  }

  AREA *area = area_of(context);
  if (!area) {
    return STATUS_INVALID_PARAMETER;
  }

  LOG *log = area->Log;
  log_lock(log);
  *reserved_records = area->ReservedRecords;
  *reserved_bytes = area->ReservedBytes;
  *total_reserved_bytes = area->ReservedBytes;
  log_unlock(log);
  return STATUS_SUCCESS;
}

typedef struct _CLFS_ERROR_STATE {
  ULONG Version;
  ULONG LogState[6];
  ULONG GlobalState[6];
} CLFS_ERROR_STATE, *PCLFS_ERROR_STATE;
MIME_STATIC_ASSERT(sizeof(CLFS_ERROR_STATE) == 0x34, "CLFS_ERROR_STATE");

NTSTATUS NTAPI ClfsPrivQueryErrorState(
  PVOID context,
  ULONG buffer_size,
  PVOID buffer
)
{
  if (!context || !buffer || buffer_size < sizeof(CLFS_ERROR_STATE)) {
    return STATUS_INVALID_PARAMETER;
  }

  AREA *area = area_of(context);
  if (!area) {
    return STATUS_INVALID_PARAMETER;
  }

  LOG *log = area->Log;
  PCLFS_ERROR_STATE out = buffer;

  log_lock(log);
  out->Version = 1;
  memcpy(out->LogState, log->ErrorState, sizeof(out->LogState));
  memcpy(out->GlobalState, g_error_state, sizeof(out->GlobalState));

  /* Transient slots are cleared on read; fatal slots 4 and 5 persist. */
  log->ErrorState[0] = 0;
  log->ErrorState[1] = 0;
  log->ErrorState[2] = 0;
  log->ErrorState[3] = 0;
  memset(g_error_state, 0, sizeof(g_error_state));
  log_unlock(log);

  return STATUS_SUCCESS;
}

/* what the area appended is flushed and what it held back is given up. read contexts keep the area until they end. */
NTSTATUS NTAPI ClfsDeleteMarshallingArea(PVOID context)
{
    AREA *area = context ? area_of(context) : nullptr;
    if (!area)
        return STATUS_INVALID_PARAMETER;
    LOG *log = area->Log;
    log_lock(log);
    BOOLEAN first = !area->Deleted;
    if (first) {
        area->Deleted = TRUE;
        if (!log->Deleted && area->MaxWrite)
            log_flush(log);
        log->Reserved -= area->ReservedBytes + area->RestartReserve;
        area->ReservedBytes = area->RestartReserve = 0;
        area->ReservedRecords = 0;
    }
    log_unlock(log);
    if (first)
        area_dereference(area);
    return STATUS_SUCCESS;
}

/*
 * appends one record of the entries and changes what the area holds back: a positive size announces a record to come,
 * a negative one gives an announcement up, and the sizes come back as the log counts them. flag 4 takes the record
 * out of what was announced, flags 1 and 2 close the block and flush it.
 */
NTSTATUS NTAPI ClfsReserveAndAppendLogAligned(PVOID context, PCLFS_WRITE_ENTRY entries, ULONG count, ULONG alignment,
                                              PCLFS_LSN undo_next, PCLFS_LSN previous, ULONG reserve_count,
                                              PLONGLONG reservations, ULONG flags, PCLFS_LSN lsn)
{
    if (!context || flags != (flags & 7))
        return STATUS_INVALID_PARAMETER;
    if (count && !entries)
        return STATUS_INVALID_USER_BUFFER;
    if (lsn)
        lsn->Value = 0;
    if (reserve_count && (!reservations || (flags & 4)))
        return STATUS_INVALID_PARAMETER;
    if (!alignment)
        return STATUS_INVALID_PARAMETER;
    AREA *area = area_of(context);
    if (!area)
        return STATUS_INVALID_PARAMETER;
    if (!area->MaxWrite)
        return STATUS_LOG_BLOCKS_EXHAUSTED;
    LOG *log = area->Log;
    NTSTATUS status = STATUS_SUCCESS;
    log_lock(log);
    if (log->Deleted || area->Deleted) {
        log_unlock(log);
        return STATUS_LOG_STATE_INVALID;
    }
    if (!area->CanWrite) {
        log_unlock(log);
        return STATUS_ACCESS_DENIED;
    }
    /* what the announcements change, in records and in bytes. */
    LONGLONG delta_bytes = 0;
    LONG delta_records = 0;
    for (ULONG i = 0; i < reserve_count && NT_SUCCESS(status); i++) {
        LONGLONG size = reservations[i];
        ULONGLONG rounded = 0;
        if (!size)
            status = STATUS_INVALID_PARAMETER;
        else
            status = record_reservation(area, reservation_size(size), &rounded);
        if (!NT_SUCCESS(status))
            break;
        delta_bytes += size > 0 ? (LONGLONG)rounded : -(LONGLONG)rounded;
        delta_records += size > 0 ? 1 : -1;
    }
    LONGLONG records = (LONGLONG)area->ReservedRecords + delta_records;
    LONGLONG bytes = area->ReservedBytes + delta_bytes;
    if (NT_SUCCESS(status) && records < 0)
        status = STATUS_LOG_RECORDS_RESERVED_INVALID;
    if (NT_SUCCESS(status) && bytes < 0)
        status = STATUS_LOG_SPACE_RESERVED_INVALID;
    if (NT_SUCCESS(status) && (bytes < (LONGLONG)SECTOR * records || (bytes > 0 && !records)))
        status = STATUS_LOG_RESERVATION_INVALID;

    ULONGLONG payload = 0, taken = 0;
    for (ULONG i = 0; i < count && NT_SUCCESS(status); i++) {
        if (entries[i].ByteLength && !entries[i].Buffer)
            status = STATUS_INVALID_USER_BUFFER;
        payload += ((ULONGLONG)entries[i].ByteLength + alignment - 1) / alignment * alignment;
    }
    if (NT_SUCCESS(status) && count && payload > area->BufferSize)
        status = STATUS_BUFFER_TOO_SMALL;
    if (NT_SUCCESS(status) && count) {
        status = record_reservation(area, payload, &taken);
        if (status == STATUS_LOG_RESERVATION_INVALID)
            status = STATUS_BUFFER_TOO_SMALL;
    }
    if (NT_SUCCESS(status) && count && (flags & 4)) {
        if (!records)
            status = STATUS_LOG_RECORDS_RESERVED_INVALID;
        else if ((LONGLONG)taken > bytes)
            status = STATUS_LOG_SPACE_RESERVED_INVALID;
        else if (bytes - (LONGLONG)taken < (LONGLONG)SECTOR * (records - 1) ||
                 (bytes - (LONGLONG)taken > 0 && records == 1))
            status = STATUS_LOG_RESERVATION_INVALID;
        if (NT_SUCCESS(status)) {
            records--;
            bytes -= (LONGLONG)taken;
            taken = 0;
        }
    }
    /* the log keeps room for all that is held back: a record that was not announced may not take it. */
    LONGLONG held = log->Reserved + (bytes - area->ReservedBytes);
    if (NT_SUCCESS(status) && (bytes > area->ReservedBytes || taken) && log_available(log) - (LONGLONG)taken < held)
        status = STATUS_LOG_FULL;
    ULONGLONG appended = 0;
    if (NT_SUCCESS(status) && count)
        status = log_append(log, area->BlockSize, entries, count, alignment, (ULONG)payload, CLFS_RECORD_DATA,
                            undo_next ? undo_next->Value : LSN_INVALID, previous ? previous->Value : LSN_INVALID,
                            &appended);
    if (NT_SUCCESS(status)) {
        log->Reserved += bytes - area->ReservedBytes;
        area->ReservedBytes = bytes;
        area->ReservedRecords = (ULONG)records;
        for (ULONG i = 0; i < reserve_count; i++) {
            ULONGLONG rounded = 0;
            LONGLONG size = reservations[i];
            record_reservation(area, reservation_size(size), &rounded);
            reservations[i] = size > 0 ? (LONGLONG)rounded : -(LONGLONG)rounded;
        }
        if (flags & 2)
            status = log_flush(log);
        else if (flags & 1)
            status = block_close(log);
    }
    log_unlock(log);
    if (lsn && count)
        lsn->Value = appended;
    return status;
}

NTSTATUS NTAPI ClfsReserveAndAppendLog(PVOID context, PCLFS_WRITE_ENTRY entries, ULONG count, PCLFS_LSN undo_next,
                                       PCLFS_LSN previous, ULONG reserve_count, PLONGLONG reservations, ULONG flags,
                                       PCLFS_LSN lsn)
{
    return ClfsReserveAndAppendLogAligned(context, entries, count, 1, undo_next, previous, reserve_count, reservations,
                                          flags, lsn);
}

/* a null lsn flushes all there is. what comes back is the first lsn that is not on disk yet. */
NTSTATUS NTAPI ClfsFlushToLsn(PVOID context, PCLFS_LSN flush, PCLFS_LSN last_flushed)
{
    if (!context || !flush)
        return STATUS_INVALID_PARAMETER;
    AREA *area = area_of(context);
    if (!area || flush->Value == LSN_INVALID)
        return STATUS_INVALID_PARAMETER;
    /* an area that does not write has nothing to flush, and is told the null lsn. */
    if (last_flushed)
        last_flushed->Value = area->MaxWrite ? LSN_INVALID : 0;
    if (!area->MaxWrite)
        return STATUS_SUCCESS;
    LOG *log = area->Log;
    NTSTATUS status = STATUS_SUCCESS;
    log_lock(log);
    if (log->Deleted)
        status = STATUS_LOG_STATE_INVALID;
    else if (!flush->Value || flush->Value >= log->FlushedLsn)
        status = log_flush(log);
    if (NT_SUCCESS(status) && last_flushed)
        last_flushed->Value = log->FlushedLsn;
    log_unlock(log);
    return status;
}

NTSTATUS NTAPI ClfsFlushBuffers(PVOID context)
{
  CLFS_LSN null_lsn = CLFS_LSN_NULL;
  CLFS_LSN last_flushed = CLFS_LSN_INVALID;
  return ClfsFlushToLsn(context, &null_lsn, &last_flushed);
}

NTSTATUS NTAPI ClfsAdvanceLogBase(
  PVOID context,
  PCLFS_LSN base_lsn,
  ULONG flags
)
{
  if (!context || flags != 0 || !base_lsn || base_lsn->Value == LSN_INVALID) {
    return STATUS_INVALID_PARAMETER;
  }

  AREA *area = area_of(context);
  if (!area) {
    return STATUS_INVALID_PARAMETER;
  }

  LOG *log = area->Log;
  NTSTATUS status = STATUS_SUCCESS;
  BOOLEAN advanced = FALSE;
  log_lock(log);

  if (log->Deleted || area->Deleted) {
    status = STATUS_LOG_STATE_INVALID;
  }
  else if (!area->CanWrite) {
    status = STATUS_ACCESS_DENIED;
  }
  else if (base_lsn->Value < log->BaseLsn ||
           base_lsn->Value > log_last_lsn(log)) {
    status = STATUS_LOG_TAIL_INVALID;
  }
  else {
    if (base_lsn->Value >= log->FlushedLsn) {
      status = log_flush(log);
    }

    if (NT_SUCCESS(status)) {
      ULONGLONG old_base = log->BaseLsn;
      log->BaseLsn = base_lsn->Value;
      status = base_write(log);
      if (NT_SUCCESS(status)) {
        advanced = base_lsn->Value > old_base;
      }
      else {
        log->BaseLsn = old_base;
      }
    }
  }

  log_unlock(log);

  if (NT_SUCCESS(status) && advanced) {
    mgmt_on_base_advanced(log);
  }

  return status;
}

/* ------------------------------------------------------------------ reading */

static void cursor_drop_block(CURSOR *cursor)
{
    area_release(cursor->Area, cursor->Block);
    cursor->Block = nullptr;
    cursor->Record = nullptr;
    cursor->BlockLength = 0;
    cursor->Partial = FALSE;
}

/* the block of an lsn in the cursor: a copy of the open block, or the block a container holds. */
static NTSTATUS cursor_load_block(CURSOR *cursor, ULONGLONG lsn)
{
    LOG *log = cursor->Area->Log;
    ULONGLONG start = lsn_block(lsn);
    if (cursor->Block && !cursor->Partial && ((BLOCK_HEADER *)cursor->Block)->Lsn == start)
        return STATUS_SUCCESS;
    cursor_drop_block(cursor);
    if (lsn == LSN_INVALID || lsn < log->BaseLsn)
        return STATUS_LOG_START_OF_LOG;
    if (lsn >= log_last_lsn(log))
        return STATUS_END_OF_FILE;
    if (log->BlockOpen && start == log->NextBlock) {
        UCHAR *copy = area_allocate(cursor->Area, log->BlockUsed);
        if (!copy)
            return STATUS_INSUFFICIENT_RESOURCES;
        memcpy(copy, log->Block, log->BlockUsed);
        BLOCK_HEADER *header = (BLOCK_HEADER *)copy;
        memset(header, 0, sizeof(*header));
        header->Signature = BLOCK_SIGNATURE;
        header->Lsn = start;
        header->Length = log->BlockUsed;
        header->Records = log->BlockRecords;
        cursor->Block = copy;
        cursor->BlockLength = log->BlockUsed;
        cursor->Partial = TRUE;
        return STATUS_SUCCESS;
    }
    return block_read(log, start, area_allocate, area_release, cursor->Area, &cursor->Block, &cursor->BlockLength);
}

/* the record of exactly this lsn. */
static NTSTATUS cursor_seek(CURSOR *cursor, ULONGLONG lsn)
{
    NTSTATUS status = cursor_load_block(cursor, lsn);
    if (!NT_SUCCESS(status))
        return status;
    cursor->Record = block_record(cursor->Block, cursor->BlockLength, lsn_record(lsn));
    if (!cursor->Record)
        return STATUS_NOT_FOUND;
    /* a record that names another place than its own would send a reader around in circles. */
    if (cursor->Record->Lsn != lsn) {
        cursor->Record = nullptr;
        return STATUS_LOG_BLOCK_INVALID;
    }
    return STATUS_SUCCESS;
}

/* the record after the current one in the order they were appended, over block and container ends. */
static NTSTATUS cursor_forward(CURSOR *cursor)
{
    LOG *log = cursor->Area->Log;
    ULONGLONG lsn = cursor->Record->Lsn;
    ULONG index = lsn_record(lsn) + 1;
    if (cursor->Partial) {
        NTSTATUS status = cursor_seek(cursor, lsn);
        if (!NT_SUCCESS(status))
            return status;
    }
    if (index < ((BLOCK_HEADER *)cursor->Block)->Records)
        return cursor_seek(cursor, lsn_block(lsn) | index);
    if (log->BlockOpen && lsn_block(lsn) == log->NextBlock)
        return STATUS_END_OF_FILE;
    ULONGLONG next = lsn_make(lsn_container(lsn),
                              lsn_offset(lsn) + ((cursor->BlockLength + SECTOR - 1) & ~(SECTOR - 1)));
    for (;;) {
        if (next > log->NextBlock || (next == log->NextBlock && !log->BlockOpen))
            return STATUS_END_OF_FILE;
        NTSTATUS status = cursor_seek(cursor, next);
        if (status != STATUS_LOG_BLOCK_INVALID || lsn_offset(next) == FIRST_BLOCK ||
            lsn_container(next) >= lsn_container(log->NextBlock))
            return status;
        next = lsn_make(lsn_container(next) + 1, FIRST_BLOCK);
    }
}

static NTSTATUS cursor_create(AREA *area, ULONG mode, BOOLEAN restart, CURSOR **out)
{
    if (!area->MaxRead || area->Readers >= (LONG)area->MaxRead)
        return STATUS_LOG_BLOCKS_EXHAUSTED;
    CURSOR *cursor = clfs_alloc(sizeof(*cursor));
    if (!cursor)
        return STATUS_INSUFFICIENT_RESOURCES;
    cursor->Signature = CURSOR_SIGNATURE;
    cursor->Size = sizeof(*cursor);
    cursor->Area = area;
    cursor->Mode = mode;
    cursor->Restart = restart;
    area->Readers++;
    __atomic_add_fetch(&area->References, 1, __ATOMIC_SEQ_CST);
    *out = cursor;
    return STATUS_SUCCESS;
}

/* called with the log locked. the area may go with its last cursor, so the caller unlocks through the log it kept. */
static void cursor_destroy(CURSOR *cursor)
{
    AREA *area = cursor->Area;
    cursor_drop_block(cursor);
    cursor->Signature = 0;
    clfs_free(cursor);
    area->Readers--;
}

static CURSOR *cursor_of(PVOID context)
{
    CURSOR *cursor = context;
    return cursor->Signature == CURSOR_SIGNATURE && cursor->Size == sizeof(*cursor) ? cursor : nullptr;
}

static void record_out(const RECORD_HEADER *record, PVOID *buffer, PULONG size, PUCHAR type, PCLFS_LSN undo_next,
                       PCLFS_LSN previous)
{
    *type = record->Type;
    undo_next->Value = record->UndoNext;
    previous->Value = record->Previous;
    *size = record->DataLength;
    *buffer = (PVOID)(record + 1);
}

NTSTATUS NTAPI ClfsReadLogRecord(PVOID context, PCLFS_LSN first, ULONG mode, PVOID *buffer, PULONG size, PUCHAR type,
                                 PCLFS_LSN undo_next, PCLFS_LSN previous, PVOID *read_context)
{
    if (!context || !first || !type || !undo_next || !previous || !buffer || !size || !read_context)
        return STATUS_INVALID_PARAMETER;
    undo_next->Value = 0;
    previous->Value = 0;
    *buffer = nullptr;
    *size = 0;
    *type = 0;
    *read_context = nullptr;
    AREA *area = area_of(context);
    if (!area)
        return STATUS_INVALID_PARAMETER;
    LOG *log = area->Log;
    log_lock(log);
    NTSTATUS status = STATUS_SUCCESS;
    CURSOR *cursor = nullptr;
    if (log->Deleted || area->Deleted)
        status = STATUS_LOG_STATE_INVALID;
    else if ((first->Value & 0xFFFFFFFF) >= log->ContainerSize || mode < CONTEXT_UNDO_NEXT || mode > CONTEXT_FORWARD)
        status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status))
        status = cursor_create(area, mode, FALSE, &cursor);
    if (NT_SUCCESS(status)) {
        status = cursor_seek(cursor, first->Value);
        if (NT_SUCCESS(status)) {
            record_out(cursor->Record, buffer, size, type, undo_next, previous);
            *read_context = cursor;
        } else {
            cursor_destroy(cursor);
            log_unlock(log);
            area_dereference(area);
            return status;
        }
    }
    log_unlock(log);
    return status;
}

/*
 * the next record of a read context that has one of the types asked for: along the undo chain, along the chain of
 * previous records, or forward. a chain may start over from an lsn the caller gives.
 */
NTSTATUS NTAPI ClfsReadNextLogRecord(PVOID read_context, PVOID *buffer, PULONG size, PUCHAR type, PCLFS_LSN user,
                                     PCLFS_LSN undo_next, PCLFS_LSN previous, PCLFS_LSN lsn)
{
    if (!read_context || !type || !undo_next || !previous || !lsn || !buffer || !size)
        return STATUS_INVALID_PARAMETER;
    undo_next->Value = 0;
    previous->Value = 0;
    lsn->Value = 0;
    *buffer = nullptr;
    *size = 0;
    if (user && user->Value == LSN_INVALID)
        return STATUS_INVALID_PARAMETER;
    UCHAR filter = *type ? *type : CLFS_RECORD_DATA;
    if (filter != (filter & 0x3F) || !(filter & 3))
        return STATUS_INVALID_PARAMETER;
    CURSOR *cursor = cursor_of(read_context);
    if (!cursor)
        return STATUS_INVALID_PARAMETER;
    if (user && (cursor->Restart || cursor->Mode == CONTEXT_FORWARD))
        return STATUS_INVALID_PARAMETER;
    LOG *log = cursor->Area->Log;
    log_lock(log);
    NTSTATUS status = STATUS_SUCCESS;
    if (log->Deleted)
        status = STATUS_LOG_STATE_INVALID;
    else if (cursor->Failed || !cursor->Record)
        status = STATUS_LOG_READ_CONTEXT_INVALID;
    else if (user && user->Value > cursor->Record->Lsn)
        status = STATUS_INVALID_PARAMETER;
    BOOLEAN given = user != nullptr;
    ULONGLONG origin = NT_SUCCESS(status) ? cursor->Record->Lsn : LSN_INVALID;
    while (NT_SUCCESS(status)) {
        if (cursor->Mode == CONTEXT_FORWARD) {
            status = cursor_forward(cursor);
        } else {
            ULONGLONG target = given ? user->Value
                               : cursor->Mode == CONTEXT_UNDO_NEXT ? cursor->Record->UndoNext
                                                                    : cursor->Record->Previous;
            /* a chain leads back in the log. one that does not would never end. */
            if (target == LSN_INVALID)
                status = STATUS_LOG_START_OF_LOG;
            else if (!given && target >= cursor->Record->Lsn)
                status = STATUS_LOG_BLOCK_INVALID;
            else
                status = cursor_seek(cursor, target);
            given = FALSE;
        }
        if (NT_SUCCESS(status) && (cursor->Record->Type & filter))
            break;
    }
    if (NT_SUCCESS(status)) {
        record_out(cursor->Record, buffer, size, type, undo_next, previous);
        lsn->Value = cursor->Record->Lsn;
    } else if (origin != LSN_INVALID) {
        /* at either end of the log the context stays where it was. after any other failure it is read no further. */
        if ((status != STATUS_END_OF_FILE && status != STATUS_LOG_START_OF_LOG) ||
            !NT_SUCCESS(cursor_seek(cursor, origin)))
            cursor->Failed = TRUE;
    }
    log_unlock(log);
    return status;
}

NTSTATUS NTAPI ClfsTerminateReadLog(PVOID read_context)
{
    CURSOR *cursor = read_context ? cursor_of(read_context) : nullptr;
    if (!cursor)
        return STATUS_INVALID_PARAMETER;
    AREA *area = cursor->Area;
    LOG *log = area->Log;
    log_lock(log);
    cursor_destroy(cursor);
    log_unlock(log);
    area_dereference(area);
    return STATUS_SUCCESS;
}

/* the restart area written last. a log that has none says so with a status that is not an error. */
NTSTATUS NTAPI ClfsReadRestartArea(PVOID context, PVOID *buffer, PULONG size, PCLFS_LSN lsn, PVOID *read_context)
{
    if (!context || !buffer || !size || !lsn || !read_context)
        return STATUS_INVALID_PARAMETER;
    *buffer = nullptr;
    *size = 0;
    *read_context = nullptr;
    lsn->Value = 0;
    AREA *area = area_of(context);
    if (!area)
        return STATUS_INVALID_PARAMETER;
    LOG *log = area->Log;
    log_lock(log);
    NTSTATUS status = STATUS_SUCCESS;
    CURSOR *cursor = nullptr;
    lsn->Value = LSN_INVALID;
    if (log->Deleted || area->Deleted)
        status = STATUS_LOG_STATE_INVALID;
    else if (log->RestartLsn == LSN_INVALID || log->RestartLsn < log->BaseLsn)
        status = STATUS_LOG_NO_RESTART;
    else
        status = cursor_create(area, CONTEXT_PREVIOUS, TRUE, &cursor);
    if (cursor) {
        status = cursor_seek(cursor, log->RestartLsn);
        if (NT_SUCCESS(status) && !(cursor->Record->Type & CLFS_RECORD_RESTART))
            status = STATUS_LOG_RESTART_INVALID;
        if (NT_SUCCESS(status)) {
            lsn->Value = cursor->Record->Lsn;
            *buffer = (PVOID)(cursor->Record + 1);
            *size = cursor->Record->DataLength;
            *read_context = cursor;
        } else {
            if (status == STATUS_LOG_START_OF_LOG)
                status = STATUS_LOG_NO_RESTART;
            cursor_destroy(cursor);
            log_unlock(log);
            area_dereference(area);
            return status;
        }
    }
    log_unlock(log);
    return status;
}

NTSTATUS NTAPI ClfsReadPreviousRestartArea(
  PVOID read_context,
  PVOID *buffer,
  PULONG size,
  PCLFS_LSN lsn
)
{
  if (!read_context || !buffer || !size || !lsn) {
    return STATUS_INVALID_PARAMETER;
  }

  *buffer = nullptr;
  *size = 0;
  lsn->Value = LSN_INVALID;

  CURSOR *cursor = cursor_of(read_context);
  if (!cursor || !cursor->Restart) {
    return STATUS_INVALID_PARAMETER;
  }

  UCHAR type = CLFS_RECORD_RESTART;
  CLFS_LSN undo_next = CLFS_LSN_NULL;
  CLFS_LSN previous = CLFS_LSN_NULL;
  return ClfsReadNextLogRecord(
    read_context,
    buffer,
    size,
    &type,
    nullptr,
    &undo_next,
    &previous,
    lsn
  );
}

/*
 * a restart area is a record of its own type, chained to the one before it, and is on disk when the call returns.
 * with a base lsn the log starts there from now on, which frees the containers below it. flag 4 writes the area out
 * of what the marshalling area announced.
 */
NTSTATUS NTAPI ClfsWriteRestartArea(PVOID context, PVOID buffer, ULONG size, PCLFS_LSN base, ULONG flags,
                                    PULONG written, PCLFS_LSN next)
{
    if (!context || (flags & ~4u) || (base && base->Value == LSN_INVALID) || !size)
        return STATUS_INVALID_PARAMETER;
    if (!buffer)
        return STATUS_INVALID_USER_BUFFER;
    AREA *area = area_of(context);
    if (!area)
        return STATUS_INVALID_PARAMETER;
    if (!area->MaxWrite)
        return STATUS_LOG_BLOCKS_EXHAUSTED;
    LOG *log = area->Log;
    log_lock(log);
    NTSTATUS status = STATUS_SUCCESS;
    ULONGLONG taken = 0, lsn = 0;
    if (log->Deleted || area->Deleted)
        status = STATUS_LOG_STATE_INVALID;
    else if (!area->CanWrite)
        status = STATUS_ACCESS_DENIED;
    else if (size > area->BufferSize)
        status = STATUS_BUFFER_TOO_SMALL;
    else if (base && (base->Value < log->BaseLsn || base->Value > log_last_lsn(log)))
        status = STATUS_LOG_TAIL_INVALID;
    if (NT_SUCCESS(status)) {
        status = record_reservation(area, size, &taken);
        if (status == STATUS_LOG_RESERVATION_INVALID)
            status = STATUS_BUFFER_TOO_SMALL;
    }
    LONGLONG bytes = area->ReservedBytes;
    ULONG records = area->ReservedRecords;
    if (NT_SUCCESS(status) && (flags & 4)) {
        if (!records)
            status = STATUS_LOG_RECORDS_RESERVED_INVALID;
        else if ((LONGLONG)taken > bytes)
            status = STATUS_LOG_SPACE_RESERVED_INVALID;
        if (NT_SUCCESS(status)) {
            records--;
            bytes -= (LONGLONG)taken;
        }
    } else if (NT_SUCCESS(status) &&
               log_available(log) - (LONGLONG)taken < log->Reserved - area->RestartReserve) {
        /* the block the area keeps back for its restart area is what this record may take. */
        status = STATUS_LOG_FULL;
    }
    if (NT_SUCCESS(status)) {
        CLFS_WRITE_ENTRY entry = {buffer, size};
        status = log_append(log, area->BlockSize, &entry, 1, 1, size, CLFS_RECORD_RESTART, LSN_INVALID,
                            log->RestartLsn, &lsn);
    }
    if (NT_SUCCESS(status)) {
        log->Reserved += bytes - area->ReservedBytes;
        area->ReservedBytes = bytes;
        area->ReservedRecords = records;
        status = log_flush(log);
    }
    BOOLEAN base_advanced = FALSE;
    if (NT_SUCCESS(status)) {
        log->RestartLsn = lsn;
        if (base) {
            base_advanced = base->Value > log->BaseLsn;
            log->BaseLsn = base->Value;
        }
        status = base_write(log);
    }
    log_unlock(log);
    if (NT_SUCCESS(status) && base_advanced) {
        mgmt_on_base_advanced(log);
    }
    if (NT_SUCCESS(status)) {
        if (written)
            *written = size;
        if (next)
            next->Value = lsn;
    }
    return status;
}

/* ------------------------------------------------------------------ management */

typedef struct _CLFS_MGMT_CLIENT_REGISTRATION {
    ULONG Version;
    PVOID AdvanceTailCallback;
    PVOID AdvanceTailCallbackData;
    PVOID LogGrowthCompleteCallback;
    PVOID LogGrowthCompleteCallbackData;
    PVOID LogUnpinnedCallback;
    PVOID LogUnpinnedCallbackData;
} CLFS_MGMT_CLIENT_REGISTRATION, *PCLFS_MGMT_CLIENT_REGISTRATION;
MIME_STATIC_ASSERT(sizeof(CLFS_MGMT_CLIENT_REGISTRATION) == 56, "CLFS_MGMT_CLIENT_REGISTRATION");

#define CLIENT_SIGNATURE 0xC1FDF012

typedef NTSTATUS(NTAPI *PCLFS_ADVANCE_TAIL_CALLBACK)(
  PFILE_OBJECT log_file,
  PCLFS_LSN target_lsn,
  PVOID client_data
);
typedef void(NTAPI *PCLFS_LOG_GROWTH_CALLBACK)(
  PFILE_OBJECT log_file,
  NTSTATUS operation_status,
  BOOLEAN log_is_pinned,
  PVOID client_data
);
typedef void(NTAPI *PCLFS_LOG_UNPINNED_CALLBACK)(
  PFILE_OBJECT log_file,
  PVOID client_data
);

typedef struct CLIENT {
  ULONG Signature;
  LIST_ENTRY Link;
  PFILE_OBJECT File;
  LOG *Log;
  CLFS_MGMT_CLIENT_REGISTRATION Registration;
  LONG HandlingFull;
  BOOLEAN WaitingGrowth;
  BOOLEAN TailAdvancePending;
  BOOLEAN WaitingUnpin;
} CLIENT;

enum {
  MGMT_WORK_GROWTH = 0,
  MGMT_WORK_ADVANCE_TAIL = 1,
  MGMT_WORK_UNPINNED = 2,
};

typedef struct MGMT_WORK {
  WORK_QUEUE_ITEM Item;
  PFILE_OBJECT File;
  PVOID Callback;
  PVOID CallbackData;
  CLFS_LSN TargetLsn;
  NTSTATUS Status;
  BOOLEAN Pinned;
  ULONG Kind;
} MGMT_WORK;

static void NTAPI mgmt_worker(PVOID context)
{
  MGMT_WORK *work = context;
  if (work->Kind == MGMT_WORK_GROWTH) {
    PCLFS_LOG_GROWTH_CALLBACK cb = (PCLFS_LOG_GROWTH_CALLBACK)work->Callback;
    cb(work->File, work->Status, work->Pinned, work->CallbackData);
  }
  else if (work->Kind == MGMT_WORK_ADVANCE_TAIL) {
    PCLFS_ADVANCE_TAIL_CALLBACK cb =
      (PCLFS_ADVANCE_TAIL_CALLBACK)work->Callback;
    cb(work->File, &work->TargetLsn, work->CallbackData);
  }
  else if (work->Kind == MGMT_WORK_UNPINNED) {
    PCLFS_LOG_UNPINNED_CALLBACK cb =
      (PCLFS_LOG_UNPINNED_CALLBACK)work->Callback;
    cb(work->File, work->CallbackData);
  }

  ObfDereferenceObject(work->File);
  ExFreePoolWithTag(work, CLFS_TAG);
}

static BOOLEAN mgmt_queue_work(
  PFILE_OBJECT file,
  PVOID callback,
  PVOID callback_data,
  ULONG kind,
  CLFS_LSN target_lsn,
  NTSTATUS status,
  BOOLEAN pinned
)
{
  if (!callback) {
    return FALSE;
  }

  MGMT_WORK *work = ExAllocatePool2(
    POOL_FLAG_NON_PAGED,
    sizeof(*work),
    CLFS_TAG
  );

  if (!work) {
    return FALSE;
  }

  ObfReferenceObject(file);
  work->Item.List.Flink = nullptr;
  work->Item.List.Blink = nullptr;
  work->Item.WorkerRoutine = mgmt_worker;
  work->Item.Parameter = work;
  work->File = file;
  work->Callback = callback;
  work->CallbackData = callback_data;
  work->TargetLsn = target_lsn;
  work->Status = status;
  work->Pinned = pinned;
  work->Kind = kind;
  ExQueueWorkItem(&work->Item, 1);
  return TRUE;
}

static void mgmt_on_base_advanced(LOG *log)
{
  log_lock(log);

  if (log->MgmtState == 1) {
    log->MgmtState = 0;
    for (PLIST_ENTRY e = log->Clients.Flink; e != &log->Clients; e = e->Flink) {
      CLIENT *c = CONTAINING_RECORD(e, CLIENT, Link);
      c->TailAdvancePending = FALSE;
      if (c->WaitingGrowth) {
        c->WaitingGrowth = FALSE;
        __atomic_store_n(&c->HandlingFull, 0, __ATOMIC_SEQ_CST);
        mgmt_queue_work(
          c->File,
          c->Registration.LogGrowthCompleteCallback,
          c->Registration.LogGrowthCompleteCallbackData,
          MGMT_WORK_GROWTH,
          CLFS_LSN_NULL,
          STATUS_SUCCESS,
          FALSE
        );
      }
    }
  }
  else if (log->MgmtState == 2) {
    log->MgmtState = 0;
    log->MgmtPinStatus = STATUS_SUCCESS;
    for (PLIST_ENTRY e = log->Clients.Flink; e != &log->Clients; e = e->Flink) {
      CLIENT *c = CONTAINING_RECORD(e, CLIENT, Link);
      if (c->WaitingUnpin) {
        c->WaitingUnpin = FALSE;
        mgmt_queue_work(
          c->File,
          c->Registration.LogUnpinnedCallback,
          c->Registration.LogUnpinnedCallbackData,
          MGMT_WORK_UNPINNED,
          CLFS_LSN_NULL,
          STATUS_SUCCESS,
          FALSE
        );
      }
    }
  }

  log_unlock(log);
}

NTSTATUS NTAPI ClfsMgmtRegisterManagedClient(PFILE_OBJECT log_file, PCLFS_MGMT_CLIENT_REGISTRATION registration,
                                             PVOID *cookie)
{
    if (!log_file || !registration || !cookie)
        return STATUS_INVALID_PARAMETER;
    CCB *ccb = ccb_of(log_file);
    if (!ccb)
        return STATUS_INVALID_PARAMETER;
    if (registration->Version != 1)
        return STATUS_NOT_SUPPORTED;
    CLIENT *client = clfs_alloc(sizeof(*client));
    if (!client)
        return STATUS_INSUFFICIENT_RESOURCES;
    client->Signature = CLIENT_SIGNATURE;
    client->File = log_file;
    client->Log = ccb->Log;
    client->Registration = *registration;
    ObfReferenceObject(log_file);
    log_lock(ccb->Log);
    InsertTailList(&ccb->Log->Clients, &client->Link);
    log_unlock(ccb->Log);
    *cookie = client;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsMgmtDeregisterManagedClient(PVOID cookie)
{
    CLIENT *client = cookie;
    if (!client || client->Signature != CLIENT_SIGNATURE)
        return STATUS_INVALID_PARAMETER;
    LOG *log = client->Log;
    PFILE_OBJECT file = client->File;
    log_lock(log);
    RemoveEntryList(&client->Link);
    /* the policies belong to the managed log, which is there for as long as a client is. */
    if (IsListEmpty(&log->Clients)) {
        for (ULONG i = 0; i < CLFS_POLICY_COUNT; i++) {
            clfs_free(log->Policies[i]);
            log->Policies[i] = nullptr;
        }
        log->MgmtState = 0;
        log->MgmtPinStatus = STATUS_SUCCESS;
        log->AutoGrowInitialized = FALSE;
    }
    log_unlock(log);
    client->Signature = 0;
    clfs_free(client);
    ObfDereferenceObject(file);
    return STATUS_SUCCESS;
}

enum {
    POLICY_MAXIMUM_SIZE,
    POLICY_MINIMUM_SIZE,
    POLICY_NEW_CONTAINER_SIZE,
    POLICY_GROWTH_RATE,
    POLICY_LOG_TAIL,
    POLICY_AUTO_SHRINK,
    POLICY_AUTO_GROW,
    POLICY_NEW_CONTAINER_PREFIX,
    POLICY_NEW_CONTAINER_SUFFIX,
    POLICY_NEW_CONTAINER_EXTENSION,
};

/* CClfsManagedLog::ValidatePolicy of CLFS. */
static NTSTATUS policy_validate(const CLFS_MGMT_POLICY *policy)
{
    ULONG first = policy->Parameters.Numbers.First, second = policy->Parameters.Numbers.Second;
    BOOLEAN invalid = FALSE;
    switch (policy->PolicyType) {
    case POLICY_MAXIMUM_SIZE:
    case POLICY_MINIMUM_SIZE:
        invalid = first < 2;
        break;
    case POLICY_GROWTH_RATE:
    case POLICY_LOG_TAIL:
        invalid = first && second;
        break;
    case POLICY_AUTO_SHRINK:
        invalid = first >= 100;
        break;
    case POLICY_AUTO_GROW:
        invalid = first > 1;
        break;
    case POLICY_NEW_CONTAINER_PREFIX:
    case POLICY_NEW_CONTAINER_EXTENSION:
        invalid = (first & 1) != 0;
        break;
    default:
        break;
    }
    return invalid ? STATUS_LOG_POLICY_INVALID : STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsMgmtInstallPolicy(PFILE_OBJECT log_file, PCLFS_MGMT_POLICY policy, ULONG length)
{
    if (!log_file)
        return STATUS_INVALID_PARAMETER_1;
    if (!policy)
        return STATUS_INVALID_PARAMETER_2;
    if (length < sizeof(*policy))
        return STATUS_INVALID_PARAMETER_3;
    CCB *ccb = ccb_of(log_file);
    if (!ccb)
        return STATUS_INVALID_PARAMETER_1;
    LOG *log = ccb->Log;
    log_lock(log);
    NTSTATUS status = STATUS_SUCCESS;
    ULONG type = policy->PolicyType, size = sizeof(*policy);
    if (IsListEmpty(&log->Clients))
        status = STATUS_NOT_FOUND;
    else if (policy->Version != 1)
        status = STATUS_INVALID_PARAMETER;
    else if (policy->PolicyFlags & 2)
        status = STATUS_NOT_SUPPORTED;
    else if ((policy->PolicyFlags & ~1u) || policy->LengthInBytes < sizeof(*policy) || type >= CLFS_POLICY_COUNT)
        status = STATUS_INVALID_PARAMETER;
    else if (log->Policies[type] && !(policy->PolicyFlags & 1))
        status = STATUS_LOG_POLICY_ALREADY_INSTALLED;
    if (NT_SUCCESS(status)) {
        if (type == POLICY_NEW_CONTAINER_PREFIX || type == POLICY_NEW_CONTAINER_EXTENSION)
            size = policy->Parameters.Text.LengthInBytes + 18;
        if (size > length)
            status = STATUS_INVALID_PARAMETER;
    }
    if (NT_SUCCESS(status)) {
        CLFS_MGMT_POLICY *copy = clfs_alloc(size < sizeof(*copy) ? sizeof(*copy) : size);
        if (!copy) {
            status = STATUS_INSUFFICIENT_RESOURCES;
        } else {
            memcpy(copy, policy, size);
            copy->LengthInBytes = size;
            status = policy_validate(copy);
            if (NT_SUCCESS(status)) {
                clfs_free(log->Policies[type]);
                log->Policies[type] = copy;
            } else {
                clfs_free(copy);
            }
        }
    }
    log_unlock(log);
    return status;
}

NTSTATUS NTAPI ClfsMgmtQueryPolicy(
  PFILE_OBJECT log_file,
  ULONG policy_type,
  PCLFS_MGMT_POLICY policy,
  PULONG policy_length
)
{
  if (!log_file) {
    return STATUS_INVALID_PARAMETER_1;
  }

  if (!policy && policy_length) {
    return STATUS_INVALID_PARAMETER_2;
  }

  if (!policy_length) {
    return STATUS_INVALID_PARAMETER_4;
  }

  CCB *ccb = ccb_of(log_file);
  if (!ccb) {
    return STATUS_INVALID_PARAMETER_1;
  }

  LOG *log = ccb->Log;
  NTSTATUS status = STATUS_SUCCESS;
  log_lock(log);

  if (IsListEmpty(&log->Clients)) {
    status = STATUS_NOT_FOUND;
  }
  else if (policy_type >= CLFS_POLICY_COUNT) {
    status = STATUS_INVALID_PARAMETER;
  }
  else if (!log->Policies[policy_type]) {
    status = STATUS_LOG_POLICY_NOT_INSTALLED;
  }
  else {
    CLFS_MGMT_POLICY *installed = log->Policies[policy_type];
    ULONG needed = installed->LengthInBytes;
    if (*policy_length < needed) {
      *policy_length = needed;
      status = STATUS_BUFFER_TOO_SMALL;
    }
    else {
      memcpy(policy, installed, needed);
      *policy_length = needed;
    }
  }

  log_unlock(log);
  return status;
}

NTSTATUS NTAPI ClfsMgmtRemovePolicy(PFILE_OBJECT log_file, ULONG policy_type)
{
  if (!log_file) {
    return STATUS_INVALID_PARAMETER_1;
  }

  CCB *ccb = ccb_of(log_file);
  if (!ccb) {
    return STATUS_INVALID_PARAMETER_1;
  }

  LOG *log = ccb->Log;
  NTSTATUS status = STATUS_SUCCESS;
  log_lock(log);

  if (IsListEmpty(&log->Clients)) {
    status = STATUS_NOT_FOUND;
  }
  else if (policy_type >= CLFS_POLICY_COUNT) {
    status = STATUS_INVALID_PARAMETER;
  }
  else if (!log->Policies[policy_type]) {
    status = STATUS_LOG_POLICY_NOT_INSTALLED;
  }
  else {
    clfs_free(log->Policies[policy_type]);
    log->Policies[policy_type] = nullptr;
  }

  log_unlock(log);
  return status;
}

static ULONGLONG mgmt_next_suffix(LOG *log)
{
  CLFS_MGMT_POLICY *p = log->Policies[POLICY_NEW_CONTAINER_SUFFIX];
  if (p) {
    ULONGLONG suffix = 0;
    memcpy(&suffix, &p->Parameters.Numbers, sizeof(suffix));
    suffix++;
    memcpy(&p->Parameters.Numbers, &suffix, sizeof(suffix));
    return suffix;
  }

  log->NextContainerSuffix++;
  return log->NextContainerSuffix;
}

static NTSTATUS mgmt_make_container_name(LOG *log, PUNICODE_STRING name)
{
  static const WCHAR blf_dir[] = L"%BLF%\\";
  static const WCHAR def_mid[] = L"_container_";
  static const WCHAR def_ext[] = L".container";

  const WCHAR *prefix_buf = nullptr;
  ULONG prefix_chars = 0;
  BOOLEAN prepend_blf = FALSE;
  BOOLEAN use_default_stem = FALSE;

  CLFS_MGMT_POLICY *pp = log->Policies[POLICY_NEW_CONTAINER_PREFIX];
  if (pp && pp->Parameters.Text.LengthInBytes >= sizeof(WCHAR)) {
    prefix_buf = pp->Parameters.Text.String;
    prefix_chars = pp->Parameters.Text.LengthInBytes / sizeof(WCHAR);
    while (prefix_chars > 0 && prefix_buf[prefix_chars - 1] == L'\0') {
      prefix_chars--;
    }

    if (prefix_chars > 0) {
      UNICODE_STRING marker, cand;
      RtlInitUnicodeString(&marker, L"%BLF%");
      cand.Buffer = (PWCHAR)prefix_buf;
      cand.Length = (USHORT)(prefix_chars * sizeof(WCHAR));
      cand.MaximumLength = cand.Length;
      if (prefix_buf[0] != L'\\' &&
          !RtlPrefixUnicodeString(&marker, &cand, TRUE)) {
        prepend_blf = TRUE;
      }
    }
  }

  const WCHAR *stem_buf = nullptr;
  ULONG stem_chars = 0;
  if (prefix_chars == 0) {
    use_default_stem = TRUE;
    prepend_blf = TRUE;
    ULONG total = log->Name.Length / sizeof(WCHAR);
    ULONG start = total;
    while (start > 0 && log->Name.Buffer[start - 1] != L'\\') {
      start--;
    }

    ULONG end = total;
    if (end - start > 4 && log->Name.Buffer[end - 4] == L'.') {
      end -= 4;
    }

    stem_buf = log->Name.Buffer + start;
    stem_chars = end - start;
  }

  const WCHAR *ext_buf = def_ext;
  ULONG ext_chars = (sizeof(def_ext) / sizeof(WCHAR)) - 1;
  CLFS_MGMT_POLICY *pe = log->Policies[POLICY_NEW_CONTAINER_EXTENSION];
  if (pe) {
    ext_buf = pe->Parameters.Text.String;
    ext_chars = pe->Parameters.Text.LengthInBytes / sizeof(WCHAR);
    while (ext_chars > 0 && ext_buf[ext_chars - 1] == L'\0') {
      ext_chars--;
    }
  }

  WCHAR digits[20];
  ULONGLONG suffix = mgmt_next_suffix(log);
  for (ULONG i = 20; i > 0; i--) {
    digits[i - 1] = (WCHAR)(L'0' + (suffix % 10));
    suffix /= 10;
  }

  ULONG total_chars = 0;
  if (prepend_blf) {
    total_chars += (sizeof(blf_dir) / sizeof(WCHAR)) - 1;
  }

  if (use_default_stem) {
    total_chars += stem_chars + ((sizeof(def_mid) / sizeof(WCHAR)) - 1);
  }
  else {
    total_chars += prefix_chars;
  }

  total_chars += 20 + ext_chars;
  if ((total_chars + 1) * sizeof(WCHAR) > 0xFFFF) {
    return STATUS_OBJECT_NAME_INVALID;
  }

  WCHAR *buf = clfs_alloc((total_chars + 1) * sizeof(WCHAR));
  if (!buf) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  WCHAR *at = buf;
  if (prepend_blf) {
    ULONG n = (sizeof(blf_dir) / sizeof(WCHAR)) - 1;
    memcpy(at, blf_dir, n * sizeof(WCHAR));
    at += n;
  }

  if (use_default_stem) {
    if (stem_chars) {
      memcpy(at, stem_buf, stem_chars * sizeof(WCHAR));
      at += stem_chars;
    }

    ULONG n = (sizeof(def_mid) / sizeof(WCHAR)) - 1;
    memcpy(at, def_mid, n * sizeof(WCHAR));
    at += n;
  }
  else {
    memcpy(at, prefix_buf, prefix_chars * sizeof(WCHAR));
    at += prefix_chars;
  }

  memcpy(at, digits, sizeof(digits));
  at += 20;

  if (ext_chars) {
    memcpy(at, ext_buf, ext_chars * sizeof(WCHAR));
    at += ext_chars;
  }

  *at = L'\0';
  name->Buffer = buf;
  name->Length = (USHORT)(total_chars * sizeof(WCHAR));
  name->MaximumLength = (USHORT)((total_chars + 1) * sizeof(WCHAR));
  return STATUS_SUCCESS;
}

static ULONGLONG mgmt_container_size(const LOG *log)
{
  if (log->ContainerSize) {
    return log->ContainerSize;
  }

  CLFS_MGMT_POLICY *p = log->Policies[POLICY_NEW_CONTAINER_SIZE];
  if (p && p->Parameters.Numbers.First) {
    return p->Parameters.Numbers.First;
  }

  return 0xA00000ull;
}

static NTSTATUS mgmt_grow_containers(
  LOG *log,
  ULONGLONG add_count,
  BOOLEAN allow_partial,
  PULONGLONG resulting
)
{
  *resulting = log->ContainerCount;
  if (!add_count) {
    return STATUS_SUCCESS;
  }

  CLFS_MGMT_POLICY *max_pol = log->Policies[POLICY_MAXIMUM_SIZE];
  if (max_pol) {
    ULONGLONG max_cnt = max_pol->Parameters.Numbers.First;
    if (log->ContainerCount + add_count > max_cnt) {
      if (log->ContainerCount >= max_cnt) {
        return STATUS_LOG_FULL;
      }

      if (!allow_partial) {
        return STATUS_LOG_FULL;
      }

      add_count = max_cnt - log->ContainerCount;
    }
  }

  ULONGLONG size = mgmt_container_size(log);
  for (ULONGLONG i = 0; i < add_count; i++) {
    NTSTATUS status = STATUS_OBJECT_NAME_COLLISION;
    for (ULONG attempt = 0; attempt < 16; attempt++) {
      UNICODE_STRING name = {};
      status = mgmt_make_container_name(log, &name);
      if (!NT_SUCCESS(status)) {
        break;
      }

      status = log_add_container(log, &size, &name);
      clfs_free(name.Buffer);
      if (status != STATUS_OBJECT_NAME_COLLISION) {
        break;
      }
    }

    if (!NT_SUCCESS(status)) {
      if (status == STATUS_LOG_CONTAINER_LIMIT_EXCEEDED) {
        status = STATUS_LOG_FULL;
      }

      *resulting = log->ContainerCount;
      return status;
    }
  }

  *resulting = log->ContainerCount;
  return STATUS_SUCCESS;
}

static NTSTATUS mgmt_shrink_containers(
  LOG *log,
  ULONGLONG target,
  PULONGLONG resulting
)
{
  ULONGLONG min_cnt = 2;
  CLFS_MGMT_POLICY *min_pol = log->Policies[POLICY_MINIMUM_SIZE];
  if (min_pol && min_pol->Parameters.Numbers.First > min_cnt) {
    min_cnt = min_pol->Parameters.Numbers.First;
  }

  if (target < min_cnt) {
    target = min_cnt;
  }

  ULONG active = lsn_container(log->NextBlock);
  while (log->ContainerCount > target) {
    ULONG pick = log->ContainerCount;
    for (ULONG i = 0; i < log->ContainerCount; i++) {
      const CONTAINER *c = &log->Containers[i];
      if (!container_is_free(log, c) || c->LogicalId == active) {
        continue;
      }

      if (pick >= log->ContainerCount ||
          (c->LogicalId == CONTAINER_UNUSED &&
           log->Containers[pick].LogicalId != CONTAINER_UNUSED)) {
        pick = i;
      }
    }

    if (pick >= log->ContainerCount) {
      break;
    }

    NTSTATUS status = log_remove_container_at(log, pick);
    if (!NT_SUCCESS(status)) {
      *resulting = log->ContainerCount;
      return status;
    }
  }

  *resulting = log->ContainerCount;
  if (log->ContainerCount > target) {
    return STATUS_LOG_SHRINK_INCOMPLETE;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsMgmtSetLogFileSizeAsClient(
  PFILE_OBJECT log_file,
  PVOID client_cookie,
  PULONGLONG new_size,
  PULONGLONG resulting_size,
  PVOID completion_routine,
  PVOID completion_data
)
{
  (void)completion_routine;
  (void)completion_data;

  if (!log_file) {
    return STATUS_INVALID_PARAMETER_1;
  }

  if (!new_size) {
    return STATUS_INVALID_PARAMETER_2;
  }

  CCB *ccb = ccb_of(log_file);
  if (!ccb) {
    return STATUS_INVALID_PARAMETER_1;
  }

  LOG *log = ccb->Log;
  if (client_cookie) {
    CLIENT *c = client_cookie;
    if (c->Signature != CLIENT_SIGNATURE || c->Log != log) {
      return STATUS_INVALID_PARAMETER;
    }
  }

  ULONGLONG requested = *new_size;
  if (requested == 1) {
    return STATUS_INVALID_PARAMETER_1;
  }

  ULONGLONG result = 0;
  NTSTATUS status = STATUS_SUCCESS;
  log_lock(log);

  if (IsListEmpty(&log->Clients)) {
    status = STATUS_NOT_FOUND;
  }
  else if (log->Deleted) {
    status = STATUS_LOG_STATE_INVALID;
  }
  else {
    ULONGLONG current = log->ContainerCount;
    result = current;

    if (requested == 0) {
      log->AutoGrowInitialized = TRUE;
      ULONGLONG min_cnt = 2;
      CLFS_MGMT_POLICY *min_pol = log->Policies[POLICY_MINIMUM_SIZE];
      if (min_pol && min_pol->Parameters.Numbers.First >= 2) {
        min_cnt = min_pol->Parameters.Numbers.First;
      }

      if (current < min_cnt) {
        status = mgmt_grow_containers(log, min_cnt - current, FALSE, &result);
        if (status == STATUS_LOG_FULL) {
          status = STATUS_LOG_POLICY_INVALID;
        }
      }
    }
    else {
      BOOLEAN grow_only = FALSE;
      if (requested == 0xFFFFFFFFFFFFFFFFull) {
        CLFS_MGMT_POLICY *max_pol = log->Policies[POLICY_MAXIMUM_SIZE];
        requested = max_pol ? max_pol->Parameters.Numbers.First : 10;
        grow_only = TRUE;
      }

      if (requested == current) {
        result = current;
      }
      else if (requested > current) {
        status = mgmt_grow_containers(log, requested - current, TRUE, &result);
        if (status == STATUS_LOG_FULL) {
          status = STATUS_LOG_POLICY_CONFLICT;
        }
      }
      else if (!grow_only) {
        status = mgmt_shrink_containers(log, requested, &result);
      }
    }
  }

  log_unlock(log);

  if (resulting_size) {
    *resulting_size = result;
  }

  return status;
}

NTSTATUS NTAPI ClfsMgmtSetLogFileSize(
  PFILE_OBJECT log_file,
  PULONGLONG new_size,
  PULONGLONG resulting_size,
  PVOID completion_routine,
  PVOID completion_data
)
{
  return ClfsMgmtSetLogFileSizeAsClient(
    log_file,
    nullptr,
    new_size,
    resulting_size,
    completion_routine,
    completion_data
  );
}

static ULONGLONG mgmt_growth_step(const LOG *log)
{
  CLFS_MGMT_POLICY *p = log->Policies[POLICY_GROWTH_RATE];
  if (!p) {
    return 2;
  }

  ULONG abs_growth = p->Parameters.Numbers.First;
  ULONG rel_pct = p->Parameters.Numbers.Second;
  if (rel_pct) {
    ULONGLONG step = (log->ContainerCount * (ULONGLONG)rel_pct) / 100;
    return step ? step : 1;
  }

  return abs_growth ? abs_growth : 2;
}

static CLFS_LSN mgmt_target_tail_lsn(const LOG *log)
{
  ULONG pct = 35;
  ULONG abs_cnt = 0;
  CLFS_MGMT_POLICY *p = log->Policies[POLICY_LOG_TAIL];
  if (p) {
    pct = p->Parameters.Numbers.First;
    abs_cnt = p->Parameters.Numbers.Second;
  }

  ULONGLONG advance = abs_cnt;
  if (!advance) {
    if (pct > 100) {
      pct = 100;
    }

    advance = (log->ContainerCount * (ULONGLONG)pct) / 100;
  }

  if (!advance) {
    advance = 1;
  }

  ULONGLONG target = lsn_make(
    lsn_container(log->BaseLsn) + (ULONG)advance,
    FIRST_BLOCK
  );

  ULONGLONG last = log_last_lsn(log);
  if (target > last) {
    target = last;
  }

  return (CLFS_LSN){target};
}

NTSTATUS NTAPI ClfsMgmtHandleLogFileFull(PVOID cookie)
{
  if (!cookie) {
    return STATUS_INVALID_PARAMETER_1;
  }

  CLIENT *client = cookie;
  if (client->Signature != CLIENT_SIGNATURE) {
    return STATUS_INVALID_PARAMETER;
  }

  LONG expected = 0;
  if (!__atomic_compare_exchange_n(
        &client->HandlingFull,
        &expected,
        1,
        FALSE,
        __ATOMIC_SEQ_CST,
        __ATOMIC_SEQ_CST
      )) {
    return STATUS_LOG_FULL_HANDLER_IN_PROGRESS;
  }

  LOG *log = client->Log;
  NTSTATUS status = STATUS_SUCCESS;
  log_lock(log);

  if (log->Deleted) {
    status = STATUS_LOG_STATE_INVALID;
    __atomic_store_n(&client->HandlingFull, 0, __ATOMIC_SEQ_CST);
    log_unlock(log);
    return status;
  }

  if (log->MgmtState == 1) {
    client->WaitingGrowth = TRUE;
    log_unlock(log);
    return STATUS_PENDING;
  }

  if (log->MgmtState == 2) {
    NTSTATUS pin_status = log->MgmtPinStatus;
    client->WaitingUnpin = TRUE;
    __atomic_store_n(&client->HandlingFull, 0, __ATOMIC_SEQ_CST);
    mgmt_queue_work(
      client->File,
      client->Registration.LogGrowthCompleteCallback,
      client->Registration.LogGrowthCompleteCallbackData,
      MGMT_WORK_GROWTH,
      CLFS_LSN_NULL,
      pin_status,
      TRUE
    );

    log_unlock(log);
    return STATUS_PENDING;
  }

  log->MgmtState = 1;
  client->WaitingGrowth = TRUE;

  ULONGLONG before = log->ContainerCount;
  ULONGLONG after = before;
  ULONGLONG min_cnt = 2;
  CLFS_MGMT_POLICY *min_pol = log->Policies[POLICY_MINIMUM_SIZE];
  if (min_pol && min_pol->Parameters.Numbers.First >= 2) {
    min_cnt = min_pol->Parameters.Numbers.First;
  }

  if (!log->AutoGrowInitialized && before < min_cnt) {
    log->AutoGrowInitialized = TRUE;
    status = mgmt_grow_containers(log, min_cnt - before, FALSE, &after);
  }

  if (NT_SUCCESS(status) && after == before) {
    ULONGLONG step = mgmt_growth_step(log);
    status = mgmt_grow_containers(log, step, TRUE, &after);
  }

  if (NT_SUCCESS(status) && after > before) {
    log->MgmtState = 0;
    client->WaitingGrowth = FALSE;
    __atomic_store_n(&client->HandlingFull, 0, __ATOMIC_SEQ_CST);
    for (PLIST_ENTRY e = log->Clients.Flink; e != &log->Clients; e = e->Flink) {
      CLIENT *c = CONTAINING_RECORD(e, CLIENT, Link);
      if (c->WaitingGrowth) {
        c->WaitingGrowth = FALSE;
        __atomic_store_n(&c->HandlingFull, 0, __ATOMIC_SEQ_CST);
        mgmt_queue_work(
          c->File,
          c->Registration.LogGrowthCompleteCallback,
          c->Registration.LogGrowthCompleteCallbackData,
          MGMT_WORK_GROWTH,
          CLFS_LSN_NULL,
          STATUS_SUCCESS,
          FALSE
        );
      }
    }

    log_unlock(log);
    return STATUS_SUCCESS;
  }

  if (status == STATUS_LOG_FULL) {
    CLFS_LSN target = mgmt_target_tail_lsn(log);
    ULONG queued = 0;
    for (PLIST_ENTRY e = log->Clients.Flink; e != &log->Clients; e = e->Flink) {
      CLIENT *c = CONTAINING_RECORD(e, CLIENT, Link);
      if (c->Registration.AdvanceTailCallback) {
        if (mgmt_queue_work(
              c->File,
              c->Registration.AdvanceTailCallback,
              c->Registration.AdvanceTailCallbackData,
              MGMT_WORK_ADVANCE_TAIL,
              target,
              STATUS_SUCCESS,
              FALSE
            )) {
          c->TailAdvancePending = TRUE;
          queued++;
        }
      }
    }

    if (queued > 0) {
      log_unlock(log);
      return STATUS_PENDING;
    }
  }

  log->MgmtState = 0;
  client->WaitingGrowth = FALSE;
  __atomic_store_n(&client->HandlingFull, 0, __ATOMIC_SEQ_CST);
  for (PLIST_ENTRY e = log->Clients.Flink; e != &log->Clients; e = e->Flink) {
    CLIENT *c = CONTAINING_RECORD(e, CLIENT, Link);
    if (c->WaitingGrowth) {
      c->WaitingGrowth = FALSE;
      __atomic_store_n(&c->HandlingFull, 0, __ATOMIC_SEQ_CST);
      mgmt_queue_work(
        c->File,
        c->Registration.LogGrowthCompleteCallback,
        c->Registration.LogGrowthCompleteCallbackData,
        MGMT_WORK_GROWTH,
        CLFS_LSN_NULL,
        status,
        FALSE
      );
    }
  }

  log_unlock(log);
  return status;
}

NTSTATUS NTAPI ClfsMgmtTailAdvanceFailure(PVOID cookie, NTSTATUS reason)
{
  if (!cookie) {
    return STATUS_INVALID_PARAMETER;
  }

  CLIENT *client = cookie;
  if (client->Signature != CLIENT_SIGNATURE) {
    return STATUS_INVALID_PARAMETER;
  }

  LOG *log = client->Log;
  log_lock(log);

  if (client->TailAdvancePending) {
    client->TailAdvancePending = FALSE;
    if (((ULONG)reason & 0xC0000000u) != 0xC0000000u) {
      reason = STATUS_UNSUCCESSFUL;
    }

    if (log->MgmtState == 1) {
      log->MgmtState = 2;
      log->MgmtPinStatus = reason;
      for (PLIST_ENTRY e = log->Clients.Flink;
           e != &log->Clients;
           e = e->Flink) {
        CLIENT *c = CONTAINING_RECORD(e, CLIENT, Link);
        if (c->WaitingGrowth) {
          c->WaitingGrowth = FALSE;
          c->WaitingUnpin = TRUE;
          __atomic_store_n(&c->HandlingFull, 0, __ATOMIC_SEQ_CST);
          mgmt_queue_work(
            c->File,
            c->Registration.LogGrowthCompleteCallback,
            c->Registration.LogGrowthCompleteCallbackData,
            MGMT_WORK_GROWTH,
            CLFS_LSN_NULL,
            reason,
            TRUE
          );
        }
      }
    }
  }

  log_unlock(log);
  return STATUS_SUCCESS;
}

typedef struct _CLFS_CONTAINER_INFO_ENTRY {
  ULONG FileAttributes;
  ULONGLONG CreationTime;
  ULONGLONG LastAccessTime;
  ULONGLONG LastWriteTime;
  LONGLONG FileSize;
  ULONG FileNameActualLength;
  ULONG FileNameLength;
  WCHAR FileName[260];
  ULONG State;
  ULONG PhysicalContainerId;
  ULONG LogicalContainerId;
} CLFS_CONTAINER_INFO_ENTRY;

typedef struct _CLFS_SCAN_CONTEXT_IMPL {
  ULONG NodeType;
  ULONG NodeSize;
  PFILE_OBJECT LogFile;
  ULONG ContainerIndex;
  ULONG ContainerCount;
  ULONG ContainersReturned;
  UCHAR ScanMode;
  CLFS_CONTAINER_INFO_ENTRY *Containers;
} CLFS_SCAN_CONTEXT_IMPL;

typedef struct _CLFS_IO_STATS_HEADER {
  UCHAR MajorVersion;
  UCHAR MinorVersion;
  UCHAR StatsClass;
  UCHAR Pad;
  ULONG Length;
  ULONG TotalLength;
} CLFS_IO_STATS_HEADER;

typedef struct _CLFS_IO_STATS {
  CLFS_IO_STATS_HEADER Header;
  ULONGLONG CounterFlush;
  ULONGLONG CounterFlushBytes;
  ULONGLONG CounterMetadataFlush;
  ULONGLONG CounterMetadataFlushBytes;
} CLFS_IO_STATS;

static volatile LONG g_clfs_module_refs = 0;

NTSTATUS NTAPI ClfsInitialize(void)
{
  clfs_initialize();
  __atomic_add_fetch(&g_clfs_module_refs, 1, __ATOMIC_ACQ_REL);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsFinalize(void)
{
  if (__atomic_load_n(&g_clfs_module_refs, __ATOMIC_ACQUIRE) > 0) {
    __atomic_sub_fetch(&g_clfs_module_refs, 1, __ATOMIC_ACQ_REL);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsDispatchIoRequest(PDEVICE_OBJECT device, PIRP irp)
{
  return clfs_dispatch(device, irp);
}

NTSTATUS NTAPI ClfsCloseAndResetLogFile(PFILE_OBJECT log_file)
{
  if (!log_file) {
    return STATUS_INVALID_PARAMETER;
  }
  CCB *ccb = ccb_of(log_file);
  if (ccb && ccb->Log) {
    LOG *log = ccb->Log;
    log_lock(log);
    if (!log->Deleted) {
      log->ArchiveTailLsn = log->BaseLsn;
    }
    log_unlock(log);
  }
  return ClfsCloseLogFileObject(log_file);
}

NTSTATUS NTAPI ClfsCreateScanContext(
  PFILE_OBJECT log_file,
  ULONG container_count,
  UCHAR scan_mode,
  CLFS_SCAN_CONTEXT_IMPL *scan_ctx
)
{
  if (!log_file || !scan_ctx) {
    return STATUS_INVALID_PARAMETER;
  }
  CCB *ccb = ccb_of(log_file);
  if (!ccb || !ccb->Log) {
    return STATUS_INVALID_HANDLE;
  }
  memset(scan_ctx, 0, sizeof(*scan_ctx));
  scan_ctx->NodeType = 0xC1F50001u;
  scan_ctx->NodeSize = sizeof(*scan_ctx);
  scan_ctx->LogFile = log_file;
  scan_ctx->ContainerCount = container_count;
  scan_ctx->ScanMode = scan_mode;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsScanLogContainers(
  CLFS_SCAN_CONTEXT_IMPL *scan_ctx,
  UCHAR scan_mode
)
{
  if (!scan_ctx || !scan_ctx->LogFile) {
    return STATUS_INVALID_PARAMETER;
  }
  CCB *ccb = ccb_of(scan_ctx->LogFile);
  if (!ccb || !ccb->Log) {
    return STATUS_INVALID_HANDLE;
  }
  LOG *log = ccb->Log;
  log_lock(log);
  if (scan_mode & 0x01u) {
    scan_ctx->ContainerIndex = 0;
  }
  ULONG avail = log->ContainerCount;
  ULONG returned = 0;
  if (scan_ctx->ContainerIndex >= avail) {
    scan_ctx->ContainersReturned = 0;
    log_unlock(log);
    return STATUS_NO_MORE_ENTRIES;
  }
  ULONG max_out = scan_ctx->ContainerCount ? scan_ctx->ContainerCount : 1;
  while (scan_ctx->ContainerIndex < avail && returned < max_out) {
    CONTAINER *c = &log->Containers[scan_ctx->ContainerIndex];
    if (scan_ctx->Containers) {
      CLFS_CONTAINER_INFO_ENTRY *dst = &scan_ctx->Containers[returned];
      memset(dst, 0, sizeof(*dst));
      dst->FileSize = (LONGLONG)log->ContainerSize;
      dst->PhysicalContainerId = scan_ctx->ContainerIndex;
      dst->LogicalContainerId = c->LogicalId;
      dst->State = c->File ? 4u : 1u;
      if (c->Name.Buffer && c->Name.Length) {
        ULONG bytes = c->Name.Length;
        ULONG cap = (ULONG)(sizeof(dst->FileName) - sizeof(WCHAR));
        if (bytes > cap) {
          bytes = cap;
        }
        memcpy(dst->FileName, c->Name.Buffer, bytes);
        dst->FileNameLength = bytes;
        dst->FileNameActualLength = c->Name.Length;
      }
    }
    scan_ctx->ContainerIndex++;
    returned++;
  }
  scan_ctx->ContainersReturned = returned;
  log_unlock(log);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsGetIoStatistics(
  PFILE_OBJECT log_file,
  PVOID stats_buf,
  ULONG stats_len,
  ULONG stats_class,
  PULONG actual_len_out
)
{
  (void)stats_class;
  if (!log_file || !stats_buf || stats_len < sizeof(CLFS_IO_STATS)) {
    if (actual_len_out) {
      *actual_len_out = sizeof(CLFS_IO_STATS);
    }
    return STATUS_BUFFER_TOO_SMALL;
  }
  CCB *ccb = ccb_of(log_file);
  if (!ccb || !ccb->Log) {
    return STATUS_INVALID_HANDLE;
  }
  LOG *log = ccb->Log;
  CLFS_IO_STATS *st = (CLFS_IO_STATS *)stats_buf;
  memset(st, 0, sizeof(*st));
  st->Header.MajorVersion = 1;
  st->Header.Length = sizeof(*st);
  st->Header.TotalLength = sizeof(*st);
  log_lock(log);
  st->CounterFlush = log->FlushedSequence;
  st->CounterFlushBytes = log->FlushedSequence * 512ull;
  st->CounterMetadataFlush = log->MetaSequence;
  st->CounterMetadataFlushBytes = log->MetaSequence * 512ull;
  log_unlock(log);
  if (actual_len_out) {
    *actual_len_out = sizeof(*st);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsSetLogFileInformation(
  PFILE_OBJECT log_file,
  ULONG info_class,
  PVOID info_buf,
  ULONG info_len
)
{
  if (!log_file || !info_buf || !info_len) {
    return STATUS_INVALID_PARAMETER;
  }
  CCB *ccb = ccb_of(log_file);
  if (!ccb || !ccb->Log) {
    return STATUS_INVALID_HANDLE;
  }
  LOG *log = ccb->Log;
  log_lock(log);
  NTSTATUS status = STATUS_SUCCESS;
  if (log->Deleted) {
    status = STATUS_LOG_STATE_INVALID;
  }
  else if (info_class == 0 && info_len >= sizeof(CLFS_INFORMATION)) {
    const CLFS_INFORMATION *ci = (const CLFS_INFORMATION *)info_buf;
    if (ci->MinArchiveTailLsn.Value != 0) {
      log->ArchiveTailLsn = ci->MinArchiveTailLsn.Value;
    }
  }
  log_unlock(log);
  return status;
}

static PVOID g_clfs_mgmt_support_iface[4] = {
  (PVOID)ClfsMgmtRegisterManagedClient,
  (PVOID)ClfsMgmtDeregisterManagedClient,
  (PVOID)ClfsMgmtInstallPolicy,
  (PVOID)ClfsMgmtQueryPolicy,
};

static PVOID g_clfs_observable_iface[2] = {
  (PVOID)ClfsQueryLogFileInformation,
  (PVOID)ClfsGetIoStatistics,
};

NTSTATUS NTAPI ClfsGetManagementSupportInterface(PVOID *iface_out)
{
  if (!iface_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *iface_out = g_clfs_mgmt_support_iface;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ClfsGetObservableInterface(PVOID *iface_out)
{
  if (!iface_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *iface_out = g_clfs_observable_iface;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
  (void)registry;
  return ClfsInitialize();
}

NTSTATUS NTAPI DllUnload(void)
{
  return ClfsFinalize();
}

/* the device of the logs, and the name LOG: that leads to it, as DriverEntry of CLFS makes them. */
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)registry;
    clfs_initialize();
    if (!driver)
        return STATUS_SUCCESS;
    UNICODE_STRING name, link;
    PDEVICE_OBJECT device = nullptr;
    RtlInitUnicodeString(&name, L"\\clfs");
    RtlInitUnicodeString(&link, L"\\??\\LOG:");
    NTSTATUS status = IoCreateDevice(driver, 0, &name, FILE_DEVICE_DISK_FILE_SYSTEM, 0, FALSE, &device);
    if (!NT_SUCCESS(status))
        return status;
    driver->MajorFunction[IRP_MJ_CREATE] = clfs_dispatch;
    driver->MajorFunction[IRP_MJ_CLEANUP] = clfs_dispatch;
    driver->MajorFunction[IRP_MJ_CLOSE] = clfs_dispatch;
    status = IoCreateSymbolicLink(&link, &name);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(device);
        return status;
    }
    g_device = device;
    device->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
