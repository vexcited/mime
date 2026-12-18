#include "../ntos.h"

/* memory manager routines drivers import that the rest of mm lacked. */
#define STATUS_NOT_SUPPORTED_ ((NTSTATUS)0xC00000BBL)
#define SECURE_TAG KI_TAG('M', 'm', 'S', 'c')
#define STATUS_INVALID_VIEW_SIZE_ ((NTSTATUS)0xC000001FL)

PVOID NTAPI MmAllocateContiguousMemorySpecifyCache(SIZE_T size, PHYSICAL_ADDRESS lowest, PHYSICAL_ADDRESS highest,
                                                   PHYSICAL_ADDRESS boundary, MEMORY_CACHING_TYPE cache);
PMDL NTAPI MmAllocatePagesForMdlEx(PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS skip, SIZE_T bytes,
                                   MEMORY_CACHING_TYPE cache, ULONG flags);
NTSTATUS NTAPI MmMapViewInSystemSpace(PVOID section, PVOID *base, PSIZE_T size);

/* every machine mime runs on addresses physical memory past 4 GB. */
KI_ALMOSTRO BOOLEAN Mm64BitPhysicalAddress = TRUE;

/* the one node of the machine. */
PMDL NTAPI MmAllocateNodePagesForMdlEx(PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS skip, SIZE_T bytes,
                                       MEMORY_CACHING_TYPE cache, ULONG node, ULONG flags)
{
    return MmAllocatePagesForMdlEx(low, high, skip, bytes, cache, flags);
}

#define MM_SECURE_EXCLUSIVE 0x00000001u
#define MM_SECURE_NO_CHANGE 0x00000002u
#define MM_SECURE_USER_ONLY 0x00000004u
#define MM_SECURE_MAX_USER_VA 0x7FFFFFFEFFFFull

typedef struct _MM_SECURED_RANGE {
  LIST_ENTRY Links;
  PEPROCESS Process;
  PMMVAD Vad;
  ULONG_PTR Start;
  ULONG_PTR End;
  ULONG ProbeMode;
  ULONG Flags;
} MM_SECURED_RANGE;

static KSPIN_LOCK g_secure_lock;
static LIST_ENTRY g_secured = {&g_secured, &g_secured};
static volatile LONG g_secured_count;
static ULONG_PTR g_secure_cookie;

static ULONG_PTR secure_cookie(void)
{
  ULONG_PTR c = __atomic_load_n(&g_secure_cookie, __ATOMIC_ACQUIRE);
  if (c)
    return c;
  LARGE_INTEGER t = KeQueryPerformanceCounter(nullptr);
  ULONG_PTR v = ((ULONG_PTR)t.QuadPart * 0x9E3779B97F4A7C15ull) ^
                0x517CC1B727220A95ull;
  if (!v)
    v = 0x517CC1B727220A95ull;
  ULONG_PTR zero = 0;
  if (__atomic_compare_exchange_n(&g_secure_cookie, &zero, v, FALSE,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    return v;
  return zero;
}

static ULONG protect_to_mm(ULONG protect)
{
  ULONG mm;
  switch (protect & 0xFFu) {
    case PAGE_READONLY:
      mm = 0x01u;
      break;
    case PAGE_EXECUTE:
      mm = 0x02u;
      break;
    case PAGE_EXECUTE_READ:
      mm = 0x03u;
      break;
    case PAGE_READWRITE:
      mm = 0x04u;
      break;
    case PAGE_WRITECOPY:
      mm = 0x05u;
      break;
    case PAGE_EXECUTE_READWRITE:
      mm = 0x06u;
      break;
    case PAGE_EXECUTE_WRITECOPY:
      mm = 0x07u;
      break;
    case PAGE_NOACCESS:
    default:
      mm = 0x18u;
      break;
  }
  if (mm != 0x18u) {
    if (protect & PAGE_NOCACHE)
      mm |= 0x08u;
    if (protect & PAGE_GUARD)
      mm |= 0x10u;
    else if (protect & PAGE_WRITECOMBINE)
      mm |= 0x18u;
  }
  return mm & 0x1Fu;
}

static UCHAR mm_rw_level(ULONG mm)
{
  ULONG base = mm & 7u;
  if (base == 0)
    return 1u;
  return base >= 4u ? 11u : 10u;
}

static ULONG page_mm_protect(PMMADDRESS_SPACE as, PMMVAD vad, ULONG_PTR va)
{
  ULONG64 pte = MiReadPte(as->Root, va);
  if (!(pte & MM_PTE_VALID) && !(pte & MM_SWPTE_COMMITTED))
    return (vad->VadFlags >> 7) & 0x1Fu;
  return protect_to_mm(MiPteToProtect(pte));
}

HANDLE NTAPI MmSecureVirtualMemoryEx(PVOID address, SIZE_T size, ULONG probe,
                                     ULONG flags)
{
  if (flags & ~0xFu)
    return nullptr;
  if (probe != PAGE_NOACCESS && probe != PAGE_READONLY &&
      probe != PAGE_READWRITE)
    return nullptr;
  if (!address)
    return nullptr;
  ULONG_PTR raw_start = (ULONG_PTR)address;
  ULONG_PTR raw_last = raw_start + size - 1;
  ULONG_PTR check_end = size ? raw_last : raw_start;
  if (check_end < raw_start || check_end > MM_SECURE_MAX_USER_VA)
    return nullptr;
  ULONG_PTR start = raw_start & ~(ULONG_PTR)(PAGE_SIZE - 1);
  ULONG_PTR end = raw_last | (PAGE_SIZE - 1);

  PEPROCESS process = PsCurrentProcess();
  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (!as->Root)
    return nullptr;
  MM_SECURED_RANGE *s =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*s), SECURE_TAG);
  if (!s)
    return nullptr;
  s->Process = process;
  s->Start = start;
  s->End = end;
  s->ProbeMode = probe;
  s->Flags = flags;

  MiLockAddressSpace(as);
  PMMVAD vad = MiFindVad(as, start);
  BOOLEAN ok = vad != nullptr && end <= vad->EndVa - 1 &&
               !(vad->Flags & MM_VAD_PLACEHOLDER) &&
               (vad->VadFlags & 0x70u) != 0x30u;
  if (ok)
    s->Vad = vad;
  if (ok && probe != PAGE_NOACCESS) {
    UCHAR need = (probe == PAGE_READONLY && !(flags & MM_SECURE_NO_CHANGE))
                   ? 10u
                   : 11u;
    for (ULONG_PTR va = start; va <= end; va += PAGE_SIZE) {
      ULONG mm = page_mm_protect(as, vad, va);
      if (mm == 0 || (mm & ~7u) == 0x10u || mm_rw_level(mm) < need) {
        ok = FALSE;
        break;
      }
    }
  }
  if (ok) {
    KIRQL irql;
    KeAcquireSpinLock(&g_secure_lock, &irql);
    for (PLIST_ENTRY e = g_secured.Flink; e != &g_secured; e = e->Flink) {
      MM_SECURED_RANGE *other =
        CONTAINING_RECORD(e, MM_SECURED_RANGE, Links);
      if (other->Process != process || other->Vad != vad)
        continue;
      if ((flags & MM_SECURE_EXCLUSIVE) ||
          (other->Flags & MM_SECURE_EXCLUSIVE)) {
        ok = FALSE;
        break;
      }
    }
    if (ok) {
      InsertTailList(&g_secured, &s->Links);
      __atomic_add_fetch(&g_secured_count, 1, __ATOMIC_RELEASE);
    }
    KeReleaseSpinLock(&g_secure_lock, irql);
  }
  MiUnlockAddressSpace(as);

  if (!ok) {
    ExFreePoolWithTag(s, SECURE_TAG);
    return nullptr;
  }
  return (HANDLE)((ULONG_PTR)s ^ secure_cookie() ^ (ULONG_PTR)process);
}

HANDLE NTAPI MmSecureVirtualMemory(PVOID address, SIZE_T size, ULONG probe)
{
  ULONG normalized = probe == PAGE_READONLY ? PAGE_READONLY : PAGE_READWRITE;
  return MmSecureVirtualMemoryEx(address, size, normalized, 0);
}

void NTAPI MmUnsecureVirtualMemory(HANDLE handle)
{
  if (!handle || !__atomic_load_n(&g_secured_count, __ATOMIC_ACQUIRE))
    return;
  PEPROCESS current = PsCurrentProcess();
  ULONG_PTR raw = (ULONG_PTR)handle ^ secure_cookie() ^ (ULONG_PTR)current;
  MM_SECURED_RANGE *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_secure_lock, &irql);
  for (PLIST_ENTRY e = g_secured.Flink; e != &g_secured; e = e->Flink) {
    MM_SECURED_RANGE *s = CONTAINING_RECORD(e, MM_SECURED_RANGE, Links);
    if ((ULONG_PTR)s == raw && s->Process == current) {
      RemoveEntryList(&s->Links);
      __atomic_sub_fetch(&g_secured_count, 1, __ATOMIC_RELEASE);
      found = s;
      break;
    }
  }
  KeReleaseSpinLock(&g_secure_lock, irql);
  if (found)
    ExFreePoolWithTag(found, SECURE_TAG);
}

NTSTATUS MiCheckSecuredProtect(PEPROCESS process, PMMADDRESS_SPACE as,
                               ULONG_PTR start, ULONG_PTR end,
                               ULONG new_protect)
{
  if (end <= start || !__atomic_load_n(&g_secured_count, __ATOMIC_ACQUIRE))
    return STATUS_SUCCESS;
  ULONG_PTR req_last = end - 1;
  ULONG new_mm = protect_to_mm(new_protect);
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  KIRQL irql;
  KeAcquireSpinLock(&g_secure_lock, &irql);
  for (PLIST_ENTRY e = g_secured.Flink; e != &g_secured; e = e->Flink) {
    MM_SECURED_RANGE *s = CONTAINING_RECORD(e, MM_SECURED_RANGE, Links);
    if (s->Process != process || start > s->End || req_last < s->Start)
      continue;
    if ((s->Flags & MM_SECURE_USER_ONLY) && mode != UserMode)
      continue;
    if (s->Flags & MM_SECURE_NO_CHANGE) {
      BOOLEAN differs = FALSE;
      for (ULONG_PTR va = start; va <= req_last; va += PAGE_SIZE) {
        ULONG cur_mm = page_mm_protect(as, s->Vad, va);
        if (cur_mm == 0 || cur_mm != new_mm) {
          differs = TRUE;
          break;
        }
      }
      if (differs) {
        KeReleaseSpinLock(&g_secure_lock, irql);
        return STATUS_INVALID_PAGE_PROTECTION;
      }
    }
    else {
      if ((new_mm & ~7u) == 0x10u) {
        KeReleaseSpinLock(&g_secure_lock, irql);
        return STATUS_INVALID_PAGE_PROTECTION;
      }
      UCHAR level = mm_rw_level(new_mm);
      if ((s->ProbeMode == PAGE_READONLY && level < 10u) ||
          (s->ProbeMode == PAGE_READWRITE && level < 11u)) {
        KeReleaseSpinLock(&g_secure_lock, irql);
        return STATUS_INVALID_PAGE_PROTECTION;
      }
    }
  }
  KeReleaseSpinLock(&g_secure_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS MiCheckSecuredDelete(PEPROCESS process, ULONG_PTR start,
                              ULONG_PTR end)
{
  if (end <= start || !__atomic_load_n(&g_secured_count, __ATOMIC_ACQUIRE))
    return STATUS_SUCCESS;
  ULONG_PTR req_last = end - 1;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  KIRQL irql;
  KeAcquireSpinLock(&g_secure_lock, &irql);
  for (PLIST_ENTRY e = g_secured.Flink; e != &g_secured; e = e->Flink) {
    MM_SECURED_RANGE *s = CONTAINING_RECORD(e, MM_SECURED_RANGE, Links);
    if (s->Process != process || start > s->End || req_last < s->Start)
      continue;
    if ((s->Flags & MM_SECURE_USER_ONLY) && mode != UserMode)
      continue;
    KeReleaseSpinLock(&g_secure_lock, irql);
    return STATUS_INVALID_PAGE_PROTECTION;
  }
  KeReleaseSpinLock(&g_secure_lock, irql);
  return STATUS_SUCCESS;
}

static void awe_purge_process(PEPROCESS process);
static void enclave_purge_process(PEPROCESS process);

void MiPurgeSecuredRanges(PEPROCESS process)
{
  awe_purge_process(process);
  enclave_purge_process(process);
  if (!__atomic_load_n(&g_secured_count, __ATOMIC_ACQUIRE))
    return;
  LIST_ENTRY dead = {&dead, &dead};
  KIRQL irql;
  KeAcquireSpinLock(&g_secure_lock, &irql);
  for (PLIST_ENTRY e = g_secured.Flink; e != &g_secured;) {
    PLIST_ENTRY next = e->Flink;
    MM_SECURED_RANGE *s = CONTAINING_RECORD(e, MM_SECURED_RANGE, Links);
    if (s->Process == process) {
      RemoveEntryList(&s->Links);
      __atomic_sub_fetch(&g_secured_count, 1, __ATOMIC_RELEASE);
      InsertTailList(&dead, &s->Links);
    }
    e = next;
  }
  KeReleaseSpinLock(&g_secure_lock, irql);
  while (!IsListEmpty(&dead)) {
    PLIST_ENTRY e = RemoveHeadList(&dead);
    MM_SECURED_RANGE *s = CONTAINING_RECORD(e, MM_SECURED_RANGE, Links);
    ExFreePoolWithTag(s, SECURE_TAG);
  }
}

/* a view of the whole section, the only kind mime's system views are; an offset or size past it is refused. */
NTSTATUS NTAPI MmMapViewInSystemSpaceEx(PVOID section, PVOID *base, PSIZE_T size, PLARGE_INTEGER offset, ULONG_PTR flags)
{
    SIZE_T whole;
    PVOID view;
    NTSTATUS status = MmMapViewInSystemSpace(section, &view, &whole);
    if (!NT_SUCCESS(status))
        return status;
    ULONG64 at = offset ? (ULONG64)offset->QuadPart : 0;
    if (at & (PAGE_SIZE - 1) || at > whole || (*size && *size > whole - at))
        return STATUS_INVALID_VIEW_SIZE_;
    *base = (PUCHAR)view + at;
    if (!*size)
        *size = whole - (SIZE_T)at;
    return STATUS_SUCCESS;
}

typedef struct _MM_READ_LIST_ENTRY {
  PVOID VirtualAddress;
  ULONG_PTR Length;
} MM_READ_LIST_ENTRY;

typedef struct _MM_READ_LIST {
  PFILE_OBJECT FileObject;
  ULONG NumberOfEntries;
  LOGICAL IsImage;
  MM_READ_LIST_ENTRY List[1];
} MM_READ_LIST;

NTSTATUS NTAPI MmPrefetchPages(ULONG count, PVOID *lists)
{
  if (!count)
    return STATUS_SUCCESS;
  if (!lists)
    return STATUS_INVALID_PARAMETER;
  for (ULONG i = 0; i < count; i++) {
    MM_READ_LIST *rl = (MM_READ_LIST *)lists[i];
    if (!rl || !rl->FileObject)
      return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

/* kernel memory here is never written to a page file, so a range is never clean behind the caller. */
BOOLEAN NTAPI MmSetAddressRangeModified(PVOID address, SIZE_T length)
{
    return TRUE;
}

/* every frame of ram is mapped cached by the pool and mdls alike. */
BOOLEAN NTAPI MmAreMdlPagesCached(PMDL mdl)
{
    return TRUE;
}

static volatile LONG64 g_mm_added_phys_bytes;

NTSTATUS NTAPI MmAddPhysicalMemory(PPHYSICAL_ADDRESS start,
                                   PLARGE_INTEGER bytes)
{
  if (!start || !bytes || bytes->QuadPart <= 0)
    return STATUS_INVALID_PARAMETER;
  if ((start->QuadPart & (PAGE_SIZE - 1)) ||
      (bytes->QuadPart & (PAGE_SIZE - 1))) {
    return STATUS_INVALID_PARAMETER;
  }
  __atomic_add_fetch(&g_mm_added_phys_bytes, bytes->QuadPart, __ATOMIC_RELAXED);
  return STATUS_SUCCESS;
}

typedef NTSTATUS(NTAPI *MM_ROTATE_COPY_FN)(PMDL dst, PMDL src, PVOID context);

NTSTATUS NTAPI MmRotatePhysicalView(PVOID address, PSIZE_T bytes, PMDL mdl,
                                    ULONG direction, PVOID copy,
                                    PVOID context)
{
  if (!address || !bytes || !*bytes)
    return STATUS_INVALID_PARAMETER;
  if (direction > 3u)
    return STATUS_INVALID_PARAMETER_4;

  ULONG_PTR addr = (ULONG_PTR)address;
  SIZE_T length = *bytes;
  if ((addr & (PAGE_SIZE - 1)) || (length & (PAGE_SIZE - 1)))
    return STATUS_INVALID_PARAMETER;
  if (addr + length < addr)
    return STATUS_INVALID_PARAMETER;

  if (direction == 1u || direction == 3u)
    return STATUS_SUCCESS;

  if (!mdl || mdl->ByteCount < PAGE_SIZE)
    return STATUS_INVALID_PARAMETER_3;

  SIZE_T mdl_aligned = (SIZE_T)mdl->ByteCount & ~(SIZE_T)(PAGE_SIZE - 1);
  if (length > mdl_aligned)
    length = mdl_aligned;

  BOOLEAN mapped_here = FALSE;
  PVOID mdl_va = nullptr;
  if (mdl->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL)) {
    mdl_va = mdl->MappedSystemVa;
  }
  else {
    mdl_va = MmMapLockedPagesSpecifyCache(mdl, KernelMode, MmCached, nullptr,
                                          FALSE, 16);
    if (!mdl_va)
      return STATUS_INSUFFICIENT_RESOURCES;
    mapped_here = TRUE;
  }

  NTSTATUS status = STATUS_SUCCESS;
  if (copy) {
    SIZE_T page_count = length >> PAGE_SHIFT;
    SIZE_T hdr_size = sizeof(MDL) + page_count * sizeof(ULONG_PTR);
    PMDL view_mdl = ExAllocatePool2(POOL_FLAG_NON_PAGED, hdr_size,
                                    KI_TAG('M', 'm', 'R', 'v'));
    if (!view_mdl) {
      status = STATUS_INSUFFICIENT_RESOURCES;
    }
    else {
      MmCreateMdl(view_mdl, address, length);
      if (addr <= MM_SECURE_MAX_USER_VA) {
        MmProbeAndLockPages(view_mdl, UserMode,
                            direction == 0u ? IoReadAccess : IoWriteAccess);
      }
      else {
        MmBuildMdlForNonPagedPool(view_mdl);
      }

      MM_ROTATE_COPY_FN fn = (MM_ROTATE_COPY_FN)copy;
      if (direction == 0u)
        status = fn(mdl, view_mdl, context);
      else
        status = fn(view_mdl, mdl, context);

      if (addr <= MM_SECURE_MAX_USER_VA)
        MmUnlockPages(view_mdl);
      ExFreePoolWithTag(view_mdl, KI_TAG('M', 'm', 'R', 'v'));
    }
  }
  else if (addr <= MM_SECURE_MAX_USER_VA) {
    if (direction == 0u)
      status = KiCopyFromUser(mdl_va, address, length);
    else
      status = KiCopyToUser(address, mdl_va, length);
  }
  else {
    if (direction == 0u)
      memcpy(mdl_va, address, length);
    else
      memcpy(address, mdl_va, length);
  }

  if (mapped_here)
    MmUnmapLockedPages(mdl_va, mdl);

  if (NT_SUCCESS(status))
    *bytes = length;
  return status;
}

/*
 * the mdl takes the frames of the pages each element names, one page per element, locked as MmProbeAndLockPages
 * locks them.
 */
void NTAPI MmProbeAndLockSelectedPages(PMDL mdl, PVOID *segments, KPROCESSOR_MODE mode, LOCK_OPERATION operation)
{
    ULONG pages = (mdl->ByteCount + mdl->ByteOffset + PAGE_SIZE - 1) / PAGE_SIZE;
    PULONG_PTR frames = (PULONG_PTR)(mdl + 1);
    UCHAR raw[sizeof(MDL) + sizeof(ULONG_PTR)];
    for (ULONG i = 0; i < pages; i++) {
        PMDL one = (PMDL)raw;
        MmCreateMdl(one, segments[i], PAGE_SIZE);
        MmProbeAndLockPages(one, mode, operation);
        frames[i] = ((PULONG_PTR)(one + 1))[0];
    }
    mdl->MdlFlags |= MDL_PAGES_LOCKED;
}

/*
 * pages of an mdl put in place of a driver's code: the mdl is checked as windows checks it, but mime maps no other
 * pages under a loaded driver, so the change itself is not done.
 */
NTSTATUS NTAPI MmChangeImageProtection(PMDL mdl, PVOID address, SIZE_T size, ULONG protection)
{
    if (protection - 1 > 1 || size != (ULONG)size || (mdl->MdlFlags & 7) != MDL_PAGES_LOCKED || mdl->ByteOffset ||
        (mdl->ByteCount & (PAGE_SIZE - 1)))
        return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_SUPPORTED;
}

extern BOOLEAN VfVerifierEnabled;

BOOLEAN NTAPI MmIsDriverSuspectForVerifier(PDRIVER_OBJECT driver)
{
  if (!driver)
    return FALSE;
  if (!__atomic_load_n(&VfVerifierEnabled, __ATOMIC_ACQUIRE))
    return FALSE;
  return (driver->Flags & 0x00000100u) != 0;
}

void NTAPI MmFreePagesFromMdl(PMDL mdl);

/* the flags may only ask to keep the pages zeroed, and the mdl must start on a page. */
void NTAPI MmFreePagesFromMdlEx(PMDL mdl, ULONG flags)
{
    if ((flags & ~1u) || (mdl->ByteOffset & (PAGE_SIZE - 1)))
        KeBugCheckEx(0x1A, 0x122E, (ULONG_PTR)mdl, flags, mdl->ByteOffset);
    MmFreePagesFromMdl(mdl);
}

NTSTATUS NTAPI MmRemovePhysicalMemory(PPHYSICAL_ADDRESS start, PLARGE_INTEGER bytes)
{
    if ((ULONGLONG)start->QuadPart >> PAGE_SHIFT >= ((ULONGLONG)start->QuadPart >> PAGE_SHIFT) + (bytes->QuadPart >> PAGE_SHIFT))
        return STATUS_INVALID_PARAMETER_MIX;
    return STATUS_NOT_SUPPORTED;
}

/*
 * the memory partitions of windows. mime keeps all its memory in the system partition, \KernelObjects\MemoryPartition0,
 * which can be opened but not divided: no other is made and every class of management known is unsupported.
 */
#define MEMORY_PARTITION_QUERY_ACCESS 0x0001
#define MEMORY_PARTITION_MODIFY_ACCESS 0x0002
#define MEMORY_PARTITION_ALL_ACCESS 0x1F0003

typedef struct _MM_PARTITION {
  struct _MM_PARTITION *Parent;
  ULONG Id;
  ULONG Node;
  ULONG Attributes;
  ULONG64 ResidentAvailablePages;
  ULONG64 MaximumCommitLimit;
  ULONG64 LowMemoryThreshold;
  ULONG64 HighMemoryThreshold;
} MM_PARTITION;

static volatile LONG g_next_partition_id;

BOOLEAN SepSinglePrivilegeCheck(ULONG luid, KPROCESSOR_MODE mode);

KI_ALMOSTRO POBJECT_TYPE PsPartitionType;

static void partition_delete(PVOID object)
{
  MM_PARTITION *part = (MM_PARTITION *)object;
  if (part->Parent)
    ObDereferenceObject(part->Parent);
}

void MiInitializePartitions(void)
{
  OBJECT_TYPE_INITIALIZER init = {};
  init.ValidAccessMask = MEMORY_PARTITION_ALL_ACCESS;
  init.DeleteProcedure = partition_delete;
  ObSetGenericMapping(&init, 0x20001, 0x20002, 0x20000,
                      MEMORY_PARTITION_ALL_ACCESS);
  PsPartitionType = ObCreateObjectType(L"Partition", &init);
  if (!PsPartitionType)
    return;
  UNICODE_STRING name =
      RTL_CONSTANT_STRING(L"\\KernelObjects\\MemoryPartition0");
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &name, OBJ_PERMANENT | OBJ_KERNEL_HANDLE,
                             nullptr, nullptr);
  MM_PARTITION *partition;
  if (!NT_SUCCESS(ObCreateObject(PsPartitionType, &oa, KernelMode,
                                 sizeof(*partition), (PVOID *)&partition)))
    return;
  memset(partition, 0, sizeof(*partition));
  partition->Id = 0;
  partition->ResidentAvailablePages = MmGetAvailablePages();
  partition->MaximumCommitLimit = MmGetTotalPages();
  HANDLE h;
  if (NT_SUCCESS(ObInsertObjectNamed(partition, &oa,
                                     MEMORY_PARTITION_ALL_ACCESS, KernelMode,
                                     &h)))
    ZwClose(h);
}

NTSTATUS NTAPI NtOpenPartition(PHANDLE handle, ACCESS_MASK access,
                               POBJECT_ATTRIBUTES attributes)
{
  OBJECT_ATTRIBUTES oa;
  UNICODE_STRING name;
  NTSTATUS status = ObCaptureObjectAttributes(attributes, &oa, &name);
  if (!NT_SUCCESS(status))
    return status;
  HANDLE h;
  status = ObOpenObjectByName(&oa, PsPartitionType, KeGetPreviousMode(),
                              nullptr, access, nullptr, &h);
  if (NT_SUCCESS(status))
    status = ObStoreHandle(handle, h);
  KiFreeCapturedString(&name);
  return status;
}

NTSTATUS NTAPI NtCreatePartition(HANDLE parent, PHANDLE handle,
                                 ACCESS_MASK access,
                                 POBJECT_ATTRIBUTES attributes, ULONG node)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!handle)
    return STATUS_INVALID_PARAMETER;
  if (!SepSinglePrivilegeCheck(4 /* SE_LOCK_MEMORY_PRIVILEGE */, mode))
    return STATUS_PRIVILEGE_NOT_HELD;
  if (node > 1 && node != 0xFFFFFFFFu)
    return STATUS_INVALID_PARAMETER;

  MM_PARTITION *parent_obj = nullptr;
  NTSTATUS status;
  if (parent) {
    status = ObReferenceHandleFor(parent, MEMORY_PARTITION_MODIFY_ACCESS,
                                  PsPartitionType, mode,
                                  (PVOID *)&parent_obj);
    if (!NT_SUCCESS(status))
      return status;
  }

  OBJECT_ATTRIBUTES oa;
  UNICODE_STRING name = {};
  status = ObCaptureObjectAttributes(attributes, &oa, &name);
  if (!NT_SUCCESS(status)) {
    if (parent_obj)
      ObDereferenceObject(parent_obj);
    return status;
  }

  MM_PARTITION *part = nullptr;
  status = ObCreateObject(PsPartitionType, attributes ? &oa : nullptr, mode,
                          sizeof(*part), (PVOID *)&part);
  if (!NT_SUCCESS(status)) {
    KiFreeCapturedString(&name);
    if (parent_obj)
      ObDereferenceObject(parent_obj);
    return status;
  }

  memset(part, 0, sizeof(*part));
  part->Parent = parent_obj;
  part->Id = (ULONG)__atomic_add_fetch(&g_next_partition_id, 1,
                                       __ATOMIC_RELAXED);
  part->Node = node == 0xFFFFFFFFu ? 0 : node;
  part->ResidentAvailablePages = MmGetAvailablePages();
  part->MaximumCommitLimit = MmGetTotalPages();

  HANDLE h;
  ACCESS_MASK granted = access ? access : MEMORY_PARTITION_ALL_ACCESS;
  status = ObInsertObjectNamed(part, attributes ? &oa : nullptr, granted, mode,
                               &h);
  KiFreeCapturedString(&name);
  if (NT_SUCCESS(status))
    status = ObStoreHandle(handle, h);
  return status;
}

NTSTATUS NTAPI NtManagePartition(HANDLE target, HANDLE source, ULONG klass,
                                 PVOID information, ULONG length)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (klass >= 15)
    return STATUS_INVALID_INFO_CLASS;

  ACCESS_MASK need = (klass == 0 || klass == 5 || klass == 7 || klass == 9)
                         ? MEMORY_PARTITION_QUERY_ACCESS
                         : MEMORY_PARTITION_MODIFY_ACCESS;
  MM_PARTITION *part = nullptr;
  NTSTATUS status =
      ObReferenceHandleFor(target, need, PsPartitionType, mode,
                           (PVOID *)&part);
  if (!NT_SUCCESS(status))
    return status;

  MM_PARTITION *src = nullptr;
  if (source) {
    status = ObReferenceHandleFor(source, MEMORY_PARTITION_MODIFY_ACCESS,
                                  PsPartitionType, mode, (PVOID *)&src);
    if (!NT_SUCCESS(status)) {
      ObDereferenceObject(part);
      return status;
    }
  }

  switch (klass) {
    case 0: {
      struct {
        ULONG Flags;
        ULONG Reserved;
        ULONG64 MaximumCommitLimit;
        ULONG64 TotalNumberOfPages;
        ULONG64 ResidentAvailablePages;
        ULONG64 CommittedPages;
        ULONG64 CommitLimit;
        ULONG64 PeakCommitment;
      } info = {};
      if (!information || length < sizeof(info)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      ULONG64 total = MmGetTotalPages();
      ULONG64 avail = MmGetAvailablePages();
      ULONG64 committed = MmGetCommittedPages();
      ULONG64 peak = MmGetPeakCommittedPages();
      info.MaximumCommitLimit =
          part->MaximumCommitLimit ? part->MaximumCommitLimit : total;
      info.TotalNumberOfPages = total;
      info.ResidentAvailablePages = avail;
      info.CommittedPages = committed;
      info.CommitLimit = total;
      info.PeakCommitment = peak;
      status = mode == UserMode ? KiCopyToUser(information, &info, sizeof(info))
                                : (memcpy(information, &info, sizeof(info)),
                                   STATUS_SUCCESS);
      break;
    }
    case 1:
    case 4: {
      struct {
        ULONG Flags;
        ULONG Reserved;
        ULONG64 NumberOfPages;
      } move = {};
      if (!information || length < sizeof(move)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      status = mode == UserMode
                   ? KiCopyFromUser(&move, information, sizeof(move))
                   : (memcpy(&move, information, sizeof(move)), STATUS_SUCCESS);
      if (NT_SUCCESS(status)) {
        part->ResidentAvailablePages += move.NumberOfPages;
        part->MaximumCommitLimit += move.NumberOfPages;
      }
      break;
    }
    case 3: {
      struct {
        ULONG Flags;
        ULONG Reserved;
        ULONG64 PagesCombined;
      } combine = {};
      if (!information || length < sizeof(combine)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      status =
          mode == UserMode
              ? KiCopyToUser(information, &combine, sizeof(combine))
              : (memcpy(information, &combine, sizeof(combine)),
                 STATUS_SUCCESS);
      break;
    }
    case 5: {
      struct {
        ULONG Flags;
        ULONG Reserved;
        HANDLE LowMemoryEvent;
        HANDLE HighMemoryEvent;
      } ev = {};
      if (!information || length < sizeof(ev)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      status = mode == UserMode ? KiCopyToUser(information, &ev, sizeof(ev))
                                : (memcpy(information, &ev, sizeof(ev)),
                                   STATUS_SUCCESS);
      break;
    }
    case 6:
    case 12: {
      ULONG attrs = 0;
      if (!information || length < sizeof(attrs)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      status = mode == UserMode
                   ? KiCopyFromUser(&attrs, information, sizeof(attrs))
                   : (memcpy(&attrs, information, sizeof(attrs)),
                      STATUS_SUCCESS);
      if (NT_SUCCESS(status)) {
        if (klass == 6)
          part->Attributes |= attrs;
        else
          part->Attributes &= ~attrs;
      }
      break;
    }
    case 7: {
      struct {
        ULONG Flags;
        ULONG NodeCount;
        ULONG64 TotalPages;
        ULONG64 AvailablePages;
      } node_info = {};
      if (!information || length < sizeof(node_info)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      node_info.NodeCount = 1;
      node_info.TotalPages = MmGetTotalPages();
      node_info.AvailablePages = MmGetAvailablePages();
      status =
          mode == UserMode
              ? KiCopyToUser(information, &node_info, sizeof(node_info))
              : (memcpy(information, &node_info, sizeof(node_info)),
                 STATUS_SUCCESS);
      break;
    }
    case 13: {
      struct {
        ULONG Flags;
        ULONG Reserved;
        ULONG64 LowThreshold;
        ULONG64 HighThreshold;
      } thresh = {};
      if (!information || length < sizeof(thresh)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      status = mode == UserMode
                   ? KiCopyFromUser(&thresh, information, sizeof(thresh))
                   : (memcpy(&thresh, information, sizeof(thresh)),
                      STATUS_SUCCESS);
      if (NT_SUCCESS(status)) {
        part->LowMemoryThreshold = thresh.LowThreshold;
        part->HighMemoryThreshold = thresh.HighThreshold;
      }
      break;
    }
    default:
      if (length && !information)
        status = STATUS_INVALID_PARAMETER;
      break;
  }

  if (src)
    ObDereferenceObject(src);
  ObDereferenceObject(part);
  return status;
}

/* banked video memory of the vdm, gone from windows: the export is left and supports nothing. */
NTSTATUS NTAPI MmSetBankedSection(HANDLE process, PVOID address, ULONG bank_length, BOOLEAN read_write,
                                  PVOID bank_routine, PVOID context)
{
    return STATUS_NOT_SUPPORTED;
}

typedef struct _MM_IO_SPACE_RANGE {
  struct _MM_IO_SPACE_RANGE *Next;
  ULONG64 PhysStart;
  ULONG64 PhysEnd;
  PVOID Va;
} MM_IO_SPACE_RANGE;

static KSPIN_LOCK g_io_space_lock;
static MM_IO_SPACE_RANGE *g_io_space_head;
static volatile LONG g_io_space_count;

void MiTrackIoSpaceMap(ULONG64 phys_addr, PVOID va, SIZE_T size)
{
  if (!va || !size || phys_addr + size < phys_addr)
    return;
  MM_IO_SPACE_RANGE *r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r),
                                         KI_TAG('M', 'm', 'I', 'o'));
  if (!r)
    return;
  r->PhysStart = phys_addr;
  r->PhysEnd = phys_addr + size;
  r->Va = va;
  KIRQL irql;
  KeAcquireSpinLock(&g_io_space_lock, &irql);
  r->Next = g_io_space_head;
  g_io_space_head = r;
  __atomic_add_fetch(&g_io_space_count, 1, __ATOMIC_RELEASE);
  KeReleaseSpinLock(&g_io_space_lock, irql);
}

void MiTrackIoSpaceUnmap(PVOID va, SIZE_T size)
{
  (void)size;
  if (!va || __atomic_load_n(&g_io_space_count, __ATOMIC_ACQUIRE) == 0)
    return;
  MM_IO_SPACE_RANGE *removed = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_io_space_lock, &irql);
  for (MM_IO_SPACE_RANGE **pp = &g_io_space_head; *pp; pp = &(*pp)->Next) {
    if ((*pp)->Va == va) {
      removed = *pp;
      *pp = removed->Next;
      __atomic_sub_fetch(&g_io_space_count, 1, __ATOMIC_RELEASE);
      break;
    }
  }
  KeReleaseSpinLock(&g_io_space_lock, irql);
  if (removed)
    ExFreePool(removed);
}

BOOLEAN NTAPI MmIsIoSpaceActive(PHYSICAL_ADDRESS start, SIZE_T bytes)
{
  if (!bytes || start.QuadPart < 0)
    return FALSE;
  if (__atomic_load_n(&g_io_space_count, __ATOMIC_ACQUIRE) == 0)
    return FALSE;
  ULONG64 lo = (ULONG64)start.QuadPart;
  ULONG64 hi = lo + bytes;
  if (hi < lo)
    return FALSE;
  BOOLEAN active = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_io_space_lock, &irql);
  for (MM_IO_SPACE_RANGE *r = g_io_space_head; r; r = r->Next) {
    if (lo < r->PhysEnd && hi > r->PhysStart) {
      active = TRUE;
      break;
    }
  }
  KeReleaseSpinLock(&g_io_space_lock, irql);
  return active;
}

typedef void(NTAPI *MM_MDL_ROUTINE)(PVOID context, PVOID address);

/*
 * the pages of the mdl in system space for as long as the routine runs: an mdl of nonpaged pool or already mapped is
 * given as it is, others are mapped and unmapped around the call. writable data only, never executable.
 */
NTSTATUS NTAPI MmMapMdl(PMDL mdl, ULONG protection, MM_MDL_ROUTINE routine, PVOID context)
{
    ULONG base = protection & 0xFF;
    if ((base != PAGE_READONLY && base != PAGE_READWRITE) || (protection & ~(0xFFu | PAGE_NOCACHE | PAGE_WRITECOMBINE)))
        return STATUS_INVALID_PAGE_PROTECTION;
    if (mdl->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL)) {
        routine(context, mdl->MappedSystemVa);
        return STATUS_SUCCESS;
    }
    MEMORY_CACHING_TYPE cache = protection & PAGE_NOCACHE ? MmNonCached
                                : protection & PAGE_WRITECOMBINE ? MmWriteCombined
                                                                 : MmCached;
    PVOID address = MmMapLockedPagesSpecifyCache(mdl, KernelMode, cache, nullptr, FALSE, 32 /* HighPagePriority */);
    if (!address)
        return STATUS_INSUFFICIENT_RESOURCES;
    routine(context, address);
    MmUnmapLockedPages(address, mdl);
    return STATUS_SUCCESS;
}

/* the largest file section the memory manager makes: 2^54 bytes, as windows tells. */
ULONG64 NTAPI MmGetMaximumFileSectionSize(void)
{
    return 0x40000000000000ull;
}

/*
 * a file system's own log is not to be written back by the modified page writer. mime's memory manager writes back
 * no section of a file system's streams, so the answer is that none will be.
 */
BOOLEAN NTAPI MmDisableModifiedWriteOfSection(PSECTION_OBJECT_POINTERS pointers)
{
    return TRUE;
}

/* the pages of a buffer in another process, probed and locked while attached to it. */
void NTAPI MmProbeAndLockProcessPages(PMDL mdl, PEPROCESS process, KPROCESSOR_MODE mode, LOCK_OPERATION operation)
{
    KAPC_STATE saved;
    KeStackAttachProcess(&process->Pcb, &saved);
    MmProbeAndLockPages(mdl, mode, operation == IoReadAccess ? IoReadAccess : IoWriteAccess);
    KeUnstackDetachProcess(&saved);
}

NTSTATUS NTAPI ZwQuerySection(HANDLE section, ULONG klass, PVOID info, SIZE_T length, PSIZE_T returned);

/*
 * what a section object holds, by the classes of NtQuerySection: basic, image, and the image one with the load
 * configuration's flags after it.
 */
NTSTATUS NTAPI MmGetSectionInformation(PVOID section, ULONG klass, PVOID info)
{
    static const UCHAR sizes[] = {24, 64, 0, 0, 72};
    if (klass >= RTL_NUMBER_OF(sizes) || !sizes[klass])
        return STATUS_INVALID_PARAMETER;
    HANDLE h;
    NTSTATUS status = ObOpenObjectByPointer(section, OBJ_KERNEL_HANDLE, nullptr, SECTION_QUERY, MmSectionType,
                                            KernelMode, &h);
    if (!NT_SUCCESS(status))
        return status;
    status = ZwQuerySection(h, klass == 4 ? 1 : klass, info, klass == 4 ? 64 : sizes[klass], nullptr);
    if (NT_SUCCESS(status) && klass == 4)
        memset((PUCHAR)info + 64, 0, 8);
    ZwClose(h);
    return status;
}

static volatile SIZE_T g_mm_ws_min = 0x100000u;
static volatile SIZE_T g_mm_ws_max = 0x40000000u;

NTSTATUS NTAPI MmAdjustWorkingSetSize(SIZE_T minimum, SIZE_T maximum,
                                      ULONG system_cache, BOOLEAN increase)
{
  (void)system_cache;
  (void)increase;
  if (minimum == (SIZE_T)-1 && maximum == (SIZE_T)-1)
    return STATUS_SUCCESS;
  if (minimum && maximum && minimum > maximum)
    return STATUS_INVALID_PARAMETER;
  if (minimum)
    __atomic_store_n(&g_mm_ws_min, minimum, __ATOMIC_RELEASE);
  if (maximum)
    __atomic_store_n(&g_mm_ws_max, maximum, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

/*
 * ranges of large physical runs a partition hands out for a virtual machine's memory. mime runs no partitions of
 * memory, so there are none to hand out or query.
 */
NTSTATUS NTAPI MmAllocateMemoryRanges(PVOID ranges)
{
    return *(PULONG)ranges != 1 ? STATUS_INVALID_PARAMETER : STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI MmQueryMemoryRanges(PVOID ranges)
{
    return *(PULONG)ranges != 1 ? STATUS_INVALID_PARAMETER : STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI MmFreeMemoryRanges(PVOID ranges)
{
  if (!ranges)
    return STATUS_INVALID_PARAMETER;
  if (*(PULONG)ranges != 1u)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI MmMdlPagesAreZero(PMDL mdl)
{
  if (!mdl || !mdl->ByteCount)
    return FALSE;
  PVOID va = (mdl->MdlFlags &
              (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL))
                 ? mdl->MappedSystemVa
                 : nullptr;
  if (!va)
    return FALSE;
  const UCHAR *p = (const UCHAR *)va;
  SIZE_T n = mdl->ByteCount;
  while (n >= 8 && (((ULONG_PTR)p & 7u) == 0)) {
    if (*(const ULONG64 *)p != 0)
      return FALSE;
    p += 8;
    n -= 8;
  }
  while (n--) {
    if (*p++ != 0)
      return FALSE;
  }
  return TRUE;
}

/* a range of persistent memory a driver wants kept at one caching type; the host decides that here. */
NTSTATUS NTAPI MmSetPermanentCacheAttribute(PHYSICAL_ADDRESS start, LARGE_INTEGER size, MEMORY_CACHING_TYPE cache,
                                            ULONG flags)
{
    if (!size.QuadPart)
        return STATUS_INVALID_PARAMETER;
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI MmMapViewInSessionSpace(PVOID section, PVOID *base, PSIZE_T size)
{
    return MmMapViewInSystemSpace(section, base, size);
}

NTSTATUS NTAPI MmUnmapViewInSessionSpace(PVOID base)
{
    return MmUnmapViewInSystemSpace(base);
}

/* pages of the system partition, the only one mime has. */
PMDL NTAPI MmAllocatePartitionNodePagesForMdlEx(PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS skip,
                                                SIZE_T total, MEMORY_CACHING_TYPE cache, ULONG node, ULONG flags,
                                                PVOID partition)
{
    if (partition && partition != (PVOID)-2 && partition != (PVOID)-1)
        return nullptr;
    return MmAllocateNodePagesForMdlEx(low, high, skip, total, cache, node, flags);
}

NTSTATUS NTAPI MmPrefetchVirtualAddresses(ULONG_PTR number_of_entries,
                                          PMEMORY_RANGE_ENTRY virtual_addresses,
                                          ULONG flags)
{
  (void)flags;
  if (!number_of_entries)
    return STATUS_SUCCESS;
  if (!virtual_addresses)
    return STATUS_INVALID_PARAMETER;

  for (ULONG_PTR i = 0; i < number_of_entries; i++) {
    ULONG_PTR base = (ULONG_PTR)virtual_addresses[i].VirtualAddress;
    SIZE_T size = virtual_addresses[i].NumberOfBytes;
    if (base + size < base)
      return STATUS_INVALID_PARAMETER;
  }

  return STATUS_SUCCESS;
}

#define AWE_TAG KI_TAG('M', 'm', 'A', 'w')
#define ENCLAVE_TAG KI_TAG('M', 'm', 'E', 'n')
#define PAGEFILE_TAG KI_TAG('M', 'm', 'P', 'f')
#define STATUS_TOO_MANY_PAGING_FILES_ ((NTSTATUS)0xC0000097L)
#define SE_LOCK_MEMORY_PRIV 4u
#define SE_CREATE_PAGEFILE_PRIV 15u

typedef struct _AWE_PAGE {
  ULONG_PTR Pfn;
  ULONG_PTR MappedVa;
  ULONG MapGen;
  ULONG Spare;
} AWE_PAGE;

typedef struct _AWE_PROCESS {
  LIST_ENTRY Links;
  PEPROCESS Process;
  AWE_PAGE *Pages;
  SIZE_T Count;
  SIZE_T Capacity;
  ULONG *HashSlots;
  ULONG HashMask;
} AWE_PROCESS;

static EX_PUSH_LOCK g_awe_lock;
static LIST_ENTRY g_awe_processes = {&g_awe_processes, &g_awe_processes};
static ULONG g_awe_map_gen;

static ULONG awe_hash_pfn(ULONG_PTR pfn)
{
  ULONG64 h = (ULONG64)pfn * 11400714819323198485ull;
  return (ULONG)(h ^ (h >> 32));
}

static void awe_invalidate_hash(AWE_PROCESS *ap)
{
  if (ap && ap->HashSlots) {
    ExFreePoolWithTag(ap->HashSlots, AWE_TAG);
    ap->HashSlots = nullptr;
    ap->HashMask = 0;
  }
}

static void awe_rebuild_hash(AWE_PROCESS *ap)
{
  awe_invalidate_hash(ap);
  if (!ap->Count)
    return;
  ULONG cap = 64u;
  while (cap < (ULONG)(ap->Count * 2u) && cap < 0x100000u)
    cap <<= 1;
  ULONG *slots = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                 (SIZE_T)cap * sizeof(ULONG), AWE_TAG);
  if (!slots)
    return;
  ULONG mask = cap - 1u;
  for (SIZE_T i = 0; i < ap->Count; i++) {
    ULONG s = awe_hash_pfn(ap->Pages[i].Pfn) & mask;
    while (slots[s])
      s = (s + 1u) & mask;
    slots[s] = (ULONG)(i + 1u);
  }
  ap->HashSlots = slots;
  ap->HashMask = mask;
}

static AWE_PROCESS *awe_find_process(PEPROCESS process, BOOLEAN create)
{
  for (PLIST_ENTRY e = g_awe_processes.Flink; e != &g_awe_processes;
       e = e->Flink) {
    AWE_PROCESS *ap = CONTAINING_RECORD(e, AWE_PROCESS, Links);
    if (ap->Process == process)
      return ap;
  }

  if (!create)
    return nullptr;

  AWE_PROCESS *ap = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ap), AWE_TAG);
  if (!ap)
    return nullptr;

  memset(ap, 0, sizeof(*ap));
  ap->Process = process;
  InsertTailList(&g_awe_processes, &ap->Links);
  return ap;
}

static BOOLEAN awe_ensure_capacity(AWE_PROCESS *ap, SIZE_T need)
{
  if (need <= ap->Capacity)
    return TRUE;

  SIZE_T cap = ap->Capacity ? ap->Capacity : 64;
  while (cap < need) {
    if (cap > ((SIZE_T)-1) / (2 * sizeof(AWE_PAGE)))
      return FALSE;
    cap *= 2;
  }

  AWE_PAGE *arr = ExAllocatePool2(POOL_FLAG_NON_PAGED, cap * sizeof(AWE_PAGE),
                                  AWE_TAG);
  if (!arr)
    return FALSE;

  if (ap->Pages && ap->Count)
    memcpy(arr, ap->Pages, ap->Count * sizeof(AWE_PAGE));
  if (ap->Pages)
    ExFreePoolWithTag(ap->Pages, AWE_TAG);
  ap->Pages = arr;
  ap->Capacity = cap;
  return TRUE;
}

static AWE_PAGE *awe_find_pfn(AWE_PROCESS *ap, ULONG_PTR pfn)
{
  if (ap->HashSlots) {
    ULONG mask = ap->HashMask;
    ULONG s = awe_hash_pfn(pfn) & mask;
    for (;;) {
      ULONG idx = ap->HashSlots[s];
      if (!idx)
        return nullptr;
      AWE_PAGE *p = &ap->Pages[idx - 1u];
      if (p->Pfn == pfn)
        return p;
      s = (s + 1u) & mask;
    }
  }
  for (SIZE_T i = 0; i < ap->Count; i++) {
    if (ap->Pages[i].Pfn == pfn)
      return &ap->Pages[i];
  }
  return nullptr;
}

static void awe_purge_process(PEPROCESS process)
{
  AWE_PROCESS *dead = nullptr;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_awe_lock);
  for (PLIST_ENTRY e = g_awe_processes.Flink; e != &g_awe_processes;
       e = e->Flink) {
    AWE_PROCESS *ap = CONTAINING_RECORD(e, AWE_PROCESS, Links);
    if (ap->Process == process) {
      RemoveEntryList(&ap->Links);
      dead = ap;
      break;
    }
  }
  ExfReleasePushLockExclusive(&g_awe_lock);
  KeLeaveCriticalRegion();

  if (!dead)
    return;

  for (SIZE_T i = 0; i < dead->Count; i++) {
    ULONG64 pa = (ULONG64)dead->Pages[i].Pfn << PAGE_SHIFT;
    if (pa)
      MmFreePage(pa);
  }
  if (dead->HashSlots)
    ExFreePoolWithTag(dead->HashSlots, AWE_TAG);
  if (dead->Pages)
    ExFreePoolWithTag(dead->Pages, AWE_TAG);
  ExFreePoolWithTag(dead, AWE_TAG);
}

static NTSTATUS awe_copy_in(KPROCESSOR_MODE mode, void *dst, const void *src,
                            SIZE_T len)
{
  if (mode == UserMode)
    return KiCopyFromUser(dst, src, len);
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static NTSTATUS awe_copy_out(KPROCESSOR_MODE mode, void *dst, const void *src,
                             SIZE_T len)
{
  if (mode == UserMode)
    return KiCopyToUser(dst, src, len);
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static NTSTATUS awe_allocate_pages(HANDLE process_handle,
                                   PULONG_PTR number_of_pages,
                                   PULONG_PTR user_pfn_array,
                                   PMEM_EXTENDED_PARAMETER ext_params,
                                   ULONG ext_count)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!SepSinglePrivilegeCheck(SE_LOCK_MEMORY_PRIV, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  if (!number_of_pages || !user_pfn_array)
    return STATUS_INVALID_PARAMETER;

  if (ext_count > 0) {
    if (!ext_params)
      return STATUS_INVALID_PARAMETER;
    MI_EXTENDED ext = {};
    NTSTATUS est = MiCaptureExtendedParameters(ext_params, ext_count, 0xFF,
                                               mode == UserMode, &ext);
    if (!NT_SUCCESS(est))
      return est;
    if (ext.Node > 1u)
      return STATUS_INVALID_PARAMETER;
  }

  ULONG_PTR requested = 0;
  NTSTATUS status = awe_copy_in(mode, &requested, number_of_pages,
                                sizeof(requested));
  if (!NT_SUCCESS(status))
    return status;

  if (requested == 0)
    return awe_copy_out(mode, number_of_pages, &requested, sizeof(requested));

  if (requested > ((SIZE_T)-1) / sizeof(ULONG_PTR))
    return STATUS_INVALID_PARAMETER;

  PEPROCESS process = nullptr;
  status = PsReferenceProcessHandle(process_handle, PROCESS_VM_OPERATION,
                                    &process);
  if (!NT_SUCCESS(status))
    return status;

  SIZE_T bytes = requested * sizeof(ULONG_PTR);
  PULONG_PTR pfns = ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes, AWE_TAG);
  if (!pfns) {
    ObDereferenceObject(process);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ULONG_PTR allocated = 0;
  for (ULONG_PTR i = 0; i < requested; i++) {
    ULONG64 pa = MmAllocatePage();
    if (!pa)
      break;
    pfns[allocated++] = (ULONG_PTR)(pa >> PAGE_SHIFT);
  }

  if (allocated == 0) {
    ExFreePoolWithTag(pfns, AWE_TAG);
    ObDereferenceObject(process);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_awe_lock);
  AWE_PROCESS *ap = awe_find_process(process, TRUE);
  BOOLEAN added = FALSE;
  if (ap && awe_ensure_capacity(ap, ap->Count + allocated)) {
    awe_invalidate_hash(ap);
    for (ULONG_PTR i = 0; i < allocated; i++) {
      ap->Pages[ap->Count].Pfn = pfns[i];
      ap->Pages[ap->Count].MappedVa = 0;
      ap->Pages[ap->Count].MapGen = 0;
      ap->Count++;
    }
    added = TRUE;
  }
  ExfReleasePushLockExclusive(&g_awe_lock);
  KeLeaveCriticalRegion();

  if (!added) {
    for (ULONG_PTR i = 0; i < allocated; i++)
      MmFreePage((ULONG64)pfns[i] << PAGE_SHIFT);
    ExFreePoolWithTag(pfns, AWE_TAG);
    ObDereferenceObject(process);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  status = awe_copy_out(mode, user_pfn_array, pfns,
                        allocated * sizeof(ULONG_PTR));
  if (NT_SUCCESS(status))
    status = awe_copy_out(mode, number_of_pages, &allocated, sizeof(allocated));

  if (!NT_SUCCESS(status)) {
    KeEnterCriticalRegion();
    ExfAcquirePushLockExclusive(&g_awe_lock);
    AWE_PROCESS *cur = awe_find_process(process, FALSE);
    if (cur) {
      awe_invalidate_hash(cur);
      for (ULONG_PTR i = 0; i < allocated; i++) {
        AWE_PAGE *p = awe_find_pfn(cur, pfns[i]);
        if (p) {
          *p = cur->Pages[cur->Count - 1];
          cur->Count--;
        }
      }
    }
    ExfReleasePushLockExclusive(&g_awe_lock);
    KeLeaveCriticalRegion();
    for (ULONG_PTR i = 0; i < allocated; i++)
      MmFreePage((ULONG64)pfns[i] << PAGE_SHIFT);
  }

  ExFreePoolWithTag(pfns, AWE_TAG);
  ObDereferenceObject(process);
  return status;
}

NTSTATUS NTAPI NtAllocateUserPhysicalPages(HANDLE process_handle,
                                           PULONG_PTR number_of_pages,
                                           PULONG_PTR user_pfn_array)
{
  return awe_allocate_pages(process_handle, number_of_pages, user_pfn_array,
                            nullptr, 0);
}

NTSTATUS NTAPI NtAllocateUserPhysicalPagesEx(
  HANDLE process_handle, PULONG_PTR number_of_pages,
  PULONG_PTR user_pfn_array, PMEM_EXTENDED_PARAMETER extended_parameters,
  ULONG extended_parameter_count)
{
  return awe_allocate_pages(process_handle, number_of_pages, user_pfn_array,
                            extended_parameters, extended_parameter_count);
}

NTSTATUS NTAPI NtFreeUserPhysicalPages(HANDLE process_handle,
                                       PULONG_PTR number_of_pages,
                                       PULONG_PTR user_pfn_array)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!number_of_pages || !user_pfn_array)
    return STATUS_INVALID_PARAMETER;

  ULONG_PTR count = 0;
  NTSTATUS status = awe_copy_in(mode, &count, number_of_pages, sizeof(count));
  if (!NT_SUCCESS(status))
    return status;

  if (count == 0)
    return STATUS_SUCCESS;

  if (count > ((SIZE_T)-1) / sizeof(ULONG_PTR))
    return STATUS_INVALID_PARAMETER;

  PEPROCESS process = nullptr;
  status = PsReferenceProcessHandle(process_handle, PROCESS_VM_OPERATION,
                                    &process);
  if (!NT_SUCCESS(status))
    return status;

  PULONG_PTR pfns = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                    count * sizeof(ULONG_PTR), AWE_TAG);
  if (!pfns) {
    ObDereferenceObject(process);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  status = awe_copy_in(mode, pfns, user_pfn_array, count * sizeof(ULONG_PTR));
  if (!NT_SUCCESS(status)) {
    ExFreePoolWithTag(pfns, AWE_TAG);
    ObDereferenceObject(process);
    return status;
  }

  PMMADDRESS_SPACE as = &process->AddressSpace;
  ULONG_PTR freed = 0;
  NTSTATUS result = STATUS_SUCCESS;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_awe_lock);
  AWE_PROCESS *ap = awe_find_process(process, FALSE);
  if (!ap) {
    result = STATUS_INVALID_PARAMETER;
  }
  else {
    MiLockAddressSpace(as);
    awe_invalidate_hash(ap);
    for (ULONG_PTR i = 0; i < count; i++) {
      AWE_PAGE *p = awe_find_pfn(ap, pfns[i]);
      if (!p) {
        result = STATUS_INVALID_PARAMETER;
        break;
      }

      if (p->MappedVa && as->Root) {
        ULONG64 pte = MiReadPte(as->Root, p->MappedVa);
        ULONG64 pa = (ULONG64)p->Pfn << PAGE_SHIFT;
        if ((pte & MM_PTE_VALID) && (pte & MM_PTE_ADDR_MASK) == pa)
          MiUnmapPage(as->Root, p->MappedVa, as->Asid);
      }

      ULONG64 pa = (ULONG64)p->Pfn << PAGE_SHIFT;
      *p = ap->Pages[ap->Count - 1];
      ap->Count--;
      MmFreePage(pa);
      freed++;
    }
    MiUnlockAddressSpace(as);
  }
  ExfReleasePushLockExclusive(&g_awe_lock);
  KeLeaveCriticalRegion();

  ExFreePoolWithTag(pfns, AWE_TAG);
  ObDereferenceObject(process);

  NTSTATUS out_st = awe_copy_out(mode, number_of_pages, &freed, sizeof(freed));
  if (!NT_SUCCESS(out_st))
    return out_st;
  return result;
}

static NTSTATUS awe_map_pages(const ULONG_PTR *vas, ULONG_PTR count,
                              const ULONG_PTR *pfns)
{
  PEPROCESS process = PsCurrentProcess();
  PMMADDRESS_SPACE as = &process->AddressSpace;
  NTSTATUS status = STATUS_SUCCESS;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_awe_lock);
  MiLockAddressSpace(as);

  if (!as->Root) {
    status = STATUS_PROCESS_IS_TERMINATING;
    goto done;
  }

  for (ULONG_PTR i = 0; i < count; i++) {
    PMMVAD vad = MiFindVad(as, vas[i]);
    if (!vad || (vad->Flags & MM_VAD_PLACEHOLDER)) {
      status = STATUS_CONFLICTING_ADDRESSES;
      goto done;
    }
  }

  AWE_PROCESS *ap = awe_find_process(process, FALSE);
  if (pfns) {
    if (!ap) {
      status = STATUS_INVALID_PARAMETER;
      goto done;
    }

    ULONG gen = ++g_awe_map_gen;
    if (!gen) {
      for (SIZE_T k = 0; k < ap->Count; k++)
        ap->Pages[k].MapGen = 0;
      gen = ++g_awe_map_gen;
    }

    if (ap->Count > 16u && !ap->HashSlots)
      awe_rebuild_hash(ap);

    for (ULONG_PTR i = 0; i < count; i++) {
      AWE_PAGE *p = awe_find_pfn(ap, pfns[i]);
      if (!p) {
        status = STATUS_INVALID_PARAMETER;
        goto done;
      }

      if (p->MapGen == gen) {
        status = STATUS_CONFLICTING_ADDRESSES;
        goto done;
      }
      p->MapGen = gen;

      if (p->MappedVa) {
        BOOLEAN in_target = FALSE;
        for (ULONG_PTR j = 0; j < count; j++) {
          if (vas[j] == p->MappedVa) {
            in_target = TRUE;
            break;
          }
        }
        if (!in_target) {
          status = STATUS_CONFLICTING_ADDRESSES;
          goto done;
        }
      }
    }
  }

  for (ULONG_PTR i = 0; i < count; i++) {
    ULONG64 old = MiReadPte(as->Root, vas[i]);
    if ((old & MM_PTE_VALID) && (old & MM_PTE_SW_SHARED)) {
      if (ap) {
        ULONG_PTR old_pfn = (ULONG_PTR)((old & MM_PTE_ADDR_MASK) >> PAGE_SHIFT);
        AWE_PAGE *op = awe_find_pfn(ap, old_pfn);
        if (op && op->MappedVa == vas[i])
          op->MappedVa = 0;
      }
      MiUnmapPage(as->Root, vas[i], as->Asid);
    }
  }

  if (pfns) {
    ULONG64 attrs = MiProtectToPte(PAGE_READWRITE, TRUE) | MM_PTE_SW_SHARED |
                    MM_PTE_VALID | MM_PTE_PAGE;
    for (ULONG_PTR i = 0; i < count; i++) {
      ULONG64 *pte = MiWalk(as->Root, vas[i], TRUE, 3);
      if (!pte) {
        for (ULONG_PTR j = 0; j < i; j++) {
          AWE_PAGE *rp = awe_find_pfn(ap, pfns[j]);
          if (rp)
            rp->MappedVa = 0;
          MiUnmapPage(as->Root, vas[j], as->Asid);
        }
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
      }

      ULONG64 pa = (ULONG64)pfns[i] << PAGE_SHIFT;
      *pte = pa | attrs;
      AWE_PAGE *p = awe_find_pfn(ap, pfns[i]);
      if (p)
        p->MappedVa = vas[i];
    }

    for (ULONG_PTR i = 0; i < count; i++)
      MiFlushTlbAddressSpaceRange(as, vas[i], 1);
  }

done:
  MiUnlockAddressSpace(as);
  ExfReleasePushLockExclusive(&g_awe_lock);
  KeLeaveCriticalRegion();
  return status;
}

NTSTATUS NTAPI NtMapUserPhysicalPages(PVOID virtual_address,
                                      ULONG_PTR number_of_pages,
                                      PULONG_PTR user_pfn_array)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!virtual_address)
    return STATUS_INVALID_PARAMETER;

  ULONG_PTR base = (ULONG_PTR)virtual_address & ~(ULONG_PTR)(PAGE_SIZE - 1);
  if (base > MM_SECURE_MAX_USER_VA)
    return STATUS_INVALID_PARAMETER;
  if (number_of_pages == 0)
    return STATUS_SUCCESS;
  if (number_of_pages > (MM_SECURE_MAX_USER_VA - base + 1) >> PAGE_SHIFT)
    return STATUS_INVALID_PARAMETER;
  if (number_of_pages > ((SIZE_T)-1) / sizeof(ULONG_PTR))
    return STATUS_INVALID_PARAMETER;

  ULONG_PTR stack_vas[64];
  ULONG_PTR stack_pfns[64];
  SIZE_T bytes = number_of_pages * sizeof(ULONG_PTR);
  PULONG_PTR vas = number_of_pages <= 64u
                       ? stack_vas
                       : ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes, AWE_TAG);
  if (!vas)
    return STATUS_INSUFFICIENT_RESOURCES;

  for (ULONG_PTR i = 0; i < number_of_pages; i++)
    vas[i] = base + (i << PAGE_SHIFT);

  PULONG_PTR pfns = nullptr;
  NTSTATUS status = STATUS_SUCCESS;
  if (user_pfn_array) {
    pfns = number_of_pages <= 64u
               ? stack_pfns
               : ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes, AWE_TAG);
    if (!pfns) {
      if (vas != stack_vas)
        ExFreePoolWithTag(vas, AWE_TAG);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = awe_copy_in(mode, pfns, user_pfn_array, bytes);
  }

  if (NT_SUCCESS(status))
    status = awe_map_pages(vas, number_of_pages, pfns);

  if (pfns && pfns != stack_pfns)
    ExFreePoolWithTag(pfns, AWE_TAG);
  if (vas != stack_vas)
    ExFreePoolWithTag(vas, AWE_TAG);
  return status;
}

NTSTATUS NTAPI NtMapUserPhysicalPagesScatter(PVOID *virtual_addresses,
                                             ULONG_PTR number_of_pages,
                                             PULONG_PTR user_pfn_array)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!virtual_addresses)
    return STATUS_INVALID_PARAMETER;
  if (number_of_pages == 0)
    return STATUS_SUCCESS;
  if (number_of_pages > ((SIZE_T)-1) / sizeof(ULONG_PTR))
    return STATUS_INVALID_PARAMETER;

  ULONG_PTR stack_vas[64];
  ULONG_PTR stack_pfns[64];
  SIZE_T bytes = number_of_pages * sizeof(ULONG_PTR);
  PULONG_PTR vas = number_of_pages <= 64u
                       ? stack_vas
                       : ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes, AWE_TAG);
  if (!vas)
    return STATUS_INSUFFICIENT_RESOURCES;

  NTSTATUS status = awe_copy_in(mode, vas, virtual_addresses, bytes);
  if (!NT_SUCCESS(status)) {
    if (vas != stack_vas)
      ExFreePoolWithTag(vas, AWE_TAG);
    return status;
  }

  for (ULONG_PTR i = 0; i < number_of_pages; i++) {
    vas[i] &= ~(ULONG_PTR)(PAGE_SIZE - 1);
    if (!vas[i] || vas[i] > MM_SECURE_MAX_USER_VA) {
      if (vas != stack_vas)
        ExFreePoolWithTag(vas, AWE_TAG);
      return STATUS_INVALID_PARAMETER;
    }
  }

  PULONG_PTR pfns = nullptr;
  if (user_pfn_array) {
    pfns = number_of_pages <= 64u
               ? stack_pfns
               : ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes, AWE_TAG);
    if (!pfns) {
      if (vas != stack_vas)
        ExFreePoolWithTag(vas, AWE_TAG);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = awe_copy_in(mode, pfns, user_pfn_array, bytes);
  }

  if (NT_SUCCESS(status))
    status = awe_map_pages(vas, number_of_pages, pfns);

  if (pfns && pfns != stack_pfns)
    ExFreePoolWithTag(pfns, AWE_TAG);
  if (vas != stack_vas)
    ExFreePoolWithTag(vas, AWE_TAG);
  return status;
}

#define MAX_PAGING_FILES 16u

typedef struct _MM_PAGING_FILE {
  BOOLEAN Active;
  UNICODE_STRING Name;
  ULONG64 MinimumSize;
  ULONG64 MaximumSize;
  ULONG64 CurrentSize;
  ULONG Priority;
} MM_PAGING_FILE;

static EX_PUSH_LOCK g_pagefile_lock;
static MM_PAGING_FILE g_paging_files[MAX_PAGING_FILES];
static ULONG g_paging_file_count;

NTSTATUS NTAPI NtCreatePagingFile(PUNICODE_STRING page_file_name,
                                  PLARGE_INTEGER minimum_size,
                                  PLARGE_INTEGER maximum_size, ULONG priority)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!SepSinglePrivilegeCheck(SE_CREATE_PAGEFILE_PRIV, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  if (!page_file_name || !minimum_size || !maximum_size)
    return STATUS_INVALID_PARAMETER;

  LARGE_INTEGER min_sz = {};
  LARGE_INTEGER max_sz = {};
  NTSTATUS status = awe_copy_in(mode, &min_sz, minimum_size, sizeof(min_sz));
  if (!NT_SUCCESS(status))
    return status;
  status = awe_copy_in(mode, &max_sz, maximum_size, sizeof(max_sz));
  if (!NT_SUCCESS(status))
    return status;

  if (min_sz.QuadPart < (LONGLONG)PAGE_SIZE ||
      max_sz.QuadPart < min_sz.QuadPart)
    return STATUS_INVALID_PARAMETER;

  UNICODE_STRING name = {};
  if (mode == UserMode) {
    status = KiCaptureUnicodeString(&name, page_file_name);
    if (!NT_SUCCESS(status))
      return status;
  }
  else {
    status = KiCaptureUnicodeStringValue(&name, *page_file_name);
    if (!NT_SUCCESS(status))
      return status;
  }

  if (!name.Length || (name.Length & 1u)) {
    KiFreeCapturedString(&name);
    return STATUS_OBJECT_NAME_INVALID;
  }

  ULONG64 aligned_min = ((ULONG64)min_sz.QuadPart + PAGE_SIZE - 1) &
                        ~(ULONG64)(PAGE_SIZE - 1);
  ULONG64 aligned_max = ((ULONG64)max_sz.QuadPart + PAGE_SIZE - 1) &
                        ~(ULONG64)(PAGE_SIZE - 1);

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_pagefile_lock);
  if (g_paging_file_count >= MAX_PAGING_FILES) {
    status = STATUS_TOO_MANY_PAGING_FILES_;
  }
  else {
    BOOLEAN dup = FALSE;
    for (ULONG i = 0; i < g_paging_file_count; i++) {
      if (g_paging_files[i].Active &&
          RtlEqualUnicodeString(&g_paging_files[i].Name, &name, TRUE)) {
        dup = TRUE;
        break;
      }
    }

    if (dup) {
      status = STATUS_OBJECT_NAME_COLLISION;
    }
    else {
      PWSTR copy = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                   name.Length + sizeof(WCHAR), PAGEFILE_TAG);
      if (!copy) {
        status = STATUS_INSUFFICIENT_RESOURCES;
      }
      else {
        memcpy(copy, name.Buffer, name.Length);
        copy[name.Length / sizeof(WCHAR)] = 0;
        MM_PAGING_FILE *pf = &g_paging_files[g_paging_file_count++];
        pf->Active = TRUE;
        pf->Name.Buffer = copy;
        pf->Name.Length = name.Length;
        pf->Name.MaximumLength = (USHORT)(name.Length + sizeof(WCHAR));
        pf->MinimumSize = aligned_min;
        pf->MaximumSize = aligned_max;
        pf->CurrentSize = aligned_min;
        pf->Priority = priority;
        status = STATUS_SUCCESS;
      }
    }
  }
  ExfReleasePushLockExclusive(&g_pagefile_lock);
  KeLeaveCriticalRegion();

  KiFreeCapturedString(&name);
  return status;
}

typedef struct _NTPSS_MEMORY_BULK_INFORMATION {
  ULONG QueryFlags;
  ULONG NumberOfEntries;
  PVOID NextValidAddress;
} NTPSS_MEMORY_BULK_INFORMATION;

NTSTATUS NTAPI NtPssCaptureVaSpaceBulk(HANDLE process_handle,
                                       PVOID base_address,
                                       PVOID bulk_information,
                                       SIZE_T bulk_information_length,
                                       PSIZE_T return_length)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  SIZE_T min_len = sizeof(NTPSS_MEMORY_BULK_INFORMATION) +
                   sizeof(MEMORY_BASIC_INFORMATION);
  if (!bulk_information)
    return STATUS_INVALID_PARAMETER;
  if (bulk_information_length < min_len) {
    if (return_length)
      awe_copy_out(mode, return_length, &min_len, sizeof(min_len));
    return STATUS_BUFFER_TOO_SMALL;
  }

  NTPSS_MEMORY_BULK_INFORMATION hdr = {};
  NTSTATUS status = awe_copy_in(mode, &hdr, bulk_information, sizeof(hdr));
  if (!NT_SUCCESS(status))
    return status;

  ULONG_PTR va = (ULONG_PTR)base_address & ~(ULONG_PTR)(PAGE_SIZE - 1);
  if (va > MM_SECURE_MAX_USER_VA)
    return STATUS_INVALID_PARAMETER;

  PEPROCESS process = nullptr;
  status = PsReferenceProcessHandle(process_handle, PROCESS_QUERY_INFORMATION,
                                    &process);
  if (!NT_SUCCESS(status))
    return status;

  SIZE_T max_entries =
    (bulk_information_length - sizeof(hdr)) / sizeof(MEMORY_BASIC_INFORMATION);
  PUCHAR out_entries = (PUCHAR)bulk_information + sizeof(hdr);
  ULONG count = 0;

  while (count < max_entries && va <= MM_SECURE_MAX_USER_VA) {
    MEMORY_BASIC_INFORMATION mbi = {};
    status = MiQueryVirtual(process, (PVOID)va, &mbi);
    if (!NT_SUCCESS(status))
      break;

    status = awe_copy_out(mode,
                          out_entries + (SIZE_T)count * sizeof(mbi), &mbi,
                          sizeof(mbi));
    if (!NT_SUCCESS(status))
      break;

    count++;
    ULONG_PTR next = (ULONG_PTR)mbi.BaseAddress + mbi.RegionSize;
    if (next <= va || next > MM_SECURE_MAX_USER_VA) {
      va = 0;
      break;
    }
    va = next;
  }

  ObDereferenceObject(process);

  if (!NT_SUCCESS(status) && count == 0)
    return status;

  hdr.NumberOfEntries = count;
  hdr.NextValidAddress =
    (va && va <= MM_SECURE_MAX_USER_VA) ? (PVOID)va : nullptr;
  status = awe_copy_out(mode, bulk_information, &hdr, sizeof(hdr));
  if (!NT_SUCCESS(status))
    return status;

  SIZE_T written =
    sizeof(hdr) + (SIZE_T)count * sizeof(MEMORY_BASIC_INFORMATION);
  if (return_length) {
    NTSTATUS rl = awe_copy_out(mode, return_length, &written, sizeof(written));
    if (!NT_SUCCESS(rl))
      return rl;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtMapCMFModule(ULONG what, ULONG index, PULONG cache_index_out,
                              PULONG cache_flags_out, PULONG view_size_out,
                              PVOID *base_address)
{
  (void)index;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (what > 2u)
    return STATUS_INVALID_PARAMETER_1;
  if (!base_address)
    return STATUS_INVALID_PARAMETER_6;

  ULONG zero_u32 = 0;
  PVOID zero_ptr = nullptr;
  NTSTATUS status = awe_copy_out(mode, base_address, &zero_ptr,
                                 sizeof(zero_ptr));
  if (!NT_SUCCESS(status))
    return status;
  if (cache_index_out) {
    status = awe_copy_out(mode, cache_index_out, &zero_u32, sizeof(zero_u32));
    if (!NT_SUCCESS(status))
      return status;
  }
  if (cache_flags_out) {
    status = awe_copy_out(mode, cache_flags_out, &zero_u32, sizeof(zero_u32));
    if (!NT_SUCCESS(status))
      return status;
  }
  if (view_size_out) {
    status = awe_copy_out(mode, view_size_out, &zero_u32, sizeof(zero_u32));
    if (!NT_SUCCESS(status))
      return status;
  }

  return what == 2u ? STATUS_NOT_FOUND : STATUS_OBJECT_NAME_NOT_FOUND;
}

#define ENCLAVE_TYPE_SGX 0x00000001u
#define ENCLAVE_TYPE_SGX2 0x00000002u
#define ENCLAVE_TYPE_VBS 0x00000010u
#define ENCLAVE_TYPE_VBS_BASIC 0x00000011u

#define ENCLAVE_STATE_CREATED 1u
#define ENCLAVE_STATE_INITIALIZED 2u
#define ENCLAVE_STATE_TERMINATED 3u

typedef struct _MM_ENCLAVE {
  LIST_ENTRY Links;
  PEPROCESS Process;
  ULONG_PTR BaseAddress;
  SIZE_T Size;
  SIZE_T InitialCommitment;
  ULONG Type;
  ULONG State;
  ULONG Flags;
  UCHAR OwnerId[32];
} MM_ENCLAVE;

static EX_PUSH_LOCK g_enclave_lock;
static LIST_ENTRY g_enclaves = {&g_enclaves, &g_enclaves};

static void enclave_purge_process(PEPROCESS process)
{
  LIST_ENTRY dead = {&dead, &dead};
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_enclave_lock);
  for (PLIST_ENTRY e = g_enclaves.Flink; e != &g_enclaves;) {
    PLIST_ENTRY next = e->Flink;
    MM_ENCLAVE *enc = CONTAINING_RECORD(e, MM_ENCLAVE, Links);
    if (enc->Process == process) {
      RemoveEntryList(&enc->Links);
      InsertTailList(&dead, &enc->Links);
    }
    e = next;
  }
  ExfReleasePushLockExclusive(&g_enclave_lock);
  KeLeaveCriticalRegion();

  while (!IsListEmpty(&dead)) {
    PLIST_ENTRY e = RemoveHeadList(&dead);
    MM_ENCLAVE *enc = CONTAINING_RECORD(e, MM_ENCLAVE, Links);
    ExFreePoolWithTag(enc, ENCLAVE_TAG);
  }
}

static MM_ENCLAVE *enclave_find_by_base(PEPROCESS process, ULONG_PTR base)
{
  for (PLIST_ENTRY e = g_enclaves.Flink; e != &g_enclaves; e = e->Flink) {
    MM_ENCLAVE *enc = CONTAINING_RECORD(e, MM_ENCLAVE, Links);
    if (enc->Process == process && enc->BaseAddress == base)
      return enc;
  }
  return nullptr;
}

static MM_ENCLAVE *enclave_find_containing(PEPROCESS process, ULONG_PTR addr,
                                           SIZE_T length)
{
  if (addr + length < addr)
    return nullptr;
  for (PLIST_ENTRY e = g_enclaves.Flink; e != &g_enclaves; e = e->Flink) {
    MM_ENCLAVE *enc = CONTAINING_RECORD(e, MM_ENCLAVE, Links);
    if (enc->Process == process && addr >= enc->BaseAddress &&
        addr + length <= enc->BaseAddress + enc->Size)
      return enc;
  }
  return nullptr;
}

NTSTATUS NTAPI NtCreateEnclave(HANDLE process_handle, PVOID *base_address,
                               ULONG_PTR zero_bits, SIZE_T size,
                               SIZE_T initial_commitment, ULONG enclave_type,
                               PVOID enclave_information,
                               ULONG enclave_information_length,
                               PULONG enclave_error)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!base_address || !size || initial_commitment > size)
    return STATUS_INVALID_PARAMETER;

  if (enclave_type != ENCLAVE_TYPE_SGX && enclave_type != ENCLAVE_TYPE_SGX2 &&
      enclave_type != ENCLAVE_TYPE_VBS &&
      enclave_type != ENCLAVE_TYPE_VBS_BASIC)
    return STATUS_INVALID_PARAMETER_6;

  PVOID requested_base = nullptr;
  NTSTATUS status = awe_copy_in(mode, &requested_base, base_address,
                                sizeof(requested_base));
  if (!NT_SUCCESS(status))
    return status;

  ULONG vbs_flags = 0;
  UCHAR owner_id[32] = {};
  if (enclave_information_length > 0) {
    if (!enclave_information)
      return STATUS_INVALID_PARAMETER;
    UCHAR probe[36] = {};
    SIZE_T copy_len = enclave_information_length < sizeof(probe)
                        ? enclave_information_length
                        : sizeof(probe);
    status = awe_copy_in(mode, probe, enclave_information, copy_len);
    if (!NT_SUCCESS(status))
      return status;
    if ((enclave_type == ENCLAVE_TYPE_VBS ||
         enclave_type == ENCLAVE_TYPE_VBS_BASIC) &&
        copy_len >= 36) {
      memcpy(&vbs_flags, probe, sizeof(vbs_flags));
      memcpy(owner_id, probe + 4, sizeof(owner_id));
    }
  }

  PEPROCESS process = nullptr;
  status = PsReferenceProcessHandle(process_handle, PROCESS_VM_OPERATION,
                                    &process);
  if (!NT_SUCCESS(status))
    return status;

  SIZE_T alloc_size = (size + PAGE_SIZE - 1) & ~(SIZE_T)(PAGE_SIZE - 1);
  if (alloc_size < size) {
    ObDereferenceObject(process);
    return STATUS_INVALID_PARAMETER;
  }

  PVOID alloc_base = requested_base;
  status = MiAllocateVirtualEx(process, &alloc_base, &alloc_size,
                               MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE,
                               zero_bits, nullptr);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(process);
    return status;
  }

  MM_ENCLAVE *enc = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*enc),
                                    ENCLAVE_TAG);
  if (!enc) {
    SIZE_T free_sz = 0;
    MiFreeVirtual(process, &alloc_base, &free_sz, MEM_RELEASE);
    ObDereferenceObject(process);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memset(enc, 0, sizeof(*enc));
  enc->Process = process;
  enc->BaseAddress = (ULONG_PTR)alloc_base;
  enc->Size = alloc_size;
  enc->InitialCommitment = initial_commitment;
  enc->Type = enclave_type;
  enc->State = ENCLAVE_STATE_CREATED;
  enc->Flags = vbs_flags;
  memcpy(enc->OwnerId, owner_id, sizeof(owner_id));

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_enclave_lock);
  InsertTailList(&g_enclaves, &enc->Links);
  ExfReleasePushLockExclusive(&g_enclave_lock);
  KeLeaveCriticalRegion();

  status = awe_copy_out(mode, base_address, &alloc_base, sizeof(alloc_base));
  if (NT_SUCCESS(status) && enclave_error) {
    ULONG zero_err = 0;
    status = awe_copy_out(mode, enclave_error, &zero_err, sizeof(zero_err));
  }

  if (!NT_SUCCESS(status)) {
    KeEnterCriticalRegion();
    ExfAcquirePushLockExclusive(&g_enclave_lock);
    RemoveEntryList(&enc->Links);
    ExfReleasePushLockExclusive(&g_enclave_lock);
    KeLeaveCriticalRegion();
    SIZE_T free_sz = 0;
    MiFreeVirtual(process, &alloc_base, &free_sz, MEM_RELEASE);
    ExFreePoolWithTag(enc, ENCLAVE_TAG);
  }

  ObDereferenceObject(process);
  return status;
}

NTSTATUS NTAPI NtLoadEnclaveData(HANDLE process_handle, PVOID base_address,
                                 PVOID buffer, SIZE_T buffer_size,
                                 ULONG protect, PVOID page_information,
                                 ULONG page_information_length,
                                 PSIZE_T number_of_bytes_written,
                                 PULONG enclave_error)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!base_address || !buffer || !buffer_size)
    return STATUS_INVALID_PARAMETER;
  if (!MiProtectionIsValid(protect))
    return STATUS_INVALID_PAGE_PROTECTION;
  if (page_information_length > 0 && !page_information)
    return STATUS_INVALID_PARAMETER;

  PEPROCESS process = nullptr;
  NTSTATUS status = PsReferenceProcessHandle(
    process_handle, PROCESS_VM_OPERATION | PROCESS_VM_WRITE, &process);
  if (!NT_SUCCESS(status))
    return status;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_enclave_lock);
  MM_ENCLAVE *enc = enclave_find_containing(process, (ULONG_PTR)base_address,
                                            buffer_size);
  if (!enc)
    status = STATUS_INVALID_ADDRESS;
  else if (enc->State != ENCLAVE_STATE_CREATED)
    status = STATUS_INVALID_PARAMETER;
  ExfReleasePushLockExclusive(&g_enclave_lock);
  KeLeaveCriticalRegion();

  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(process);
    return status;
  }

  const SIZE_T chunk_cap = 16384;
  PUCHAR scratch = ExAllocatePool2(POOL_FLAG_NON_PAGED, chunk_cap, ENCLAVE_TAG);
  if (!scratch) {
    ObDereferenceObject(process);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  SIZE_T done = 0;
  while (done < buffer_size) {
    SIZE_T n = buffer_size - done;
    if (n > chunk_cap)
      n = chunk_cap;
    status = awe_copy_in(mode, scratch, (const UCHAR *)buffer + done, n);
    if (!NT_SUCCESS(status))
      break;
    status = IopCopyToProcess(process, (PUCHAR)base_address + done, scratch, n);
    if (!NT_SUCCESS(status))
      break;
    done += n;
  }
  ExFreePoolWithTag(scratch, ENCLAVE_TAG);

  if (NT_SUCCESS(status)) {
    PVOID prot_base = base_address;
    SIZE_T prot_size = buffer_size;
    ULONG old_prot = 0;
    status = MiProtectVirtual(process, &prot_base, &prot_size, protect,
                              &old_prot);
  }

  ObDereferenceObject(process);

  if (NT_SUCCESS(status) && number_of_bytes_written)
    status = awe_copy_out(mode, number_of_bytes_written, &done, sizeof(done));
  if (NT_SUCCESS(status) && enclave_error) {
    ULONG zero_err = 0;
    status = awe_copy_out(mode, enclave_error, &zero_err, sizeof(zero_err));
  }

  return status;
}

NTSTATUS NTAPI NtInitializeEnclave(HANDLE process_handle, PVOID base_address,
                                   PVOID enclave_information,
                                   ULONG enclave_information_length,
                                   PULONG enclave_error)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!base_address)
    return STATUS_INVALID_PARAMETER;
  if (enclave_information_length > 0 && !enclave_information)
    return STATUS_INVALID_PARAMETER;

  PEPROCESS process = nullptr;
  NTSTATUS status = PsReferenceProcessHandle(process_handle,
                                             PROCESS_VM_OPERATION, &process);
  if (!NT_SUCCESS(status))
    return status;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_enclave_lock);
  MM_ENCLAVE *enc = enclave_find_by_base(process, (ULONG_PTR)base_address);
  if (!enc) {
    status = STATUS_INVALID_ADDRESS;
  }
  else if (enc->State != ENCLAVE_STATE_CREATED) {
    status = STATUS_INVALID_PARAMETER;
  }
  else {
    enc->State = ENCLAVE_STATE_INITIALIZED;
    status = STATUS_SUCCESS;
  }
  ExfReleasePushLockExclusive(&g_enclave_lock);
  KeLeaveCriticalRegion();

  ObDereferenceObject(process);

  if (NT_SUCCESS(status) && enclave_error) {
    ULONG zero_err = 0;
    status = awe_copy_out(mode, enclave_error, &zero_err, sizeof(zero_err));
  }

  return status;
}

NTSTATUS NTAPI NtCallEnclave(PVOID routine, PVOID parameter,
                             BOOLEAN wait_for_thread, PVOID *return_value)
{
  (void)parameter;
  (void)wait_for_thread;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!routine)
    return STATUS_INVALID_PARAMETER;

  PEPROCESS process = PsCurrentProcess();
  NTSTATUS status = STATUS_SUCCESS;

  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_enclave_lock);
  MM_ENCLAVE *enc = enclave_find_containing(process, (ULONG_PTR)routine, 1);
  if (!enc)
    status = STATUS_INVALID_ADDRESS;
  else if (enc->State != ENCLAVE_STATE_INITIALIZED)
    status = STATUS_INVALID_PARAMETER;
  ExfReleasePushLockShared(&g_enclave_lock);
  KeLeaveCriticalRegion();

  if (!NT_SUCCESS(status))
    return status;

  MEMORY_BASIC_INFORMATION mbi = {};
  status = MiQueryVirtual(process, routine, &mbi);
  if (!NT_SUCCESS(status))
    return status;
  if (mbi.State != MEM_COMMIT)
    return STATUS_ACCESS_VIOLATION;

  if (return_value) {
    PVOID ret = nullptr;
    status = awe_copy_out(mode, return_value, &ret, sizeof(ret));
    if (!NT_SUCCESS(status))
      return status;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtTerminateEnclave(PVOID base_address, BOOLEAN wait_for_thread)
{
  (void)wait_for_thread;
  if (!base_address)
    return STATUS_INVALID_PARAMETER;

  PEPROCESS process = PsCurrentProcess();
  MM_ENCLAVE *dead = nullptr;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_enclave_lock);
  MM_ENCLAVE *enc = enclave_find_by_base(process, (ULONG_PTR)base_address);
  if (enc) {
    enc->State = ENCLAVE_STATE_TERMINATED;
    RemoveEntryList(&enc->Links);
    dead = enc;
  }
  ExfReleasePushLockExclusive(&g_enclave_lock);
  KeLeaveCriticalRegion();

  if (!dead)
    return STATUS_INVALID_ADDRESS;

  PVOID va = (PVOID)dead->BaseAddress;
  SIZE_T sz = 0;
  MiFreeVirtual(process, &va, &sz, MEM_RELEASE);
  ExFreePoolWithTag(dead, ENCLAVE_TAG);
  return STATUS_SUCCESS;
}

#define STATUS_HARDWARE_MEMORY_ERROR_ ((NTSTATUS)0xC0000709L)
#define BAD_PFN_TAG KI_TAG('M', 'm', 'B', 'p')
#define BAD_PFN_EMPTY (~0ULL)
#define BAD_PFN_INIT_CAP 64u
#define MM_KERNEL_STACK_GROW_STEP 0x3000u

PVOID NTAPI MmMapIoSpace(ULONG64 address, SIZE_T size,
                         MEMORY_CACHING_TYPE cache);
void NTAPI MmUnmapIoSpace(PVOID base, SIZE_T size);
BOOLEAN NTAPI SeSinglePrivilegeCheck(LUID privilege, KPROCESSOR_MODE mode);

NTSTATUS NTAPI MmGetCacheAttributeEx(PHYSICAL_ADDRESS physical_address,
                                     ULONG flags,
                                     MEMORY_CACHING_TYPE *cache_type)
{
  if (flags & ~1u)
    return STATUS_INVALID_PARAMETER_2;
  if (!cache_type)
    return STATUS_INVALID_PARAMETER_3;

  ULONG64 pa = (ULONG64)physical_address.QuadPart & ~(ULONG64)(PAGE_SIZE - 1u);
  PMMPFN pfn = MiGetPfn(pa);
  if (pfn) {
    *cache_type = MmCached;
    return STATUS_SUCCESS;
  }

  if (flags & 1u)
    return STATUS_NOT_FOUND;

  *cache_type = MmNonCached;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI MmGetCacheAttribute(PHYSICAL_ADDRESS physical_address,
                                   MEMORY_CACHING_TYPE *cache_type)
{
  return MmGetCacheAttributeEx(physical_address, 0, cache_type);
}

NTSTATUS NTAPI MiGrowKernelStackExport(PVOID current_stack)
{
  PKTHREAD thread = KiCurrentThread();
  if (!thread || !current_stack)
    return STATUS_INVALID_PARAMETER;

  ULONG_PTR sp = (ULONG_PTR)current_stack;
  ULONG_PTR limit = (ULONG_PTR)thread->StackLimit;
  ULONG_PTR base = (ULONG_PTR)thread->StackBase;
  if (sp < limit || sp >= base)
    return STATUS_STACK_OVERFLOW;

  if (sp - limit >= MM_KERNEL_STACK_GROW_STEP)
    return STATUS_SUCCESS;

  if (!thread->StackAllocation)
    return STATUS_STACK_OVERFLOW;

  return MmGrowKernelStack(thread, MM_KERNEL_STACK_GROW_STEP)
           ? STATUS_SUCCESS
           : STATUS_STACK_OVERFLOW;
}

BOOLEAN NTAPI MmIsRecursiveIoFault(void)
{
  PETHREAD thread = PsCurrentThread();
  if (!thread)
    return FALSE;

  const UCHAR *raw = (const UCHAR *)thread;
  if (raw[0x5AD] != 0 || raw[0x5AC] == 1)
    return TRUE;

  return (ULONG_PTR)thread->TopLevelIrp == 3u;
}

PVOID NTAPI MmMapVideoDisplay(PHYSICAL_ADDRESS physical_address,
                              SIZE_T number_of_bytes,
                              MEMORY_CACHING_TYPE cache_type)
{
  if (!number_of_bytes || (ULONG)cache_type >= 6u)
    return nullptr;

  return MmMapIoSpace((ULONG64)physical_address.QuadPart, number_of_bytes,
                      cache_type);
}

void NTAPI MmUnmapVideoDisplay(PVOID base_address, SIZE_T number_of_bytes)
{
  MmUnmapIoSpace(base_address, number_of_bytes);
}

NTSTATUS NTAPI MmMapUserAddressesToPage(PVOID base_address,
                                        SIZE_T number_of_bytes,
                                        PVOID page_address)
{
  if (!base_address || !number_of_bytes || !page_address)
    return STATUS_INVALID_PARAMETER;

  ULONG_PTR start = (ULONG_PTR)base_address;
  if ((start & (PAGE_SIZE - 1u)) || (number_of_bytes & (PAGE_SIZE - 1u)))
    return STATUS_INVALID_PARAMETER;
  if (start + number_of_bytes < start ||
      start + number_of_bytes - 1u > MM_SECURE_MAX_USER_VA) {
    return STATUS_INVALID_PARAMETER;
  }

  LARGE_INTEGER phys = MmGetPhysicalAddress(page_address);
  ULONG64 pa = (ULONG64)phys.QuadPart & ~(ULONG64)(PAGE_SIZE - 1u);
  if (!pa)
    return STATUS_INVALID_PARAMETER;

  PEPROCESS process = PsCurrentProcess();
  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (!as->Root)
    return STATUS_INVALID_ADDRESS;

  SIZE_T pages = number_of_bytes >> PAGE_SHIFT;
  ULONG64 attrs = MiProtectToPte(PAGE_READWRITE, TRUE) | MM_PTE_SW_SHARED;

  for (SIZE_T i = 0; i < pages; i++) {
    ULONG_PTR va = start + (i << PAGE_SHIFT);
    if (!MiMapPageView(as->Root, va, pa, attrs)) {
      for (SIZE_T j = 0; j < i; j++)
        MiUnmapPage(as->Root, start + (j << PAGE_SHIFT), as->Asid);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
  }

  return STATUS_SUCCESS;
}

typedef struct _BAD_PFN_SET {
  ULONG64 *Entries;
  ULONG Capacity;
  ULONG Count;
} BAD_PFN_SET;

static EX_PUSH_LOCK g_bad_pfn_lock;
static BAD_PFN_SET g_bad_pfns;

static inline ULONG bad_pfn_hash(ULONG64 pfn)
{
  pfn ^= pfn >> 33;
  pfn *= 0xFF51AFD7ED558CCDULL;
  pfn ^= pfn >> 33;
  pfn *= 0xC4CEB9FE1A85EC53ULL;
  pfn ^= pfn >> 33;
  return (ULONG)pfn;
}

static BOOLEAN bad_pfn_grow_locked(ULONG min_cap)
{
  ULONG cap = g_bad_pfns.Capacity ? g_bad_pfns.Capacity : BAD_PFN_INIT_CAP;
  while (cap < min_cap) {
    if (cap >= 0x40000000u)
      return FALSE;
    cap <<= 1;
  }

  ULONG64 *table = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                   (SIZE_T)cap * sizeof(ULONG64), BAD_PFN_TAG);
  if (!table)
    return FALSE;

  for (ULONG i = 0; i < cap; i++)
    table[i] = BAD_PFN_EMPTY;

  ULONG mask = cap - 1u;
  if (g_bad_pfns.Entries) {
    for (ULONG i = 0; i < g_bad_pfns.Capacity; i++) {
      ULONG64 pfn = g_bad_pfns.Entries[i];
      if (pfn == BAD_PFN_EMPTY)
        continue;
      ULONG idx = bad_pfn_hash(pfn) & mask;
      while (table[idx] != BAD_PFN_EMPTY)
        idx = (idx + 1u) & mask;
      table[idx] = pfn;
    }
    ExFreePoolWithTag(g_bad_pfns.Entries, BAD_PFN_TAG);
  }

  g_bad_pfns.Entries = table;
  g_bad_pfns.Capacity = cap;
  return TRUE;
}

static BOOLEAN bad_pfn_contains_locked(ULONG64 pfn)
{
  if (!g_bad_pfns.Entries || !g_bad_pfns.Count)
    return FALSE;

  ULONG mask = g_bad_pfns.Capacity - 1u;
  ULONG idx = bad_pfn_hash(pfn) & mask;
  while (g_bad_pfns.Entries[idx] != BAD_PFN_EMPTY) {
    if (g_bad_pfns.Entries[idx] == pfn)
      return TRUE;
    idx = (idx + 1u) & mask;
  }

  return FALSE;
}

static BOOLEAN bad_pfn_insert_locked(ULONG64 pfn)
{
  if (!g_bad_pfns.Entries ||
      (g_bad_pfns.Count + 1u) * 4u >= g_bad_pfns.Capacity * 3u) {
    ULONG target = g_bad_pfns.Capacity ? g_bad_pfns.Capacity * 2u
                                       : BAD_PFN_INIT_CAP;
    if (!bad_pfn_grow_locked(target))
      return FALSE;
  }

  ULONG mask = g_bad_pfns.Capacity - 1u;
  ULONG idx = bad_pfn_hash(pfn) & mask;
  while (g_bad_pfns.Entries[idx] != BAD_PFN_EMPTY) {
    if (g_bad_pfns.Entries[idx] == pfn)
      return TRUE;
    idx = (idx + 1u) & mask;
  }

  g_bad_pfns.Entries[idx] = pfn;
  g_bad_pfns.Count++;
  return TRUE;
}

static BOOLEAN bad_pfn_remove_locked(ULONG64 pfn)
{
  if (!g_bad_pfns.Entries || !g_bad_pfns.Count)
    return FALSE;

  ULONG mask = g_bad_pfns.Capacity - 1u;
  ULONG idx = bad_pfn_hash(pfn) & mask;
  while (g_bad_pfns.Entries[idx] != BAD_PFN_EMPTY) {
    if (g_bad_pfns.Entries[idx] == pfn) {
      ULONG hole = idx;
      ULONG cur = (hole + 1u) & mask;
      while (g_bad_pfns.Entries[cur] != BAD_PFN_EMPTY) {
        ULONG home = bad_pfn_hash(g_bad_pfns.Entries[cur]) & mask;
        if (((cur - home) & mask) >= ((cur - hole) & mask)) {
          g_bad_pfns.Entries[hole] = g_bad_pfns.Entries[cur];
          hole = cur;
        }
        cur = (cur + 1u) & mask;
      }
      g_bad_pfns.Entries[hole] = BAD_PFN_EMPTY;
      g_bad_pfns.Count--;
      return TRUE;
    }
    idx = (idx + 1u) & mask;
  }

  return FALSE;
}

NTSTATUS NTAPI MmMarkPhysicalMemoryAsBad(PPHYSICAL_ADDRESS start_address,
                                         PLARGE_INTEGER number_of_bytes)
{
  if (!start_address || !number_of_bytes)
    return STATUS_INVALID_PARAMETER;

  ULONG64 raw_start = (ULONG64)start_address->QuadPart;
  if ((raw_start & 0xFFEu) != 0)
    return STATUS_INVALID_PARAMETER_1;
  if (number_of_bytes->QuadPart <= 0 ||
      ((ULONG64)number_of_bytes->QuadPart & 0xFFFu) != 0) {
    return STATUS_INVALID_PARAMETER_2;
  }

  ULONG64 start_pfn = raw_start >> PAGE_SHIFT;
  ULONG64 count = (ULONG64)number_of_bytes->QuadPart >> PAGE_SHIFT;
  if (start_pfn + count < start_pfn)
    return STATUS_INVALID_PARAMETER;

  ULONG64 marked = 0;
  NTSTATUS status = STATUS_SUCCESS;

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_bad_pfn_lock);
  for (ULONG64 i = 0; i < count; i++) {
    if (!bad_pfn_insert_locked(start_pfn + i)) {
      status = STATUS_INSUFFICIENT_RESOURCES;
      break;
    }
    marked++;
  }
  ExfReleasePushLockExclusive(&g_bad_pfn_lock);
  KeLeaveCriticalRegion();

  number_of_bytes->QuadPart = (LONGLONG)(marked << PAGE_SHIFT);
  return status;
}

NTSTATUS NTAPI MmMarkPhysicalMemoryAsGood(PPHYSICAL_ADDRESS start_address,
                                          PLARGE_INTEGER number_of_bytes)
{
  if (!start_address || !number_of_bytes)
    return STATUS_INVALID_PARAMETER;

  ULONG64 raw_start = (ULONG64)start_address->QuadPart;
  if ((raw_start & 0xFFFu) != 0)
    return STATUS_INVALID_PARAMETER_1;
  if (number_of_bytes->QuadPart <= 0 ||
      ((ULONG64)number_of_bytes->QuadPart & 0xFFFu) != 0) {
    return STATUS_INVALID_PARAMETER_2;
  }

  ULONG64 start_pfn = raw_start >> PAGE_SHIFT;
  ULONG64 count = (ULONG64)number_of_bytes->QuadPart >> PAGE_SHIFT;
  if (start_pfn + count < start_pfn)
    return STATUS_INVALID_PARAMETER;

  ULONG64 recovered = 0;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_bad_pfn_lock);
  for (ULONG64 i = 0; i < count; i++) {
    if (bad_pfn_remove_locked(start_pfn + i))
      recovered++;
  }
  ExfReleasePushLockExclusive(&g_bad_pfn_lock);
  KeLeaveCriticalRegion();

  number_of_bytes->QuadPart = (LONGLONG)(recovered << PAGE_SHIFT);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI MmGetPageBadStatus(PPHYSICAL_ADDRESS physical_address)
{
  if (!physical_address)
    return STATUS_INVALID_PARAMETER;

  ULONG64 pfn = (ULONG64)physical_address->QuadPart >> PAGE_SHIFT;
  BOOLEAN bad = FALSE;

  KeEnterCriticalRegion();
  ExfAcquirePushLockShared(&g_bad_pfn_lock);
  bad = bad_pfn_contains_locked(pfn);
  ExfReleasePushLockShared(&g_bad_pfn_lock);
  KeLeaveCriticalRegion();

  return bad ? STATUS_HARDWARE_MEMORY_ERROR_ : STATUS_SUCCESS;
}

static volatile SIZE_T g_paged_pool_lock_charges;
static volatile SIZE_T g_precharged_locked_pages;

BOOLEAN NTAPI MmObtainChargesToLockPagedPool(PVOID paged_pool_address,
                                             SIZE_T number_of_bytes)
{
  if (!paged_pool_address || !number_of_bytes)
    return FALSE;

  ULONG_PTR addr = (ULONG_PTR)paged_pool_address;
  if (addr + number_of_bytes < addr)
    return FALSE;

  SIZE_T pages = ADDRESS_AND_SIZE_TO_SPAN_PAGES(paged_pool_address,
                                                number_of_bytes);
  SIZE_T max_pages = HalBootInfo && HalBootInfo->ram_size
                       ? (SIZE_T)(HalBootInfo->ram_size >> (PAGE_SHIFT + 1))
                       : 0x100000u;

  SIZE_T cur = __atomic_load_n(&g_paged_pool_lock_charges, __ATOMIC_ACQUIRE);
  for (;;) {
    if (pages > max_pages || cur > max_pages - pages)
      return FALSE;
    if (__atomic_compare_exchange_n(&g_paged_pool_lock_charges, &cur,
                                    cur + pages, FALSE, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE)) {
      return TRUE;
    }
  }
}

void NTAPI MmReturnChargesToLockPagedPool(PVOID paged_pool_address,
                                          SIZE_T number_of_bytes)
{
  if (!paged_pool_address || !number_of_bytes)
    return;

  SIZE_T pages = ADDRESS_AND_SIZE_TO_SPAN_PAGES(paged_pool_address,
                                                number_of_bytes);
  SIZE_T cur = __atomic_load_n(&g_paged_pool_lock_charges, __ATOMIC_ACQUIRE);
  for (;;) {
    SIZE_T next = cur > pages ? cur - pages : 0;
    if (__atomic_compare_exchange_n(&g_paged_pool_lock_charges, &cur, next,
                                    FALSE, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE)) {
      return;
    }
  }
}

void NTAPI MmLockPreChargedPagedPool(PVOID address, SIZE_T number_of_bytes)
{
  if (!address || !number_of_bytes)
    return;

  SIZE_T pages = ADDRESS_AND_SIZE_TO_SPAN_PAGES(address, number_of_bytes);
  __atomic_add_fetch(&g_precharged_locked_pages, pages, __ATOMIC_RELAXED);
}

void NTAPI MmUnlockPreChargedPagedPool(PVOID address, SIZE_T number_of_bytes)
{
  if (!address || !number_of_bytes)
    return;

  SIZE_T pages = ADDRESS_AND_SIZE_TO_SPAN_PAGES(address, number_of_bytes);
  SIZE_T cur = __atomic_load_n(&g_precharged_locked_pages, __ATOMIC_ACQUIRE);
  for (;;) {
    SIZE_T next = cur > pages ? cur - pages : 0;
    if (__atomic_compare_exchange_n(&g_precharged_locked_pages, &cur, next,
                                    FALSE, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE)) {
      return;
    }
  }
}

NTSTATUS NTAPI MmConfigureGraphicsPtes(PVOID address, SIZE_T size, ULONG flags)
{
  if (!address || !size)
    return STATUS_INVALID_PARAMETER;
  if (((ULONG_PTR)address & (PAGE_SIZE - 1u)) || (size & (PAGE_SIZE - 1u)))
    return STATUS_INVALID_PARAMETER;
  if ((ULONG_PTR)address + size < (ULONG_PTR)address)
    return STATUS_INVALID_PARAMETER;
  if (flags & ~3u)
    return STATUS_INVALID_PARAMETER_3;

  return STATUS_NOT_SUPPORTED_;
}

NTSTATUS NTAPI MmSetGraphicsPtes(PVOID base_address, SIZE_T size,
                                 const ULONG_PTR *pfn_array, ULONG flags)
{
  if (!base_address || !size)
    return STATUS_INVALID_PARAMETER;

  ULONG_PTR start = (ULONG_PTR)base_address;
  if ((start & (PAGE_SIZE - 1u)) || (size & (PAGE_SIZE - 1u)))
    return STATUS_INVALID_PARAMETER;
  if (start + size < start || start + size - 1u > MM_SECURE_MAX_USER_VA)
    return STATUS_INVALID_PARAMETER;

  PEPROCESS process = PsCurrentProcess();
  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (!as->Root)
    return STATUS_INVALID_ADDRESS;

  SIZE_T pages = size >> PAGE_SHIFT;
  ULONG64 attrs = MiProtectToPte(PAGE_READWRITE, TRUE) | MM_PTE_SW_SHARED;
  if (flags & 1u)
    attrs |= MM_PTE_UNCACHED;

  for (SIZE_T i = 0; i < pages; i++) {
    ULONG_PTR va = start + (i << PAGE_SHIFT);
    ULONG_PTR pfn = pfn_array ? pfn_array[i] : 0;
    if (!pfn) {
      MiUnmapPage(as->Root, va, as->Asid);
      continue;
    }
    ULONG64 pa = (ULONG64)pfn << PAGE_SHIFT;
    if (!MiMapPageView(as->Root, va, pa, attrs))
      return STATUS_INSUFFICIENT_RESOURCES;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI MmCreateMirror(void)
{
  LUID priv = {.LowPart = 22u, .HighPart = 0};
  if (KeGetPreviousMode() == UserMode &&
      !SeSinglePrivilegeCheck(priv, UserMode)) {
    return STATUS_PRIVILEGE_NOT_HELD;
  }

  UNICODE_STRING key_path = RTL_CONSTANT_STRING(
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\"
    L"Session Manager\\Memory Management");
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &key_path,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                             nullptr, nullptr);
  HANDLE key = nullptr;
  NTSTATUS status = ZwOpenKey(&key, 0x20019u, &oa);
  if (NT_SUCCESS(status)) {
    UNICODE_STRING val_name = RTL_CONSTANT_STRING(L"Mirroring");
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    ULONG got = 0;
    NTSTATUS q = ZwQueryValueKey(key, &val_name, KeyValuePartialInformation,
                                 buf, sizeof(buf), &got);
    ZwClose(key);
    if (!NT_SUCCESS(q) ||
        ((PKEY_VALUE_PARTIAL_INFORMATION)buf)->DataLength < sizeof(ULONG) ||
        !*(PULONG)((PKEY_VALUE_PARTIAL_INFORMATION)buf)->Data) {
      return STATUS_NOT_SUPPORTED_;
    }
  }

  return STATUS_NOT_SUPPORTED_;
}
