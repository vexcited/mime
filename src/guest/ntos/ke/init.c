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

/*
 * entered from KiSystemStartup on the boot stack with interrupts masked.
 * the boot context ends up as the idle thread of processor 0.
 */
void KiInitializeKernel(MimeBootInfo *boot)
{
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
    ExInitializePool();
#ifdef __x86_64__
    KiMigrateBootProcessor();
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

#ifndef __x86_64__
    KiEnableInterrupts();
#endif
    idle_loop();
}

static void KiPhase1Initialization(PVOID context)
{
    PspStartReaper();
    ExpStartEtw();
    ExpInitializeErrorPort();
    ExpCreateCallbacks();
    MiInitializeLoadedModules();
    KdInitializeDataBlock();
    IoInitialize();
    CmInitSystem1();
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
    MmLoadExportDriver("FLTMGR.SYS");
    MmLoadExportDriver("msrpc.sys");
    MmLoadExportDriver("cng.sys");
    MmLoadExportDriver("WDFLDR.SYS");
    MmLoadExportDriver("NETIO.SYS");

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

    /* IoInitSystem: the drivers of the services, boot first. */
    IopInitializeSystemDrivers();

    ExInitializeCsr();
    /* On Windows, user-mode subsystem processes (smss/csrss) start after Phase 1 system drivers finish initializing. */
    extern void PspCreateSubsystemProcess(void);
    PspCreateSubsystemProcess();

    extern void ExPopulateReference(void);
    ExPopulateReference();
    IopPublishDeviceLinks();
    MiInitializePartitions();
    MiSyncSystemImages();
#ifdef MIME_KERNEL_LAYOUT
    MiFreeKernelInitialization();
#endif
    KiInitializePatchGuard();
    MiSessionInitialize();
}
