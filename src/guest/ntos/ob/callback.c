#include "../ntos.h"

/*
 * ObRegisterCallbacks: drivers see each handle to a process or a thread being created or duplicated, before and
 * after, and may take access away from it before. as on windows, only an image built to have its integrity
 * checked may register, an altitude belongs to one registration, and the callbacks run by altitude.
 */

#define OB_OPERATION_HANDLE_CREATE 1
#define OB_OPERATION_HANDLE_DUPLICATE 2
#define OB_FLT_REGISTRATION_VERSION 0x0100
#define STATUS_FLT_INSTANCE_ALTITUDE_COLLISION ((NTSTATUS)0xC01C0011L)
#define IMAGE_DLLCHARACTERISTICS_FORCE_INTEGRITY 0x0080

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

typedef struct _OB_CALLBACK_ENTRY OB_CALLBACK_ENTRY;

typedef struct _OB_CALLBACK_ENTRY_ITEM {
  LIST_ENTRY EntryItemList;
  ULONG Operations;
  ULONG Active;
  OB_CALLBACK_ENTRY *CallbackEntry;
  POBJECT_TYPE ObjectType;
  OB_PRE_CALLBACK PreOperation;
  OB_POST_CALLBACK PostOperation;
  ULONG64 Reserved;
} OB_CALLBACK_ENTRY_ITEM;
MIME_STATIC_ASSERT(offsetof(OB_CALLBACK_ENTRY_ITEM, CallbackEntry) == 0x18,
                   "OB_CALLBACK_ENTRY_ITEM.CallbackEntry");
MIME_STATIC_ASSERT(offsetof(OB_CALLBACK_ENTRY_ITEM, ObjectType) == 0x20,
                   "OB_CALLBACK_ENTRY_ITEM.ObjectType");
MIME_STATIC_ASSERT(offsetof(OB_CALLBACK_ENTRY_ITEM, PreOperation) == 0x28,
                   "OB_CALLBACK_ENTRY_ITEM.PreOperation");
MIME_STATIC_ASSERT(offsetof(OB_CALLBACK_ENTRY_ITEM, PostOperation) == 0x30,
                   "OB_CALLBACK_ENTRY_ITEM.PostOperation");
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

static ERESOURCE g_resource;
static LONG g_ready;
static volatile LONG g_total_callbacks;

static void ensure_ready(void)
{
    if (__atomic_load_n(&g_ready, __ATOMIC_ACQUIRE) == 2)
        return;
    LONG expected = 0;
    if (__atomic_compare_exchange_n(&g_ready, &expected, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        ExInitializeResourceLite(&g_resource);
        __atomic_store_n(&g_ready, 2, __ATOMIC_RELEASE);
    }
    while (__atomic_load_n(&g_ready, __ATOMIC_ACQUIRE) != 2)
        KiPause();
}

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
    PIMAGE_DOS_HEADER dos = module->DllBase;
    PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)((PUCHAR)dos + dos->e_lfanew);
    return (nt->OptionalHeader.DllCharacteristics & IMAGE_DLLCHARACTERISTICS_FORCE_INTEGRITY) != 0;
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
      !registration->OperationRegistrationCount ||
      !registration->Altitude.Length ||
      registration->Altitude.Length > 63 * sizeof(WCHAR))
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
  ensure_ready();
  KeEnterCriticalRegion();
  ExAcquireResourceExclusiveLite(&g_resource, TRUE);
  NTSTATUS st = STATUS_SUCCESS;
  ULONG inserted = 0;
  for (ULONG i = 0; i < count; i++) {
    OB_OPERATION_REGISTRATION *op = &registration->OperationRegistration[i];
    OB_CALLBACK_ENTRY_ITEM *it = &items[i];
    it->Operations = op->Operations;
    it->Active = 1u;
    it->CallbackEntry = entry;
    it->ObjectType = *op->ObjectType;
    it->PreOperation = op->PreOperation;
    it->PostOperation = op->PostOperation;
    st = insert_callback_item(it->ObjectType, it);
    if (!NT_SUCCESS(st))
      break;
    inserted++;
  }
  if (!NT_SUCCESS(st)) {
    for (ULONG i = 0; i < inserted; i++) {
      RemoveEntryList(&items[i].EntryItemList);
      items[i].Active = 0;
    }
    ExReleaseResourceLite(&g_resource);
    KeLeaveCriticalRegion();
    ExFreePool(entry);
    return st;
  }
  __atomic_add_fetch(&g_total_callbacks, (LONG)count, __ATOMIC_RELEASE);
  ExReleaseResourceLite(&g_resource);
  KeLeaveCriticalRegion();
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
  ensure_ready();
  KeEnterCriticalRegion();
  ExAcquireResourceExclusiveLite(&g_resource, TRUE);
  for (ULONG i = 0; i < count; i++) {
    if (items[i].Active) {
      RemoveEntryList(&items[i].EntryItemList);
      items[i].Active = 0;
      __atomic_sub_fetch(&g_total_callbacks, 1, __ATOMIC_RELEASE);
    }
  }
  ExReleaseResourceLite(&g_resource);
  KeLeaveCriticalRegion();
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

/* the access a handle gets after the pre operation callbacks took what they would from it. */
ACCESS_MASK ObpCallPreCallbacks(PVOID object, ACCESS_MASK access,
                                BOOLEAN duplicate, BOOLEAN kernel_handle,
                                PEPROCESS source, PEPROCESS target,
                                OB_CALL_STATE *state)
{
  POBJECT_TYPE type = OBJECT_TO_HEADER(object)->Type;
  ULONG operation =
    duplicate ? OB_OPERATION_HANDLE_DUPLICATE : OB_OPERATION_HANDLE_CREATE;
  if (state)
    state->Count = 0;
  KeEnterCriticalRegion();
  ExAcquireResourceSharedLite(&g_resource, TRUE);
  PLIST_ENTRY head = &type->CallbackList;
  ACCESS_MASK orig_access = access;
  for (PLIST_ENTRY cur = head->Flink; cur != head; cur = cur->Flink) {
    OB_CALLBACK_ENTRY_ITEM *it =
      CONTAINING_RECORD(cur, OB_CALLBACK_ENTRY_ITEM, EntryItemList);
    if (!it->Active || !(it->Operations & operation) || !it->PreOperation)
      continue;
    OB_PRE_PARAMETERS parameters = {access, orig_access, source, target};
    OB_PRE_OPERATION_INFORMATION info = {
      operation, kernel_handle ? 1u : 0u, object, type, nullptr, &parameters};
    it->PreOperation(it->CallbackEntry->RegistrationContext, &info);
    if (state && info.CallContext && state->Count < OB_MAX_CALL_CONTEXTS) {
      state->Entries[state->Count] = it;
      state->Contexts[state->Count] = info.CallContext;
      state->Count++;
    }
    if (!kernel_handle)
      access &= parameters.DesiredAccess;
  }
  ExReleaseResourceLite(&g_resource);
  KeLeaveCriticalRegion();
  return access;
}

void ObpCallPostCallbacks(PVOID object, ACCESS_MASK granted, NTSTATUS result,
                          BOOLEAN duplicate, BOOLEAN kernel_handle,
                          const OB_CALL_STATE *state)
{
  POBJECT_TYPE type = OBJECT_TO_HEADER(object)->Type;
  ULONG operation =
    duplicate ? OB_OPERATION_HANDLE_DUPLICATE : OB_OPERATION_HANDLE_CREATE;
  KeEnterCriticalRegion();
  ExAcquireResourceSharedLite(&g_resource, TRUE);
  PLIST_ENTRY head = &type->CallbackList;
  for (PLIST_ENTRY cur = head->Flink; cur != head; cur = cur->Flink) {
    OB_CALLBACK_ENTRY_ITEM *it =
      CONTAINING_RECORD(cur, OB_CALLBACK_ENTRY_ITEM, EntryItemList);
    if (!it->Active || !(it->Operations & operation) || !it->PostOperation)
      continue;
    PVOID call_ctx = nullptr;
    if (state) {
      for (ULONG j = 0; j < state->Count; j++) {
        if (state->Entries[j] == it) {
          call_ctx = state->Contexts[j];
          break;
        }
      }
    }
    OB_POST_PARAMETERS parameters = {granted};
    OB_POST_OPERATION_INFORMATION info = {
      operation, kernel_handle ? 1u : 0u, object, type, call_ctx, result,
      &parameters};
    it->PostOperation(it->CallbackEntry->RegistrationContext, &info);
  }
  ExReleaseResourceLite(&g_resource);
  KeLeaveCriticalRegion();
}
