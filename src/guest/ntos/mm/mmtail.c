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

void MiPurgeSecuredRanges(PEPROCESS process)
{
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

/* the pages of the lists are read ahead by the paging of their files, which mime does as the pages are touched. */
NTSTATUS NTAPI MmPrefetchPages(ULONG count, PVOID *lists)
{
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

/* memory is added by the host, never by a driver. */
NTSTATUS NTAPI MmAddPhysicalMemory(PPHYSICAL_ADDRESS start, PLARGE_INTEGER bytes)
{
    return STATUS_NOT_SUPPORTED_;
}

NTSTATUS NTAPI MmRotatePhysicalView(PVOID address, PSIZE_T bytes, PMDL mdl, ULONG direction, PVOID copy, PVOID context)
{
    return STATUS_NOT_SUPPORTED_;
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

/* the driver verifier finds no driver suspect while it is off, and mime never turns it on. */
BOOLEAN NTAPI MmIsDriverSuspectForVerifier(PDRIVER_OBJECT driver)
{
    return FALSE;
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
#define MEMORY_PARTITION_ALL_ACCESS 0x1F0003

BOOLEAN SepSinglePrivilegeCheck(ULONG luid, KPROCESSOR_MODE mode);

KI_ALMOSTRO POBJECT_TYPE PsPartitionType;

void MiInitializePartitions(void)
{
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = MEMORY_PARTITION_ALL_ACCESS;
    ObSetGenericMapping(&init, 0x20001, 0x20002, 0x20000, MEMORY_PARTITION_ALL_ACCESS);
    PsPartitionType = ObCreateObjectType(L"Partition", &init);
    if (!PsPartitionType)
        return;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\KernelObjects\\MemoryPartition0");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &name, OBJ_PERMANENT | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    PVOID partition;
    if (!NT_SUCCESS(ObCreateObject(PsPartitionType, &oa, KernelMode, sizeof(ULONG64), &partition)))
        return;
    memset(partition, 0, sizeof(ULONG64));
    HANDLE h;
    if (NT_SUCCESS(ObInsertObjectNamed(partition, &oa, MEMORY_PARTITION_ALL_ACCESS, KernelMode, &h)))
        ZwClose(h);
}

NTSTATUS NTAPI NtOpenPartition(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = ObCaptureObjectAttributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    HANDLE h;
    status = ObOpenObjectByName(&oa, PsPartitionType, KeGetPreviousMode(), nullptr, access, nullptr, &h);
    if (NT_SUCCESS(status))
        status = ObStoreHandle(handle, h);
    KiFreeCapturedString(&name);
    return status;
}

/* a new partition takes memory from its parent, which needs the right to lock memory; mime makes none. */
NTSTATUS NTAPI NtCreatePartition(HANDLE parent, PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                                 ULONG node)
{
    if (!SepSinglePrivilegeCheck(4 /* SE_LOCK_MEMORY_PRIVILEGE */, KeGetPreviousMode()))
        return STATUS_PRIVILEGE_NOT_HELD;
    return STATUS_NOT_SUPPORTED;
}

/* the memory partitions of windows, which mime does not divide its memory into: every class known is unsupported. */
NTSTATUS NTAPI NtManagePartition(HANDLE target, HANDLE source, ULONG klass, PVOID information, ULONG length)
{
    if (klass >= 15)
        return STATUS_INVALID_INFO_CLASS;
    return STATUS_NOT_SUPPORTED;
}

/* banked video memory of the vdm, gone from windows: the export is left and supports nothing. */
NTSTATUS NTAPI MmSetBankedSection(HANDLE process, PVOID address, ULONG bank_length, BOOLEAN read_write,
                                  PVOID bank_routine, PVOID context)
{
    return STATUS_NOT_SUPPORTED;
}

/* no driver maps i/o space in mime that another could still be using. */
BOOLEAN NTAPI MmIsIoSpaceActive(PHYSICAL_ADDRESS start, SIZE_T bytes)
{
    return FALSE;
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

/* a process's working set limits; mime's host pages the guest, so they bound nothing. */
NTSTATUS NTAPI MmAdjustWorkingSetSize(SIZE_T minimum, SIZE_T maximum, ULONG system_cache, BOOLEAN increase)
{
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
    return STATUS_INVALID_PARAMETER;
}

/* whether the pages are known to be zero without reading them; mime keeps no list of zeroed pages, so none are. */
BOOLEAN NTAPI MmMdlPagesAreZero(PMDL mdl)
{
    return FALSE;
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
