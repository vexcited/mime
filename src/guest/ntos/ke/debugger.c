#include "../ntos.h"

/*
 * the kernel debugger of a windows booted without one, which pitches it: the variables say there is none, the
 * services that would change it are inactive and a prompt is a breakpoint for the caller's handlers.
 */
#define STATUS_DEBUGGER_INACTIVE ((NTSTATUS)0xC0000354L)
#define BREAKPOINT_PROMPT 2

BOOLEAN KdDebuggerEnabled = FALSE;
BOOLEAN KdDebuggerNotPresent = TRUE;
ULONG KdEnteredDebugger = FALSE;
static BOOLEAN g_kd_breakin_pending = FALSE;

NTSTATUS NTAPI KdChangeOption(ULONG option, ULONG in_length, PVOID in,
                              ULONG out_length, PVOID out, PULONG needed)
{
  (void)option;
  (void)in_length;
  (void)in;
  (void)out_length;
  (void)out;
  if (needed)
    *needed = 0;
  if (__atomic_load_n(&KdDebuggerNotPresent, __ATOMIC_ACQUIRE) ||
      !__atomic_load_n(&KdDebuggerEnabled, __ATOMIC_ACQUIRE)) {
    return STATUS_DEBUGGER_INACTIVE;
  }
  return STATUS_INVALID_INFO_CLASS;
}

NTSTATUS NTAPI KdDisableDebugger(void)
{
  if (__atomic_load_n(&KdDebuggerNotPresent, __ATOMIC_ACQUIRE) ||
      !__atomic_load_n(&KdDebuggerEnabled, __ATOMIC_ACQUIRE)) {
    return STATUS_DEBUGGER_INACTIVE;
  }
  __atomic_store_n(&KdDebuggerEnabled, FALSE, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KdEnableDebugger(void)
{
  if (__atomic_load_n(&KdDebuggerNotPresent, __ATOMIC_ACQUIRE))
    return STATUS_DEBUGGER_INACTIVE;
  __atomic_store_n(&KdDebuggerEnabled, TRUE, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI KdRefreshDebuggerNotPresent(void)
{
  return __atomic_load_n(&KdDebuggerNotPresent, __ATOMIC_ACQUIRE);
}

BOOLEAN NTAPI KdPollBreakIn(void)
{
  if (__atomic_load_n(&KdDebuggerNotPresent, __ATOMIC_ACQUIRE) ||
      !__atomic_load_n(&KdDebuggerEnabled, __ATOMIC_ACQUIRE)) {
    return FALSE;
  }
  return __atomic_exchange_n(&g_kd_breakin_pending, FALSE, __ATOMIC_ACQ_REL);
}

/* the debug service windows makes of it: the prompt in rcx and dx, the reply's buffer in r8 and r9w. */
ULONG NTAPI DbgPrompt(PCSTR prompt, PSTR response, ULONG length)
{
    ULONG result;
    ULONG64 prompt_length = strlen(prompt) & 0xFFFF;
    register PSTR reply __asm__("r8") = response;
    register ULONG64 reply_length __asm__("r9") = length & 0xFFFF;
    __asm__ volatile("int $0x2d\n\t"
                     "int3"
                     : "=a"(result)
                     : "a"(BREAKPOINT_PROMPT), "c"(prompt), "d"(prompt_length), "r"(reply), "r"(reply_length)
                     : "memory");
    return result;
}

/*
 * KDDEBUGGER_DATA64 as KdCopyDataBlock hands it out on windows: the debugger's view of the kernel, the
 * structure offsets of that build, which mime's thread, process and processor regions follow, and the addresses of
 * the kernel's lists. what this kernel keeps in another shape than windows, the pfn database, the cid table and the
 * page table self map, is left out as a kernel without them would.
 */
#define KDBG_SIZE 0x3A0
#define KDBG_TAG 0x4742444B /* "KDBG" */

extern const PVOID MmHighestUserAddress;
extern const PVOID MmSystemRangeStart;
extern ULONG_PTR KiBugCheckData[5];
void NTAPI DbgBreakPointWithStatus(ULONG status);

#define MM_UNLOADED_DRIVERS_MAX 50

typedef struct _MM_UNLOADED_DRIVER {
    UNICODE_STRING Name;
    PVOID ModuleStart;
    PVOID ModuleEnd;
    ULONG64 UnloadTime;
} MM_UNLOADED_DRIVER, *PMM_UNLOADED_DRIVER;

static MM_UNLOADED_DRIVER g_unloaded_drivers[MM_UNLOADED_DRIVERS_MAX];
PMM_UNLOADED_DRIVER MmUnloadedDrivers = g_unloaded_drivers;
ULONG MmLastUnloadedDriver;
static PMM_UNLOADED_DRIVER *g_genuine_unloaded_drivers;
static PULONG g_genuine_last_unloaded_driver;

void MiAdoptUnloadedDrivers(PVOID *drivers_slot, PULONG last_slot)
{
  if (MmUnloadedDrivers == g_unloaded_drivers) {
    PMM_UNLOADED_DRIVER pool = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, sizeof(g_unloaded_drivers),
      KI_TAG('M', 'm', 'U', 'n'));
    if (pool) {
      memcpy(pool, g_unloaded_drivers, sizeof(g_unloaded_drivers));
      MmUnloadedDrivers = pool;
    }
  }
  if (drivers_slot) {
    *drivers_slot = MmUnloadedDrivers;
    g_genuine_unloaded_drivers = (PMM_UNLOADED_DRIVER *)drivers_slot;
  }
  if (last_slot) {
    *last_slot = MmLastUnloadedDriver;
    g_genuine_last_unloaded_driver = last_slot;
  }
}

void MiRememberUnloadedDriver(PCUNICODE_STRING name, PVOID base, ULONG size)
{
    if (!MmUnloadedDrivers || !name || !name->Buffer || !name->Length)
        return;
    ULONG slot = MmLastUnloadedDriver < MM_UNLOADED_DRIVERS_MAX ? MmLastUnloadedDriver++
                                                                : (MmLastUnloadedDriver++ % MM_UNLOADED_DRIVERS_MAX);
    if (g_genuine_last_unloaded_driver)
        *g_genuine_last_unloaded_driver = MmLastUnloadedDriver;
    PMM_UNLOADED_DRIVER entry = &MmUnloadedDrivers[slot];
    if (entry->Name.Buffer)
        ExFreePool(entry->Name.Buffer);
    PWSTR copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, name->Length, KI_TAG('M', 'm', 'U', 'n'));
    if (!copy) {
        memset(entry, 0, sizeof(*entry));
        return;
    }
    memcpy(copy, name->Buffer, name->Length);
    entry->Name.Length = name->Length;
    entry->Name.MaximumLength = name->Length;
    entry->Name.Buffer = copy;
    entry->ModuleStart = base;
    entry->ModuleEnd = (PUCHAR)base + size;
    entry->UnloadTime = KiQueryTickSystemTime();
}

static ULONG g_ke_time_increment = 156250;
static LIST_ENTRY g_bugcheck_callbacks = {&g_bugcheck_callbacks,
                                          &g_bugcheck_callbacks};
static LIST_ENTRY g_error_log_head = {&g_error_log_head, &g_error_log_head};
static LIST_ENTRY g_exp_system_resources_list = {
  &g_exp_system_resources_list,
  &g_exp_system_resources_list,
};
static PVOID g_psp_cid_table;
static ULONG64 g_mm_nonpaged_pool_start;
static SIZE_T g_mm_max_nonpaged_pool;
static struct {
  ULONG NumberOfRuns;
  ULONG Pad;
  ULONG_PTR NumberOfPages;
  ULONG_PTR BasePage;
  ULONG_PTR PageCount;
} g_mm_phys_mem_desc;
static PVOID g_mm_physical_memory_block = &g_mm_phys_mem_desc;
static PVOID g_pool_track_table;
static PVOID g_pool_big_table;
static SIZE_T g_pool_big_size;
static ULONG g_genuine_mm_rvas[7];
static ULONG g_mm_number_of_paging_files;
static SIZE_T g_mm_peak_commitment;
static ULONG_PTR g_mm_lowest_physical_page;
static ULONG_PTR g_mm_highest_physical_page;
static ULONG_PTR g_mm_number_of_physical_pages;
static SIZE_T g_paged_pool_size = 0x10000000;
static const CHAR g_nt_build_lab_ex[] =
  "26100.1.amd64fre.ge_release.240331-1435";
static ULONG g_verifier_triage;
static ULONG g_special_pool_tag;
static ULONG g_kernel_verifier;
static ULONG g_csd_version;
static BOOLEAN g_kernel_cet_enabled;

#ifdef __x86_64__
static ULONG64 g_mm_pfn_database;

static ULONG64 pfn_database_base(void)
{
  if (!g_mm_pfn_database && HalBootInfo && HalBootInfo->ram_size) {

    g_mm_pfn_database = 0xFFFFDE0000000000ull;
  }
  return g_mm_pfn_database;
}

ULONG64 MiPfnDatabaseAddress(void)
{
  return pfn_database_base();
}
#endif

static const struct {
    USHORT Offset;
    ULONG64 Value;
} g_kdbg_constants[] = {
    {0x30, 0x0011000000000000ull},  {0x138, 0x0000000000001000ull}, {0x298, 0x0028005800f00218ull},
    {0x2a0, 0x00000000018400b8ull}, {0x2a8, 0x002802d002e00840ull}, {0x2b0, 0x0044000838bacf00ull},
    {0x2b8, 0x002401f08f900040ull}, {0x2c0, 0x0000000000000798ull}, {0x2e0, 0x018000200018d080ull},
    {0x2f0, 0x0018001001000000ull}, {0x2f8, 0x0000002800300000ull}, {0x300, 0x0050002000400000ull},
    {0x338, 0x0000000000008fc0ull}, {0x340, 0x0000003800000030ull}, {0x348, 0x0000054000000208ull},
    {0x350, 0x8fd838a038bc0018ull}, {0x358, 0x0000028302a00050ull}, {0x378, 0x0000077800000000ull},
    {0x380, 0x0000041800000420ull}, {0x398, 0x0000000000008768ull},
};

static void put64(PUCHAR at, ULONG offset, ULONG64 value)
{
    memcpy(at + offset, &value, sizeof(value));
}

static void put32(PUCHAR at, ULONG offset, ULONG value)
{
    memcpy(at + offset, &value, sizeof(value));
}

/* the block is the one entry of the list of debugger data, its header links it there. */
UCHAR KdDebuggerDataBlock[KDBG_SIZE] __attribute__((aligned(16)));
BOOLEAN KdpDataBlockEncoded;
static LIST_ENTRY KdpDebuggerDataListHead;

/*
 * windows booted without a debugger encodes the block in KeInitSystem with the keys of KiInitializeKernel, and
 * KdCopyDataBlock decodes a copy for whoever asks. mime never boots with one.
 */
static void refresh_mm_globals(void)
{
  ULONG64 phys_ram = HalBootInfo && HalBootInfo->phys_ram_size &&
                             HalBootInfo->phys_ram_size <= HalBootInfo->ram_size
                       ? HalBootInfo->phys_ram_size
                       : (HalBootInfo ? HalBootInfo->ram_size : 0);
  ULONG_PTR page_count = MmGetTotalPages();
  if (!page_count && phys_ram >= PAGE_SIZE)
    page_count = (ULONG_PTR)(phys_ram >> PAGE_SHIFT);
  ULONG_PTR base_page =
    HalBootInfo ? (ULONG_PTR)(HalBootInfo->ram_base >> PAGE_SHIFT) : 0;
  g_mm_nonpaged_pool_start = MIME_KVA_SYSTEM;
  g_mm_max_nonpaged_pool = (SIZE_T)phys_ram;
  g_mm_phys_mem_desc.NumberOfRuns = page_count ? 1u : 0u;
  g_mm_phys_mem_desc.NumberOfPages = page_count;
  g_mm_phys_mem_desc.BasePage = base_page;
  g_mm_phys_mem_desc.PageCount = page_count;
  g_mm_peak_commitment = page_count;
  g_mm_lowest_physical_page = page_count ? base_page : 0;
  g_mm_highest_physical_page = page_count ? base_page + page_count - 1 : 0;
  g_mm_number_of_physical_pages = page_count;
  g_pool_track_table = ExGetWinPoolTrackTable();
  g_pool_big_table = ExGetWinBigPoolTable(&g_pool_big_size);
}

void KdSetGenuineMmGlobals(const ULONG rvas[7])
{
  if (!rvas)
    return;
  for (ULONG i = 0; i < 7; i++)
    g_genuine_mm_rvas[i] = rvas[i];
}

void KdQueryMmGlobals(ULONG *paging_files, ULONG_PTR *lowest_page,
                      ULONG_PTR *highest_page, ULONG_PTR *num_pages,
                      SIZE_T *max_np, ULONG64 *np_start, SIZE_T *peak_commit)
{
  refresh_mm_globals();
  if (paging_files)
    *paging_files = g_mm_number_of_paging_files;
  if (lowest_page)
    *lowest_page = g_mm_lowest_physical_page;
  if (highest_page)
    *highest_page = g_mm_highest_physical_page;
  if (num_pages)
    *num_pages = g_mm_number_of_physical_pages;
  if (max_np)
    *max_np = g_mm_max_nonpaged_pool;
  if (np_start)
    *np_start = g_mm_nonpaged_pool_start;
  if (peak_commit)
    *peak_commit = g_mm_peak_commitment;
}

void KdInitializeDataBlock(void)
{
    PUCHAR out = KdDebuggerDataBlock;
    memset(out, 0, KDBG_SIZE);
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_kdbg_constants); i++)
        put64(out, g_kdbg_constants[i].Offset, g_kdbg_constants[i].Value);
    KdpDebuggerDataListHead.Flink = KdpDebuggerDataListHead.Blink = (PLIST_ENTRY)out;
    put64(out, 0, (ULONG64)&KdpDebuggerDataListHead);
    put64(out, 8, (ULONG64)&KdpDebuggerDataListHead);
    put32(out, 0x10, KDBG_TAG);
    put32(out, 0x14, KDBG_SIZE);
  refresh_mm_globals();

  PKLDR_DATA_TABLE_ENTRY km = MiKernelModule();
  BOOLEAN gen26300 = km && km->DllBase && km->TimeDateStamp == 0xFDA9ED74u &&
                     km->SizeOfImage > 0x0FD0000u;
  PUCHAR kbase = gen26300 ? (PUCHAR)km->DllBase : nullptr;

  if (kbase) {
    put64(out, 0, (ULONG64)(kbase + 0x00F592F0u));
    put64(out, 8, (ULONG64)(kbase + 0x00F592F0u));
  }
  PVOID dbg_bp = MiKernelGenuineExport("DbgBreakPointWithStatus");
  PVOID mm_highest = MiKernelGenuineExport("MmHighestUserAddress");
  PVOID mm_sys_start = MiKernelGenuineExport("MmSystemRangeStart");
  PVOID mm_user_probe = MiKernelGenuineExport("MmUserProbeAddress");
  put64(out, 0x18, (ULONG64)km->DllBase);
  put64(out, 0x20, (ULONG64)(dbg_bp ? dbg_bp : (PVOID)DbgBreakPointWithStatus));
  put64(out, 0x38,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x6AEEA0u) : (PVOID)KiCallUserMode));
  put64(out, 0x48, (ULONG64)MiLoadedModuleList());
  put64(out, 0x50,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00F05DC0u)
                        : (PVOID)PsActiveProcessList()));
  put64(out, 0x58,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00FC6CE8u)
                        : (PVOID)&g_psp_cid_table));
  put64(out, 0x60,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00EFAAA0u)
                        : (PVOID)&g_exp_system_resources_list));
  put64(out, 0x78,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x0FC6BBCu)
                        : (PVOID)&g_ke_time_increment));
  put64(out, 0x80,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x0F22AE0u)
                        : (PVOID)&g_bugcheck_callbacks));
  put64(out, 0x88,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x0F46BE0u)
                        : (PVOID)KiBugCheckData));
  put64(out, 0x90,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00F8CCF0u)
                        : (PVOID)&g_error_log_head));
  put64(out, 0x98,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00F0F498u)
                        : (PVOID)&ObRootDirectory));
  put64(out, 0xa0,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00F0F490u)
                        : (PVOID)&ObTypeType));
#ifdef __x86_64__
  pfn_database_base();
  put64(out, 0xc0,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x0FC6C78u)
                        : (PVOID)&g_mm_pfn_database));
  put64(out, 0x360, MmPteBase);
#endif
  put64(out, 0xe0,
        (ULONG64)(kbase && g_genuine_mm_rvas[0]
                    ? (PVOID)(kbase + g_genuine_mm_rvas[0])
                    : (PVOID)&g_mm_number_of_paging_files));
  put64(out, 0xe8,
        (ULONG64)(kbase && g_genuine_mm_rvas[1]
                    ? (PVOID)(kbase + g_genuine_mm_rvas[1])
                    : (PVOID)&g_mm_lowest_physical_page));
  put64(out, 0xf0,
        (ULONG64)(kbase && g_genuine_mm_rvas[2]
                    ? (PVOID)(kbase + g_genuine_mm_rvas[2])
                    : (PVOID)&g_mm_highest_physical_page));
  put64(out, 0xf8,
        (ULONG64)(kbase && g_genuine_mm_rvas[3]
                    ? (PVOID)(kbase + g_genuine_mm_rvas[3])
                    : (PVOID)&g_mm_number_of_physical_pages));
  put64(out, 0x100,
        (ULONG64)(kbase && g_genuine_mm_rvas[4]
                    ? (PVOID)(kbase + g_genuine_mm_rvas[4])
                    : (PVOID)&g_mm_max_nonpaged_pool));
  put64(out, 0x110,
        (ULONG64)(kbase && g_genuine_mm_rvas[5]
                    ? (PVOID)(kbase + g_genuine_mm_rvas[5])
                    : (PVOID)&g_mm_nonpaged_pool_start));
  put64(out, 0x258,
        (ULONG64)(kbase && g_genuine_mm_rvas[6]
                    ? (PVOID)(kbase + g_genuine_mm_rvas[6])
                    : (PVOID)&g_mm_peak_commitment));
  put64(out, 0x140,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00FC6F50u)
                        : (PVOID)&g_paged_pool_size));
  put64(out, 0x1b8,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00EFEBB8u)
                        : (PVOID)&g_pool_track_table));
  put64(out, 0x1c8,
        (ULONG64)(mm_highest ? mm_highest : (PVOID)&MmHighestUserAddress));
  put64(out, 0x1d0,
        (ULONG64)(mm_sys_start ? mm_sys_start : (PVOID)&MmSystemRangeStart));
  put64(out, 0x1d8,
        (ULONG64)(mm_user_probe ? mm_user_probe : (PVOID)&MmUserProbeAddress));
  if (kbase) {
    put64(out, 0x1e0, (ULONG64)(kbase + 0x00F46C80u));
    put64(out, 0x1e8, (ULONG64)(kbase + 0x00F47C80u));
    put64(out, 0x1f0, (ULONG64)(kbase + 0x00E07078u));
    put64(out, 0x1f8, (ULONG64)(kbase + 0x00F47C80u));
  }
  put64(out, 0x208,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x0FC3820u)
                        : (PVOID)g_nt_build_lab_ex));
  put64(out, 0x218,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x0FC8C80u)
                        : (PVOID)KiProcessorBlock));
  put64(out, 0x220,
        (ULONG64)(g_genuine_unloaded_drivers
                    ? (PVOID)g_genuine_unloaded_drivers
                    : (PVOID)&MmUnloadedDrivers));
  put64(out, 0x228,
        (ULONG64)(g_genuine_last_unloaded_driver
                    ? (PVOID)g_genuine_last_unloaded_driver
                    : (PVOID)&MmLastUnloadedDriver));
  put64(out, 0x230,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00F04834u)
                        : (PVOID)&g_verifier_triage));
  put64(out, 0x238,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00FC6C68u)
                        : (PVOID)&g_special_pool_tag));
  put64(out, 0x240,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00F04830u)
                        : (PVOID)&g_kernel_verifier));
  if (kbase)
    put64(out, 0x248, (ULONG64)(kbase + 0x00F04840u));
  put64(out, 0x268,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00FC3800u)
                        : (PVOID)&g_csd_version));
  put64(out, 0x270,
        (ULONG64)(kbase ? (PVOID)(kbase + 0x00FC6BC8u)
                        : (PVOID)&g_mm_physical_memory_block));
  if (kbase) {
    put64(out, 0x2c8, (ULONG64)(kbase + 0x00E07070u));
    put64(out, 0x2d0, (ULONG64)(kbase + 0x00E0AA58u));
    put64(out, 0x2d8, (ULONG64)(kbase + 0x00FC6B60u));
    put64(out, 0x308, (ULONG64)(kbase + 0x0F8DFE0u));
    put64(out, 0x310, (ULONG64)(kbase + 0x0F8CFE0u));
    put64(out, 0x330, (ULONG64)(kbase + 0x00E0EBC8u));
  }
  else {
    put64(out, 0x308, (ULONG64)&g_pool_big_table);
    put64(out, 0x310, (ULONG64)&g_pool_big_size);
  }
  put64(out, 0x388,
        (ULONG64)(kbase && km->SizeOfImage > 0x01201848u
                    ? (PVOID)(kbase + 0x01201841u)
                    : (PVOID)&g_kernel_cet_enabled));
    KdpDataBlockEncoded = TRUE;
    PULONG64 q = (PULONG64)out;
    for (ULONG i = 0; i < KDBG_SIZE / 8; i++)
        q[i] = KiWaitNever ^ __builtin_rotateright64((ULONG64)&KdpDataBlockEncoded ^
                                                         __builtin_bswap64(KiWaitAlways ^ q[i]),
                                                     KiWaitNever & 63);
}

#ifndef __x86_64__
void KdCopyDataBlock(PVOID buffer)
{
    const ULONG64 *in = (const ULONG64 *)KdDebuggerDataBlock;
    PULONG64 out = buffer;
    for (ULONG i = 0; i < KDBG_SIZE / 8; i++)
        out[i] = KdpDataBlockEncoded ? KiWaitAlways ^ __builtin_bswap64((ULONG64)&KdpDataBlockEncoded ^
                                                                        __builtin_rotateleft64(KiWaitNever ^ in[i],
                                                                                               KiWaitNever & 63))
                                     : in[i];
}
#endif

/*
 * KeCapturePersistentThreadState: the triage dump header windows writes for a thread into the caller's 256 KiB, its
 * context, the debugger data, its processor block, process and thread, and the stack it is on. the buffer is filled
 * with "PAGE" first, as a dump file's unused space is.
 */
#define DUMP_SIZE 0x40000
#define DUMP_PAGE 0x45474150   /* "PAGE" */
#define DUMP_VALID 0x34365544  /* "DU64" */
#define DUMP_END 0x44554D50    /* "PMUD" */
#define DUMP_CONTEXT 0x348
#define DUMP_KDBG 0x2080
#define DUMP_PRCB 0x2420
#define DUMP_PROCESS 0xF320
#define DUMP_THREAD 0xFB60
#define DUMP_STACK 0x102F8

ULONG NTAPI KeCapturePersistentThreadState(PCONTEXT context, PKTHREAD thread, ULONG code, ULONG_PTR p1, ULONG_PTR p2,
                                           ULONG_PTR p3, ULONG_PTR p4, PVOID buffer)
{
    PUCHAR out = buffer;
    if (!out)
        return 0;
    if (!thread)
        thread = KiCurrentThread();
    memset(out, 0, DUMP_SIZE);
    for (ULONG i = 0; i < 0x2000; i += 4)
        put32(out, i, DUMP_PAGE);
    put32(out, 4, DUMP_VALID);
    put32(out, 8, 0xF);
    put32(out, 12, MIME_NT_BUILD_NUMBER & 0xFFFF);
    put64(out, 16, (ULONG64)thread->ApcStateProcess->DirectoryTableBase & ~0xFFFull);
#ifdef __x86_64__
    put64(out, 24, pfn_database_base());
#else
    put64(out, 24, 0);
#endif
    put64(out, 32, (ULONG64)MiLoadedModuleList());
    put64(out, 40, (ULONG64)PsActiveProcessList());
    put32(out, 48, IMAGE_FILE_MACHINE_AMD64);
    put32(out, 52, KeNumberProcessors);
    put32(out, 56, code);
    put64(out, 64, p1);
    put64(out, 72, p2);
    put64(out, 80, p3);
    put64(out, 88, p4);
    PKLDR_DATA_TABLE_ENTRY km = MiKernelModule();
    ULONG64 kdbg_va = (ULONG64)KdDebuggerDataBlock;
    if (km && km->DllBase && km->TimeDateStamp == 0xFDA9ED74u &&
        km->SizeOfImage > 0x0E02000u) {
      kdbg_va = (ULONG64)((PUCHAR)km->DllBase + 0x0E01040u);
    }
    put64(out, 128, kdbg_va);
    memset(out + 0xF00, 0, 0x98);
    put32(out, 0xF00, STATUS_BREAKPOINT);
    put32(out, 0xF04, 1);
    put64(out, 0xF10, context ? context->Rip : 0);
    put32(out, 0xF98, 4);
    put64(out, 0xFA0, DUMP_SIZE);
    put32(out, 0xFA8, SharedUserData->SystemTime.LowPart);
    put32(out, 0xFAC, (ULONG)SharedUserData->SystemTime.High1Time);
    put32(out, 0x1030, SharedUserData->InterruptTime.LowPart);
    put32(out, 0x1034, (ULONG)SharedUserData->InterruptTime.High1Time);
    put32(out, 0x1040, SharedUserData->NtProductType);
    put32(out, 0x1044, SharedUserData->SuiteMask);
    put32(out, 0x1050, 24);
    put32(out, 0x1054, *(PULONG)((PUCHAR)SharedUserData + 0x2C4));
    /* the triage header: what it holds, and where. */
    ULONG flags = 0x82 | 1 | 0x400 | 4 | 8 | 0x10;
    memset(out + 0x2000, 0, 0x80);
    put32(out, 0x2000, 0);
    put32(out, 0x2004, DUMP_SIZE);
    put32(out, 0x2008, DUMP_SIZE - 4);
    put32(out, 0x200C, DUMP_CONTEXT);
    put32(out, 0x2010, 0xF00);
    put32(out, 0x201C, DUMP_PRCB);
    put32(out, 0x2020, DUMP_PROCESS);
    put32(out, 0x2024, DUMP_THREAD);
    put32(out, 0x2070, DUMP_KDBG);
    put32(out, 0x2074, KDBG_SIZE);
    if (context)
        memcpy(out + DUMP_CONTEXT, context, sizeof(CONTEXT));
    KdCopyDataBlock(out + DUMP_KDBG);
    memcpy(out + DUMP_PRCB, KeGetCurrentPrcb(), 0xCF00);
    memcpy(out + DUMP_PROCESS, thread->ApcStateProcess, 0x840);
    memcpy(out + DUMP_THREAD, thread, 0x798);
    /* the stack of the current thread from the context's stack pointer up, as far as it is there. */
    if (thread == KiCurrentThread() && context) {
        ULONG_PTR from = context->Rsp, base = (ULONG_PTR)thread->StackBase, limit = (ULONG_PTR)thread->StackLimit;
        if (from < limit || from >= base)
            from = limit;
        ULONG size = base > from ? (ULONG)(base - from) : 0;
        if (size > 0x7FFF)
            size = 0x7FFF;
        ULONG valid = 0;
        while (valid < size && MmIsAddressValid((PVOID)(from + valid)))
            valid += PAGE_SIZE - ((from + valid) & (PAGE_SIZE - 1));
        if (valid > size)
            valid = size;
        if (valid) {
            flags |= 0x20;
            put32(out, 0x2028, DUMP_STACK);
            put32(out, 0x202C, valid);
            put64(out, 0x2048, from);
            memcpy(out + DUMP_STACK, (PVOID)from, valid);
        }
    }
    put32(out, 0x1038, flags);
    put32(out, DUMP_SIZE - 4, DUMP_END);
    return DUMP_SIZE;
}

#define DUMP_HEADER_SIZE 0x2000

static void io_fill_dump_header(PUCHAR out, ULONG dump_type, ULONG code,
                                ULONG_PTR p1, ULONG_PTR p2, ULONG_PTR p3,
                                ULONG_PTR p4, PKTHREAD thread) {
  for (ULONG i = 0; i < DUMP_HEADER_SIZE; i += 4)
    put32(out, i, DUMP_PAGE);
  put32(out, 0x04, DUMP_VALID);
  put32(out, 0x08, 0xF);
  put32(out, 0x0C, MIME_NT_BUILD_NUMBER & 0xFFFF);
  ULONG64 dtb = thread ? (ULONG64)thread->ApcStateProcess->DirectoryTableBase
                       : 0;
  put64(out, 0x10, dtb & ~0xFFFull);
#ifdef __x86_64__
  put64(out, 0x18, pfn_database_base());
#else
  put64(out, 0x18, 0);
#endif
  put64(out, 0x20, (ULONG64)MiLoadedModuleList());
  put64(out, 0x28, (ULONG64)PsActiveProcessList());
#ifdef __aarch64__
  put32(out, 0x30, IMAGE_FILE_MACHINE_ARM64);
#else
  put32(out, 0x30, IMAGE_FILE_MACHINE_AMD64);
#endif
  put32(out, 0x34, KeNumberProcessors);
  put32(out, 0x38, code);
  put64(out, 0x40, p1);
  put64(out, 0x48, p2);
  put64(out, 0x50, p3);
  put64(out, 0x58, p4);
  PKLDR_DATA_TABLE_ENTRY km = MiKernelModule();
  ULONG64 kdbg_va = (ULONG64)KdDebuggerDataBlock;
  if (km && km->DllBase && km->TimeDateStamp == 0xFDA9ED74u &&
      km->SizeOfImage > 0x0E02000u) {
    kdbg_va = (ULONG64)((PUCHAR)km->DllBase + 0x0E01040u);
  }
  put64(out, 0x80, kdbg_va);
  memset(out + 0x88, 0, 0x2BC);
  ULONG64 phys_ram = HalBootInfo->phys_ram_size &&
                             HalBootInfo->phys_ram_size <= HalBootInfo->ram_size
                       ? HalBootInfo->phys_ram_size
                       : HalBootInfo->ram_size;
  if (phys_ram >= PAGE_SIZE) {
    ULONG64 base_page = HalBootInfo->ram_base >> 12;
    ULONG64 page_count = MmGetTotalPages();
    if (!page_count)
      page_count = phys_ram >> 12;
    put32(out, 0x88, 1);
    put64(out, 0x90, page_count);
    put64(out, 0x98, base_page);
    put64(out, 0xA0, page_count);
  }
  memset(out + 0x348, 0, 0xBB8);
  memset(out + 0xF00, 0, 0x98);
  put32(out, 0xF00, STATUS_BREAKPOINT);
  put32(out, 0xF04, 1);
  put32(out, 0xF98, dump_type);
  put32(out, 0xFA8, SharedUserData->SystemTime.LowPart);
  put32(out, 0xFAC, (ULONG)SharedUserData->SystemTime.High1Time);
  put32(out, 0x1030, SharedUserData->InterruptTime.LowPart);
  put32(out, 0x1034, (ULONG)SharedUserData->InterruptTime.High1Time);
  put32(out, 0x1040, SharedUserData->NtProductType);
  put32(out, 0x1044, SharedUserData->SuiteMask);
  out[0x104E] = 4;
  put32(out, 0x1050, 0);
  put32(out, 0x1054, *(PULONG)((PUCHAR)SharedUserData + 0x2C4));
}

NTSTATUS NTAPI KeInitializeCrashDumpHeader(ULONG dump_type, ULONG flags,
                                           PVOID buffer, ULONG buffer_size,
                                           PULONG buffer_needed) {
  if (buffer_needed)
    *buffer_needed = DUMP_HEADER_SIZE;
  if (dump_type != 1)
    return (NTSTATUS)0xC00000EFL;
  if (flags != 0)
    return (NTSTATUS)0xC00000F0L;
  if (buffer_size < DUMP_HEADER_SIZE)
    return (NTSTATUS)0xC00000F2L;
  if (!buffer)
    return (NTSTATUS)0xC00000F1L;
  io_fill_dump_header(buffer, dump_type, 0, 0, 0, 0, 0, KiCurrentThread());
  return STATUS_SUCCESS;
}

BOOLEAN KdEventLoggingEnabled;
static volatile LONG64 g_kd_log_prints;

void NTAPI KdSetEventLoggingPresent(BOOLEAN present)
{
  __atomic_store_n(&KdEventLoggingEnabled, present != FALSE, __ATOMIC_RELEASE);
}

PVOID NTAPI KdGetDebugDevice(void)
{
  if (__atomic_load_n(&KdDebuggerNotPresent, __ATOMIC_ACQUIRE))
    return nullptr;
  return &KdDebuggerEnabled;
}

void NTAPI KdLogDbgPrint(const STRING *str)
{
  if (!str || !str->Buffer || !str->Length)
    return;
  __atomic_add_fetch(&g_kd_log_prints, 1, __ATOMIC_RELAXED);
}

NTSTATUS NTAPI KdPowerTransitionEx(ULONG state, BOOLEAN lock);

NTSTATUS NTAPI KdPowerTransition(ULONG state)
{
  return KdPowerTransitionEx(state, FALSE);
}

NTSTATUS NTAPI NtSystemDebugControl(ULONG command, PVOID in, ULONG in_length,
                                    PVOID out, ULONG out_length,
                                    PULONG returned);

NTSTATUS NTAPI KdSystemDebugControl(ULONG command, PVOID in, ULONG in_length,
                                    PVOID out, ULONG out_length,
                                    PULONG returned, KPROCESSOR_MODE mode)
{
  (void)mode;
  return NtSystemDebugControl(command, in, in_length, out, out_length,
                              returned);
}
