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
 * of ntoskrnl. a host this kernel does not offer is not found, as on windows without the part behind it.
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

#define KSR_HASH_BUCKETS 64u
#define KSR_HASH_MASK (KSR_HASH_BUCKETS - 1u)
#define KSR_BLOCK_TYPE_CONVENTIONAL 1u
#define KSR_BLOCK_TYPE_METADATA 2u
#define KSR_BLOCK_TYPE_PARTITION 3u

typedef struct _KSR_PERSISTED_BLOCK {
  struct _KSR_PERSISTED_BLOCK *HashNext;
  GUID Id;
  ULONG64 HandleId;
  PVOID Data;
  SIZE_T DataSize;
  PVOID Metadata;
  SIZE_T MetadataSize;
  PVOID PartitionObject;
  ULONG Flags;
  ULONG BlockType;
  BOOLEAN Claimed;
} KSR_PERSISTED_BLOCK;

typedef struct _KSR_MEMORY_RUN {
  ULONG64 BasePage;
  ULONG64 PageCount;
} KSR_MEMORY_RUN;

typedef struct _KSR_FIRMWARE_INFORMATION {
  ULONG Version;
  ULONG Flags;
  ULONG64 Capabilities;
} KSR_FIRMWARE_INFORMATION;

typedef struct _KSR_ENUM_ENTRY {
  GUID Id;
  PVOID Data;
  SIZE_T DataSize;
} KSR_ENUM_ENTRY;

typedef NTSTATUS(NTAPI *PKSR_ENUM_CALLBACK)(const GUID *id, PVOID data,
                                            SIZE_T size, PVOID context);

static KSR_PERSISTED_BLOCK *g_ksr_buckets[KSR_HASH_BUCKETS];
static ULONG g_ksr_block_count;
static volatile LONG64 g_ksr_next_handle;
static EX_PUSH_LOCK g_ksr_lock;
static BOOLEAN g_ksr_initialized;
static BOOLEAN g_ksr_page_db_ready;
static BOOLEAN g_trace_initialized;
static ULONG g_run_level_state;
static ULONG g_state_sep_phase;
static BOOLEAN g_state_sep_enabled;
static PVOID g_state_sep_paths[2];

static ULONG ksr_guid_bucket(const GUID *id)
{
  const ULONG *words = (const ULONG *)id;
  ULONG h = words[0] ^ (words[1] * 0x9E3779B1u);
  h ^= (words[2] * 0x85EBCA77u) ^ (words[3] * 0xC2B2AE3Du);
  h ^= h >> 16;
  return h & KSR_HASH_MASK;
}

static KSR_PERSISTED_BLOCK *ksr_find_locked(const GUID *id)
{
  ULONG bucket = ksr_guid_bucket(id);

  for (KSR_PERSISTED_BLOCK *b = g_ksr_buckets[bucket]; b; b = b->HashNext) {
    if (!memcmp(&b->Id, id, sizeof(GUID)))
      return b;
  }

  return nullptr;
}

static KSR_PERSISTED_BLOCK *ksr_find_by_handle_locked(ULONG64 handle_id)
{
  for (ULONG i = 0; i < KSR_HASH_BUCKETS; i++) {
    for (KSR_PERSISTED_BLOCK *b = g_ksr_buckets[i]; b; b = b->HashNext) {
      if (b->HandleId == handle_id || (PVOID)b == (PVOID)(ULONG_PTR)handle_id)
        return b;
    }
  }

  return nullptr;
}

static void ksr_unlink_locked(KSR_PERSISTED_BLOCK *target)
{
  ULONG bucket = ksr_guid_bucket(&target->Id);
  KSR_PERSISTED_BLOCK **pp = &g_ksr_buckets[bucket];

  while (*pp) {
    if (*pp == target) {
      *pp = target->HashNext;
      target->HashNext = nullptr;
      if (g_ksr_block_count)
        g_ksr_block_count--;
      return;
    }
    pp = &(*pp)->HashNext;
  }
}

static void ksr_insert_locked(KSR_PERSISTED_BLOCK *b)
{
  ULONG bucket = ksr_guid_bucket(&b->Id);
  b->HashNext = g_ksr_buckets[bucket];
  g_ksr_buckets[bucket] = b;
  g_ksr_block_count++;
}

static void ksr_free_block(KSR_PERSISTED_BLOCK *b)
{
  if (b->Data)
    ExFreePool(b->Data);
  if (b->Metadata)
    ExFreePool(b->Metadata);
  if (b->PartitionObject)
    ObDereferenceObject(b->PartitionObject);
  ExFreePool(b);
}

static ULONG64 ksr_alloc_handle_id(void)
{
  return (ULONG64)__atomic_add_fetch(&g_ksr_next_handle, 1, __ATOMIC_RELAXED);
}

NTSTATUS NTAPI KsrInitSystem(PVOID loader_block, PVOID callbacks, PVOID flags)
{
  (void)loader_block;
  (void)callbacks;
  (void)flags;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  g_ksr_initialized = TRUE;
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KsrInitPageDatabase(PVOID data, ULONG size)
{
  if (size && !data)
    return STATUS_INVALID_PARAMETER;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  g_ksr_page_db_ready = TRUE;
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KsrCleanupPageDatabase(BOOLEAN free_pages)
{
  KSR_PERSISTED_BLOCK *to_free = nullptr;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  if (free_pages) {
    for (ULONG i = 0; i < KSR_HASH_BUCKETS; i++) {
      KSR_PERSISTED_BLOCK *b = g_ksr_buckets[i];
      g_ksr_buckets[i] = nullptr;
      while (b) {
        KSR_PERSISTED_BLOCK *next = b->HashNext;
        b->HashNext = to_free;
        to_free = b;
        b = next;
      }
    }
    g_ksr_block_count = 0;
  }
  g_ksr_page_db_ready = FALSE;
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();

  while (to_free) {
    KSR_PERSISTED_BLOCK *next = to_free->HashNext;
    ksr_free_block(to_free);
    to_free = next;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KsrGetFirmwareInformation(PVOID info)
{
  if (!info)
    return STATUS_INVALID_PARAMETER;

  KSR_FIRMWARE_INFORMATION *out = (KSR_FIRMWARE_INFORMATION *)info;
  out->Version = 1;
  out->Flags = (g_ksr_initialized ? 1u : 0u) | (g_ksr_page_db_ready ? 2u : 0u);
  out->Capabilities = 0;

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KsrMdlToMemoryRuns(PMDL mdl, PVOID runs_buf, ULONG buffer_size,
                                  PULONG required_size)
{
  if (!mdl || !required_size)
    return STATUS_INVALID_PARAMETER;

  ULONG byte_count = mdl->ByteCount;
  ULONG offset = mdl->ByteOffset;
  ULONG page_count =
      byte_count ? (ULONG)((offset + byte_count + PAGE_SIZE - 1) >> PAGE_SHIFT)
                 : 0;
  PULONG_PTR pfns = (PULONG_PTR)(mdl + 1);

  ULONG run_count = 0;
  for (ULONG i = 0; i < page_count; i++) {
    if (i == 0 || pfns[i] != pfns[i - 1] + 1)
      run_count++;
  }

  ULONG need = run_count * (ULONG)sizeof(KSR_MEMORY_RUN);
  *required_size = need;
  if (!runs_buf || buffer_size < need)
    return STATUS_BUFFER_TOO_SMALL;

  KSR_MEMORY_RUN *runs = (KSR_MEMORY_RUN *)runs_buf;
  ULONG out_idx = 0;
  for (ULONG i = 0; i < page_count; i++) {
    if (i == 0 || pfns[i] != pfns[i - 1] + 1) {
      runs[out_idx].BasePage = pfns[i];
      runs[out_idx].PageCount = 1;
      out_idx++;
    }
    else {
      runs[out_idx - 1].PageCount++;
    }
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KsrPersistMemoryWithMetadata(const GUID *id, PVOID data,
                                            SIZE_T size, PVOID metadata,
                                            SIZE_T metadata_size, ULONG flags)
{
  if (!id || (size && !data) || (metadata_size && !metadata))
    return STATUS_INVALID_PARAMETER;

  KSR_PERSISTED_BLOCK *b = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*b),
                                           KI_TAG('K', 's', 'r', 'B'));
  if (!b)
    return STATUS_INSUFFICIENT_RESOURCES;
  memset(b, 0, sizeof(*b));
  b->Id = *id;
  b->HandleId = ksr_alloc_handle_id();
  b->Flags = flags;
  b->BlockType = KSR_BLOCK_TYPE_CONVENTIONAL;

  if (size) {
    b->Data = ExAllocatePool2(POOL_FLAG_NON_PAGED, size,
                              KI_TAG('K', 's', 'r', 'D'));
    if (!b->Data) {
      ksr_free_block(b);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memcpy(b->Data, data, size);
    b->DataSize = size;
  }

  if (metadata_size) {
    b->Metadata = ExAllocatePool2(POOL_FLAG_NON_PAGED, metadata_size,
                                  KI_TAG('K', 's', 'r', 'M'));
    if (!b->Metadata) {
      ksr_free_block(b);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memcpy(b->Metadata, metadata, metadata_size);
    b->MetadataSize = metadata_size;
  }

  KSR_PERSISTED_BLOCK *old = nullptr;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  old = ksr_find_locked(id);
  if (old)
    ksr_unlink_locked(old);
  ksr_insert_locked(b);
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();

  if (old)
    ksr_free_block(old);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KsrPersistMemory(const GUID *id, PVOID memory_runs,
                                ULONG run_count, PULONG64 handle_out)
{
  if (!id || (run_count && !memory_runs))
    return STATUS_INVALID_PARAMETER;

  SIZE_T data_size = (SIZE_T)run_count * sizeof(KSR_MEMORY_RUN);
  KSR_PERSISTED_BLOCK *b = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*b),
                                           KI_TAG('K', 's', 'r', 'B'));
  if (!b)
    return STATUS_INSUFFICIENT_RESOURCES;

  memset(b, 0, sizeof(*b));
  b->Id = *id;
  b->HandleId = ksr_alloc_handle_id();
  b->BlockType = KSR_BLOCK_TYPE_CONVENTIONAL;

  if (data_size) {
    b->Data = ExAllocatePool2(POOL_FLAG_NON_PAGED, data_size,
                              KI_TAG('K', 's', 'r', 'D'));
    if (!b->Data) {
      ksr_free_block(b);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memcpy(b->Data, memory_runs, data_size);
    b->DataSize = data_size;
  }

  ULONG64 hid = b->HandleId;
  KSR_PERSISTED_BLOCK *old = nullptr;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  old = ksr_find_locked(id);
  if (old)
    ksr_unlink_locked(old);
  ksr_insert_locked(b);
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();

  if (old)
    ksr_free_block(old);
  if (handle_out)
    *handle_out = hid;

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KsrPersistMetadata(const GUID *id, PVOID metadata,
                                  SIZE_T metadata_size, PULONG64 handle_out)
{
  if (!id || (metadata_size && !metadata))
    return STATUS_INVALID_PARAMETER;

  PVOID copy = nullptr;
  if (metadata_size) {
    copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, metadata_size,
                           KI_TAG('K', 's', 'r', 'M'));
    if (!copy)
      return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(copy, metadata, metadata_size);
  }

  KSR_PERSISTED_BLOCK *fresh = nullptr;
  PVOID old_meta = nullptr;
  ULONG64 hid = 0;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  KSR_PERSISTED_BLOCK *b = ksr_find_locked(id);
  if (b) {
    old_meta = b->Metadata;
    b->Metadata = copy;
    b->MetadataSize = metadata_size;
    hid = b->HandleId;
    ExfReleasePushLockExclusive(&g_ksr_lock);
    KeLeaveCriticalRegion();

    if (old_meta)
      ExFreePool(old_meta);
    if (handle_out)
      *handle_out = hid;
    return STATUS_SUCCESS;
  }
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();

  fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fresh),
                          KI_TAG('K', 's', 'r', 'B'));
  if (!fresh) {
    if (copy)
      ExFreePool(copy);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memset(fresh, 0, sizeof(*fresh));
  fresh->Id = *id;
  fresh->HandleId = ksr_alloc_handle_id();
  fresh->Metadata = copy;
  fresh->MetadataSize = metadata_size;
  fresh->BlockType = KSR_BLOCK_TYPE_METADATA;
  hid = fresh->HandleId;

  KSR_PERSISTED_BLOCK *old = nullptr;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  old = ksr_find_locked(id);
  if (old) {
    old_meta = old->Metadata;
    old->Metadata = copy;
    old->MetadataSize = metadata_size;
    hid = old->HandleId;
    fresh->Metadata = nullptr;
  }
  else {
    ksr_insert_locked(fresh);
    fresh = nullptr;
  }
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();

  if (old_meta)
    ExFreePool(old_meta);
  if (fresh)
    ksr_free_block(fresh);
  if (handle_out)
    *handle_out = hid;

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KsrGetMemoryBlockType(PVOID block, PULONG block_type_out)
{
  if (!block || !block_type_out)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = STATUS_OBJECT_NAME_NOT_FOUND;
  ULONG type = 0;

  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_ksr_lock);
  KSR_PERSISTED_BLOCK *b = ksr_find_by_handle_locked((ULONG64)(ULONG_PTR)block);
  if (!b)
    b = ksr_find_locked((const GUID *)block);
  if (b) {
    type = b->BlockType;
    status = STATUS_SUCCESS;
  }
  ExfReleasePushLockShared(&g_ksr_lock);
  KeLeaveCriticalRegion();

  if (NT_SUCCESS(status))
    *block_type_out = type;

  return status;
}

NTSTATUS NTAPI KsrPersistMemoryPartition(const GUID *id,
                                         PVOID partition_object)
{
  if (!id || !partition_object)
    return STATUS_INVALID_PARAMETER;

  KSR_PERSISTED_BLOCK *b = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*b),
                                           KI_TAG('K', 's', 'r', 'B'));
  if (!b)
    return STATUS_INSUFFICIENT_RESOURCES;

  memset(b, 0, sizeof(*b));
  b->Id = *id;
  b->HandleId = ksr_alloc_handle_id();
  b->BlockType = KSR_BLOCK_TYPE_PARTITION;
  ObReferenceObject(partition_object);
  b->PartitionObject = partition_object;

  KSR_PERSISTED_BLOCK *old = nullptr;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  old = ksr_find_locked(id);
  if (old)
    ksr_unlink_locked(old);
  ksr_insert_locked(b);
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();

  if (old)
    ksr_free_block(old);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KsrQueryPersistedMemoryPartition(const GUID *id,
                                                PVOID *partition_out)
{
  if (!id || !partition_out)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = STATUS_OBJECT_NAME_NOT_FOUND;
  PVOID part = nullptr;

  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_ksr_lock);
  KSR_PERSISTED_BLOCK *b = ksr_find_locked(id);
  if (b && b->PartitionObject) {
    part = b->PartitionObject;
    ObReferenceObject(part);
    status = STATUS_SUCCESS;
  }
  ExfReleasePushLockShared(&g_ksr_lock);
  KeLeaveCriticalRegion();

  if (NT_SUCCESS(status))
    *partition_out = part;
  else
    *partition_out = nullptr;

  return status;
}

NTSTATUS NTAPI KsrUnpersistMemoryPartition(const GUID *id)
{
  if (!id)
    return STATUS_INVALID_PARAMETER;

  KSR_PERSISTED_BLOCK *removed = nullptr;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  KSR_PERSISTED_BLOCK *b = ksr_find_locked(id);
  if (b && b->PartitionObject) {
    ksr_unlink_locked(b);
    removed = b;
  }
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();

  if (!removed)
    return STATUS_OBJECT_NAME_NOT_FOUND;

  ksr_free_block(removed);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KsrClaimPersistedMemory(const GUID *id, PVOID *data_out,
                                       PSIZE_T size_out, ULONG flags,
                                       PVOID context, PVOID out_extra)
{
  (void)flags;
  (void)context;
  (void)out_extra;

  if (!id)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = STATUS_OBJECT_NAME_NOT_FOUND;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  KSR_PERSISTED_BLOCK *b = ksr_find_locked(id);
  if (b) {
    b->Claimed = TRUE;
    if (data_out)
      *data_out = b->Data;
    if (size_out)
      *size_out = b->DataSize;
    status = STATUS_SUCCESS;
  }
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();

  return status;
}

NTSTATUS NTAPI KsrFreePersistedMemory(const GUID *id)
{
  if (!id)
    return STATUS_INVALID_PARAMETER;

  KSR_PERSISTED_BLOCK *removed = nullptr;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  KSR_PERSISTED_BLOCK *b = ksr_find_locked(id);
  if (b) {
    ksr_unlink_locked(b);
    removed = b;
  }
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();

  if (!removed)
    return STATUS_OBJECT_NAME_NOT_FOUND;

  ksr_free_block(removed);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KsrFreePersistedMemoryBlock(const GUID *id, PVOID block,
                                           BOOLEAN free_all)
{
  (void)free_all;
  if (id)
    return KsrFreePersistedMemory(id);
  if (!block)
    return STATUS_INVALID_PARAMETER;

  KSR_PERSISTED_BLOCK *removed = nullptr;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  KSR_PERSISTED_BLOCK *b = ksr_find_by_handle_locked((ULONG64)(ULONG_PTR)block);
  if (b) {
    ksr_unlink_locked(b);
    removed = b;
  }
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();

  if (!removed)
    return STATUS_OBJECT_NAME_NOT_FOUND;

  ksr_free_block(removed);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KsrQueryMetadata(const GUID *id, PVOID buffer,
                                SIZE_T buffer_size, PSIZE_T required_size,
                                ULONG flags)
{
  (void)flags;
  if (!id)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = STATUS_OBJECT_NAME_NOT_FOUND;
  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_ksr_lock);
  KSR_PERSISTED_BLOCK *b = ksr_find_locked(id);
  if (b) {
    if (required_size)
      *required_size = b->MetadataSize;
    if (b->MetadataSize && (!buffer || buffer_size < b->MetadataSize)) {
      status = STATUS_BUFFER_TOO_SMALL;
    }
    else {
      if (b->MetadataSize && buffer)
        memcpy(buffer, b->Metadata, b->MetadataSize);
      status = STATUS_SUCCESS;
    }
  }
  ExfReleasePushLockShared(&g_ksr_lock);
  KeLeaveCriticalRegion();

  return status;
}

NTSTATUS NTAPI KsrEnumeratePersistedMemory(const GUID *id, PVOID callback,
                                           PVOID context)
{
  if (!callback)
    return STATUS_INVALID_PARAMETER;

  PKSR_ENUM_CALLBACK fn = (PKSR_ENUM_CALLBACK)callback;
  KSR_ENUM_ENTRY stack_entries[16];
  KSR_ENUM_ENTRY *entries = stack_entries;
  ULONG capacity = 16;
  ULONG count = 0;

  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_ksr_lock);

  if (id) {
    KSR_PERSISTED_BLOCK *b = ksr_find_locked(id);
    if (b) {
      entries[0].Id = b->Id;
      entries[0].Data = b->Data;
      entries[0].DataSize = b->DataSize;
      count = 1;
    }
  }
  else {
    ULONG total = g_ksr_block_count;
    if (total > capacity) {
      entries = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                (SIZE_T)total * sizeof(KSR_ENUM_ENTRY),
                                KI_TAG('K', 's', 'r', 'E'));
      if (!entries) {
        ExfReleasePushLockShared(&g_ksr_lock);
        KeLeaveCriticalRegion();
        return STATUS_INSUFFICIENT_RESOURCES;
      }
      capacity = total;
    }
    for (ULONG i = 0; i < KSR_HASH_BUCKETS && count < capacity; i++) {
      for (KSR_PERSISTED_BLOCK *b = g_ksr_buckets[i];
           b && count < capacity; b = b->HashNext) {
        entries[count].Id = b->Id;
        entries[count].Data = b->Data;
        entries[count].DataSize = b->DataSize;
        count++;
      }
    }
  }

  ExfReleasePushLockShared(&g_ksr_lock);
  KeLeaveCriticalRegion();

  NTSTATUS status = STATUS_SUCCESS;
  for (ULONG i = 0; i < count; i++) {
    status = fn(&entries[i].Id, entries[i].Data, entries[i].DataSize, context);
    if (!NT_SUCCESS(status))
      break;
  }

  if (entries != stack_entries)
    ExFreePool(entries);

  return status;
}

void NTAPI PsGetProcessParameterOverrides(PVOID query, PVOID *overrides_out)
{
  (void)query;
  if (overrides_out)
    *overrides_out = nullptr;
}

void NTAPI PsDestroyProcessParameterOverrides(PVOID overrides)
{
  if (overrides)
    ExFreePool(overrides);
}

NTSTATUS NTAPI TraceInitSystem(void)
{
  if (!g_trace_initialized)
    g_trace_initialized = TRUE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI QueryUpdateFileEaAllowedExt(PULONG allowed_out)
{
  if (!allowed_out)
    return STATUS_INVALID_PARAMETER;
  *allowed_out = 1;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExpInitializeRunLevel0(PVOID state)
{
  g_run_level_state = 1;
  if (state)
    *(PULONG)state = g_run_level_state;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExpInitializeStateSeparationPhase0(BOOLEAN enabled,
                                                  BOOLEAN strict)
{
  (void)strict;
  g_state_sep_enabled = enabled;
  g_state_sep_phase = enabled ? 1u : 0u;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExpInitializeStateSeparationPhase1(BOOLEAN enabled)
{
  if (enabled)
    g_state_sep_enabled = TRUE;
  if (g_state_sep_enabled)
    g_state_sep_phase = 2u;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExpInitializeStateSeparationPhase2(BOOLEAN enabled, PVOID path1,
                                                  PVOID path2)
{
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_ksr_lock);
  if (enabled)
    g_state_sep_enabled = TRUE;
  g_state_sep_paths[0] = path1;
  g_state_sep_paths[1] = path2;
  if (g_state_sep_enabled && g_state_sep_phase < 3u)
    g_state_sep_phase = 3u;
  ExfReleasePushLockExclusive(&g_ksr_lock);
  KeLeaveCriticalRegion();
  return STATUS_SUCCESS;
}
