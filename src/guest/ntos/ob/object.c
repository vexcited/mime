/* object manager: object types, reference counting, handles and the object namespace. */
#include "../ntos.h"
#include <mime/ntrtlsec.h>

POBJECT_TYPE ObTypeType;
POBJECT_TYPE ObDirectoryType;
POBJECT_TYPE ObSymbolicLinkType;
POBJECT_DIRECTORY ObRootDirectory;

/* a type as windows has it: its index and what NtQueryObject tells of it beside its counts. */
typedef struct OB_TYPE_REFERENCE {
    PCWSTR Name;
    UCHAR Index;
    ULONG InvalidAttributes;
    GENERIC_MAPPING GenericMapping;
    ULONG ValidAccessMask;
    BOOLEAN SecurityRequired, MaintainHandleCount;
    ULONG PoolType, DefaultPagedPoolCharge, DefaultNonPagedPoolCharge;
} OB_TYPE_REFERENCE;

#include "obtypes.inc"

#define OB_TYPE_FIRST_INDEX 2
#define OB_TYPE_SLOTS 96

/* by index, less the two windows keeps: a type windows has sits where windows has it, the others come after them. */
static POBJECT_TYPE g_types[OB_TYPE_SLOTS];
static ULONG g_type_extra = RTL_NUMBER_OF(ObpTypeReference);
static KSPIN_LOCK g_namespace_lock;
static UCHAR g_ob_header_cookie = 0x5Au;
static POBJECT_TYPE *g_win_type_table;

void ObAdoptWinTypeTable(POBJECT_TYPE *table, PUCHAR cookie_slot)
{
  if (cookie_slot)
    *cookie_slot = g_ob_header_cookie;
  if (!table)
    return;
  g_win_type_table = table;
  for (ULONG i = 0; i < OB_TYPE_SLOTS; i++) {
    if (g_types[i])
      g_win_type_table[g_types[i]->TypeIndex] = g_types[i];
  }
}

static const OB_TYPE_REFERENCE *type_reference(PCWSTR name)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(ObpTypeReference); i++)
        if (!wcscmp(ObpTypeReference[i].Name, name))
            return &ObpTypeReference[i];
    return nullptr;
}

static GENERIC_MAPPING mapping_of(PCWSTR name, ACCESS_MASK all);

POBJECT_TYPE ObCreateObjectType(PCWSTR name, const OBJECT_TYPE_INITIALIZER *init)
{
  POBJECT_TYPE type = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(OBJECT_TYPE),
                                      KI_TAG('O', 'b', 'T', 'y'));
  if (!type)
    return nullptr;
  InitializeListHead(&type->TypeList);
  InitializeListHead(&type->CallbackList);
  size_t len = wcslen(name);
  if (len >= RTL_NUMBER_OF(type->NameBuffer))
    len = RTL_NUMBER_OF(type->NameBuffer) - 1;
  memcpy(type->NameBuffer, name, len * sizeof(WCHAR));
  type->NameBuffer[len] = 0;
  RtlInitUnicodeString(&type->Name, type->NameBuffer);
  type->Init = *init;
  const OB_TYPE_REFERENCE *reference = type_reference(type->NameBuffer);
  if (reference && g_types[reference->Index - OB_TYPE_FIRST_INDEX])
    reference = nullptr;
  type->Index = reference ? (ULONG)reference->Index - OB_TYPE_FIRST_INDEX
                          : g_type_extra++;
  type->TypeIndex = (UCHAR)(reference ? reference->Index
                                      : (type->Index + OB_TYPE_FIRST_INDEX));

  type->TypeInfo.Length = sizeof(WINDOWS_OBJECT_TYPE_INITIALIZER);
  if (!_wcsicmp(type->NameBuffer, L"Process") ||
      !_wcsicmp(type->NameBuffer, L"Thread") ||
      !_wcsicmp(type->NameBuffer, L"Desktop")) {
    type->TypeInfo.ObjectTypeFlags |= 0x40u;
  }
  /* the rights object callbacks cannot take, as PspInitPhase0 sets them. */
  if (!_wcsicmp(type->NameBuffer, L"Process"))
    type->TypeInfo.RetainAccess = 0x101000u;
  else if (!_wcsicmp(type->NameBuffer, L"Thread"))
    type->TypeInfo.RetainAccess = 0x101800u;
  GENERIC_MAPPING gm = mapping_of(type->NameBuffer, init->ValidAccessMask);
  type->TypeInfo.GenericMapping[0] = gm.GenericRead;
  type->TypeInfo.GenericMapping[1] = gm.GenericWrite;
  type->TypeInfo.GenericMapping[2] = gm.GenericExecute;
  type->TypeInfo.GenericMapping[3] = gm.GenericAll;
  type->TypeInfo.ValidAccessMask = init->ValidAccessMask;
  type->TypeInfo.PoolType = init->PoolType;
  type->TypeInfo.DefaultNonPagedPoolCharge = init->DefaultObjectSize;

  UCHAR tag[4] = {' ', ' ', ' ', ' '};
  for (ULONG i = 0; i < 4u && i < len; i++)
    tag[i] = (UCHAR)type->NameBuffer[i];
  type->Key = (ULONG)tag[0] | ((ULONG)tag[1] << 8) | ((ULONG)tag[2] << 16) |
              ((ULONG)tag[3] << 24);

  if (type->Index < OB_TYPE_SLOTS)
    g_types[type->Index] = type;
  if (g_win_type_table)
    g_win_type_table[type->TypeIndex] = type;
  ExpNoteObjectType(type);
  return type;
}

/* NtQueryObject's type information, in Windows' layout. */
typedef struct OB_TYPE_INFORMATION {
    UNICODE_STRING TypeName;
    ULONG TotalNumberOfObjects, TotalNumberOfHandles;
    ULONG TotalPagedPoolUsage, TotalNonPagedPoolUsage, TotalNamePoolUsage, TotalHandleTableUsage;
    ULONG HighWaterNumberOfObjects, HighWaterNumberOfHandles;
    ULONG HighWaterPagedPoolUsage, HighWaterNonPagedPoolUsage, HighWaterNamePoolUsage, HighWaterHandleTableUsage;
    ULONG InvalidAttributes;
    GENERIC_MAPPING GenericMapping;
    ULONG ValidAccessMask;
    BOOLEAN SecurityRequired, MaintainHandleCount;
    UCHAR TypeIndex;
    CHAR ReservedByte;
    ULONG PoolType;
    ULONG DefaultPagedPoolCharge, DefaultNonPagedPoolCharge;
} OB_TYPE_INFORMATION;
MIME_STATIC_ASSERT(sizeof(OB_TYPE_INFORMATION) == 0x68, "OB_TYPE_INFORMATION");

/* generic mappings of the types programs open most. other types map only GENERIC_ALL. */
static GENERIC_MAPPING mapping_of(PCWSTR name, ACCESS_MASK all)
{
    static const struct {
        PCWSTR name;
        GENERIC_MAPPING mapping;
    } known[] = {
        {L"File", {0x120089, 0x120116, 0x1200A0, 0x1F01FF}},
        {L"Event", {0x20001, 0x20002, 0x120000, 0x1F0003}},
        {L"Mutant", {0x20001, 0x20000, 0x120000, 0x1F0001}},
        {L"Semaphore", {0x20001, 0x20002, 0x120000, 0x1F0003}},
        {L"Timer", {0x20001, 0x20002, 0x120000, 0x1F0003}},
        {L"IoCompletion", {0x20001, 0x20002, 0x120000, 0x1F0003}},
        {L"Section", {0x20001, 0x20002, 0x20000, 0xF001F}},
        {L"Process", {0x20410, 0x20BEA, 0x121001, 0x1FFFFF}},
        {L"Thread", {0x20048, 0x20437, 0x121A00, 0x1FFFFF}},
        {L"Key", {0x20019, 0x20006, 0x20019, 0xF003F}},
        {L"Token", {0x20008, 0x200E0, 0x20000, 0xF01FF}},
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(known); i++) {
        if (!_wcsicmp(known[i].name, name))
            return known[i].mapping;
    }
    return (GENERIC_MAPPING){0, 0, 0, all};
}

ACCESS_MASK ObMapGenericAccess(POBJECT_TYPE type, ACCESS_MASK mask)
{
    GENERIC_MAPPING mapping = mapping_of(type->Name.Buffer, type->Init.ValidAccessMask);
    RtlMapGenericMask(&mask, &mapping);
    return mask;
}

/* the name as the block carries it: its characters and their nul, padded to eight bytes. */
static ULONG type_name_room(USHORT name_bytes)
{
    return (name_bytes + sizeof(WCHAR) + 7) & ~7u;
}

/*
 * the information of a type, its name after it. a type windows has tells what windows tells of it, whether this
 * kernel made it or not; the counts are this kernel's. out will be copied to user_base in the caller, so the name
 * pointer is relative to that. the bytes after the nul are left to the caller.
 */
static ULONG build_type_information(POBJECT_TYPE type, const OB_TYPE_REFERENCE *reference, PUCHAR out, PUCHAR user_base)
{
    OB_TYPE_INFORMATION *info = (OB_TYPE_INFORMATION *)out;
    PCWSTR name = reference ? reference->Name : type->Name.Buffer;
    USHORT bytes = (USHORT)(wcslen(name) * sizeof(WCHAR));
    memset(out, 0, sizeof(*info) + type_name_room(bytes));
    memcpy(out + sizeof(*info), name, bytes);
    info->TypeName.Length = bytes;
    info->TypeName.MaximumLength = (USHORT)(bytes + sizeof(WCHAR));
    info->TypeName.Buffer = (PWSTR)(user_base + sizeof(*info));
    if (type) {
      info->TotalNumberOfObjects = (ULONG)type->TotalObjects;
      info->TotalNumberOfHandles = (ULONG)type->TotalHandles;
      info->HighWaterNumberOfObjects = (ULONG)type->HighWaterObjects;
      info->HighWaterNumberOfHandles = (ULONG)type->HighWaterHandles;
    }
    if (reference) {
        info->InvalidAttributes = reference->InvalidAttributes;
        info->GenericMapping = reference->GenericMapping;
        info->ValidAccessMask = reference->ValidAccessMask;
        info->SecurityRequired = reference->SecurityRequired;
        info->MaintainHandleCount = reference->MaintainHandleCount;
        info->TypeIndex = reference->Index;
        info->PoolType = reference->PoolType;
        info->DefaultPagedPoolCharge = reference->DefaultPagedPoolCharge;
        info->DefaultNonPagedPoolCharge = reference->DefaultNonPagedPoolCharge;
    } else {
        info->GenericMapping = mapping_of(name, type->Init.ValidAccessMask);
        info->ValidAccessMask = type->Init.ValidAccessMask;
        info->SecurityRequired = TRUE;
        info->TypeIndex = (UCHAR)(type->Index + OB_TYPE_FIRST_INDEX);
        info->PoolType = 0x200;
        info->DefaultNonPagedPoolCharge = type->Init.DefaultObjectSize;
    }
    return (ULONG)sizeof(*info) + bytes + sizeof(WCHAR);
}

/*
 * ObjectTypeInformation: the block and the name with its nul, in a room rounded up to
 * eight bytes that the returned length always tells; the bytes of the rounding are not written.
 */
NTSTATUS ObQueryTypeInformation(POBJECT_TYPE type, PVOID info, ULONG length, PULONG returned)
{
    UCHAR answer[sizeof(OB_TYPE_INFORMATION) + sizeof(type->NameBuffer) + 8];
    const OB_TYPE_REFERENCE *reference = type->Index < RTL_NUMBER_OF(ObpTypeReference) ? &ObpTypeReference[type->Index] : nullptr;
    ULONG written = build_type_information(type, reference, answer, info), need = (written + 7) & ~7u;
    if (returned)
        KiCopyToUser(returned, &need, sizeof(need));
    if (length < need)
        return STATUS_INFO_LENGTH_MISMATCH;
    /* the four bytes that pad the lengths of the name are not written either. */
    NTSTATUS status = KiCopyToUser(info, answer, 2 * sizeof(USHORT));
    return NT_SUCCESS(status) ? KiCopyToUser((PUCHAR)info + 8, answer + 8, written - 8) : status;
}

/*
 * ObjectTypesInformation: the count, then each type's information, each aligned to eight bytes. less than the count's room is told eight bytes, and a room too short still gets the count and the types
 * that fit whole.
 */
NTSTATUS ObQueryAllTypesInformation(PVOID info, ULONG length, PULONG returned)
{
  ULONG need = 8;
  ULONG count = 0;

  if (length < sizeof(ULONG)) {
    if (returned)
      KiCopyToUser(returned, &need, sizeof(need));
    return STATUS_INFO_LENGTH_MISMATCH;
  }
    PUCHAR answer = ExAllocatePool2(POOL_FLAG_NON_PAGED, 8 + OB_TYPE_SLOTS * (sizeof(OB_TYPE_INFORMATION) + 0x48),
                                    KI_TAG('O', 'b', 'Q', 't'));
    if (!answer)
        return STATUS_INSUFFICIENT_RESOURCES;
    ULONG fit = sizeof(ULONG);
    for (ULONG i = 0; i < OB_TYPE_SLOTS; i++) {
        const OB_TYPE_REFERENCE *reference = i < RTL_NUMBER_OF(ObpTypeReference) ? &ObpTypeReference[i] : nullptr;
        if (!reference && !g_types[i])
            continue;
        ULONG written = build_type_information(g_types[i], reference, answer + need, (PUCHAR)info + need);
        if (need + written <= length)
            fit = need + written;
        need += (written + 7) & ~7u;
        count++;
    }
    *(PULONG)answer = count;
    *(PULONG)(answer + sizeof(ULONG)) = 0;
    /* the type of types counts every type. */
    if (g_types[0]) {
        OB_TYPE_INFORMATION *first = (OB_TYPE_INFORMATION *)(answer + 8);
        first->TotalNumberOfObjects = first->HighWaterNumberOfObjects = count;
    }
    if (returned)
        KiCopyToUser(returned, &need, sizeof(need));
    NTSTATUS status = KiCopyToUser(info, answer, length < need ? fit : need);
    if (NT_SUCCESS(status) && length < need)
        status = STATUS_INFO_LENGTH_MISMATCH;
    ExFreePool(answer);
    return status;
}

POBJECT_TYPE ObGetObjectType(PVOID object)
{
    return OBJECT_TO_HEADER(object)->Type;
}

NTSTATUS ObCreateObject(POBJECT_TYPE type, POBJECT_ATTRIBUTES attributes, KPROCESSOR_MODE mode, ULONG body_size,
                        PVOID *object)
{
    OBJECT_HEADER *h = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(OBJECT_HEADER) + body_size, KI_TAG('O', 'b', 'j', ' '));
    if (!h)
        return STATUS_INSUFFICIENT_RESOURCES;
    PVOID body = HEADER_TO_OBJECT(h);
    h->Type = type;
    h->Directory = nullptr;
    h->Name = (UNICODE_STRING){};
    h->Flags = OB_FLAG_SD_PENDING;
    h->Pad = 0;
    h->Pad2 = 0;
    h->PointerCount = 1;
    h->HandleCount = 0;
    h->Lock = 0;
    h->TypeIndex = (UCHAR)(type->TypeIndex ^ g_ob_header_cookie ^
                           (UCHAR)(((ULONG_PTR)body - 0x30u) >> 8));
    h->TraceFlags = 0;
    h->InfoMask = 0;
    h->WinFlags = 0;
    h->Spare = 0;
    h->QuotaBlockCharged = nullptr;
    /* no descriptor yet: one that is never assigned must not be read out of what the pool held before. */
    h->Reserved = 0;
    if (attributes) {
      if (attributes->Attributes & OBJ_PERMANENT) {
        h->Flags |= OB_FLAG_PERMANENT;
        h->WinFlags |= 0x10u;
      }
      if (attributes->Attributes & OBJ_KERNEL_HANDLE) {
        h->Flags |= OB_FLAG_KERNEL;
        h->WinFlags |= 0x02u;
      }
      if (attributes->Attributes & OBJ_EXCLUSIVE) {
        h->Flags |= OB_FLAG_EXCLUSIVE;
        h->WinFlags |= 0x08u;
      }
    }
    LONG objs = __atomic_add_fetch(&type->TotalObjects, 1, __ATOMIC_RELAXED);
    LONG peak = __atomic_load_n(&type->HighWaterObjects, __ATOMIC_RELAXED);
    while (objs > peak && !__atomic_compare_exchange_n(
                              &type->HighWaterObjects, &peak, objs, TRUE,
                              __ATOMIC_RELAXED, __ATOMIC_RELAXED))
      ;
    *object = body;
    return STATUS_SUCCESS;
}

LONG_PTR FASTCALL ObfReferenceObject(PVOID object)
{
    return __atomic_add_fetch(&OBJECT_TO_HEADER(object)->PointerCount, 1, __ATOMIC_RELAXED);
}

/* a reference to an object that may already be on its way out, as an entry of a list kept until deletion. */
BOOLEAN ObReferenceObjectSafe(PVOID object)
{
    OBJECT_HEADER *h = OBJECT_TO_HEADER(object);
    LONG_PTR count = __atomic_load_n(&h->PointerCount, __ATOMIC_RELAXED);
    while (count > 0)
        if (__atomic_compare_exchange_n(&h->PointerCount, &count, count + 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            return TRUE;
    return FALSE;
}

static void remove_from_directory(OBJECT_HEADER *h);

static void delete_object(OBJECT_HEADER *h)
{
#ifdef __x86_64__
    ULONG64 took = KiForeignEnter(nullptr, nullptr);
#endif
    PVOID body = HEADER_TO_OBJECT(h);
    if (h->Directory)
        remove_from_directory(h);
    if (h->Type->Init.DeleteProcedure)
        h->Type->Init.DeleteProcedure(body);
    if (h->Name.Buffer)
        ExFreePool(h->Name.Buffer);
    ObpFreeSecurity(h);
    __atomic_sub_fetch(&h->Type->TotalObjects, 1, __ATOMIC_RELAXED);
    ExFreePool(h);
#ifdef __x86_64__
    KiForeignLeave(took);
#endif
}

LONG_PTR FASTCALL ObfDereferenceObject(PVOID object)
{
    OBJECT_HEADER *h = OBJECT_TO_HEADER(object);
    LONG_PTR count = __atomic_sub_fetch(&h->PointerCount, 1, __ATOMIC_ACQ_REL);
    if (count == 0)
        delete_object(h);
    else if (count < 0)
        KeBugCheckEx(0x00000018, 0, (ULONG_PTR)object, (ULONG_PTR)count, 0); /* REFERENCE_BY_POINTER. */
    return count;
}

BOOLEAN ObDereferenceObjectFast(PVOID object)
{
    OBJECT_HEADER *h = OBJECT_TO_HEADER(object);
    LONG_PTR count = __atomic_load_n(&h->PointerCount, __ATOMIC_RELAXED);
    while (count > 1)
        if (__atomic_compare_exchange_n(&h->PointerCount, &count, count - 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            return TRUE;
    return FALSE;
}

typedef struct _WORK_QUEUE_ITEM {
  LIST_ENTRY List;
  void(NTAPI *WorkerRoutine)(PVOID parameter);
  PVOID Parameter;
} WORK_QUEUE_ITEM;

NTKERNELAPI void NTAPI ExQueueWorkItem(WORK_QUEUE_ITEM *item, ULONG type);
BOOLEAN ExpWorkersStarted(void);

/* the objects a worker has to delete, linked through HandleCount. */
static OBJECT_HEADER *g_deferred;

static void NTAPI delete_deferred(PVOID context)
{
  (void)context;
  OBJECT_HEADER *h =
    __atomic_exchange_n(&g_deferred, nullptr, __ATOMIC_ACQUIRE);
  while (h) {
    OBJECT_HEADER *next = (OBJECT_HEADER *)h->HandleCount;
    h->HandleCount = 0;
    delete_object(h);
    h = next;
  }
}

static WORK_QUEUE_ITEM g_deferred_item = {.WorkerRoutine = delete_deferred};
static KDPC g_deferred_dpc;

static void NTAPI queue_deferred(PRKDPC dpc, PVOID context, PVOID arg1,
                                 PVOID arg2)
{
  (void)dpc, (void)context, (void)arg1, (void)arg2;
  ExQueueWorkItem(&g_deferred_item, 0 /* CriticalWorkQueue */);
}

static void defer_delete(OBJECT_HEADER *h)
{
  OBJECT_HEADER *head = __atomic_load_n(&g_deferred, __ATOMIC_RELAXED);
  do {
    h->HandleCount = (LONG_PTR)head;
  } while (!__atomic_compare_exchange_n(&g_deferred, &head, h, TRUE,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED));
  /* whoever finds the list empty wakes the worker for all of it. */
  if (head)
    return;
  if (KiCurrentIrql() > DISPATCH_LEVEL)
    KeInsertQueueDpc(&g_deferred_dpc, nullptr, nullptr);
  else
    ExQueueWorkItem(&g_deferred_item, 0 /* CriticalWorkQueue */);
}

void NTAPI ObDereferenceObjectDeferDelete(PVOID object)
{
  OBJECT_HEADER *h = OBJECT_TO_HEADER(object);
  LONG_PTR count = __atomic_sub_fetch(&h->PointerCount, 1, __ATOMIC_ACQ_REL);
  if (count > 0)
    return;
  /* REFERENCE_BY_POINTER. */
  if (count < 0)
    KeBugCheckEx(0x18, 0, (ULONG_PTR)object, 4, (ULONG_PTR)count);
  if (h->HandleCount)
    KeBugCheckEx(0x18, (ULONG_PTR)h->Type, (ULONG_PTR)object, 3,
                 (ULONG_PTR)h->HandleCount);

  if (KiCurrentIrql() == PASSIVE_LEVEL && !ExpWorkersStarted())
    delete_object(h);
  else
    defer_delete(h);
}

NTSTATUS NTAPI ObReferenceObjectByPointer(PVOID object, ACCESS_MASK access, POBJECT_TYPE type, KPROCESSOR_MODE mode)
{
    if (type && OBJECT_TO_HEADER(object)->Type != type)
        return STATUS_OBJECT_TYPE_MISMATCH;
    ObfReferenceObject(object);
    return STATUS_SUCCESS;
}

PDISPATCHER_HEADER ObGetWaitObject(PVOID object)
{
    POBJECT_TYPE type = OBJECT_TO_HEADER(object)->Type;
    if (type->Init.WaitObject)
        return type->Init.WaitObject(object);
    if (type->Init.Waitable)
        return object;
    return nullptr;
}

/* ---------------------------------------------------------- directory */

static ULONG name_hash(PCUNICODE_STRING name)
{
    ULONG h = 0;
    for (USHORT i = 0; i < name->Length / sizeof(WCHAR); i++)
        h = h * 31 + towupper(name->Buffer[i]);
    return h % OB_DIRECTORY_BUCKETS;
}

static PVOID directory_lookup(POBJECT_DIRECTORY dir, PCUNICODE_STRING name)
{
    for (OBJECT_DIRECTORY_ENTRY *e = dir->Buckets[name_hash(name)]; e; e = e->Next) {
        OBJECT_HEADER *h = OBJECT_TO_HEADER(e->Object);
        if (RtlEqualUnicodeString(&h->Name, name, TRUE))
            return e->Object;
    }
    return nullptr;
}

BOOLEAN ObDirectoryHasName(POBJECT_DIRECTORY dir, PCUNICODE_STRING name)
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_namespace_lock);
    BOOLEAN found = directory_lookup(dir, name) != nullptr;
    KeReleaseSpinLock(&g_namespace_lock, irql);
    return found;
}

NTSTATUS ObInsertIntoDirectory(POBJECT_DIRECTORY dir, PVOID object, PCUNICODE_STRING name)
{
    OBJECT_HEADER *h = OBJECT_TO_HEADER(object);
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_namespace_lock);
    if (directory_lookup(dir, name)) {
        KeReleaseSpinLock(&g_namespace_lock, irql);
        return STATUS_OBJECT_NAME_COLLISION;
    }
    KeReleaseSpinLock(&g_namespace_lock, irql);

    OBJECT_DIRECTORY_ENTRY *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), KI_TAG('O', 'b', 'D', 'e'));
    PWSTR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, name->Length + sizeof(WCHAR), KI_TAG('O', 'b', 'N', 'm'));
    if (!e || !buf) {
        ExFreePool(e);
        ExFreePool(buf);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    memcpy(buf, name->Buffer, name->Length);
    buf[name->Length / sizeof(WCHAR)] = 0;
    h->Name.Buffer = buf;
    h->Name.Length = name->Length;
    h->Name.MaximumLength = (USHORT)(name->Length + sizeof(WCHAR));
    e->Object = object;
    irql = KeAcquireSpinLockRaiseToDpc(&g_namespace_lock);
    ULONG bucket = name_hash(name);
    e->Next = dir->Buckets[bucket];
    dir->Buckets[bucket] = e;
    h->Directory = dir;
    /* an object inserted without a descriptor was placed by the kernel, not created by a program. */
    if (h->Flags & OB_FLAG_SD_PENDING)
        h->Flags |= OB_FLAG_BOOT;
    KeReleaseSpinLock(&g_namespace_lock, irql);
    return STATUS_SUCCESS;
}

static void remove_from_directory(OBJECT_HEADER *h)
{
    POBJECT_DIRECTORY dir = h->Directory;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_namespace_lock);
    OBJECT_DIRECTORY_ENTRY **link = &dir->Buckets[name_hash(&h->Name)];
    PVOID body = HEADER_TO_OBJECT(h);
    while (*link) {
        if ((*link)->Object == body) {
            OBJECT_DIRECTORY_ENTRY *e = *link;
            *link = e->Next;
            KeReleaseSpinLock(&g_namespace_lock, irql);
            ExFreePool(e);
            h->Directory = nullptr;
            return;
        }
        link = &(*link)->Next;
    }
    KeReleaseSpinLock(&g_namespace_lock, irql);
    h->Directory = nullptr;
}

/*
 * ObpDeleteNameCheck: a named object that is not permanent leaves the namespace with its last handle, while references
 * may keep it alive, so the name is free for a new object.
 */
void ObpDeleteNameCheck(PVOID object)
{
    OBJECT_HEADER *h = OBJECT_TO_HEADER(object);
    if (h->Directory && !(h->Flags & OB_FLAG_PERMANENT) && !__atomic_load_n(&h->HandleCount, __ATOMIC_ACQUIRE))
        remove_from_directory(h);
}

/*
 * symbolic links are followed. when a component has a parse procedure, as devices do, the rest of the
 * path is handed to it, which is how file opens reach file system drivers.
 */
/* the most names a lookup is sent on to, by links of the namespace and by links of the file systems together. */
#define OB_MAX_REPARSE 63

/*
 * a parse procedure answered STATUS_REPARSE: the complete name that it gives replaces the path, and the lookup begins again at
 * the root. the name is a block of the pool that is freed here.
 */
static NTSTATUS take_reparse(PUNICODE_STRING name, WCHAR *path, ULONG *length, ULONG attributes, ULONG *reparsed)
{
    NTSTATUS status = STATUS_REPARSE;
    ULONG n = name->Length / sizeof(WCHAR);
    if (attributes & OBJ_DONT_REPARSE_)
        status = STATUS_REPARSE_POINT_ENCOUNTERED;
    else if (++*reparsed > OB_MAX_REPARSE)
        status = STATUS_REPARSE_POINT_NOT_RESOLVED;
    else if (n >= 1024)
        status = STATUS_NAME_TOO_LONG;
    else {
        memcpy(path, name->Buffer, name->Length);
        path[n] = 0;
        *length = n;
    }
    ExFreePool(name->Buffer);
    name->Buffer = nullptr;
    return status;
}

static NTSTATUS lookup_name(PUNICODE_STRING name, HANDLE root, ULONG attributes, POBJECT_TYPE type, KPROCESSOR_MODE mode,
                            PVOID parse_context, PVOID *object, ULONG *reparsed)
{
    /* no name means an empty one: the root directory itself, or without a root a name nobody can parse. */
    UNICODE_STRING nothing = {};
    if (!name)
        name = &nothing;
    WCHAR *path = ExAllocatePool2(POOL_FLAG_PAGED, 1024 * sizeof(WCHAR), KI_TAG('O', 'b', 'P', 't'));
    if (!path)
        return STATUS_INSUFFICIENT_RESOURCES;
    ULONG len = 0;
    PVOID current = nullptr;

    PETHREAD thread = PsCurrentThread();
    if (thread)
        thread->ParseRootObject = nullptr;
    if (root) {
        ACCESS_MASK root_access;
        NTSTATUS status = ObReferenceHandle(root, nullptr, mode, &current, &root_access);
        if (!NT_SUCCESS(status)) {
            ExFreePool(path);
            return status;
        }
        /* parse procedures may rely on the root handle's access, as the registry does to create a key under it. */
        if (thread) {
            thread->ParseRootObject = current;
            thread->ParseRootAccess = root_access;
        }
        if (OBJECT_TO_HEADER(current)->Type != ObDirectoryType) {
            /* relative opens below a non directory object go straight to its parse procedure. */
            POBJECT_TYPE t = OBJECT_TO_HEADER(current)->Type;
            NTSTATUS st = STATUS_OBJECT_TYPE_MISMATCH;
            if (t->Init.ParseProcedure) {
                UNICODE_STRING complete = *name, remaining = *name;
                st = t->Init.ParseProcedure(current, type, attributes, &complete, &remaining, parse_context, object);
                if (st == STATUS_REPARSE) {
                    /* the name is a whole one, so the lookup is made again without the root. */
                    ULONG n = 0;
                    st = take_reparse(&complete, path, &n, attributes, reparsed);
                    if (st == STATUS_REPARSE) {
                        UNICODE_STRING again = {(USHORT)(n * 2), (USHORT)(n * 2), path};
                        ObDereferenceObject(current);
                        st = lookup_name(&again, nullptr, attributes, type, mode, parse_context, object, reparsed);
                        ExFreePool(path);
                        return st;
                    }
                }
            }
            ObDereferenceObject(current);
            ExFreePool(path);
            return st;
        }
        /* a name under a directory does not begin with a backslash. */
        if (name->Length >= sizeof(WCHAR) && name->Buffer[0] == '\\') {
            ObDereferenceObject(current);
            ExFreePool(path);
            return STATUS_OBJECT_PATH_SYNTAX_BAD;
        }
    } else {
        if (name->Length < sizeof(WCHAR) || name->Buffer[0] != '\\') {
            ExFreePool(path);
            return STATUS_OBJECT_PATH_SYNTAX_BAD;
        }
        current = ObRootDirectory;
        ObReferenceObject(current);
    }

    len = name->Length / sizeof(WCHAR);
    if (len >= 1024) {
        ObDereferenceObject(current);
        ExFreePool(path);
        return STATUS_NAME_TOO_LONG;
    }
    memcpy(path, name->Buffer, name->Length);
    path[len] = 0;
    ULONG pos = 0;
    NTSTATUS status = STATUS_SUCCESS;
    int bypass = -1;

    for (;;) {
        OBJECT_HEADER *ch = OBJECT_TO_HEADER(current);
        if (ch->Type != ObDirectoryType && ch->Type->Init.ParseProcedure && (pos < len || parse_context)) {
            /* the remaining path keeps its leading backslash. an empty one opens the object itself. */
            UNICODE_STRING complete = {(USHORT)(len * 2), (USHORT)(len * 2), path};
            UNICODE_STRING remaining = {(USHORT)((len - pos) * 2), (USHORT)((len - pos) * 2), path + pos};
            status = ch->Type->Init.ParseProcedure(current, type, attributes, &complete, &remaining, parse_context,
                                                   object);
            ObDereferenceObject(current);
            if (status == STATUS_REPARSE) {
                status = take_reparse(&complete, path, &len, attributes, reparsed);
                if (status == STATUS_REPARSE) {
                    pos = 0;
                    current = ObRootDirectory;
                    ObReferenceObject(current);
                    continue;
                }
            }
            break;
        }
        while (pos < len && path[pos] == '\\')
            pos++;
        if (pos >= len) {
            *object = current;
            status = (type && ch->Type != type) ? STATUS_OBJECT_TYPE_MISMATCH : STATUS_SUCCESS;
            if (!NT_SUCCESS(status))
                ObDereferenceObject(current);
            break;
        }
        if (ch->Type != ObDirectoryType) {
            status = STATUS_OBJECT_PATH_NOT_FOUND;
            ObDereferenceObject(current);
            break;
        }
        ULONG start = pos;
        while (pos < len && path[pos] != '\\')
            pos++;
        /* without the bypass traverse privilege, a program needs traverse access on each directory. */
        if (mode == UserMode) {
            if (bypass < 0)
                bypass = SeThreadBypassesTraverse();
            ACCESS_MASK passed;
            if (!bypass && !NT_SUCCESS(status = ObCheckOpenAccess(current, 0x2 /* DIRECTORY_TRAVERSE */, mode, &passed))) {
                ObDereferenceObject(current);
                break;
            }
        }
        UNICODE_STRING component = {(USHORT)((pos - start) * 2), (USHORT)((pos - start) * 2), path + start};
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_namespace_lock);
        PVOID next = directory_lookup((POBJECT_DIRECTORY)current, &component);
        if (next)
            ObReferenceObject(next);
        KeReleaseSpinLock(&g_namespace_lock, irql);
        if (!next) {
            status = pos >= len ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_OBJECT_PATH_NOT_FOUND;
            ObDereferenceObject(current);
            break;
        }
        ObDereferenceObject(current);
        current = next;

        OBJECT_HEADER *nh = OBJECT_TO_HEADER(next);
        if (nh->Type == ObSymbolicLinkType && !(pos >= len && (attributes & OBJ_OPENLINK))) {
            /* splice the target in front of the remaining path and restart at the root. */
            POBJECT_SYMBOLIC_LINK link = next;
            ULONG tlen = link->Target.Length / sizeof(WCHAR);
            ULONG rest = len - pos;
            /* the aliases of the dos devices are not links a program made, and do not count. */
            BOOLEAN alias = link->Target.Length == 9 * sizeof(WCHAR) && !memcmp(link->Target.Buffer, L"\\GLOBAL??", 9 * sizeof(WCHAR));
            if (tlen + rest >= 1024 || (!alias && ++*reparsed > OB_MAX_REPARSE)) {
                status = STATUS_NAME_TOO_LONG;
                ObDereferenceObject(current);
                break;
            }
            memmove(path + tlen, path + pos, rest * sizeof(WCHAR));
            memcpy(path, link->Target.Buffer, tlen * sizeof(WCHAR));
            len = tlen + rest;
            path[len] = 0;
            pos = 0;
            ObDereferenceObject(current);
            /* a target that is no name of the namespace, as the dos path of KnownDllPath, cannot be followed. */
            if (len && path[0] != '\\') {
                status = STATUS_OBJECT_NAME_INVALID;
                break;
            }
            current = ObRootDirectory;
            ObReferenceObject(current);
        }
    }
    ExFreePool(path);
    return status;
}

NTSTATUS ObLookupObjectName(PUNICODE_STRING name, HANDLE root, ULONG attributes, POBJECT_TYPE type,
                            KPROCESSOR_MODE mode, PVOID parse_context, PVOID *object)
{
    ULONG reparsed = 0;
    return lookup_name(name, root, attributes, type, mode, parse_context, object, &reparsed);
}

NTSTATUS NTAPI ObReferenceObjectByName(PUNICODE_STRING name, ULONG attributes, PVOID access_state,
                                       ACCESS_MASK access, POBJECT_TYPE type, KPROCESSOR_MODE mode,
                                       PVOID parse_context, PVOID *object)
{
    return ObLookupObjectName(name, nullptr, attributes, type, mode, parse_context, object);
}

/* creates or opens a directory chain such as L"\\Device". */
NTSTATUS ObCreateDirectory(PCWSTR path, POBJECT_DIRECTORY *out)
{
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, path);
    PVOID existing;
    if (NT_SUCCESS(ObLookupObjectName(&name, nullptr, 0, ObDirectoryType, KernelMode, nullptr, &existing))) {
        if (out)
            *out = existing;
        else
            ObDereferenceObject(existing);
        return STATUS_OBJECT_NAME_EXISTS;
    }
    const WCHAR *slash = wcsrchr(path, '\\');
    POBJECT_DIRECTORY parent = ObRootDirectory;
    BOOLEAN deref_parent = FALSE;
    if (slash != path) {
        WCHAR parent_path[256];
        size_t n = (size_t)(slash - path);
        if (n >= RTL_NUMBER_OF(parent_path))
            return STATUS_NAME_TOO_LONG;
        memcpy(parent_path, path, n * sizeof(WCHAR));
        parent_path[n] = 0;
        NTSTATUS status = ObCreateDirectory(parent_path, &parent);
        if (!NT_SUCCESS(status))
            return status;
        deref_parent = TRUE;
    }
    POBJECT_DIRECTORY dir;
    NTSTATUS status = ObCreateObject(ObDirectoryType, nullptr, KernelMode, sizeof(OBJECT_DIRECTORY), (PVOID *)&dir);
    if (NT_SUCCESS(status)) {
        memset(dir, 0, sizeof(*dir));
        UNICODE_STRING leaf;
        RtlInitUnicodeString(&leaf, slash + 1);
        OBJECT_TO_HEADER(dir)->Flags |= OB_FLAG_PERMANENT;
        status = ObInsertIntoDirectory(parent, dir, &leaf);
        if (NT_SUCCESS(status) && out) {
            ObReferenceObject(dir);
            *out = dir;
        }
    }
    if (deref_parent)
        ObDereferenceObject(parent);
    return status;
}

NTSTATUS ObCreateSymbolicLinkObject(PCUNICODE_STRING link, PCUNICODE_STRING target, BOOLEAN permanent)
{
    const WCHAR *buf = link->Buffer;
    ULONG len = link->Length / sizeof(WCHAR);
    ULONG slash = len;
    while (slash > 0 && buf[slash - 1] != '\\')
        slash--;
    if (slash == 0)
        return STATUS_OBJECT_PATH_SYNTAX_BAD;
    POBJECT_DIRECTORY parent = ObRootDirectory;
    BOOLEAN deref = FALSE;
    if (slash > 1) {
        UNICODE_STRING dir_name = {(USHORT)((slash - 1) * 2), (USHORT)((slash - 1) * 2), (PWSTR)buf};
        NTSTATUS status = ObLookupObjectName(&dir_name, nullptr, 0, ObDirectoryType, KernelMode, nullptr, (PVOID *)&parent);
        if (!NT_SUCCESS(status))
            return status;
        deref = TRUE;
    }
    POBJECT_SYMBOLIC_LINK sl;
    NTSTATUS status = ObCreateObject(ObSymbolicLinkType, nullptr, KernelMode, sizeof(OBJECT_SYMBOLIC_LINK), (PVOID *)&sl);
    if (NT_SUCCESS(status)) {
        sl->Target.Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, target->Length + sizeof(WCHAR), KI_TAG('O', 'b', 'S', 'l'));
        if (!sl->Target.Buffer) {
            ObDereferenceObject(sl);
            status = STATUS_INSUFFICIENT_RESOURCES;
        } else {
            memcpy(sl->Target.Buffer, target->Buffer, target->Length);
            sl->Target.Buffer[target->Length / sizeof(WCHAR)] = 0;
            sl->Target.Length = target->Length;
            sl->Target.MaximumLength = (USHORT)(target->Length + sizeof(WCHAR));
            KeQuerySystemTime(&sl->CreationTime);
            UNICODE_STRING leaf = {(USHORT)((len - slash) * 2), (USHORT)((len - slash) * 2), (PWSTR)buf + slash};
            if (permanent)
                OBJECT_TO_HEADER(sl)->Flags |= OB_FLAG_PERMANENT;
            status = ObInsertIntoDirectory(parent, sl, &leaf);
            if (!NT_SUCCESS(status))
                ObDereferenceObject(sl);
        }
    }
    if (deref)
        ObDereferenceObject(parent);
    return status;
}

NTSTATUS ObCreateSymbolicLink(PCWSTR link, PCWSTR target)
{
    UNICODE_STRING l, t;
    RtlInitUnicodeString(&l, link);
    RtlInitUnicodeString(&t, target);
    return ObCreateSymbolicLinkObject(&l, &t, TRUE);
}

NTSTATUS NTAPI IoCreateSymbolicLink(PUNICODE_STRING link, PUNICODE_STRING target)
{
    return ObCreateSymbolicLinkObject(link, target, TRUE);
}

NTSTATUS NTAPI IoDeleteSymbolicLink(PUNICODE_STRING link)
{
    PVOID object;
    NTSTATUS status = ObLookupObjectName(link, nullptr, OBJ_OPENLINK, ObSymbolicLinkType, KernelMode, nullptr, &object);
    if (!NT_SUCCESS(status))
        return status;
    OBJECT_HEADER *h = OBJECT_TO_HEADER(object);
    if (h->Directory)
        remove_from_directory(h);
    if (h->Flags & OB_FLAG_PERMANENT) {
        h->Flags &= ~OB_FLAG_PERMANENT;
        ObDereferenceObject(object);
    }
    ObDereferenceObject(object);
    return STATUS_SUCCESS;
}

void ObMakeTemporaryObject(PVOID object)
{
    /* drops the reference that kept a permanent object named, so it leaves with its last reference. */
    OBJECT_HEADER *h = OBJECT_TO_HEADER(object);
    if (__atomic_fetch_and(&h->Flags, ~OB_FLAG_PERMANENT, __ATOMIC_ACQ_REL) & OB_FLAG_PERMANENT)
        ObDereferenceObject(object);
}

/* a name and its nul fill at most what a UNICODE_STRING counts. */
#define OB_NAME_CHARS_MAX (0xFFFEu / sizeof(WCHAR) - 1)

static NTSTATUS name_room(PUNICODE_STRING name, ULONG chars, PWSTR buffer,
                          ULONG buffer_chars)
{
  *name = (UNICODE_STRING){};
  if (chars > OB_NAME_CHARS_MAX)
    return STATUS_NAME_TOO_LONG;
  name->Length = (USHORT)(chars * sizeof(WCHAR));
  name->MaximumLength = (USHORT)(name->Length + sizeof(WCHAR));
  if (chars >= buffer_chars)
    return STATUS_BUFFER_TOO_SMALL;
  name->Buffer = buffer;
  return STATUS_SUCCESS;
}

/*
 * like IopQueryName, a file's name is its device's and its path on it, \Device\HarddiskVolume1\Windows\..., and like
 * CmpQueryKeyName a key's is its full path under \REGISTRY.
 */
static NTSTATUS query_typed_name(PVOID object, PUNICODE_STRING name,
                                 PWSTR buffer, ULONG buffer_chars,
                                 BOOLEAN *done)
{
  *done = TRUE;
  POBJECT_TYPE type = OBJECT_TO_HEADER(object)->Type;
  NTSTATUS status;
  ULONG chars = 0;
  if (type == IoFileObjectTypeObject) {
    PFILE_OBJECT file = object;
    UNICODE_STRING device = {};
    if (file->DeviceObject && OBJECT_TO_HEADER(file->DeviceObject)->Directory) {
      status = ObpQueryNameString(file->DeviceObject, &device, buffer,
                                  buffer_chars);
      if (!NT_SUCCESS(status) && status != STATUS_BUFFER_TOO_SMALL)
        return status;
    }
    chars = device.Length / sizeof(WCHAR);
    ULONG path = file->FileName.Length / sizeof(WCHAR);
    BOOLEAN slash = path && file->FileName.Buffer[0] != '\\' && chars;
    status = name_room(name, chars + slash + path, buffer, buffer_chars);
    if (!NT_SUCCESS(status))
      return status;
    if (slash)
      buffer[chars++] = '\\';
    memcpy(buffer + chars, file->FileName.Buffer, path * sizeof(WCHAR));
    chars += path;
  }
  else if (type == CmKeyType) {
    chars = CmQueryKeyObjectName(object, buffer,
                                 buffer_chars ? buffer_chars - 1 : 0);
    status = name_room(name, chars, buffer, buffer_chars);
    if (!NT_SUCCESS(status))
      return status;
  }
  else {
    *done = FALSE;
    return STATUS_SUCCESS;
  }
  buffer[chars] = 0;
  return STATUS_SUCCESS;
}

/* a buffer too small still leaves the length of the whole name in name. */
NTSTATUS ObpQueryNameString(PVOID object, PUNICODE_STRING name, PWSTR buffer,
                            ULONG buffer_chars)
{
  BOOLEAN typed;
  NTSTATUS status = query_typed_name(object, name, buffer, buffer_chars,
                                     &typed);
  if (typed)
    return status;

  ULONG chars = 0;
  OBJECT_HEADER *h = OBJECT_TO_HEADER(object);
  while (h->Directory && h->Name.Length) {
    chars += h->Name.Length / sizeof(WCHAR) + 1;
    if (chars > OB_NAME_CHARS_MAX || h->Directory == ObRootDirectory)
      break;
    h = OBJECT_TO_HEADER(h->Directory);
  }
  status = name_room(name, chars, buffer, buffer_chars);
  if (!NT_SUCCESS(status))
    return status;

  buffer[chars] = 0;
  h = OBJECT_TO_HEADER(object);
  while (chars) {
    ULONG n = h->Name.Length / sizeof(WCHAR);
    chars -= n;
    memcpy(buffer + chars, h->Name.Buffer, n * sizeof(WCHAR));
    buffer[--chars] = '\\';
    h = OBJECT_TO_HEADER(h->Directory);
  }
  return STATUS_SUCCESS;
}

/* the whole name in pool, for the caller to free. */
NTSTATUS ObpCaptureNameString(PVOID object, PUNICODE_STRING name)
{
  ULONG capacity = 512;
  for (;;) {
    PWSTR buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                   capacity * sizeof(WCHAR),
                                   KI_TAG('O', 'b', 'N', 'm'));
    NTSTATUS status = buffer
      ? ObpQueryNameString(object, name, buffer, capacity)
      : STATUS_INSUFFICIENT_RESOURCES;
    if (NT_SUCCESS(status) && name->Length)
      return status;
    if (buffer)
      ExFreePool(buffer);
    if (status != STATUS_BUFFER_TOO_SMALL) {
      *name = (UNICODE_STRING){};
      return status;
    }
    capacity = name->MaximumLength / sizeof(WCHAR);
  }
}

/* windows' form: an OBJECT_NAME_INFORMATION with the name after it, an empty name for an unnamed object. */
NTSTATUS NTAPI ObQueryNameString(PVOID object, POBJECT_NAME_INFORMATION info,
                                 ULONG length, PULONG returned)
{
  UNICODE_STRING name;
  NTSTATUS status = ObpCaptureNameString(object, &name);
  if (!NT_SUCCESS(status))
    return status;
  ULONG needed = sizeof(OBJECT_NAME_INFORMATION) + name.MaximumLength;
  if (returned)
    *returned = needed;
  if (length < needed) {
    status = STATUS_INFO_LENGTH_MISMATCH;
  }
  else {
    info->Name.Length = name.Length;
    info->Name.MaximumLength = name.MaximumLength;
    info->Name.Buffer = name.Length ? (PWSTR)(info + 1) : nullptr;
    if (name.Length)
      memcpy(info->Name.Buffer, name.Buffer, name.MaximumLength);
  }
  KiFreeCapturedString(&name);
  return status;
}

static void symlink_delete(PVOID object)
{
    POBJECT_SYMBOLIC_LINK link = object;
    if (link->Target.Buffer)
        ExFreePool(link->Target.Buffer);
}

static void directory_delete(PVOID object)
{
    ObpForgetNamespace(object);
}

void ObInitialize(void)
{
    ObpInitializeSecurity();
    KeInitializeDpc(&g_deferred_dpc, queue_deferred, nullptr);
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = DIRECTORY_ALL_ACCESS;
    ObSetGenericMapping(&init, 0x20000, 0x20000, 0x20000, 0xF0001);
    ObTypeType = ObCreateObjectType(L"Type", &init);
    ObSetGenericMapping(&init, 0x20003, 0x2000C, 0x20003, 0xF000F);
    init.DeleteProcedure = directory_delete;
    ObDirectoryType = ObCreateObjectType(L"Directory", &init);
    init.ValidAccessMask = SYMBOLIC_LINK_ALL_ACCESS;
    init.DeleteProcedure = symlink_delete;
    ObSetGenericMapping(&init, 0x20001, 0x20000, 0x20001, 0xF0001);
    ObSymbolicLinkType = ObCreateObjectType(L"SymbolicLink", &init);

    ObCreateObject(ObDirectoryType, nullptr, KernelMode, sizeof(OBJECT_DIRECTORY), (PVOID *)&ObRootDirectory);
    memset(ObRootDirectory, 0, sizeof(*ObRootDirectory));
    OBJECT_TO_HEADER(ObRootDirectory)->Flags |= OB_FLAG_PERMANENT;

    static const PCWSTR dirs[] = {
        L"\\Device", L"\\Driver", L"\\FileSystem", L"\\GLOBAL??", L"\\KnownDlls", L"\\BaseNamedObjects",
        L"\\Sessions", L"\\Sessions\\BNOLINKS", L"\\Sessions\\1", L"\\Sessions\\1\\BaseNamedObjects", L"\\Windows",
        L"\\Windows\\WindowStations",
        L"\\Sessions\\1\\Windows", L"\\Sessions\\1\\Windows\\WindowStations", L"\\ObjectTypes",
        L"\\Callback", L"\\KernelObjects", L"\\RPC Control",
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(dirs); i++)
        ObCreateDirectory(dirs[i], nullptr);
    ObCreateSymbolicLink(L"\\??", L"\\GLOBAL??");
    ObCreateSymbolicLink(L"\\DosDevices", L"\\GLOBAL??");
    ObCreateSymbolicLink(L"\\SystemRoot", L"\\GLOBAL??\\C:\\Windows");
    ObCreateSymbolicLink(L"\\GLOBAL??\\Global", L"\\GLOBAL??");
    ObCreateSymbolicLink(L"\\Sessions\\1\\BaseNamedObjects\\Global", L"\\BaseNamedObjects");
    /* Session\<n>\ names reach another session's objects. */
    ObCreateSymbolicLink(L"\\Sessions\\1\\BaseNamedObjects\\Session", L"\\Sessions\\BNOLINKS");
    ObCreateSymbolicLink(L"\\Sessions\\BNOLINKS\\1", L"\\Sessions\\1\\BaseNamedObjects");
    ObCreateSymbolicLink(L"\\BaseNamedObjects\\Global", L"\\BaseNamedObjects");
    ObCreateSymbolicLink(L"\\BaseNamedObjects\\Session", L"\\Sessions\\BNOLINKS");
}

/* ------------------------------------------------------------------ directory listing */

typedef struct DIRECTORY_INFORMATION {
    UNICODE_STRING Name;
    UNICODE_STRING TypeName;
} DIRECTORY_INFORMATION;

/*
 * Windows' layout: the entries, a zeroed entry, then their null terminated strings. the context is the
 * index of the next entry, in hash bucket order.
 */
NTSTATUS NTAPI NtQueryDirectoryObject(HANDLE handle, PVOID buffer, ULONG length, BOOLEAN single, BOOLEAN restart,
                                      PULONG user_context, PULONG user_returned)
{
    POBJECT_DIRECTORY dir;
    NTSTATUS status = ObReferenceHandleFor(handle, DIRECTORY_QUERY, ObDirectoryType, KeGetPreviousMode(), &dir);
    if (!NT_SUCCESS(status))
        return status;
    ULONG start = 0;
    if (!restart && user_context && !NT_SUCCESS(KiCopyFromUser(&start, user_context, sizeof(start)))) {
        ObDereferenceObject(dir);
        return STATUS_ACCESS_VIOLATION;
    }
    if (length > 0x100000)
        length = 0x100000;
    PUCHAR out = ExAllocatePool2(POOL_FLAG_NON_PAGED, length ? length : 1, KI_TAG('O', 'b', 'Q', 'd'));
    if (!out) {
        ObDereferenceObject(dir);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    /* the first pass counts what fits, the second writes it. names are copied under the lock. */
    ULONG index = 0, taken = 0, needed = 0;
    SIZE_T strings = 0;
    BOOLEAN more = FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_namespace_lock);
    ULONG total = 0;
    for (ULONG b = 0; b < OB_DIRECTORY_BUCKETS; b++)
        for (OBJECT_DIRECTORY_ENTRY *e = dir->Buckets[b]; e; e = e->Next)
            total++;
    for (ULONG pass = 0; pass < 2; pass++) {
        index = 0;
        ULONG count = 0;
        SIZE_T text = 0;
        for (ULONG b = 0; b < OB_DIRECTORY_BUCKETS; b++) {
            for (OBJECT_DIRECTORY_ENTRY *e = dir->Buckets[b]; e; e = e->Next, index++) {
                if (index < start)
                    continue;
                OBJECT_HEADER *h = OBJECT_TO_HEADER(e->Object);
                POBJECT_TYPE type = ObGetObjectType(e->Object);
                SIZE_T name = h->Name.Length + sizeof(WCHAR), type_name = type->Name.Length + sizeof(WCHAR);
                if (pass == 0) {
                    SIZE_T size = (count + 2) * sizeof(DIRECTORY_INFORMATION) + text + name + type_name;
                    if ((single && count == 1) || size > length) {
                        if (!count)
                            needed = (ULONG)size;
                        more = TRUE;
                        goto counted;
                    }
                    count++;
                    text += name + type_name;
                    continue;
                }
                if (count >= taken)
                    goto written;
                DIRECTORY_INFORMATION *info = (DIRECTORY_INFORMATION *)out + count;
                PUCHAR place = out + (taken + 1) * sizeof(DIRECTORY_INFORMATION) + text;
                memcpy(place, h->Name.Buffer, h->Name.Length);
                ((PWCHAR)place)[h->Name.Length / sizeof(WCHAR)] = 0;
                info->Name = (UNICODE_STRING){h->Name.Length, (USHORT)name, (PWSTR)place};
                memcpy(place + name, type->Name.Buffer, type->Name.Length);
                ((PWCHAR)(place + name))[type->Name.Length / sizeof(WCHAR)] = 0;
                info->TypeName = (UNICODE_STRING){type->Name.Length, (USHORT)type_name, (PWSTR)(place + name)};
                text += name + type_name;
                count++;
            }
        }
    counted:
        if (pass == 0) {
            taken = count;
            strings = text;
        }
    }
written:
    KeReleaseSpinLock(&g_namespace_lock, irql);
    ObDereferenceObject(dir);
    ULONG used = (ULONG)((taken + 1) * sizeof(DIRECTORY_INFORMATION) + strings);
    if (!taken) {
        ExFreePool(out);
        if (start >= total)
            return STATUS_NO_MORE_ENTRIES;
        if (user_returned)
            KiCopyToUser(user_returned, &needed, sizeof(needed));
        return STATUS_BUFFER_TOO_SMALL;
    }
    memset((DIRECTORY_INFORMATION *)out + taken, 0, sizeof(DIRECTORY_INFORMATION));
    /* rebase the string pointers onto the caller's buffer. */
    for (ULONG i = 0; i < taken; i++) {
        DIRECTORY_INFORMATION *info = (DIRECTORY_INFORMATION *)out + i;
        info->Name.Buffer = (PWSTR)((PUCHAR)buffer + ((PUCHAR)info->Name.Buffer - out));
        info->TypeName.Buffer = (PWSTR)((PUCHAR)buffer + ((PUCHAR)info->TypeName.Buffer - out));
    }
    status = KiCopyToUser(buffer, out, used);
    ExFreePool(out);
    if (!NT_SUCCESS(status))
        return status;
    ULONG next = start + taken;
    if (user_context)
        KiCopyToUser(user_context, &next, sizeof(next));
    if (user_returned)
        KiCopyToUser(user_returned, &used, sizeof(used));
    return more && !single ? STATUS_MORE_ENTRIES : STATUS_SUCCESS;
}
