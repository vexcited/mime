#include "../ntos.h"

#define OB_OPERATION_HANDLE_CREATE 1
#define OB_OPERATION_HANDLE_DUPLICATE 2
#define OB_FLT_REGISTRATION_VERSION 0x0100
#define STATUS_FLT_INSTANCE_ALTITUDE_COLLISION ((NTSTATUS)0xC01C0011L)
#define LDRP_IMAGE_INTEGRITY_FORCED 0x20u
#define OB_CALLS_FAILED 0xFFFFFFFFu

typedef struct {
    ACCESS_MASK DesiredAccess;
    ACCESS_MASK OriginalDesiredAccess;
    PVOID SourceProcess;
    PVOID TargetProcess;
} OB_PRE_PARAMETERS;

typedef struct {
    ULONG Operation;
    ULONG Flags;
    PVOID Object;
    POBJECT_TYPE ObjectType;
    PVOID CallContext;
    OB_PRE_PARAMETERS *Parameters;
} OB_PRE_OPERATION_INFORMATION;

typedef struct {
    ACCESS_MASK GrantedAccess;
} OB_POST_PARAMETERS;

typedef struct {
    ULONG Operation;
    ULONG Flags;
    PVOID Object;
    POBJECT_TYPE ObjectType;
    PVOID CallContext;
    NTSTATUS ReturnStatus;
    OB_POST_PARAMETERS *Parameters;
} OB_POST_OPERATION_INFORMATION;

typedef ULONG(NTAPI *OB_PRE_CALLBACK)(PVOID context, OB_PRE_OPERATION_INFORMATION *info);
typedef void(NTAPI *OB_POST_CALLBACK)(PVOID context, OB_POST_OPERATION_INFORMATION *info);

typedef struct {
    POBJECT_TYPE *ObjectType;
    ULONG Operations;
    OB_PRE_CALLBACK PreOperation;
    OB_POST_CALLBACK PostOperation;
} OB_OPERATION_REGISTRATION;

typedef struct {
    USHORT Version;
    USHORT OperationRegistrationCount;
    UNICODE_STRING Altitude;
    PVOID RegistrationContext;
    OB_OPERATION_REGISTRATION *OperationRegistration;
} OB_CALLBACK_REGISTRATION;

typedef struct EX_RUNDOWN_REF {
  ULONG_PTR Count;
} EX_RUNDOWN_REF, *PEX_RUNDOWN_REF;

void NTAPI ExInitializeRundownProtection(PEX_RUNDOWN_REF ref);
BOOLEAN FASTCALL ExAcquireRundownProtection(PEX_RUNDOWN_REF ref);
void FASTCALL ExReleaseRundownProtection(PEX_RUNDOWN_REF ref);
void FASTCALL ExWaitForRundownProtectionRelease(PEX_RUNDOWN_REF ref);

typedef struct _OB_CALLBACK_ENTRY OB_CALLBACK_ENTRY;

typedef struct _OB_CALLBACK_ENTRY_ITEM {
  LIST_ENTRY EntryItemList;
  ULONG Operations;
  ULONG Active;
  OB_CALLBACK_ENTRY *CallbackEntry;
  POBJECT_TYPE ObjectType;
  OB_PRE_CALLBACK PreOperation;
  OB_POST_CALLBACK PostOperation;
  EX_RUNDOWN_REF Rundown;
} OB_CALLBACK_ENTRY_ITEM;
MIME_STATIC_ASSERT(offsetof(OB_CALLBACK_ENTRY_ITEM, CallbackEntry) == 0x18,
                   "OB_CALLBACK_ENTRY_ITEM.CallbackEntry");
MIME_STATIC_ASSERT(offsetof(OB_CALLBACK_ENTRY_ITEM, ObjectType) == 0x20,
                   "OB_CALLBACK_ENTRY_ITEM.ObjectType");
MIME_STATIC_ASSERT(offsetof(OB_CALLBACK_ENTRY_ITEM, PreOperation) == 0x28,
                   "OB_CALLBACK_ENTRY_ITEM.PreOperation");
MIME_STATIC_ASSERT(offsetof(OB_CALLBACK_ENTRY_ITEM, PostOperation) == 0x30,
                   "OB_CALLBACK_ENTRY_ITEM.PostOperation");
MIME_STATIC_ASSERT(offsetof(OB_CALLBACK_ENTRY_ITEM, Rundown) == 0x38,
                   "OB_CALLBACK_ENTRY_ITEM.Rundown");
MIME_STATIC_ASSERT(sizeof(OB_CALLBACK_ENTRY_ITEM) == 0x40,
                   "OB_CALLBACK_ENTRY_ITEM");

struct _OB_CALLBACK_ENTRY {
  USHORT Version;
  USHORT OperationRegistrationCount;
  ULONG Flags;
  PVOID RegistrationContext;
  UNICODE_STRING Altitude;
};
MIME_STATIC_ASSERT(offsetof(OB_CALLBACK_ENTRY, Altitude) == 0x10,
                   "OB_CALLBACK_ENTRY.Altitude");
MIME_STATIC_ASSERT(sizeof(OB_CALLBACK_ENTRY) == 0x20, "OB_CALLBACK_ENTRY");

static KSPIN_LOCK g_lock;
static volatile LONG g_total_callbacks;

/* a callback must be code of an image whose integrity is checked. */
static BOOLEAN verified_code(PVOID routine)
{
    if (!routine)
        return TRUE;
    PKLDR_DATA_TABLE_ENTRY module = MiLookupModule((ULONG_PTR)routine);
    if (!module)
        return FALSE;
    if (module == MiKernelModule() || module == MiBackingKernelModule())
        return TRUE;
    return (module->Flags & LDRP_IMAGE_INTEGRITY_FORCED) != 0;
}

extern POBJECT_TYPE ExDesktopObjectType;
LONG NTAPI RtlCompareAltitudes(PCUNICODE_STRING first, PCUNICODE_STRING second);

static BOOLEAN callback_supported_type(POBJECT_TYPE type)
{
  if (!type)
    return FALSE;
  return (type->TypeInfo.ObjectTypeFlags & 0x40u) != 0 ||
         type == PsProcessTypeObject || type == PsThreadTypeObject ||
         (ExDesktopObjectType && type == ExDesktopObjectType);
}

static NTSTATUS insert_callback_item(POBJECT_TYPE type,
                                     OB_CALLBACK_ENTRY_ITEM *item)
{
  PLIST_ENTRY head = &type->CallbackList;
  PLIST_ENTRY cur = head->Flink;
  while (cur != head) {
    OB_CALLBACK_ENTRY_ITEM *other =
      CONTAINING_RECORD(cur, OB_CALLBACK_ENTRY_ITEM, EntryItemList);
    LONG order = RtlCompareAltitudes(&other->CallbackEntry->Altitude,
                                     &item->CallbackEntry->Altitude);
    if (order == 0)
      return STATUS_FLT_INSTANCE_ALTITUDE_COLLISION;
    if (order < 0)
      break;
    cur = cur->Flink;
  }
  item->EntryItemList.Flink = cur;
  item->EntryItemList.Blink = cur->Blink;
  cur->Blink->Flink = &item->EntryItemList;
  cur->Blink = &item->EntryItemList;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ObRegisterCallbacks(OB_CALLBACK_REGISTRATION *registration,
                                   PVOID *handle)
{
  if (!registration || !handle ||
      (registration->Version & 0xFF00) != OB_FLT_REGISTRATION_VERSION ||
      !registration->OperationRegistrationCount)
    return STATUS_INVALID_PARAMETER;
  ULONG count = registration->OperationRegistrationCount;
  for (ULONG i = 0; i < count; i++) {
    OB_OPERATION_REGISTRATION *op = &registration->OperationRegistration[i];
    if (!op->ObjectType || !callback_supported_type(*op->ObjectType) ||
        !(op->Operations &
          (OB_OPERATION_HANDLE_CREATE | OB_OPERATION_HANDLE_DUPLICATE)) ||
        (!op->PreOperation && !op->PostOperation))
      return STATUS_INVALID_PARAMETER;
    if (!verified_code((PVOID)op->PreOperation) ||
        !verified_code((PVOID)op->PostOperation))
      return STATUS_ACCESS_DENIED;
  }
  SIZE_T items_bytes = (SIZE_T)count * sizeof(OB_CALLBACK_ENTRY_ITEM);
  SIZE_T alt_bytes = registration->Altitude.Length;
  SIZE_T total_bytes = sizeof(OB_CALLBACK_ENTRY) + items_bytes + alt_bytes;
  OB_CALLBACK_ENTRY *entry = ExAllocatePool2(POOL_FLAG_NON_PAGED, total_bytes,
                                             KI_TAG('O', 'b', 'F', 'l'));
  if (!entry)
    return STATUS_INSUFFICIENT_RESOURCES;
  memset(entry, 0, total_bytes);
  entry->Version = registration->Version;
  entry->OperationRegistrationCount = (USHORT)count;
  entry->RegistrationContext = registration->RegistrationContext;
  PWSTR alt_buf = (PWSTR)((PUCHAR)(entry + 1) + items_bytes);
  memcpy(alt_buf, registration->Altitude.Buffer, registration->Altitude.Length);
  entry->Altitude.Length = registration->Altitude.Length;
  entry->Altitude.MaximumLength = registration->Altitude.Length;
  entry->Altitude.Buffer = alt_buf;

  OB_CALLBACK_ENTRY_ITEM *items = (OB_CALLBACK_ENTRY_ITEM *)(entry + 1);
  for (ULONG i = 0; i < count; i++) {
    OB_OPERATION_REGISTRATION *op = &registration->OperationRegistration[i];
    OB_CALLBACK_ENTRY_ITEM *it = &items[i];
    it->Operations = op->Operations;
    it->Active = 1u;
    it->CallbackEntry = entry;
    it->ObjectType = *op->ObjectType;
    it->PreOperation = op->PreOperation;
    it->PostOperation = op->PostOperation;
    ExInitializeRundownProtection(&it->Rundown);
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  NTSTATUS st = STATUS_SUCCESS;
  ULONG inserted = 0;
  while (inserted < count) {
    OB_CALLBACK_ENTRY_ITEM *it = &items[inserted];
    st = insert_callback_item(it->ObjectType, it);
    if (!NT_SUCCESS(st))
      break;
    inserted++;
  }
  if (!NT_SUCCESS(st)) {
    while (inserted)
      RemoveEntryList(&items[--inserted].EntryItemList);
    KeReleaseSpinLock(&g_lock, irql);
    ExFreePool(entry);
    return st;
  }
  __atomic_add_fetch(&g_total_callbacks, (LONG)count, __ATOMIC_RELEASE);
  KeReleaseSpinLock(&g_lock, irql);
  *handle = entry;
  return STATUS_SUCCESS;
}

void NTAPI ObUnRegisterCallbacks(PVOID handle)
{
  if (!handle)
    return;
  OB_CALLBACK_ENTRY *entry = (OB_CALLBACK_ENTRY *)handle;
  OB_CALLBACK_ENTRY_ITEM *items = (OB_CALLBACK_ENTRY_ITEM *)(entry + 1);
  ULONG count = entry->OperationRegistrationCount;
  for (ULONG i = 0; i < count; i++) {
    /* a walk of the list only stands on an item it protects. */
    ExWaitForRundownProtectionRelease(&items[i].Rundown);
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    RemoveEntryList(&items[i].EntryItemList);
    __atomic_sub_fetch(&g_total_callbacks, 1, __ATOMIC_RELEASE);
    KeReleaseSpinLock(&g_lock, irql);
  }
  ExFreePool(entry);
}

USHORT NTAPI ObGetFilterVersion(void)
{
    return OB_FLT_REGISTRATION_VERSION;
}

BOOLEAN ObpObjectCallbacksPresent(PVOID object)
{
  if (__atomic_load_n(&g_total_callbacks, __ATOMIC_ACQUIRE) <= 0)
    return FALSE;
  POBJECT_TYPE type = OBJECT_TO_HEADER(object)->Type;
  return type && !IsListEmpty(&type->CallbackList);
}

/* the next callback of the operation past `last`, protected until released. */
static OB_CALLBACK_ENTRY_ITEM *next_callback(POBJECT_TYPE type, ULONG operation,
                                             OB_CALLBACK_ENTRY_ITEM *last)
{
  PLIST_ENTRY head = &type->CallbackList;
  OB_CALLBACK_ENTRY_ITEM *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  PLIST_ENTRY cur = last ? last->EntryItemList.Flink : head->Flink;
  for (; cur != head && !found; cur = cur->Flink) {
    OB_CALLBACK_ENTRY_ITEM *it =
      CONTAINING_RECORD(cur, OB_CALLBACK_ENTRY_ITEM, EntryItemList);
    if (it->Active && (it->Operations & operation) &&
        ExAcquireRundownProtection(&it->Rundown))
      found = it;
  }
  KeReleaseSpinLock(&g_lock, irql);
  return found;
}

/* the last slot of the state leads to the calls the others have no room for. */
#define CALLS_INLINE (OB_MAX_CALL_CONTEXTS - 1)

typedef struct OB_CALL {
  OB_CALLBACK_ENTRY_ITEM *Item;
  PVOID Context;
} OB_CALL;

static BOOLEAN record_call(OB_CALL_STATE *state, OB_CALLBACK_ENTRY_ITEM *item,
                           PVOID context)
{
  if (state->Count < CALLS_INLINE) {
    state->Entries[state->Count] = item;
    state->Contexts[state->Count++] = context;
    return TRUE;
  }

  OB_CALL *calls = state->Entries[CALLS_INLINE];
  ULONG_PTR capacity = (ULONG_PTR)state->Contexts[CALLS_INLINE];
  ULONG used = state->Count - CALLS_INLINE;
  if (used == capacity) {
    ULONG_PTR grown = capacity ? capacity * 2 : OB_MAX_CALL_CONTEXTS;
    OB_CALL *bigger =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, grown * sizeof(*bigger),
                      KI_TAG('O', 'b', 'C', 'C'));
    if (!bigger)
      return FALSE;
    if (calls) {
      memcpy(bigger, calls, used * sizeof(*calls));
      ExFreePool(calls);
    }
    calls = bigger;
    state->Entries[CALLS_INLINE] = calls;
    state->Contexts[CALLS_INLINE] = (PVOID)grown;
  }
  calls[used] = (OB_CALL){item, context};
  state->Count++;
  return TRUE;
}

/*
 * the access a handle gets after the pre operation callbacks took what they
 * would from it. those with a post operation stay protected until it ran, and
 * the state counts OB_CALLS_FAILED when there is no memory to remember them.
 */
ACCESS_MASK ObpCallPreCallbacks(PVOID object, ACCESS_MASK access,
                                BOOLEAN duplicate, BOOLEAN kernel_handle,
                                PEPROCESS source, PEPROCESS target,
                                OB_CALL_STATE *state)
{
  POBJECT_TYPE type = OBJECT_TO_HEADER(object)->Type;
  ULONG operation =
    duplicate ? OB_OPERATION_HANDLE_DUPLICATE : OB_OPERATION_HANDLE_CREATE;
  OB_PRE_PARAMETERS parameters = {access, access, source, target};
  OB_PRE_OPERATION_INFORMATION info = {
    operation, kernel_handle ? 1u : 0u, object, type, nullptr, &parameters};
  *state = (OB_CALL_STATE){};

  OB_CALLBACK_ENTRY_ITEM *it = next_callback(type, operation, nullptr);
  while (it) {
    info.CallContext = nullptr;
    if (it->PreOperation) {
      KiInvokeCallback4((PVOID)it->PreOperation, FALSE,
                        (ULONG_PTR)it->CallbackEntry->RegistrationContext,
                        (ULONG_PTR)&info, 0, 0);
    }

    BOOLEAN post = it->PostOperation != nullptr;
    if (post && !record_call(state, it, info.CallContext)) {
      ExReleaseRundownProtection(&it->Rundown);
      ObpCallPostCallbacks(object, 0, STATUS_INSUFFICIENT_RESOURCES, duplicate,
                           kernel_handle, state);
      state->Count = OB_CALLS_FAILED;
      return 0;
    }

    OB_CALLBACK_ENTRY_ITEM *next = next_callback(type, operation, it);
    if (!post)
      ExReleaseRundownProtection(&it->Rundown);
    it = next;
  }

  /* windows ignores what the callbacks ask of a kernel handle. */
  if (kernel_handle)
    return access;
  return access &
         (parameters.DesiredAccess | (access & type->TypeInfo.RetainAccess));
}

/* the post operations of the callbacks the state names, the last first. */
void ObpCallPostCallbacks(PVOID object, ACCESS_MASK granted, NTSTATUS result,
                          BOOLEAN duplicate, BOOLEAN kernel_handle,
                          const OB_CALL_STATE *state)
{
  OB_CALL *more = state->Entries[CALLS_INLINE];
  OB_POST_PARAMETERS parameters = {granted};
  OB_POST_OPERATION_INFORMATION info = {
    duplicate ? OB_OPERATION_HANDLE_DUPLICATE : OB_OPERATION_HANDLE_CREATE,
    kernel_handle ? 1u : 0u,
    object,
    OBJECT_TO_HEADER(object)->Type,
    nullptr,
    result,
    &parameters};

  for (ULONG i = state->Count; i-- > 0;) {
    OB_CALL call = i < CALLS_INLINE
                     ? (OB_CALL){state->Entries[i], state->Contexts[i]}
                     : more[i - CALLS_INLINE];
    info.CallContext = call.Context;
    KiInvokeCallback4((PVOID)call.Item->PostOperation, FALSE,
                      (ULONG_PTR)call.Item->CallbackEntry->RegistrationContext,
                      (ULONG_PTR)&info, 0, 0);
    ExReleaseRundownProtection(&call.Item->Rundown);
  }
  if (more)
    ExFreePool(more);
}
