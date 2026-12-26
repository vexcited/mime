/* handle tables and handle based object services. */
#include "../ntos.h"
#include "../se/se.h"

#define KERNEL_HANDLE_BIT 0xFFFFFFFF80000000ull
#define OBJ_PROTECT_CLOSE 0x00000001 /* set by SetHandleInformation's HANDLE_FLAG_PROTECT_FROM_CLOSE. */
#define STATUS_HANDLE_NOT_CLOSABLE ((NTSTATUS)0xC0000235L)
#define ObjectHandleFlagInformation 4
#define HANDLE_TO_INDEX(h) ((((ULONG_PTR)(h)) & 0x7FFFFFFF) / 4 - 1)
#define INDEX_TO_HANDLE(i) ((HANDLE)(ULONG_PTR)(((i) + 1) * 4))

typedef struct {
  ULONG64 LowValue;
  ULONG64 HighValue;
} WIN_HANDLE_TABLE_ENTRY;

#define WIN_OBJECT_HEADER_SIZE 0x30
#define WIN_GRANTED_ACCESS_BITS 0x1FFFFFFull

static WIN_HANDLE_TABLE_ENTRY *win_handle_slot(PHANDLE_TABLE table, ULONG index)
{
  ULONG slot = index + 1u;
  ULONG page = slot >> 8;
  if (page >= table->WinPageCount)
    return nullptr;
  WIN_HANDLE_TABLE_ENTRY *l0 = nullptr;
  if (table->WinL1)
    l0 = (WIN_HANDLE_TABLE_ENTRY *)(ULONG_PTR)table->WinL1[page];
  else if (page == 0 && (table->TableCode & ~3ull))
    l0 = (WIN_HANDLE_TABLE_ENTRY *)(ULONG_PTR)(table->TableCode & ~3ull);
  return l0 ? &l0[slot & 0xFFu] : nullptr;
}

static void win_handle_set(PHANDLE_TABLE table, ULONG index, PVOID object,
                           ACCESS_MASK access, ULONG attributes)
{
  WIN_HANDLE_TABLE_ENTRY *we = win_handle_slot(table, index);
  if (!we)
    return;
  if (object) {
    ULONG64 header = (ULONG64)(ULONG_PTR)object - WIN_OBJECT_HEADER_SIZE;
    ULONG win_attrs = 0;
    if (attributes & OBJ_PROTECT_CLOSE)
      win_attrs |= 1u;
    if (attributes & OBJ_INHERIT)
      win_attrs |= 2u;
    we->HighValue = (ULONG64)(access & WIN_GRANTED_ACCESS_BITS);
    __atomic_store_n(&we->LowValue,
                     1ull | (0x1FFull << 1) | ((ULONG64)win_attrs << 17) |
                       ((header >> 4) << 20),
                     __ATOMIC_RELEASE);
  }
  else {
    __atomic_store_n(&we->LowValue, 0ull, __ATOMIC_RELEASE);
    we->HighValue = 0ull;
  }
}

static void ensure_win_pages_unlocked(PHANDLE_TABLE table, ULONG min_slots)
{
  ULONG need = (min_slots + 255u) / 256u;
  if (need > 512u)
    need = 512u;
  ULONG64 state = ObLockHandleTable(table);
  if (!table->Entries || need <= table->WinPageCount) {
    ObUnlockHandleTable(table, state);
    return;
  }
  ULONG cur = table->WinPageCount;
  BOOLEAN need_l1 = (need > 1u && !table->WinL1);
  ObUnlockHandleTable(table, state);

  ULONG delta = need - cur;
  ULONG64 *l1 = nullptr;
  if (need_l1) {
    l1 = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE,
                         KI_TAG('O', 'b', 'H', 'w'));
    if (!l1)
      return;
    memset(l1, 0, PAGE_SIZE);
  }
  PVOID *pages = ExAllocatePool2(POOL_FLAG_NON_PAGED, delta * sizeof(PVOID),
                                 KI_TAG('O', 'b', 'H', 'w'));
  if (!pages) {
    if (l1)
      ExFreePool(l1);
    return;
  }
  ULONG got = 0;
  for (; got < delta; got++) {
    pages[got] = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE,
                                 KI_TAG('O', 'b', 'H', 'w'));
    if (!pages[got])
      break;
    memset(pages[got], 0, PAGE_SIZE);
  }

  ULONG used = 0;
  state = ObLockHandleTable(table);
  if (table->Entries) {
    if (need > 1u && !table->WinL1 && l1) {
      if (table->WinPageCount >= 1u && (table->TableCode & ~3ull))
        l1[0] = table->TableCode & ~3ull;
      table->WinL1 = l1;
      l1 = nullptr;
    }
    if (table->WinPageCount == 0 && got > 0 && need == 1u) {
      table->WinPageCount = 1u;
      __atomic_store_n(&table->TableCode, (ULONG64)(ULONG_PTR)pages[used++],
                       __ATOMIC_RELEASE);
      __atomic_store_n(&table->NextHandleNeedingPool, 0x400u,
                       __ATOMIC_RELEASE);
    }
    else if (table->WinL1) {
      while (table->WinPageCount < need && used < got) {
        table->WinL1[table->WinPageCount] = (ULONG64)(ULONG_PTR)pages[used++];
        table->WinPageCount++;
      }
      __atomic_store_n(&table->TableCode,
                       (ULONG64)(ULONG_PTR)table->WinL1 | 1ull,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&table->NextHandleNeedingPool,
                       table->WinPageCount * 0x400u, __ATOMIC_RELEASE);
    }
  }
  ObUnlockHandleTable(table, state);

  if (l1)
    ExFreePool(l1);
  for (ULONG i = used; i < got; i++)
    ExFreePool(pages[i]);
  ExFreePool(pages);
}

static LIST_ENTRY g_handle_tables = {&g_handle_tables, &g_handle_tables};
static KSPIN_LOCK g_handle_tables_lock;

NTSTATUS ObInitializeHandleTable(PHANDLE_TABLE table)
{
    memset(table, 0, sizeof(*table));
    InitializeListHead(&table->HandleTableList);
    table->Capacity = 64;
    table->Count = 0;
    table->FirstFree = 0;
    table->Lock = 0;
    /* ExpAllocateHandleTable of ntoskrnl sets the flag in every new table: a child never inherits it. */
    table->RaiseOnInvalidClose = TRUE;
    table->Entries = ExAllocatePool2(POOL_FLAG_NON_PAGED, table->Capacity * sizeof(HANDLE_TABLE_ENTRY),
                                     KI_TAG('O', 'b', 'H', 't'));
    if (!table->Entries)
        return STATUS_INSUFFICIENT_RESOURCES;
    PVOID l0 = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE,
                               KI_TAG('O', 'b', 'H', 'w'));
    if (l0) {
      memset(l0, 0, PAGE_SIZE);
      table->WinPageCount = 1u;
      table->TableCode = (ULONG64)(ULONG_PTR)l0;
      table->NextHandleNeedingPool = 0x400u;
    }
    KIRQL irql;
    KeAcquireSpinLock(&g_handle_tables_lock, &irql);
    InsertTailList(&g_handle_tables, &table->HandleTableList);
    KeReleaseSpinLock(&g_handle_tables_lock, irql);
    return STATUS_SUCCESS;
}

static PHANDLE_TABLE table_for(HANDLE handle, KPROCESSOR_MODE mode, PEPROCESS *owner)
{
    if (((ULONG_PTR)handle & KERNEL_HANDLE_BIT) == KERNEL_HANDLE_BIT && mode == KernelMode) {
        *owner = PsInitialSystemProcess;
        return &PsInitialSystemProcess->HandleTable;
    }
    *owner = PsCurrentProcess();
    return &(*owner)->HandleTable;
}

static NTSTATUS create_handle(PEPROCESS process, PVOID object, ACCESS_MASK access, ULONG attributes, PHANDLE handle);

static ACCESS_MASK own_rights(const OBJECT_TYPE *type, ACCESS_MASK access);

/* what ObpCallPreCallbacks counts when it had no memory for the calls. */
#define OB_CALLS_FAILED 0xFFFFFFFFu

static NTSTATUS create_handle_seen(PEPROCESS process, PVOID object,
                                   ACCESS_MASK access, ULONG attributes,
                                   PHANDLE handle, BOOLEAN duplicate,
                                   PEPROCESS source)
{
  OBJECT_HEADER *header = OBJECT_TO_HEADER(object);
  if (header->Type->Init.GenericMapping[3]) {
    access = own_rights(header->Type, access);
  }
  else if (access &
           (GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | GENERIC_ALL)) {
    access = ObMapGenericAccess(header->Type, access);
  }
  if (header->Type->Init.ImplyAccess)
    access = header->Type->Init.ImplyAccess(access);
  if (!ObpObjectCallbacksPresent(object))
    return create_handle(process, object, access, attributes, handle);
  /* every handle of the system process is a kernel one to the callbacks. */
  BOOLEAN kernel_handle = process == PsInitialSystemProcess;
  OB_CALL_STATE state;
  KeEnterCriticalRegion();
  access = ObpCallPreCallbacks(object, access, duplicate, kernel_handle, source,
                               process, &state);
  NTSTATUS status = STATUS_INSUFFICIENT_RESOURCES;
  if (state.Count != OB_CALLS_FAILED) {
    status = create_handle(process, object, access, attributes, handle);
    ObpCallPostCallbacks(object, access, status, duplicate, kernel_handle,
                         &state);
  }
  KeLeaveCriticalRegion();
  return status;
}

NTSTATUS ObCreateHandle(PEPROCESS process, PVOID object, ACCESS_MASK access, ULONG attributes, PHANDLE handle)
{
    return create_handle_seen(process, object, access, attributes, handle, FALSE, nullptr);
}

NTSTATUS ObpCreateDuplicateHandle(PEPROCESS source, PEPROCESS process, PVOID object, ACCESS_MASK access,
                                  ULONG attributes, PHANDLE handle)
{
    return create_handle_seen(process, object, access, attributes, handle, TRUE, source);
}

static NTSTATUS create_handle(PEPROCESS process, PVOID object, ACCESS_MASK access, ULONG attributes, PHANDLE handle)
{
    OBJECT_HEADER *header = OBJECT_TO_HEADER(object);
    PHANDLE_TABLE table = &process->HandleTable;
    PHANDLE_TABLE_ENTRY prepared = nullptr;
    ULONG prepared_capacity = 0;
    for (;;) {
        ULONG64 state = ObLockHandleTable(table);
        if (!table->Entries || !table->Capacity) {
            ObUnlockHandleTable(table, state);
            if (prepared)
                ExFreePool(prepared);
            return STATUS_PROCESS_IS_TERMINATING;
        }
        ULONG index = table->FirstFree;
        while (index < table->Capacity && table->Entries[index].Object)
            index++;
        PHANDLE_TABLE_ENTRY old = nullptr;
        if (index >= table->Capacity) {
            if (prepared_capacity > table->Capacity) {
                memcpy(prepared, table->Entries, table->Capacity * sizeof(HANDLE_TABLE_ENTRY));
                old = table->Entries;
                index = table->Capacity;
                table->Entries = prepared;
                table->Capacity = prepared_capacity;
                prepared = nullptr;
            } else {
                ULONG capacity = table->Capacity;
                ObUnlockHandleTable(table, state);
                if (prepared)
                    ExFreePool(prepared);
                if (capacity >= (1u << 24))
                    return STATUS_INSUFFICIENT_RESOURCES;
                prepared_capacity = capacity * 2;
                prepared = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                           prepared_capacity * sizeof(HANDLE_TABLE_ENTRY), KI_TAG('O', 'b', 'H', 't'));
                if (!prepared)
                    return STATUS_INSUFFICIENT_RESOURCES;
                if (prepared_capacity >= 256u)
                    ensure_win_pages_unlocked(table, prepared_capacity + 1u);
                continue;
            }
        }
        /* publish the handle counts before another thread can close the new entry. */
        __atomic_add_fetch(&header->HandleCount, 1, __ATOMIC_RELAXED);
        LONG hcnt = __atomic_add_fetch(&header->Type->TotalHandles, 1,
                                       __ATOMIC_RELAXED);
        LONG hpeak = __atomic_load_n(&header->Type->HighWaterHandles,
                                     __ATOMIC_RELAXED);
        while (hcnt > hpeak && !__atomic_compare_exchange_n(
                                   &header->Type->HighWaterHandles, &hpeak,
                                   hcnt, TRUE, __ATOMIC_RELAXED,
                                   __ATOMIC_RELAXED))
          ;
        table->Entries[index].Object = object;
        table->Entries[index].GrantedAccess = access;
        table->Entries[index].Attributes =
            attributes & (OBJ_INHERIT | OBJ_KERNEL_HANDLE);
        win_handle_set(table, index, object, access,
                       table->Entries[index].Attributes);
        table->Count++;
        table->FirstFree = index + 1;
        ObUnlockHandleTable(table, state);
        if (old)
            ExFreePool(old);
        if (prepared)
            ExFreePool(prepared);
        HANDLE value = INDEX_TO_HANDLE(index);
        if (process == PsInitialSystemProcess && (attributes & OBJ_KERNEL_HANDLE))
            value = (HANDLE)((ULONG_PTR)value | KERNEL_HANDLE_BIT);
        *handle = value;
        return STATUS_SUCCESS;
    }
}

static BOOLEAN handle_listed(const HANDLE *list, ULONG count, ULONG_PTR index)
{
    ULONG low = 0, high = count;
    while (low < high) {
        ULONG mid = (low + high) / 2;
        ULONG_PTR at = HANDLE_TO_INDEX(list[mid]);
        if (at == index)
            return TRUE;
        if (at < index)
            low = mid + 1;
        else
            high = mid;
    }
    return FALSE;
}

/*
 * like Windows ExDupHandleTable, whole values must rise, so a handle listed
 * twice fails. a handle of 0 is accepted, sorts first and matches no entry, so
 * the handles after it are neither checked nor inherited.
 */
static NTSTATUS check_handle_list(const HANDLE_TABLE *from, const HANDLE *list,
                                  ULONG count)
{
  for (ULONG i = 0; i < count; i++) {
    ULONG_PTR value = (ULONG_PTR)list[i];
    if ((value & 3) || value / 4 > from->Capacity ||
        (i && value <= (ULONG_PTR)list[i - 1]))
      return STATUS_INVALID_PARAMETER;
  }
  for (ULONG i = 0; list[0] && i < count; i++) {
    const HANDLE_TABLE_ENTRY *e = &from->Entries[HANDLE_TO_INDEX(list[i])];
    if (!e->Object || !(e->Attributes & OBJ_INHERIT))
      return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

/*
 * like Windows, the parent's inheritable handles land at the same values in the child's empty table. with a
 * list, only the listed handles, sorted, and each must be an inheritable handle of the parent.
 */
static NTSTATUS inherit_handles(PEPROCESS parent, PEPROCESS child, const HANDLE *list, ULONG list_count)
{
    PHANDLE_TABLE from = &parent->HandleTable, to = &child->HandleTable;
    ULONG64 state = ObLockHandleTable(from);
    if (list) {
      NTSTATUS status = check_handle_list(from, list, list_count);
      if (!NT_SUCCESS(status) || !list[0]) {
        ObUnlockHandleTable(from, state);
        return status;
      }
    }
    ULONG end = 0;
    for (ULONG i = 0; i < from->Capacity; i++)
        if (from->Entries[i].Object && (from->Entries[i].Attributes & OBJ_INHERIT) &&
            (!list || handle_listed(list, list_count, i)))
            end = i + 1;
    ObUnlockHandleTable(from, state);
    if (!end)
        return STATUS_SUCCESS;
    ULONG capacity = to->Capacity;
    while (capacity < end)
        capacity *= 2;
    PHANDLE_TABLE_ENTRY entries = ExAllocatePool2(POOL_FLAG_NON_PAGED, capacity * sizeof(HANDLE_TABLE_ENTRY),
                                                  KI_TAG('O', 'b', 'H', 't'));
    if (!entries)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(entries, 0, capacity * sizeof(HANDLE_TABLE_ENTRY));
    ULONG count = 0;
    state = ObLockHandleTable(from);
    for (ULONG i = 0; i < from->Capacity && i < capacity; i++) {
        HANDLE_TABLE_ENTRY *e = &from->Entries[i];
        if (!e->Object || !(e->Attributes & OBJ_INHERIT) || (list && !handle_listed(list, list_count, i)))
            continue;
        OBJECT_HEADER *h = OBJECT_TO_HEADER(e->Object);
        ObReferenceObject(e->Object);
        __atomic_add_fetch(&h->HandleCount, 1, __ATOMIC_RELAXED);
        LONG hcnt = __atomic_add_fetch(&h->Type->TotalHandles, 1,
                                       __ATOMIC_RELAXED);
        LONG hpeak = __atomic_load_n(&h->Type->HighWaterHandles,
                                     __ATOMIC_RELAXED);
        while (hcnt > hpeak && !__atomic_compare_exchange_n(
                                   &h->Type->HighWaterHandles, &hpeak, hcnt,
                                   TRUE, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
          ;
        entries[i] = *e;
        count++;
    }
    ObUnlockHandleTable(from, state);
    if (capacity >= 256u)
      ensure_win_pages_unlocked(to, capacity + 1u);
    state = ObLockHandleTable(to);
    PHANDLE_TABLE_ENTRY old = to->Entries;
    to->Entries = entries;
    to->Capacity = capacity;
    to->Count = count;
    to->FirstFree = 0;
    for (ULONG i = 0; i < capacity; i++) {
      if (entries[i].Object)
        win_handle_set(to, i, entries[i].Object, entries[i].GrantedAccess,
                       entries[i].Attributes);
    }
    ObUnlockHandleTable(to, state);
    ExFreePool(old);
    return STATUS_SUCCESS;
}

NTSTATUS ObInheritHandles(PEPROCESS parent, PEPROCESS child)
{
    return inherit_handles(parent, child, nullptr, 0);
}

NTSTATUS ObInheritHandleList(PEPROCESS parent, PEPROCESS child, const HANDLE *list, ULONG count)
{
    return inherit_handles(parent, child, list, count);
}

#define GENERIC_RIGHTS (GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | GENERIC_ALL | MAXIMUM_ALLOWED)

/* generic rights become the type's own, and MAXIMUM_ALLOWED gets everything the type has. */
static ACCESS_MASK own_rights(const OBJECT_TYPE *type, ACCESS_MASK access)
{
    const ULONG *mapping = type->Init.GenericMapping;
    if (!(access & GENERIC_RIGHTS))
        return access;
    ACCESS_MASK mapped = access & ~GENERIC_RIGHTS;
    if (access & (GENERIC_ALL | MAXIMUM_ALLOWED))
        mapped |= mapping[3];
    if (access & GENERIC_READ)
        mapped |= mapping[0];
    if (access & GENERIC_WRITE)
        mapped |= mapping[1];
    if (access & GENERIC_EXECUTE)
        mapped |= mapping[2];
    return mapped;
}

/* consumes the caller's pointer reference to object. */
NTSTATUS ObInsertObject(PVOID object, ACCESS_MASK access, ULONG attributes, PHANDLE handle)
{
    /* ACCESS_SYSTEM_SECURITY needs the security privilege, as when opening a file or key. */
    if ((access & ACCESS_SYSTEM_SECURITY) && KeGetPreviousMode() == UserMode &&
        !SepSinglePrivilegeCheck(SE_SECURITY_PRIVILEGE, UserMode)) {
        ObDereferenceObject(object);
        return STATUS_PRIVILEGE_NOT_HELD;
    }
    if (OBJECT_TO_HEADER(object)->Type->Init.GenericMapping[3])
        access = own_rights(OBJECT_TO_HEADER(object)->Type, access);
    if (OBJECT_TO_HEADER(object)->Flags & OB_FLAG_SD_PENDING) {
        NTSTATUS status = (OBJECT_TO_HEADER(object)->Flags & OB_FLAG_BOOT) ? ObAssignBootSecurity(object)
                                                                            : ObAssignSecurity(object, nullptr, nullptr, KernelMode);
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(object);
            return status;
        }
    }
    PEPROCESS process = PsCurrentProcess();
    if (attributes & OBJ_KERNEL_HANDLE)
        process = PsInitialSystemProcess;
    NTSTATUS status = handle ? ObCreateHandle(process, object, access, attributes, handle) : STATUS_SUCCESS;
    if (!NT_SUCCESS(status) || !handle)
        ObDereferenceObject(object);
    return status;
}

/* handles OBJ_OPENIF and name collisions. */
NTSTATUS ObInsertObjectNamed(PVOID object, POBJECT_ATTRIBUTES attributes, ACCESS_MASK access, KPROCESSOR_MODE mode,
                             PHANDLE handle)
{
    ULONG attrs = attributes ? attributes->Attributes : 0;
    if (mode == UserMode)
        attrs &= ~OBJ_KERNEL_HANDLE;
    if (!attributes || !attributes->ObjectName || !attributes->ObjectName->Length) {
        NTSTATUS status = ObAssignSecurity(object, attributes, nullptr, mode);
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(object);
            return status;
        }
        return ObInsertObject(object, access, attrs, handle);
    }

    UNICODE_STRING name = *attributes->ObjectName;
    POBJECT_DIRECTORY parent = nullptr;
    UNICODE_STRING leaf = name;
    ULONG len = name.Length / sizeof(WCHAR);
    ULONG slash = len;
    while (slash > 0 && name.Buffer[slash - 1] != '\\')
        slash--;
    NTSTATUS status;
    if (attributes->RootDirectory) {
        status = ObReferenceHandle(attributes->RootDirectory, ObDirectoryType, mode, (PVOID *)&parent, nullptr);
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(object);
            return status;
        }
        if (slash == 1) {
            ObDereferenceObject(parent);
            ObDereferenceObject(object);
            return STATUS_OBJECT_NAME_INVALID;
        }
        if (slash) {
            /* a path below the root directory, through symbolic links such as Global. */
            UNICODE_STRING dir = {(USHORT)((slash - 1) * 2), (USHORT)((slash - 1) * 2), name.Buffer};
            ObDereferenceObject(parent);
            status = ObLookupObjectName(&dir, attributes->RootDirectory, 0, ObDirectoryType, mode, nullptr,
                                        (PVOID *)&parent);
            if (!NT_SUCCESS(status)) {
                ObDereferenceObject(object);
                return status == STATUS_OBJECT_NAME_NOT_FOUND ? STATUS_OBJECT_PATH_NOT_FOUND : status;
            }
            leaf.Buffer = name.Buffer + slash;
            leaf.Length = leaf.MaximumLength = (USHORT)((len - slash) * 2);
        }
    } else {
        if (slash == 0) {
            ObDereferenceObject(object);
            return STATUS_OBJECT_PATH_SYNTAX_BAD;
        }
        UNICODE_STRING dir = {(USHORT)((slash > 1 ? slash - 1 : 1) * 2), 0, name.Buffer};
        dir.MaximumLength = dir.Length;
        status = ObLookupObjectName(&dir, nullptr, 0, ObDirectoryType, mode, nullptr, (PVOID *)&parent);
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(object);
            return STATUS_OBJECT_PATH_NOT_FOUND;
        }
        leaf.Buffer = name.Buffer + slash;
        leaf.Length = leaf.MaximumLength = (USHORT)((len - slash) * 2);
    }

    /* a free name is created only where the caller may create objects, but a taken one is still found. */
    NTSTATUS may_create = ObCheckCreateAccess(parent, mode);
    status = ObAssignSecurity(object, attributes, parent, mode);
    if (NT_SUCCESS(status)) {
        if (NT_SUCCESS(may_create))
            status = ObInsertIntoDirectory(parent, object, &leaf);
        else
            status = ObDirectoryHasName(parent, &leaf) ? STATUS_OBJECT_NAME_COLLISION : may_create;
    }
    if (status == STATUS_OBJECT_NAME_COLLISION && (attrs & OBJ_OPENIF)) {
        PVOID existing;
        UNICODE_STRING full = name;
        NTSTATUS st = ObLookupObjectName(&full, attributes->RootDirectory, attrs, OBJECT_TO_HEADER(object)->Type,
                                         mode, nullptr, &existing);
        ObDereferenceObject(parent);
        ObDereferenceObject(object);
        if (!NT_SUCCESS(st))
            return st == STATUS_OBJECT_TYPE_MISMATCH ? st : STATUS_OBJECT_NAME_COLLISION;
        /* the existing object is opened like any other, checked against the access asked for. */
        ACCESS_MASK granted;
        st = ObCheckOpenAccess(existing, access, mode, &granted);
        if (!NT_SUCCESS(st)) {
            ObDereferenceObject(existing);
            return st;
        }
        st = ObInsertObject(existing, granted, attrs, handle);
        return NT_SUCCESS(st) ? STATUS_OBJECT_NAME_EXISTS : st;
    }
    ObDereferenceObject(parent);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(object);
        return status;
    }
    if (attrs & OBJ_PERMANENT) {
        OBJECT_TO_HEADER(object)->Flags |= OB_FLAG_PERMANENT;
        ObReferenceObject(object);
    }
    return ObInsertObject(object, access, attrs, handle);
}

/*
 * with strict handle checks, an invalid handle raises an exception as the system call returns. the null
 * handle is assumed exempt.
 */
static NTSTATUS invalid_handle(HANDLE handle, KPROCESSOR_MODE mode)
{
    if (mode == UserMode && handle && PsGetCurrentProcess()->MitigationPolicy[MIME_POLICY_STRICT_HANDLE_CHECK] & MIME_STRICT_HANDLE_RAISE)
        PsCurrentThread()->PendingException = STATUS_INVALID_HANDLE;
    return STATUS_INVALID_HANDLE;
}

/*
 * a service a program calls needs its rights in the handle the object came from. kernel mode callers are not
 * checked.
 */
BOOLEAN ObHandleAllows(PVOID object, ACCESS_MASK granted, ACCESS_MASK desired, KPROCESSOR_MODE mode, PCSTR service)
{
    if (mode != UserMode || (granted & desired) == desired)
        return TRUE;
    const OBJECT_TYPE *type = OBJECT_TO_HEADER(object)->Type;
    if ((granted | desired) & GENERIC_RIGHTS) {
        /* a type without rights of its own for the generic ones cannot be judged. */
        if (!type->Init.GenericMapping[3])
            return TRUE;
        granted = own_rights(type, granted);
        desired = own_rights(type, desired);
        if ((granted & desired) == desired)
            return TRUE;
    }
    return FALSE;
}

/* the rights of a handle as its type names them. a type that names none for the generic ones gives them all. */
ACCESS_MASK ObHandleRights(PVOID object, ACCESS_MASK granted)
{
    const OBJECT_TYPE *type = OBJECT_TO_HEADER(object)->Type;
    if (!(granted & GENERIC_RIGHTS))
        return granted;
    return type->Init.GenericMapping[3] ? own_rights(type, granted) : ~0u;
}

NTSTATUS ObReferenceHandleAccess(HANDLE handle, ACCESS_MASK desired, POBJECT_TYPE type, KPROCESSOR_MODE mode,
                                 PVOID *object, PCSTR service)
{
    ACCESS_MASK granted = 0;
    NTSTATUS status = ObReferenceHandle(handle, type, mode, object, &granted);
    if (NT_SUCCESS(status) && !ObHandleAllows(*object, granted, desired, mode, service)) {
        ObDereferenceObject(*object);
        *object = nullptr;
        status = STATUS_ACCESS_DENIED;
    }
    return status;
}

/*
 * an object of either type, or with no type given any object that can be waited on. a handle without the
 * rights gives nothing, and the service that takes over answers for it.
 */
PVOID ObReferenceHandleFast(HANDLE handle, ACCESS_MASK access, POBJECT_TYPE type, POBJECT_TYPE other)
{
    /* pseudo handles and kernel handles have these bits. */
    if (!handle || (ULONG_PTR)handle >> 31)
        return nullptr;
    PHANDLE_TABLE table = &PsCurrentProcess()->HandleTable;
    ULONG_PTR index = HANDLE_TO_INDEX(handle);
    PVOID object = nullptr;
    ULONG64 state = ObLockHandleTable(table);
    if (index < table->Capacity && table->Entries[index].Object) {
        object = table->Entries[index].Object;
        POBJECT_TYPE found = OBJECT_TO_HEADER(object)->Type;
        if ((table->Entries[index].GrantedAccess & access) != access)
            object = nullptr;
        else if (type ? found == type || found == other : found->Init.Waitable || found->Init.WaitObject)
            ObReferenceObject(object);
        else
            object = nullptr;
    }
    ObUnlockHandleTable(table, state);
    return object;
}

NTSTATUS ObReferenceHandle(HANDLE handle, POBJECT_TYPE type, KPROCESSOR_MODE mode, PVOID *object,
                           ACCESS_MASK *granted)
{
    if (handle == NtCurrentProcess()) {
        PVOID p = PsCurrentProcess();
        if (type && type != PsProcessTypeObject)
            return STATUS_OBJECT_TYPE_MISMATCH;
        ObReferenceObject(p);
        *object = p;
        if (granted)
            *granted = PROCESS_ALL_ACCESS;
        return STATUS_SUCCESS;
    }
    if (handle == NtCurrentThread()) {
        PVOID t = PsCurrentThread();
        if (type && type != PsThreadTypeObject)
            return STATUS_OBJECT_TYPE_MISMATCH;
        ObReferenceObject(t);
        *object = t;
        if (granted)
            *granted = THREAD_ALL_ACCESS;
        return STATUS_SUCCESS;
    }
    PEPROCESS owner;
    PHANDLE_TABLE table = table_for(handle, mode, &owner);
    ULONG_PTR index = HANDLE_TO_INDEX(handle);
    ULONG64 state = ObLockHandleTable(table);
    if (!handle || index >= table->Capacity || !table->Entries[index].Object) {
        ObUnlockHandleTable(table, state);
        return invalid_handle(handle, mode);
    }
    PVOID obj = table->Entries[index].Object;
    ACCESS_MASK access = table->Entries[index].GrantedAccess;
    if (type && OBJECT_TO_HEADER(obj)->Type != type) {
        ObUnlockHandleTable(table, state);
        return STATUS_OBJECT_TYPE_MISMATCH;
    }
    ObReferenceObject(obj);
    ObUnlockHandleTable(table, state);
    *object = obj;
    if (granted)
        *granted = access;
    return STATUS_SUCCESS;
}

typedef struct _OBJECT_HANDLE_INFORMATION {
  ULONG HandleAttributes;
  ACCESS_MASK GrantedAccess;
} OBJECT_HANDLE_INFORMATION, *POBJECT_HANDLE_INFORMATION;

static NTSTATUS reference_handle_with_info(HANDLE handle, ACCESS_MASK desired,
                                           POBJECT_TYPE type,
                                           KPROCESSOR_MODE mode, PVOID *object,
                                           POBJECT_HANDLE_INFORMATION info,
                                           PCSTR service)
{
  ULONG attrs = 0;
  ACCESS_MASK granted = 0;
  if (handle == NtCurrentProcess()) {
    PVOID p = PsCurrentProcess();
    if (type && type != PsProcessTypeObject)
      return STATUS_OBJECT_TYPE_MISMATCH;
    granted = PROCESS_ALL_ACCESS;
    if (info) {
      info->HandleAttributes = 0;
      info->GrantedAccess = granted;
    }
    if (!ObHandleAllows(p, granted, desired, mode, service)) {
      *object = nullptr;
      return STATUS_ACCESS_DENIED;
    }
    ObReferenceObject(p);
    *object = p;
    return STATUS_SUCCESS;
  }
  if (handle == NtCurrentThread()) {
    PVOID t = PsCurrentThread();
    if (type && type != PsThreadTypeObject)
      return STATUS_OBJECT_TYPE_MISMATCH;
    granted = THREAD_ALL_ACCESS;
    if (info) {
      info->HandleAttributes = 0;
      info->GrantedAccess = granted;
    }
    if (!ObHandleAllows(t, granted, desired, mode, service)) {
      *object = nullptr;
      return STATUS_ACCESS_DENIED;
    }
    ObReferenceObject(t);
    *object = t;
    return STATUS_SUCCESS;
  }
  PEPROCESS owner;
  PHANDLE_TABLE table = table_for(handle, mode, &owner);
  ULONG_PTR index = HANDLE_TO_INDEX(handle);
  ULONG64 state = ObLockHandleTable(table);
  if (!handle || index >= table->Capacity || !table->Entries[index].Object) {
    ObUnlockHandleTable(table, state);
    return invalid_handle(handle, mode);
  }
  PVOID obj = table->Entries[index].Object;
  granted = table->Entries[index].GrantedAccess;
  attrs = table->Entries[index].Attributes;
  if (type && OBJECT_TO_HEADER(obj)->Type != type) {
    ObUnlockHandleTable(table, state);
    return STATUS_OBJECT_TYPE_MISMATCH;
  }
  if (info) {
    info->HandleAttributes = attrs;
    info->GrantedAccess = granted;
  }
  if (!ObHandleAllows(obj, granted, desired, mode, service)) {
    ObUnlockHandleTable(table, state);
    *object = nullptr;
    return STATUS_ACCESS_DENIED;
  }
  ObReferenceObject(obj);
  ObUnlockHandleTable(table, state);
  *object = obj;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ObReferenceObjectByHandle(HANDLE handle, ACCESS_MASK access,
                                         POBJECT_TYPE type,
                                         KPROCESSOR_MODE mode, PVOID *object,
                                         PVOID info)
{
  return reference_handle_with_info(handle, access, type, mode, object,
                                    (POBJECT_HANDLE_INFORMATION)info,
                                    "ObReferenceObjectByHandle");
}

NTSTATUS NTAPI ObReferenceObjectByHandleWithTag(HANDLE handle,
                                                ACCESS_MASK access,
                                                POBJECT_TYPE type,
                                                KPROCESSOR_MODE mode, ULONG tag,
                                                PVOID *object, PVOID info)
{
  (void)tag;
  return reference_handle_with_info(handle, access, type, mode, object,
                                    (POBJECT_HANDLE_INFORMATION)info,
                                    "ObReferenceObjectByHandleWithTag");
}

static void close_object_handle(PEPROCESS process, PVOID object)
{
    OBJECT_HEADER *header = OBJECT_TO_HEADER(object);
    LONG_PTR remaining = __atomic_sub_fetch(&header->HandleCount, 1, __ATOMIC_ACQ_REL);
    __atomic_sub_fetch(&header->Type->TotalHandles, 1, __ATOMIC_RELAXED);
    if (header->Type->Init.CloseProcedure)
        header->Type->Init.CloseProcedure(process, object, (ULONG)remaining + 1);
    if (!remaining)
        ObpDeleteNameCheck(object);
    ObDereferenceObject(object);
}

static NTSTATUS close_in_table(PEPROCESS process, PHANDLE_TABLE table, ULONG_PTR index)
{
    ULONG64 state = ObLockHandleTable(table);
    if (index >= table->Capacity || !table->Entries[index].Object) {
        ObUnlockHandleTable(table, state);
        return STATUS_INVALID_HANDLE;
    }
    PVOID obj = table->Entries[index].Object;
    table->Entries[index].Object = nullptr;
    win_handle_set(table, (ULONG)index, nullptr, 0, 0);
    table->Count--;
    if (index < table->FirstFree)
        table->FirstFree = (ULONG)index;
    ObUnlockHandleTable(table, state);

    close_object_handle(process, obj);
    return STATUS_SUCCESS;
}

/*
 * NtClose of ntoskrnl raises for an invalid handle under strict handle checks only while the table has the
 * flag of class 71, which NtSetInformationProcess clears and sets. every other service raises whatever the flag.
 * measured on windows 11: the null handle fails and never raises.
 */
static NTSTATUS invalid_close(PHANDLE_TABLE table, HANDLE handle, KPROCESSOR_MODE mode)
{
    return table->RaiseOnInvalidClose ? invalid_handle(handle, mode) : STATUS_INVALID_HANDLE;
}

NTSTATUS ObCloseHandle(HANDLE handle, KPROCESSOR_MODE mode)
{
    if (handle == NtCurrentProcess() || handle == NtCurrentThread())
        return STATUS_SUCCESS;
    /* measured on windows 11: the values -3 to -6 of a program close with success too, there is nothing behind them. */
    if (mode == UserMode && (LONG_PTR)handle < 0 && (LONG_PTR)handle >= -6)
        return STATUS_SUCCESS;
    PEPROCESS owner;
    PHANDLE_TABLE table = table_for(handle, mode, &owner);
    ULONG_PTR index = HANDLE_TO_INDEX(handle);
    /* a protected handle stays open, though process exit still closes it. */
    ULONG64 state = ObLockHandleTable(table);
    BOOLEAN protected = index < table->Capacity && table->Entries[index].Object &&
                        (table->Entries[index].Attributes & OBJ_PROTECT_CLOSE);
    ObUnlockHandleTable(table, state);
    if (protected)
        return STATUS_HANDLE_NOT_CLOSABLE;
    NTSTATUS status = close_in_table(owner, table, index);
    return status == STATUS_INVALID_HANDLE ? invalid_close(table, handle, mode) : status;
}

typedef struct OBJECT_HANDLE_FLAGS {
    BOOLEAN Inherit;
    BOOLEAN ProtectFromClose;
} OBJECT_HANDLE_FLAGS;

static NTSTATUS handle_flags(HANDLE handle, OBJECT_HANDLE_FLAGS *flags,
                             BOOLEAN set, ACCESS_MASK *granted)
{
  if ((LONG_PTR)handle < 0 && (LONG_PTR)handle >= -6) {
    if (set)
      return STATUS_ACCESS_DENIED;
    if (handle == NtCurrentProcess() || handle == NtCurrentThread()) {
      flags->Inherit = FALSE;
      flags->ProtectFromClose = FALSE;
      if (granted)
        *granted = handle == NtCurrentProcess() ? PROCESS_ALL_ACCESS
                                                : THREAD_ALL_ACCESS;
      return STATUS_SUCCESS;
    }
    return STATUS_INVALID_HANDLE;
  }

  PEPROCESS owner;
  PHANDLE_TABLE table = table_for(handle, KeGetPreviousMode(), &owner);
  ULONG_PTR index = HANDLE_TO_INDEX(handle);
  ULONG64 state = ObLockHandleTable(table);

  if (index >= table->Capacity || !table->Entries[index].Object) {
    ObUnlockHandleTable(table, state);
    return set ? STATUS_ACCESS_DENIED : STATUS_INVALID_HANDLE;
  }

  HANDLE_TABLE_ENTRY *e = &table->Entries[index];
  if (set) {
    ULONG keep = e->Attributes & ~(ULONG)(OBJ_INHERIT | OBJ_PROTECT_CLOSE);
    e->Attributes = keep | (flags->Inherit ? OBJ_INHERIT : 0) |
                    (flags->ProtectFromClose ? OBJ_PROTECT_CLOSE : 0);
    win_handle_set(table, (ULONG)index, e->Object, e->GrantedAccess,
                   e->Attributes);
  }
  else {
    flags->Inherit = (e->Attributes & OBJ_INHERIT) != 0;
    flags->ProtectFromClose = (e->Attributes & OBJ_PROTECT_CLOSE) != 0;
  }

  if (granted)
    *granted = e->GrantedAccess;
  ObUnlockHandleTable(table, state);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtSetInformationObject(HANDLE handle, ULONG klass, PVOID info,
                                      ULONG length)
{
  if (klass == ObjectHandleFlagInformation) {
    OBJECT_HANDLE_FLAGS flags;

    if (length != sizeof(flags))
      return STATUS_INFO_LENGTH_MISMATCH;
    NTSTATUS status = KiCopyFromUser(&flags, info, sizeof(flags));
    return NT_SUCCESS(status) ? handle_flags(handle, &flags, TRUE, nullptr)
                              : status;
  }

  if (klass == 5 || klass == 6) {
    KPROCESSOR_MODE mode = KeGetPreviousMode();

    if (!SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, mode))
      return STATUS_PRIVILEGE_NOT_HELD;
    PVOID dir;
    NTSTATUS status =
        ObReferenceHandle(handle, ObDirectoryType, mode, &dir, nullptr);
    if (NT_SUCCESS(status))
      ObDereferenceObject(dir);
    return status;
  }

  return STATUS_INVALID_INFO_CLASS;
}

NTSTATUS NTAPI NtClose(HANDLE handle)
{
    return ObCloseHandle(handle, KeGetPreviousMode());
}

NTSTATUS NTAPI ZwClose(HANDLE handle)
{
    return ObCloseHandle(handle, KernelMode);
}

void ObKillProcessHandles(PEPROCESS process)
{
    PHANDLE_TABLE table = &process->HandleTable;
    ULONG64 state = ObLockHandleTable(table);
    PHANDLE_TABLE_ENTRY entries = table->Entries;
    ULONG capacity = table->Capacity;
    ULONG64 *win_l1 = table->WinL1;
    ULONG win_pages = table->WinPageCount;
    ULONG64 win_tc = table->TableCode;
    process->ObjectTable = nullptr;
    table->NextHandleNeedingPool = 0;
    table->TableCode = 0;
    table->WinL1 = nullptr;
    table->WinPageCount = 0;
    table->Entries = nullptr;
    table->Capacity = 0;
    table->Count = 0;
    table->FirstFree = 0;
    ObUnlockHandleTable(table, state);
    KIRQL irql;
    KeAcquireSpinLock(&g_handle_tables_lock, &irql);
    if (!IsListEmpty(&table->HandleTableList)) {
      RemoveEntryList(&table->HandleTableList);
      InitializeListHead(&table->HandleTableList);
    }
    KeReleaseSpinLock(&g_handle_tables_lock, irql);
    for (ULONG i = 0; i < capacity; i++)
        if (entries[i].Object)
            close_object_handle(process, entries[i].Object);
    if (entries)
        ExFreePool(entries);
    if (win_l1) {
      for (ULONG p = 0; p < win_pages; p++) {
        if (win_l1[p])
          ExFreePool((PVOID)(ULONG_PTR)win_l1[p]);
      }
      ExFreePool(win_l1);
    }
    else if (win_pages >= 1u && (win_tc & ~3ull)) {
      ExFreePool((PVOID)(ULONG_PTR)(win_tc & ~3ull));
    }
}

NTSTATUS NTAPI ObOpenObjectByName(POBJECT_ATTRIBUTES attributes, POBJECT_TYPE type, KPROCESSOR_MODE mode,
                                  PVOID access_state, ACCESS_MASK access, PVOID parse_context, PHANDLE handle)
{
    if (!attributes || !attributes->ObjectName)
        return STATUS_OBJECT_NAME_INVALID;
    PVOID object;
    NTSTATUS status = ObLookupObjectName(attributes->ObjectName, attributes->RootDirectory, attributes->Attributes,
                                         type, mode, parse_context, &object);
    if (!NT_SUCCESS(status))
        return status;
    ULONG attrs = attributes->Attributes;
    if (mode == UserMode)
        attrs &= ~OBJ_KERNEL_HANDLE;
    ACCESS_MASK granted;
    status = ObCheckOpenAccess(object, access, mode, &granted);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(object);
        return status;
    }
    return ObInsertObject(object, granted, attrs, handle);
}

NTSTATUS NTAPI ObOpenObjectByPointer(PVOID object, ULONG attributes,
                                     PVOID access_state, ACCESS_MASK access,
                                     POBJECT_TYPE type, KPROCESSOR_MODE mode,
                                     PHANDLE handle)
{
  if (type && OBJECT_TO_HEADER(object)->Type != type)
    return STATUS_OBJECT_TYPE_MISMATCH;
  access = ObMapGenericAccess(OBJECT_TO_HEADER(object)->Type, access);
  ObReferenceObject(object);
  if (mode == UserMode)
    attributes &= ~OBJ_KERNEL_HANDLE;
  return ObInsertObject(object, access, attributes, handle);
}

#define DUPLICATE_CLOSE_SOURCE 0x00000001
#define DUPLICATE_SAME_ACCESS 0x00000002
#define DUPLICATE_SAME_ATTRIBUTES 0x00000004

typedef struct OB_DUPLICATE_SOURCE {
  PEPROCESS Owner; /* of the table the handle is in, none for a pseudo one. */
  PVOID Object;
  ACCESS_MASK Granted;
  ULONG Attributes;
} OB_DUPLICATE_SOURCE;

/*
 * ObDuplicateObject: the process pseudo handle names the source process, while
 * the thread one is the calling thread whatever the source process.
 */
static NTSTATUS reference_source(PEPROCESS process, HANDLE handle,
                                 KPROCESSOR_MODE mode, OB_DUPLICATE_SOURCE *out)
{
  *out = (OB_DUPLICATE_SOURCE){};
  if (handle == NtCurrentProcess() || handle == NtCurrentThread()) {
    BOOLEAN thread = handle == NtCurrentThread();
    out->Object = thread ? (PVOID)PsCurrentThread() : (PVOID)process;
    out->Granted = thread ? THREAD_ALL_ACCESS : PROCESS_ALL_ACCESS;
    ObReferenceObject(out->Object);
    return STATUS_SUCCESS;
  }

  if ((LONG)(LONG_PTR)handle < 0) {
    if (mode == UserMode)
      return STATUS_INVALID_HANDLE;
    process = PsInitialSystemProcess;
  }

  PHANDLE_TABLE table = &process->HandleTable;
  ULONG_PTR index = HANDLE_TO_INDEX(handle);
  ULONG64 state = ObLockHandleTable(table);
  NTSTATUS status = STATUS_SUCCESS;
  if (!table->Entries)
    status = STATUS_PROCESS_IS_TERMINATING;
  else if (!handle || index >= table->Capacity || !table->Entries[index].Object)
    status = STATUS_INVALID_HANDLE;
  else {
    out->Owner = process;
    out->Object = table->Entries[index].Object;
    out->Granted = table->Entries[index].GrantedAccess;
    out->Attributes = table->Entries[index].Attributes;
    ObReferenceObject(out->Object);
  }
  ObUnlockHandleTable(table, state);
  return status;
}

static NTSTATUS duplicate_access(PVOID object, ACCESS_MASK granted,
                                 ACCESS_MASK wanted, KPROCESSOR_MODE mode,
                                 ACCESS_MASK *access)
{
  const OBJECT_TYPE *type = OBJECT_TO_HEADER(object)->Type;
  if (wanted & MAXIMUM_ALLOWED)
    wanted = (wanted & ~MAXIMUM_ALLOWED) | granted;
  else
    wanted = ObMapGenericAccess(OBJECT_TO_HEADER(object)->Type, wanted);

  /* a sandbox asks for synchronization rights that a mutex does not have. */
  if (type->Init.ValidAccessMask)
    wanted &= type->Init.ValidAccessMask | ACCESS_SYSTEM_SECURITY;

  /*
   * the rights beyond those of the source are checked as an open checks them.
   * a section keeps to its source, so a read-only one never becomes writable.
   */
  if (mode == UserMode && (wanted & ~granted)) {
    SD_BLOB *sd = nullptr;
    /* keys and files check their own descriptor, nothing to repeat here. */
    if (type != MmSectionType && type->Init.GenericMapping[3] &&
        !type->Init.GetSecurity)
      ObReferenceSecurity(object, &sd);
    if (!sd)
      return STATUS_ACCESS_DENIED;

    ACCESS_MASK more;
    NTSTATUS status =
      ObCheckOpenAccess(object, wanted & ~granted, UserMode, &more);
    SeSdDereference(sd);
    if (!NT_SUCCESS(status))
      return STATUS_ACCESS_DENIED;
  }

  *access = wanted;
  return STATUS_SUCCESS;
}

static BOOLEAN table_gone(PEPROCESS process)
{
  ULONG64 state = ObLockHandleTable(&process->HandleTable);
  BOOLEAN gone = process->HandleTable.Entries == nullptr;
  ObUnlockHandleTable(&process->HandleTable, state);
  return gone;
}

NTSTATUS ObDuplicateHandle(PEPROCESS source_process, HANDLE source,
                           PEPROCESS target_process, PHANDLE target,
                           ACCESS_MASK access, ULONG attributes, ULONG options)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == KernelMode && (attributes & OBJ_KERNEL_HANDLE))
    target_process = PsInitialSystemProcess;

  OB_DUPLICATE_SOURCE from;
  NTSTATUS status = reference_source(source_process, source, mode, &from);
  if (!NT_SUCCESS(status))
    return status;

  if (options & DUPLICATE_SAME_ATTRIBUTES)
    attributes = from.Attributes;
  attributes &= ~OBJ_KERNEL_HANDLE;
  if (target_process == PsInitialSystemProcess)
    attributes |= OBJ_KERNEL_HANDLE;

  BOOLEAN created = FALSE;
  if (!target_process)
    status = (options & DUPLICATE_CLOSE_SOURCE) ? STATUS_SUCCESS
                                                : STATUS_INVALID_PARAMETER;
  else if (table_gone(target_process))
    status = STATUS_PROCESS_IS_TERMINATING;
  else {
    ACCESS_MASK granted = from.Granted;
    if (!(options & DUPLICATE_SAME_ACCESS))
      status = duplicate_access(from.Object, from.Granted, access, mode,
                                &granted);
    if (NT_SUCCESS(status) && target) {
      status = ObpCreateDuplicateHandle(source_process, target_process,
                                        from.Object, granted, attributes,
                                        target);
      created = NT_SUCCESS(status);
    }
  }
  if (!created)
    ObDereferenceObject(from.Object);

  /* the source closes even when the duplicate failed. */
  if ((options & DUPLICATE_CLOSE_SOURCE) && from.Owner &&
      !(from.Attributes & OBJ_PROTECT_CLOSE))
    close_in_table(from.Owner, &from.Owner->HandleTable,
                   HANDLE_TO_INDEX(source));
  return status;
}

NTSTATUS NTAPI NtDuplicateObject(HANDLE source_process_handle, HANDLE source, HANDLE target_process_handle,
                                 PHANDLE target, ACCESS_MASK access, ULONG attributes, ULONG options)
{
    PEPROCESS sp, tp = nullptr;
    NTSTATUS status = PsReferenceProcessHandle(source_process_handle, PROCESS_DUP_HANDLE, &sp);
    if (!NT_SUCCESS(status))
        return status;
    if (target_process_handle) {
        status = PsReferenceProcessHandle(target_process_handle, PROCESS_DUP_HANDLE, &tp);
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(sp);
            return status;
        }
    }
    HANDLE h = nullptr;
    status = ObDuplicateHandle(sp, source, tp, target ? &h : nullptr, access, attributes, options);
    if (target && (NT_SUCCESS(status) || status == STATUS_PROCESS_IS_TERMINATING)) {
      if (KeGetPreviousMode() == UserMode) {
        NTSTATUS copy = KiCopyToUser(target, &h, sizeof(h));
        if (!NT_SUCCESS(copy))
          status = copy;
      }
      else {
        *target = h;
      }
    }
    ObDereferenceObject(sp);
    if (tp)
        ObDereferenceObject(tp);
    return status;
}

/* -------------------------------------------------------- object apis */

static NTSTATUS capture_attributes(POBJECT_ATTRIBUTES user, POBJECT_ATTRIBUTES copy, PUNICODE_STRING name)
{
    name->Buffer = nullptr;
    if (!user) {
        memset(copy, 0, sizeof(*copy));
        return STATUS_SUCCESS;
    }
    if (KeGetPreviousMode() == UserMode) {
        if (!NT_SUCCESS(KiCopyFromUser(copy, user, sizeof(*copy))))
            return STATUS_ACCESS_VIOLATION;
    } else {
        *copy = *user;
    }
    if (copy->ObjectName) {
        NTSTATUS status = KiCaptureUnicodeString(name, copy->ObjectName);
        if (!NT_SUCCESS(status))
            return status;
        copy->ObjectName = name;
    }
    return STATUS_SUCCESS;
}

NTSTATUS ObCaptureObjectAttributes(POBJECT_ATTRIBUTES user, POBJECT_ATTRIBUTES copy, PUNICODE_STRING name)
{
    return capture_attributes(user, copy, name);
}

NTSTATUS ObStoreHandle(PHANDLE user_handle, HANDLE handle)
{
    if (KeGetPreviousMode() == UserMode) {
        NTSTATUS status = KiCopyToUser(user_handle, &handle, sizeof(handle));
        if (!NT_SUCCESS(status))
            NtClose(handle);
        return status;
    }
    *user_handle = handle;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtCreateDirectoryObject(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = capture_attributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    POBJECT_DIRECTORY dir;
    status = ObCreateObject(ObDirectoryType, &oa, KeGetPreviousMode(), sizeof(OBJECT_DIRECTORY), (PVOID *)&dir);
    if (NT_SUCCESS(status)) {
        memset(dir, 0, sizeof(*dir));
        HANDLE h;
        status = ObInsertObjectNamed(dir, &oa, access, KeGetPreviousMode(), &h);
        if (NT_SUCCESS(status))
            status = ObStoreHandle(handle, h) == STATUS_SUCCESS ? status : STATUS_ACCESS_VIOLATION;
    }
    KiFreeCapturedString(&name);
    return status;
}

NTSTATUS NTAPI NtCreateDirectoryObjectEx(PHANDLE handle, ACCESS_MASK access,
                                         POBJECT_ATTRIBUTES attributes,
                                         HANDLE shadow_directory, ULONG flags)
{
  if (flags & ~1u)
    return STATUS_INVALID_PARAMETER;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  POBJECT_DIRECTORY shadow = nullptr;
  if (shadow_directory) {
    NTSTATUS st = ObReferenceHandleFor(shadow_directory, DIRECTORY_QUERY,
                                       ObDirectoryType, mode,
                                       (PVOID *)&shadow);
    if (!NT_SUCCESS(st))
      return st;
  }

  NTSTATUS status = NtCreateDirectoryObject(handle, access, attributes);
  if (shadow)
    ObDereferenceObject(shadow);
  return status;
}

/*
 * a private namespace is a directory with no name, found by its boundary: the name and the sids of a boundary
 * descriptor. one namespace has a boundary while it lives and nobody deleted it.
 */
typedef struct OB_NAMESPACE {
    LIST_ENTRY Links;
    POBJECT_DIRECTORY Directory;
    ULONG Size;
    UCHAR Boundary[]; /* the entries of the descriptor, after its header. */
} OB_NAMESPACE;

#define BOUNDARY_HEADER 16
#define BOUNDARY_MAX 0x10000
#define BOUNDARY_NAME 1
#define BOUNDARY_IL 3

static LIST_ENTRY g_namespaces = {&g_namespaces, &g_namespaces};
static KSPIN_LOCK g_namespaces_lock;

/* the entries of a boundary descriptor from the caller, checked: one name, sids and at most one level. */
static NTSTATUS capture_boundary(PVOID user, PUCHAR *out, ULONG *size)
{
    ULONG head[4];
    if (!user)
        return STATUS_INVALID_PARAMETER;
    NTSTATUS status = KeGetPreviousMode() == UserMode ? KiCopyFromUser(head, user, sizeof(head))
                                                      : (memcpy(head, user, sizeof(head)), STATUS_SUCCESS);
    if (!NT_SUCCESS(status))
        return STATUS_ACCESS_VIOLATION;
    if (head[0] != 1 || head[2] < BOUNDARY_HEADER || head[2] > BOUNDARY_MAX)
        return STATUS_INVALID_PARAMETER;
    ULONG n = head[2] - BOUNDARY_HEADER;
    PUCHAR copy = ExAllocatePool2(POOL_FLAG_PAGED, n ? n : 1, 'sNbO');
    if (!copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    status = KeGetPreviousMode() == UserMode ? KiCopyFromUser(copy, (PUCHAR)user + BOUNDARY_HEADER, n)
                                             : (memcpy(copy, (PUCHAR)user + BOUNDARY_HEADER, n), STATUS_SUCCESS);
    ULONG names = 0, levels = 0, offset = 0, items = 0;
    while (NT_SUCCESS(status) && items < head[1]) {
        ULONG type, length;
        if (offset + 8 > n) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        memcpy(&type, copy + offset, 4);
        memcpy(&length, copy + offset + 4, 4);
        if (length < 8 || length > n - offset || type < BOUNDARY_NAME || type > BOUNDARY_IL) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        names += type == BOUNDARY_NAME;
        levels += type == BOUNDARY_IL;
        offset += (length + 7) & ~7u;
        items++;
    }
    if (NT_SUCCESS(status) && (names != 1 || levels > 1))
        status = STATUS_INVALID_PARAMETER;
    if (!NT_SUCCESS(status)) {
        ExFreePool(copy);
        return KeGetPreviousMode() == UserMode && status == STATUS_ACCESS_VIOLATION ? status : STATUS_INVALID_PARAMETER;
    }
    *out = copy;
    *size = offset > n ? n : offset;
    return STATUS_SUCCESS;
}

static OB_NAMESPACE *find_namespace(const UCHAR *boundary, ULONG size)
{
    for (LIST_ENTRY *e = g_namespaces.Flink; e != &g_namespaces; e = e->Flink) {
        OB_NAMESPACE *ns = CONTAINING_RECORD(e, OB_NAMESPACE, Links);
        if (ns->Size == size && !memcmp(ns->Boundary, boundary, size))
            return ns;
    }
    return nullptr;
}

void ObpForgetNamespace(POBJECT_DIRECTORY directory)
{
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_namespaces_lock);
    OB_NAMESPACE *ns = directory->Namespace;
    directory->Namespace = nullptr;
    if (ns && ns->Links.Flink)
        RemoveEntryList(&ns->Links);
    KeReleaseSpinLock(&g_namespaces_lock, irql);
    if (ns)
        ExFreePool(ns);
}

NTSTATUS NTAPI NtCreatePrivateNamespace(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                                        PVOID boundary_descriptor)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = capture_attributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR boundary = nullptr;
    ULONG size = 0;
    if (oa.ObjectName || oa.RootDirectory)
        status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status))
        status = capture_boundary(boundary_descriptor, &boundary, &size);
    OB_NAMESPACE *ns = nullptr;
    if (NT_SUCCESS(status)) {
        ns = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ns) + size, 'sNbO');
        status = ns ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    }
    POBJECT_DIRECTORY dir = nullptr;
    if (NT_SUCCESS(status)) {
        memset(ns, 0, sizeof(*ns));
        ns->Size = size;
        memcpy(ns->Boundary, boundary, size);
        status = ObCreateObject(ObDirectoryType, &oa, KeGetPreviousMode(), sizeof(OBJECT_DIRECTORY), (PVOID *)&dir);
    }
    if (NT_SUCCESS(status)) {
        memset(dir, 0, sizeof(*dir));
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_namespaces_lock);
        if (find_namespace(ns->Boundary, size)) {
            status = STATUS_OBJECT_NAME_COLLISION;
        } else {
            ns->Directory = dir;
            dir->Namespace = ns;
            InsertTailList(&g_namespaces, &ns->Links);
            ns = nullptr;
        }
        KeReleaseSpinLock(&g_namespaces_lock, irql);
        HANDLE h;
        if (NT_SUCCESS(status))
            status = ObInsertObjectNamed(dir, &oa, access, KeGetPreviousMode(), &h);
        else
            ObDereferenceObject(dir);
        if (NT_SUCCESS(status))
            status = ObStoreHandle(handle, h);
    }
    if (ns)
        ExFreePool(ns);
    if (boundary)
        ExFreePool(boundary);
    KiFreeCapturedString(&name);
    return status;
}

NTSTATUS NTAPI NtOpenPrivateNamespace(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                                      PVOID boundary_descriptor)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = capture_attributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR boundary = nullptr;
    ULONG size = 0;
    status = capture_boundary(boundary_descriptor, &boundary, &size);
    POBJECT_DIRECTORY dir = nullptr;
    if (NT_SUCCESS(status)) {
        KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_namespaces_lock);
        OB_NAMESPACE *ns = find_namespace(boundary, size);
        if (ns) {
            dir = ns->Directory;
            ObReferenceObject(dir);
        }
        KeReleaseSpinLock(&g_namespaces_lock, irql);
        status = dir ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
    }
    HANDLE h;
    if (NT_SUCCESS(status)) {
        /* the handle takes the reference. */
        status = ObCreateHandle(PsCurrentProcess(), dir, access, oa.Attributes & OBJ_INHERIT, &h);
        if (!NT_SUCCESS(status))
            ObDereferenceObject(dir);
    }
    if (NT_SUCCESS(status))
        status = ObStoreHandle(handle, h);
    if (boundary)
        ExFreePool(boundary);
    KiFreeCapturedString(&name);
    return status;
}

/* the namespace is no longer found by its boundary; what it holds lives on with its handles. */
NTSTATUS NTAPI NtDeletePrivateNamespace(HANDLE handle)
{
    POBJECT_DIRECTORY dir;
    ACCESS_MASK granted = 0;
    NTSTATUS status = ObReferenceHandle(handle, ObDirectoryType, KeGetPreviousMode(), (PVOID *)&dir, &granted);
    if (!NT_SUCCESS(status))
        return status;
    if (!(granted & 0x10000 /* DELETE */)) {
        ObDereferenceObject(dir);
        return STATUS_ACCESS_DENIED;
    }
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_namespaces_lock);
    OB_NAMESPACE *ns = dir->Namespace;
    if (ns && ns->Links.Flink) {
        RemoveEntryList(&ns->Links);
        ns->Links.Flink = ns->Links.Blink = nullptr;
    }
    KeReleaseSpinLock(&g_namespaces_lock, irql);
    ObDereferenceObject(dir);
    return ns ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

/*
 * directories, links and sections do not take OBJ_OPENLINK, which is of the registry.
 * the name is looked up without it first, so a name that is not found or cannot be followed tells that, and a
 * name that is found tells c000000d. the attribute is taken off here and the caller refuses what it opened.
 */
BOOLEAN ObRefuseOpenLink(POBJECT_ATTRIBUTES attributes)
{
    if (KeGetPreviousMode() != UserMode || !(attributes->Attributes & OBJ_OPENLINK))
        return FALSE;
    attributes->Attributes &= ~(ULONG)OBJ_OPENLINK;
    return TRUE;
}

NTSTATUS NTAPI NtOpenDirectoryObject(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = capture_attributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    BOOLEAN refused = ObRefuseOpenLink(&oa);
    HANDLE h;
    status = ObOpenObjectByName(&oa, ObDirectoryType, KeGetPreviousMode(), nullptr, access, nullptr, &h);
    if (NT_SUCCESS(status) && refused) {
        NtClose(h);
        status = STATUS_INVALID_PARAMETER;
    }
    if (NT_SUCCESS(status))
        status = ObStoreHandle(handle, h);
    KiFreeCapturedString(&name);
    return status;
}

NTSTATUS NTAPI NtOpenSymbolicLinkObject(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = capture_attributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    /* the type opens a link itself rather than what it names. a program may not ask for that, see ObRefuseOpenLink. */
    BOOLEAN refused = ObRefuseOpenLink(&oa);
    oa.Attributes |= OBJ_OPENLINK;
    HANDLE h;
    status = ObOpenObjectByName(&oa, ObSymbolicLinkType, KeGetPreviousMode(), nullptr, access, nullptr, &h);
    if (NT_SUCCESS(status) && refused) {
        NtClose(h);
        status = STATUS_INVALID_PARAMETER;
    }
    if (NT_SUCCESS(status))
        status = ObStoreHandle(handle, h);
    KiFreeCapturedString(&name);
    return status;
}

NTSTATUS NTAPI NtCreateSymbolicLinkObject(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                                          PUNICODE_STRING target)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name, captured;
    NTSTATUS status = capture_attributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    status = KiCaptureUnicodeString(&captured, target);
    if (!NT_SUCCESS(status)) {
        KiFreeCapturedString(&name);
        return status;
    }
    POBJECT_SYMBOLIC_LINK link;
    status = ObCreateObject(ObSymbolicLinkType, &oa, KeGetPreviousMode(), sizeof(OBJECT_SYMBOLIC_LINK), (PVOID *)&link);
    if (NT_SUCCESS(status)) {
        /* the link owns its target. ObCreateObject left the body uninitialized. */
        link->Target.Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, captured.Length + sizeof(WCHAR), KI_TAG('O', 'b', 'S', 'l'));
        if (!link->Target.Buffer) {
            link->Target.Length = link->Target.MaximumLength = 0;
            ObDereferenceObject(link);
            status = STATUS_INSUFFICIENT_RESOURCES;
        } else {
            if (captured.Length)
                memcpy(link->Target.Buffer, captured.Buffer, captured.Length);
            link->Target.Buffer[captured.Length / sizeof(WCHAR)] = 0;
            link->Target.Length = captured.Length;
            link->Target.MaximumLength = (USHORT)(captured.Length + sizeof(WCHAR));
            KeQuerySystemTime(&link->CreationTime);
            HANDLE h;
            status = ObInsertObjectNamed(link, &oa, access, KeGetPreviousMode(), &h);
            if (NT_SUCCESS(status))
                status = ObStoreHandle(handle, h);
        }
    }
    KiFreeCapturedString(&captured);
    KiFreeCapturedString(&name);
    return status;
}

NTSTATUS NTAPI NtMakeTemporaryObject(HANDLE handle)
{
    PVOID object;
    ACCESS_MASK granted;
    NTSTATUS status = ObReferenceHandle(handle, nullptr, KeGetPreviousMode(), &object, &granted);
    if (!NT_SUCCESS(status))
        return status;
    if (KeGetPreviousMode() == UserMode && !(granted & DELETE)) {
        ObDereferenceObject(object);
        return STATUS_ACCESS_DENIED;
    }
    ObMakeTemporaryObject(object);
    ObDereferenceObject(object);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtMakePermanentObject(HANDLE handle)
{
  extern BOOLEAN SepSinglePrivilegeCheck(ULONG privilege, KPROCESSOR_MODE mode);
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!SepSinglePrivilegeCheck(16 /* SE_CREATE_PERMANENT_PRIVILEGE */, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  PVOID object;
  NTSTATUS status = ObReferenceHandle(handle, nullptr, mode, &object, nullptr);
  if (!NT_SUCCESS(status))
    return status;

  OBJECT_HEADER *h = OBJECT_TO_HEADER(object);
  if (!(__atomic_fetch_or(&h->Flags, OB_FLAG_PERMANENT, __ATOMIC_ACQ_REL) &
        OB_FLAG_PERMANENT)) {
    ObReferenceObject(object);
  }
  ObDereferenceObject(object);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtSetInformationSymbolicLink(HANDLE handle, ULONG klass,
                                            PVOID info, ULONG length)
{
  if (klass != 1 && klass != 2)
    return STATUS_INVALID_INFO_CLASS;
  if (!info || length < sizeof(ULONG))
    return STATUS_INFO_LENGTH_MISMATCH;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  ULONG val = 0;
  if (mode == UserMode) {
    if (!NT_SUCCESS(KiCopyFromUser(&val, info, sizeof(val))))
      return STATUS_ACCESS_VIOLATION;
  }
  else {
    val = *(PULONG)info;
  }
  (void)val;

  POBJECT_SYMBOLIC_LINK link;
  NTSTATUS status = ObReferenceHandleFor(handle, SYMBOLIC_LINK_ALL_ACCESS,
                                         ObSymbolicLinkType, mode,
                                         (PVOID *)&link);
  if (!NT_SUCCESS(status))
    return status;
  ObDereferenceObject(link);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtQuerySymbolicLinkObject(HANDLE handle, PUNICODE_STRING target, PULONG returned)
{
    POBJECT_SYMBOLIC_LINK link;
    NTSTATUS status = ObReferenceHandleFor(handle, SYMBOLIC_LINK_QUERY, ObSymbolicLinkType, KeGetPreviousMode(), &link);
    if (!NT_SUCCESS(status))
        return status;
    UNICODE_STRING out;
    status = KiCopyFromUser(&out, target, sizeof(out));
    if (NT_SUCCESS(status)) {
        /*
         * a caller that takes the length is told the target with its nul, needs the room
         * of both and gets both. one that does not needs the room of the characters only.
         */
        ULONG need = returned ? link->Target.MaximumLength : link->Target.Length;
        if (returned)
            KiCopyToUser(returned, &need, sizeof(need));
        if (need > out.MaximumLength) {
            status = STATUS_BUFFER_TOO_SMALL;
        } else {
            status = KiCopyToUser(out.Buffer, link->Target.Buffer, need);
            out.Length = link->Target.Length;
            if (NT_SUCCESS(status))
                status = KiCopyToUser(target, &out, sizeof(out));
        }
    }
    ObDereferenceObject(link);
    return status;
}

/* no right is needed, a pseudo handle is the object it stands for. */
NTSTATUS NTAPI NtCompareObjects(HANDLE first, HANDLE second)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    PVOID a, b;
    NTSTATUS status = ObReferenceHandle(first, nullptr, mode, &a, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    status = ObReferenceHandle(second, nullptr, mode, &b, nullptr);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(a);
        return status;
    }
    status = a == b ? STATUS_SUCCESS : STATUS_NOT_SAME_OBJECT;
    ObDereferenceObject(b);
    ObDereferenceObject(a);
    return status;
}

NTSTATUS ObpCaptureNameString(PVOID object, PUNICODE_STRING name);

static BOOLEAN object_has_queryable_name(const OBJECT_HEADER *h)
{
  return h->Type == IoFileObjectTypeObject || h->Type == CmKeyType ||
         h->Directory != nullptr;
}

NTSTATUS NTAPI NtQueryObject(HANDLE handle, OBJECT_INFORMATION_CLASS klass, PVOID info, ULONG length,
                             PULONG returned)
{
    /* windows probes the buffer, then the return length, before it looks at the handle or the class. */
    NTSTATUS status = KiProbeQueryBuffer(info, length, klass == ObjectHandleFlagInformation ? 1 : sizeof(ULONG), TRUE);
    if (NT_SUCCESS(status))
        status = KiProbeReturnLength(returned);
    if (!NT_SUCCESS(status))
        return status;
    /* the table of all types needs no handle. */
    if ((ULONG)klass == 3 /* ObjectTypesInformation */)
        return ObQueryAllTypesInformation(info, length, returned);
    PVOID object;
    status = ObReferenceHandle(handle, nullptr, KeGetPreviousMode(), &object, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    if (klass == ObjectNameInformation) {
      UNICODE_STRING name = {};
      if (object_has_queryable_name(OBJECT_TO_HEADER(object)))
        status = ObpCaptureNameString(object, &name);
      if (!NT_SUCCESS(status)) {
        ObDereferenceObject(object);
        return status;
      }

      OBJECT_NAME_INFORMATION oni = {};
      ULONG need = (ULONG)sizeof(oni) + name.MaximumLength;
      if (length < need) {
        if (OBJECT_TO_HEADER(object)->Type == IoFileObjectTypeObject &&
            length >= sizeof(oni))
          status = STATUS_BUFFER_OVERFLOW;
        else
          status = STATUS_INFO_LENGTH_MISMATCH;
      }
      else {
        if (name.Length) {
          oni.Name.Length = name.Length;
          oni.Name.MaximumLength = name.MaximumLength;
          oni.Name.Buffer = (PWSTR)((PUCHAR)info + sizeof(oni));
        }
        status = KiCopyToUser(info, &oni, sizeof(oni));
        if (NT_SUCCESS(status))
          status = KiCopyToUser(oni.Name.Buffer, name.Buffer,
                                name.MaximumLength);
      }
      if (returned)
        KiCopyToUser(returned, &need, sizeof(need));
      KiFreeCapturedString(&name);
    }
    else if (klass == ObjectHandleFlagInformation ||
             klass == ObjectBasicInformation) {
      if (klass == ObjectBasicInformation && length != 56) {
        ObDereferenceObject(object);
        return STATUS_INFO_LENGTH_MISMATCH;
      }

      OBJECT_HANDLE_FLAGS flags = {};
      ACCESS_MASK granted = 0;
      status = handle_flags(handle, &flags, FALSE, &granted);

      struct {
        ULONG Attributes;
        ACCESS_MASK GrantedAccess;
        ULONG HandleCount, PointerCount, PagedPoolCharge, NonPagedPoolCharge;
        ULONG Reserved[3];
        ULONG NameInfoSize, TypeInfoSize, SecurityDescriptorSize;
        LARGE_INTEGER CreationTime;
      } basic = {};

      if (NT_SUCCESS(status)) {
        OBJECT_HEADER *h = OBJECT_TO_HEADER(object);
        basic.Attributes = (flags.Inherit ? OBJ_INHERIT : 0) |
                           (flags.ProtectFromClose ? OBJ_PROTECT_CLOSE : 0);
        if (h->Flags & OB_FLAG_PERMANENT)
          basic.Attributes |= OBJ_PERMANENT;
        if (h->Flags & OB_FLAG_EXCLUSIVE)
          basic.Attributes |= OBJ_EXCLUSIVE;
        if (object_has_queryable_name(h)) {
          UNICODE_STRING name;
          ObpQueryNameString(object, &name, nullptr, 0);
          if (name.Length)
            basic.NameInfoSize = (ULONG)sizeof(name) + name.MaximumLength;
        }
        if (h->Type)
          basic.TypeInfoSize = 0x68 + h->Type->Name.Length + sizeof(WCHAR);
        if (granted & READ_CONTROL) {
          SD_BLOB *sd = nullptr;
          if (NT_SUCCESS(ObReferenceSecurity(object, &sd)) && sd) {
            ULONG sd_len = 0;
            SeSdQuery(0xF, sd, nullptr, &sd_len);
            basic.SecurityDescriptorSize = sd_len;
            SeSdDereference(sd);
          }
        }
        if (h->Type == ObSymbolicLinkType)
          basic.CreationTime = ((POBJECT_SYMBOLIC_LINK)object)->CreationTime;
        basic.GrantedAccess = granted;
        basic.HandleCount = (ULONG)h->HandleCount;
        basic.PointerCount = (ULONG)h->PointerCount;
      }

      const void *out = klass == ObjectBasicInformation ? (const void *)&basic
                                                        : (const void *)&flags;
      ULONG need =
          klass == ObjectBasicInformation ? sizeof(basic) : sizeof(flags);

      if (NT_SUCCESS(status))
        status = length < need ? STATUS_INFO_LENGTH_MISMATCH
                               : KiCopyToUser(info, out, need);
      if (returned &&
          (NT_SUCCESS(status) || status == STATUS_INFO_LENGTH_MISMATCH))
        KiCopyToUser(returned, &need, sizeof(need));
    } else if (klass == ObjectTypeInformation) {
        status = ObQueryTypeInformation(OBJECT_TO_HEADER(object)->Type, info, length, returned);
    } else {
        status = STATUS_INVALID_INFO_CLASS;
    }
    ObDereferenceObject(object);
    return status;
}

/*
 * ExEnumHandleTable: each handle as windows' HANDLE_TABLE_ENTRY, its object header taken to be 0x30 bytes before the
 * body as windows has it, until the callback returns TRUE. access the callback takes away from the entry is taken
 * from the handle.
 */
typedef BOOLEAN(NTAPI *EX_ENUMERATE_HANDLE_ROUTINE)(PHANDLE_TABLE table, WIN_HANDLE_TABLE_ENTRY *entry, HANDLE handle,
                                                    PVOID context);

BOOLEAN NTAPI ExEnumHandleTable(PHANDLE_TABLE table, EX_ENUMERATE_HANDLE_ROUTINE routine, PVOID context, PHANDLE found)
{
    if (!table || !routine)
        return FALSE;
    if ((PVOID)table == PsWinCidTable())
        return PsEnumWinCidTable((PVOID)routine, context, found);
    for (ULONG index = 0;; index++) {
        ULONG64 state = ObLockHandleTable(table);
        if (!table->Entries || index >= table->Capacity) {
            ObUnlockHandleTable(table, state);
            return FALSE;
        }
        PVOID object = table->Entries[index].Object;
        ACCESS_MASK access = table->Entries[index].GrantedAccess;
        ULONG attributes = table->Entries[index].Attributes;
        if (object)
            ObReferenceObject(object);
        ObUnlockHandleTable(table, state);
        if (!object)
            continue;
        ULONG64 header = (ULONG64)object - WIN_OBJECT_HEADER_SIZE;
        WIN_HANDLE_TABLE_ENTRY entry;
        entry.LowValue = 1 | ((ULONG64)(attributes & 7) << 17) | ((header >> 4) << 20);
        entry.HighValue = access & WIN_GRANTED_ACCESS_BITS;
        HANDLE handle = INDEX_TO_HANDLE(index);
        BOOLEAN unlocked = KiForeignUnlock((PVOID)routine);
        BOOLEAN stop =
            KiInvokeCallback4((PVOID)routine, FALSE, (ULONG_PTR)table,
                              (ULONG_PTR)&entry, (ULONG_PTR)handle,
                              (ULONG_PTR)context) != 0;
        KiForeignRelock(unlocked);
        ACCESS_MASK left = (ACCESS_MASK)(entry.HighValue & WIN_GRANTED_ACCESS_BITS);
        if (left != (access & WIN_GRANTED_ACCESS_BITS)) {
            state = ObLockHandleTable(table);
            if (table->Entries && index < table->Capacity && table->Entries[index].Object == object) {
                table->Entries[index].GrantedAccess &= left | ~(ACCESS_MASK)WIN_GRANTED_ACCESS_BITS;
                win_handle_set(table, index, object,
                               table->Entries[index].GrantedAccess,
                               table->Entries[index].Attributes);
            }
            ObUnlockHandleTable(table, state);
        }
        ObDereferenceObject(object);
        if (stop) {
            if (found)
                *found = handle;
            return TRUE;
        }
    }
}

BOOLEAN NTAPI ObpEnumFindHandleProcedure(PHANDLE_TABLE table, WIN_HANDLE_TABLE_ENTRY *entry, HANDLE handle,
                                         PVOID context)
{
    (void)table, (void)handle;
    const ULONG64 *ctx = context;
    ULONG64 header = (ULONG64)(((LONG64)entry->LowValue >> 20) << 4);
    PVOID object = (PVOID)(header + WIN_OBJECT_HEADER_SIZE);
    if (ctx[0] && header != ctx[0])
        return FALSE;
    if (ctx[1] && OBJECT_TO_HEADER(object)->Type != (POBJECT_TYPE)ctx[1])
        return FALSE;
    const OBJECT_HANDLE_INFORMATION *criteria = (const OBJECT_HANDLE_INFORMATION *)ctx[2];
    if (criteria) {
        ULONG attrs = (ULONG)((entry->LowValue >> 17) & 7);
        ACCESS_MASK access = (ACCESS_MASK)(entry->HighValue & WIN_GRANTED_ACCESS_BITS);
        if (attrs != criteria->HandleAttributes || access != (criteria->GrantedAccess & WIN_GRANTED_ACCESS_BITS))
            return FALSE;
    }
    return TRUE;
}

#ifndef __x86_64__
/* the first handle of a process to an object, or to any object of a type, with the attributes and access asked. */
BOOLEAN NTAPI ObFindHandleForObject(PEPROCESS process, PVOID object, POBJECT_TYPE type,
                                    POBJECT_HANDLE_INFORMATION criteria, PHANDLE handle)
{
    ULONG64 ctx[3] = {object ? (ULONG64)object - WIN_OBJECT_HEADER_SIZE : 0, (ULONG64)type, (ULONG64)criteria};
    return ExEnumHandleTable(&process->HandleTable, ObpEnumFindHandleProcedure, ctx, handle);
}
#endif

typedef struct PROCESS_HANDLE_TABLE_ENTRY_INFO_ {
  HANDLE HandleValue;
  ULONG_PTR HandleCount;
  ULONG_PTR PointerCount;
  ULONG GrantedAccess;
  ULONG ObjectTypeIndex;
  ULONG HandleAttributes;
  ULONG Reserved;
} PROCESS_HANDLE_TABLE_ENTRY_INFO_;
MIME_STATIC_ASSERT(sizeof(PROCESS_HANDLE_TABLE_ENTRY_INFO_) == 0x28,
                   "PROCESS_HANDLE_TABLE_ENTRY_INFO_");

typedef struct PROCESS_HANDLE_SNAPSHOT_INFORMATION_ {
  ULONG_PTR NumberOfHandles;
  ULONG_PTR Reserved;
} PROCESS_HANDLE_SNAPSHOT_INFORMATION_;
MIME_STATIC_ASSERT(sizeof(PROCESS_HANDLE_SNAPSHOT_INFORMATION_) == 0x10,
                   "PROCESS_HANDLE_SNAPSHOT_INFORMATION_");

NTSTATUS ObQueryProcessHandleInformation(PEPROCESS process, PVOID info,
                                         ULONG length, PULONG returned)
{
  if (length < sizeof(PROCESS_HANDLE_SNAPSHOT_INFORMATION_)) {
    ULONG min_size = sizeof(PROCESS_HANDLE_SNAPSHOT_INFORMATION_);
    if (returned)
      KiCopyToUser(returned, &min_size, sizeof(min_size));
    return STATUS_INFO_LENGTH_MISMATCH;
  }

  PHANDLE_TABLE table = &process->HandleTable;
  ULONG max_entries =
      (length - sizeof(PROCESS_HANDLE_SNAPSHOT_INFORMATION_)) /
      sizeof(PROCESS_HANDLE_TABLE_ENTRY_INFO_);

  PROCESS_HANDLE_TABLE_ENTRY_INFO_ *buf = nullptr;
  ULONG alloc_entries = 0;
  ULONG written = 0;
  ULONG need = sizeof(PROCESS_HANDLE_SNAPSHOT_INFORMATION_);
  NTSTATUS status = STATUS_SUCCESS;

  for (;;) {
    ULONG64 state = ObLockHandleTable(table);
    if (!table->Entries || !table->Capacity) {
      ObUnlockHandleTable(table, state);
      if (buf)
        ExFreePool(buf);
      return STATUS_PROCESS_IS_TERMINATING;
    }

    ULONG cap = table->Capacity;
    ULONG want = cap < max_entries ? cap : max_entries;
    if (want > alloc_entries) {
      ObUnlockHandleTable(table, state);
      if (buf)
        ExFreePool(buf);
      buf = ExAllocatePool2(
          POOL_FLAG_PAGED,
          (SIZE_T)want * sizeof(PROCESS_HANDLE_TABLE_ENTRY_INFO_),
          KI_TAG('O', 'b', 'H', 's'));
      if (!buf)
        return STATUS_INSUFFICIENT_RESOURCES;
      alloc_entries = want;
      continue;
    }

    written = 0;
    need = sizeof(PROCESS_HANDLE_SNAPSHOT_INFORMATION_);
    status = STATUS_SUCCESS;
    for (ULONG i = 0; i < cap; i++) {
      HANDLE_TABLE_ENTRY *e = &table->Entries[i];
      if (!e->Object)
        continue;
      need += sizeof(PROCESS_HANDLE_TABLE_ENTRY_INFO_);
      if (written < max_entries) {
        OBJECT_HEADER *h = OBJECT_TO_HEADER(e->Object);
        PROCESS_HANDLE_TABLE_ENTRY_INFO_ *dst = &buf[written++];
        dst->HandleValue = INDEX_TO_HANDLE(i);
        dst->HandleCount =
            (ULONG_PTR)__atomic_load_n(&h->HandleCount, __ATOMIC_RELAXED);
        dst->PointerCount =
            (ULONG_PTR)__atomic_load_n(&h->PointerCount, __ATOMIC_RELAXED);
        dst->GrantedAccess = e->GrantedAccess & WIN_GRANTED_ACCESS_BITS;
        dst->ObjectTypeIndex = h->Type ? (ULONG)(h->Type->Index + 2) : 0;
        dst->HandleAttributes = e->Attributes & 7u;
        dst->Reserved = 0;
      }
      else {
        status = STATUS_INFO_LENGTH_MISMATCH;
      }
    }
    ObUnlockHandleTable(table, state);
    break;
  }

  PROCESS_HANDLE_SNAPSHOT_INFORMATION_ head = {written, 0};
  NTSTATUS copy = KiCopyToUser(info, &head, sizeof(head));
  if (NT_SUCCESS(copy) && written) {
    copy = KiCopyToUser(
        (PUCHAR)info + sizeof(head), buf,
        (SIZE_T)written * sizeof(PROCESS_HANDLE_TABLE_ENTRY_INFO_));
  }
  if (buf)
    ExFreePool(buf);
  if (!NT_SUCCESS(copy))
    return copy;
  if (returned) {
    copy = KiCopyToUser(returned, &need, sizeof(need));
    if (!NT_SUCCESS(copy))
      return copy;
  }
  return status;
}
