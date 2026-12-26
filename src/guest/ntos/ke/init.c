/*
 * kernel initialization, logging and bug checks.
 */
#include "../ntos.h"

KPCR KiBootPcr;

void KiLogPrintf(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = mime_vformat(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if ((SIZE_T)n > sizeof(buf) - 2)
        n = (int)sizeof(buf) - 2;
    if (n == 0 || buf[n - 1] != '\n')
        buf[n++] = '\n';
    HalLog(buf, (SIZE_T)n);
}

ULONG DbgPrint(PCSTR format, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, format);
    int n = mime_vformat(buf, sizeof(buf), format, ap);
    va_end(ap);
    if (n > (int)sizeof(buf) - 1)
        n = (int)sizeof(buf) - 1;
    if (n > 0)
        HalLog(buf, (SIZE_T)n);
    return STATUS_SUCCESS;
}

void KiNotifyDebugPrintCallbacks(PCSTR text, SIZE_T length, ULONG component,
                                 ULONG level);

ULONG vDbgPrintEx(ULONG component, ULONG level, PCSTR format, va_list ap)
{
    char buf[512];
    int n = mime_vformat(buf, sizeof(buf), format, ap);
    if (n > (int)sizeof(buf) - 1)
        n = (int)sizeof(buf) - 1;
    if (n > 0) {
        HalLog(buf, (SIZE_T)n);
        KiNotifyDebugPrintCallbacks(buf, (SIZE_T)n, component, level);
    }
    return STATUS_SUCCESS;
}

/* the prefix, then the message, in one write as windows hands both to the debugger at once. */
ULONG vDbgPrintExWithPrefix(PCSTR prefix, ULONG component, ULONG level, PCSTR format, va_list ap)
{
    char buf[512];
    SIZE_T n = strnlen(prefix, sizeof(buf) - 1);
    memcpy(buf, prefix, n);
    int m = mime_vformat(buf + n, sizeof(buf) - n, format, ap);
    if (m > (int)(sizeof(buf) - n) - 1)
        m = (int)(sizeof(buf) - n) - 1;
    if (m > 0)
        n += (SIZE_T)m;
    if (n) {
        HalLog(buf, n);
        KiNotifyDebugPrintCallbacks(buf, n, component, level);
    }
    return STATUS_SUCCESS;
}

ULONG DbgPrintEx(ULONG component, ULONG level, PCSTR format, ...)
{
    va_list ap;
    va_start(ap, format);
    vDbgPrintEx(component, level, format, ap);
    va_end(ap);
    return STATUS_SUCCESS;
}

void NTAPI KeBugCheckEx(ULONG code, ULONG_PTR p1, ULONG_PTR p2, ULONG_PTR p3, ULONG_PTR p4)
{
    char buf[256];
    KiDisableInterrupts();
    ULONG64 fp = (ULONG64)__builtin_frame_address(0);
    KiLogPrintf("bug check on processor %u, thread %p", KeGetCurrentPrcb()->Number, KiCurrentThread());
    for (int depth = 0; depth < 16 && fp && !(fp & 7) && MmIsAddressValid((PVOID)fp) &&
                        MmIsAddressValid((PVOID)(fp + 8));
         depth++) {
        KiLogPrintf("  frame %d: %p", depth, (PVOID)((ULONG64 *)fp)[1]);
        fp = ((ULONG64 *)fp)[0];
    }
    mime_format(buf, sizeof(buf), "*** STOP: 0x%08X (0x%llX, 0x%llX, 0x%llX, 0x%llX)", code, (ULONG64)p1,
                (ULONG64)p2, (ULONG64)p3, (ULONG64)p4);
    HalPanic(buf);
}

void NTAPI KeBugCheck(ULONG code)
{
    KeBugCheckEx(code, 0, 0, 0, 0);
}

static void KiPhase1Initialization(PVOID context);

#ifdef __x86_64__
/*
 * every processor ends here, with interrupts masked. an idle processor works without the kernel lock: it switches
 * to a ready thread under the dispatcher lock alone, and the thread takes the kernel lock when it needs it. so a
 * thread woken on an idle processor costs the lock's holders nothing until it runs.
 *
 * the idle thread gets the lock with the processor, from a thread that blocked or an interrupt in KiIdleWait, and
 * takes it for dpcs. it lets go of it before it waits. interrupts are open in KiIdleWait only.
 */
static DECLSPEC_NORETURN void idle_loop(void)
{
    PKPRCB prcb = KeGetCurrentPrcb();
    for (;;) {
        KiDisableInterrupts();
        /* a thread that waits in a service without the kernel lock leaves it set, see KiFastSystemService. */
        KeGetPcr()->UserMode = 0;
        if (KiKernelLock[KI_LOCK_OWNER] == prcb->Number) {
            /* dpcs, and a switch that hands the lock to the next thread. */
            KiDispatchPendingWork();
            /* the idle thread may be back on a processor without the lock. */
            if (KiKernelLock[KI_LOCK_OWNER] == prcb->Number)
                KiReleaseKernelLock();
            continue;
        }
        if (prcb->DpcPending) {
            KiAcquireKernelLock();
            continue;
        }
        if (prcb->DispatchPending) {
            KiCheckPreemption();
            continue;
        }
        /* nothing from here to the wait switches threads, so the processor still has no lock there. */
        PspReapDeadThreads();
        if (prcb->Number == 0 && MmDiscardIdleDue()) {
            KiAcquireKernelLock();
            MmDiscardIdle();
            KiReleaseKernelLock();
        }
        if (!prcb->DispatchPending && !prcb->DpcPending) {
            prcb->IdleTicks++;
            KiIdleWait();
        }
    }
}
#else
/*
 * every processor ends here, holding the kernel lock. it lets go only
 * while sleeping in KiIdleWait, so an interrupt is always taken with the
 * lock held and a wakeup posted meanwhile ends the sleep.
 */
static DECLSPEC_NORETURN void idle_loop(void)
{
    PKPRCB prcb = KeGetCurrentPrcb();
    for (;;) {
        KiDisableInterrupts();
        KiDispatchPendingWork();
        if (!prcb->DispatchPending && !prcb->DpcPending) {
            prcb->IdleTicks++;
            if (prcb->Number == 0)
                MmDiscardIdle();
            KiIdleWait();
        }
        KiEnableInterrupts();
        PspReapDeadThreads();
    }
}
#endif

PVOID KiIdleLoopAddress(void)
{
  return (PVOID)idle_loop;
}

/* the host starts each secondary processor on its idle thread's stack. */
void KiStartProcessors(void)
{
    ULONG count = HalBootInfo->cpu_count;
    if (count > MAXIMUM_PROCESSORS)
        count = MAXIMUM_PROCESSORS;
    for (ULONG i = 1; i < count; i++) {
        /* windows' processor block is over 50 KiB, so the regions of the other processors come from the pool. */
        PKPCR pcr = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*pcr), KI_TAG('K', 'p', 'c', 'r'));
        if (!pcr)
            break;
        memset(pcr, 0, sizeof(*pcr));
        pcr->Self = pcr;
        pcr->CurrentPrcb = &pcr->Prcb;
        pcr->Irql = PASSIVE_LEVEL;
        pcr->Prcb.Number = i;
        KiInitializeProcessorTimerTable(&pcr->Prcb);
        PVOID stack = PsCreateIdleThread(&pcr->Prcb);
        if (!stack)
            break;
        KiProcessorBlock[i] = &pcr->Prcb;
        if (HalHypercall(MIME_HC_CPU_START, i, (ULONG64)KiSecondaryStartup, (ULONG64)pcr, (ULONG64)stack, 0, 0,
                         nullptr) != MIME_HC_STATUS_OK) {
            KiProcessorBlock[i] = nullptr;
            break;
        }
        KeNumberProcessors = i + 1;
    }
    /* the threads made so far got the one processor there was as their affinity. */
    ULONG64 s = KiAcquireDispatcherLock();
    PLIST_ENTRY head = &PsInitialSystemProcess->Pcb.ThreadListHead;
    for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink)
        CONTAINING_RECORD(e, KTHREAD, ThreadListEntry)->Affinity = KiAllProcessors();
    KiReleaseDispatcherLock(s);
}

/* a secondary processor, on its idle thread with interrupts masked. */
void KiInitializeProcessor(PKPCR pcr)
{
    KiAcquireKernelLock();
    KiInitializeProcessorArch();
    KiSwitchAddressSpace(&PsInitialSystemProcess->Pcb);
    HalInitializeProcessor();
    ULONG64 s = KiAcquireDispatcherLock();
    KiProgramNextTimer();
    KiReleaseDispatcherLock(s);
    idle_loop();
}

#ifdef __x86_64__
#define BOOT_IDLE_STACK_SIZE (64 * 1024)
static volatile LONG g_boot_stack_state;
static BOOLEAN g_boot_remapped;
static BOOLEAN g_shared_remapped;
static BOOLEAN g_rom_remapped;
static BOOLEAN g_window_remapped;

static ULONG64 mix_va_entropy(ULONG64 x)
{
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return x;
}

static void remap_boot_and_shared(void)
{
  ULONG64 seed = HalBootInfo->boot_entropy[0] ^ HalBootInfo->boot_entropy[1] ^
                 HalReadCounter();
  ULONG64 base_slot = MIME_KVA_SYSTEM + 0x8000000000ull;
  ULONG64 shared_pg = (mix_va_entropy(seed) & 0x01FFFE00ull) + 0x100u;
  ULONG64 boot_pg =
    (mix_va_entropy(seed ^ 0x9E3779B97F4A7C15ull) & 0x01FFFE00ull) + 0x100u;
  if (boot_pg + 64u >= shared_pg && shared_pg + 64u >= boot_pg)
    boot_pg = ((boot_pg + 0x1000u) & 0x01FFFE00ull) + 0x100u;

  ULONG64 shared_pa = HalBootInfo->shared_phys & ~(ULONG64)(PAGE_SIZE - 1);
  ULONG_PTR shared_va = (ULONG_PTR)(base_slot + (shared_pg << PAGE_SHIFT));
  if (shared_pa &&
      MiMapPageView(MiKernelRoot(), shared_va, shared_pa, MM_KERNEL_RW)) {
    HalSharedPage = (MimeSharedPage *)shared_va;
    g_shared_remapped = TRUE;
  }

  if (HalBootInfoPhys) {
    ULONG64 boot_pa = HalBootInfoPhys & ~(ULONG64)(PAGE_SIZE - 1);
    ULONG64 boot_off = HalBootInfoPhys & (PAGE_SIZE - 1);
    ULONG64 boot_len = HalBootInfo->size > sizeof(MimeBootInfo)
                         ? HalBootInfo->size
                         : sizeof(MimeBootInfo);
    SIZE_T boot_pages = BYTES_TO_PAGES(boot_off + boot_len);
    ULONG_PTR boot_va = (ULONG_PTR)(base_slot + (boot_pg << PAGE_SHIFT));
    BOOLEAN ok = TRUE;
    for (SIZE_T i = 0; i < boot_pages; i++) {
      if (!MiMapPageView(MiKernelRoot(), boot_va + (i << PAGE_SHIFT),
                         boot_pa + (i << PAGE_SHIFT), MM_KERNEL_RW)) {
        ok = FALSE;
        break;
      }
    }
    if (ok) {
      HalBootInfo = (MimeBootInfo *)(boot_va + boot_off);
      g_boot_remapped = TRUE;
    }
  }

  ULONG64 rom_pa = HalBootInfo->rom_phys ? HalBootInfo->rom_phys
                                         : MIME_ROM_BASE;
  ULONG64 rom_len = ROUND_TO_PAGES(HalBootInfo->rom_size);
  if (rom_len && rom_len <= 0x40000000ull) {
    ULONG64 rom_slot =
      mix_va_entropy(seed ^ 0x517CC1B727220A95ull) % 0xFE00ull;
    ULONG_PTR rom_va =
      (ULONG_PTR)(base_slot + 0x2000000000ull + (rom_slot << 21));
    ULONG64 off = 0;
    BOOLEAN ok = TRUE;
    while (off < rom_len) {
      if (((rom_va + off) & 0x1FFFFFull) == 0 &&
          ((rom_pa + off) & 0x1FFFFFull) == 0 &&
          rom_len - off >= 0x200000ull) {
        ULONG64 *pde = MiWalk(MiKernelRoot(), rom_va + off, TRUE, 2);
        if (!pde) {
          ok = FALSE;
          break;
        }
        *pde = (rom_pa + off) | MM_PTE_VALID | MM_PTE_ACCESSED |
               MM_PTE_LARGE | MM_PTE_GLOBAL | MM_PTE_NX;
        off += 0x200000ull;
      }
      else {
        if (!MiMapPageView(MiKernelRoot(), rom_va + off, rom_pa + off,
                           MM_KERNEL_RO)) {
          ok = FALSE;
          break;
        }
        off += PAGE_SIZE;
      }
    }
    if (ok) {
      HalSetRomView((PVOID)rom_va, rom_pa, rom_len);
      g_rom_remapped = TRUE;
    }
  }

  ULONG_PTR win_va = (ULONG_PTR)(base_slot + 0x4000000000ull);
  BOOLEAN win_ok = TRUE;
  for (ULONG64 off = 0; off < MIME_WINDOW_SIZE; off += 1ull << 30) {
    ULONG64 *src = MiWalk(MiKernelRoot(),
                          (ULONG_PTR)(KiPhysmapBase + MIME_WINDOW_BASE + off),
                          FALSE, 1);
    ULONG64 *dst = MiWalk(MiKernelRoot(), win_va + off, TRUE, 1);
    if (!src || !(*src & MM_PTE_VALID) || !dst) {
      win_ok = FALSE;
      break;
    }
    *dst = *src;
  }
  if (win_ok) {
    __atomic_store_n(&KiWindowMapBase, (ULONG64)win_va, __ATOMIC_RELEASE);
    g_window_remapped = TRUE;
  }
}

static DECLSPEC_NORETURN void boot_idle_trampoline(void)
{
  __atomic_store_n(&g_boot_stack_state, 1, __ATOMIC_RELEASE);
  idle_loop();
}

static void finalize_physmap_isolation(void)
{
  KiCacheFirmwareDirectory();
  LONG stack_state = 0;
  while (!(stack_state = __atomic_load_n(&g_boot_stack_state, __ATOMIC_ACQUIRE)))
    KiPause();

  if (stack_state == 1 && HalBootInfo->boot_stack_phys &&
      HalBootInfo->boot_stack_size) {
    memset(HalPhysmap(HalBootInfo->boot_stack_phys), 0,
           (SIZE_T)HalBootInfo->boot_stack_size);
    MiUnmapPhysmapRange(HalBootInfo->boot_stack_phys,
                        HalBootInfo->boot_stack_size);
  }
  if (g_boot_remapped && HalBootInfoPhys) {
    ULONG64 boot_len = HalBootInfo->size > sizeof(MimeBootInfo)
                         ? HalBootInfo->size
                         : sizeof(MimeBootInfo);
    MiUnmapPhysmapRange(HalBootInfoPhys, boot_len);
  }
  if (g_shared_remapped && HalBootInfo->shared_phys)
    MiUnmapPhysmapRange(HalBootInfo->shared_phys, sizeof(MimeSharedPage));
  if (HalBootInfo->firmware_phys && HalBootInfo->firmware_size) {
    MiUnmapPhysmapRange(HalBootInfo->firmware_phys,
                        ROUND_TO_PAGES(HalBootInfo->firmware_size));
  }
  if (HalBootInfo->kernel_phys && HalBootInfo->kernel_size) {
    MiUnmapPhysmapRange(HalBootInfo->kernel_phys,
                        ROUND_TO_PAGES(HalBootInfo->kernel_size));
  }
  if (g_rom_remapped && HalBootInfo->rom_size) {
    ULONG64 rom_pa = HalBootInfo->rom_phys ? HalBootInfo->rom_phys
                                           : MIME_ROM_BASE;
    MiUnmapPhysmapRange(rom_pa, ROUND_TO_PAGES(HalBootInfo->rom_size));
  }
  if (g_window_remapped) {
    BOOLEAN any = FALSE;
    for (ULONG64 off = 0; off < MIME_WINDOW_SIZE; off += 1ull << 30) {
      ULONG64 *pdpt = MiWalk(
        MiKernelRoot(), (ULONG_PTR)(KiPhysmapBase + MIME_WINDOW_BASE + off),
        FALSE, 1);
      if (pdpt && (*pdpt & MM_PTE_VALID)) {
        __atomic_store_n(pdpt, 0ull, __ATOMIC_RELEASE);
        any = TRUE;
      }
    }
    if (any)
      MiFlushTlbAll();
  }
  MiUnmapAllBackingImagesFromPhysmap();
}
#endif

/*
 * entered from KiSystemStartup on the boot stack with interrupts masked.
 * the boot context ends up as the idle thread of processor 0.
 */
void KiInitializeKernel(MimeBootInfo *boot)
{
#ifdef __x86_64__
    if (boot && boot->physmap_base)
        KiPhysmapBase = boot->physmap_base;
    KiApicEoiVa = KiPhysmapBase + MIME_APIC_BASE + 0xB0ull;
#endif
    PKPCR pcr = &KiBootPcr;
    pcr->Self = pcr;
    pcr->CurrentPrcb = &pcr->Prcb;
    KiInitializeProcessorArch();
    /* interrupts stay masked in daif until the idle loop, so init code may freely raise and lower. */
    pcr->Irql = PASSIVE_LEVEL;
    KiAcquireKernelLock();

    HalInitialize(boot);
    KiKernelLockPhys = HalPhysicalOf((const void *)KiKernelLock);
    KiUseMwaitx = boot->idle_mwaitx != 0;
    if (boot->magic != MIME_BOOT_MAGIC || boot->version != MIME_ABI_VERSION)
        HalPanic("boot information mismatch between the vmm and the kernel");
    *(volatile ULONG64 *)&boot->magic = 0;

    MmInitialize(boot);
    /* before the start takes what whole blocks the host has. */
    MmKeepWholeBlocks(TRUE);
    ExInitializePool();
#ifdef __x86_64__
    KiMigrateBootProcessor();
    remap_boot_and_shared();
#endif
    KiInitializeScheduler();
    ObInitialize();
    ExInitialize();
    PsInitialize();
    SepInitialize();
    KiInitializeSystemServices();
    extern void KiRegisterLateServices(void);
    KiRegisterLateServices();
    KiInitializeTimers();

    PETHREAD phase1;
    NTSTATUS status = PspCreateThread(PsInitialSystemProcess, TRUE, KiPhase1Initialization, nullptr, &phase1);
    if (!NT_SUCCESS(status))
        KeBugCheckEx(0x00000032, status, 0, 0, 0); /* PHASE1_INITIALIZATION_FAILED. */
    KiStartThread(&phase1->Tcb);
    ObDereferenceObject(phase1);
    KiStartProcessors();
    KiInitGenericCallAreas();

#ifdef __x86_64__
    {
      PVOID limit = nullptr, top = nullptr;
      PVOID alloc = MmAllocateKernelStack(BOOT_IDLE_STACK_SIZE,
                                          BOOT_IDLE_STACK_SIZE, &limit, &top);
      if (alloc && top) {
        PKPRCB prcb = KeGetCurrentPrcb();
        PKTHREAD idle = prcb->IdleThread;
        idle->InitialStack = top;
        idle->StackBase = top;
        idle->StackLimit = limit;
        idle->StackAllocation = alloc;
        idle->StackAllocationSize = BOOT_IDLE_STACK_SIZE;
        prcb->RspBase = (ULONG64)top;
        __asm__ volatile("movq %0, %%rsp\n\t"
                         "xorl %%ebp, %%ebp\n\t"
                         "call *%1"
                         :
                         : "r"((ULONG64)top - 16ull), "r"(boot_idle_trampoline)
                         : "memory");
        __builtin_unreachable();
      }
      __atomic_store_n(&g_boot_stack_state, 2, __ATOMIC_RELEASE);
    }
#else
    KiEnableInterrupts();
#endif
    idle_loop();
}

static void KiPhase1Initialization(PVOID context)
{
    PspStartReaper();
    ExpInitializeWorkers();
    ExpStartEtw();
    ExpInitializeErrorPort();
    ExpCreateCallbacks();
    MiInitializeLoadedModules();
    KdInitializeDataBlock();
    IoInitialize();
    CmInitSystem1();
    ExInitializeTimerResolution();
    ExInitializeBootSharedData();
    ExInitializeTimeZone();
    IopStartCameras();
    NTSTATUS status = PspInitializeSystemDll();
    if (!NT_SUCCESS(status))
        KeBugCheckEx(0x0000006B, status, 0, 0, 0); /* PROCESS1_INITIALIZATION_FAILED. */
    ExCreateKnownDlls();
    MiBindKernelImports();
    ExpInitializeLibraries();
    SepVerifyKernelSignature();
    MiSyncSystemGlobals();
    MiInstallKernelTraps();
    /* boot export drivers loaded before any third-party driver or system image list sync. */
    static const char *const export_drivers[] = {
      "FLTMGR.SYS", "msrpc.sys", "cng.sys", "WDFLDR.SYS", "NETIO.SYS",
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(export_drivers); i++) {
      status = MmLoadExportDriver(export_drivers[i]);
      if (!NT_SUCCESS(status))
        KiLogPrintf("cannot load export driver %s: %08x", export_drivers[i],
                    status);
    }

    /* win32k is part of the base system image set (before third-party boot/system drivers's load order). */
    UNICODE_STRING win32k = RTL_CONSTANT_STRING(L"\\SystemRoot\\System32\\win32k.sys");
    PKLDR_DATA_TABLE_ENTRY module;
    status = MmLoadSystemImage(&win32k, &module);
    if (NT_SUCCESS(status)) {
      MiBindKernelImports();
      PDRIVER_OBJECT driver;
      status = IoCreateDriver(L"\\Driver\\Win32k",
                              (PDRIVER_INITIALIZE)module->EntryPoint, &driver);
      if (!NT_SUCCESS(status))
        KiLogPrintf("win32k initialization failed: %08x", status);
    }
    else {
      KiLogPrintf("cannot load win32k.sys: %08x", status);
    }

    /* a driver of a program finds in DriverEntry what one of windows finds. */
    extern void ExInitializeAlpc(void);
    ExInitializeAlpc();
    extern void ExPopulateBootDevices(void);
    ExPopulateBootDevices();
    IopPublishDeviceLinks();
    MiInitializePartitions();
    MiInitializeDumpWindows();
    MiSyncSystemImages();

#ifdef __x86_64__
    finalize_physmap_isolation();
#endif

    /* IoInitSystem: the drivers of the services, boot first. */
    IopInitializeSystemDrivers();

    ExInitializeCsr();
    /* On Windows, user-mode subsystem processes (smss/csrss) start after Phase 1 system drivers finish initializing. */
    extern void PspCreateSubsystemProcess(void);
    PspCreateSubsystemProcess();

    extern void ExPopulateSessionObjects(void);
    ExPopulateSessionObjects();
    /* the drivers loaded above may have made objects the list names. */
    MiSyncSystemImages();
#ifdef MIME_KERNEL_LAYOUT
    MiFreeKernelInitialization();
#endif
    KiInitializePatchGuard();
    MiSessionInitialize();
}
