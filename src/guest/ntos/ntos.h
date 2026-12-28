/* mime kernel internal interface. */
#ifndef MIME_NTOS_H
#define MIME_NTOS_H

#define MIME_KERNEL 1
#include <mime/abi.h>
#include <mime/hyperv.h>
#include <mime/ddk.h>
#include <mime/ntapi.h>
#include <mime/mitigation.h>

#include "../rtl/rtl.h"

#define KI_TAG(a, b, c, d) ((ULONG)(a) | (ULONG)(b) << 8 | (ULONG)(c) << 16 | (ULONG)(d) << 24)

/*
 * the sections windows keeps data of its kernel in, where the kernel is linked to its layout: ALMOSTRO is what only
 * the start of the system writes, PAGEDATA what may be paged out. the image tool refuses an export in another section
 * than the one of windows, and moves the routines itself.
 */
#ifdef MIME_KERNEL_LAYOUT
#define KI_ALMOSTRO [[gnu::section("ALMOSTRO")]]
#define KI_PAGEDATA [[gnu::section("PAGEDATA")]]
#else
#define KI_ALMOSTRO
#define KI_PAGEDATA
#endif

#ifdef __x86_64__
#include "arch/x64/arch.h"
#else
#include "arch/arm64/arch.h"
#endif

[[gnu::returns_twice]] int KiSetJump(KJUMP_BUFFER *buffer);
DECLSPEC_NORETURN void KiLongJump(KJUMP_BUFFER *buffer, int value);
void KiThreadStartup(void);
DECLSPEC_NORETURN void KiEnterUserMode(PKTRAP_FRAME frame);
NTSTATUS KiCallUserMode(ULONG64 *callback_sp_slot, PKTRAP_FRAME frame);
DECLSPEC_NORETURN void KiCallbackReturnInternal(ULONG64 callback_sp, NTSTATUS status);
ULONG64 KiCallService(PVOID routine, ULONG64 *args, ULONG stack_args);

/* ------------------------------------------------------------------ hal */

extern MimeBootInfo *HalBootInfo;
extern MimeSharedPage *HalSharedPage;
extern ULONG64 KiPhysmapBase;
extern ULONG64 KiApicEoiVa;
extern ULONG64 HalBootInfoPhys;
#ifdef __x86_64__
extern ULONG64 KiRomMapBase;
extern ULONG64 KiWindowMapBase;
void HalSetRomView(PVOID va, ULONG64 phys, ULONG64 size);
#endif

ULONG64 HalHypercall(ULONG64 nr, ULONG64 a1, ULONG64 a2, ULONG64 a3, ULONG64 a4, ULONG64 a5, ULONG64 a6,
                     PULONG64 value);
/*
 * for host calls that can take milliseconds, like a file flush: the kernel lock is released meanwhile.
 * the caller holds no spin lock, is below DISPATCH_LEVEL and relies on nothing only the kernel lock guards.
 */
ULONG64 HalHypercallUnlocked(ULONG64 nr, ULONG64 a1, ULONG64 a2, ULONG64 a3, ULONG64 a4, ULONG64 a5, ULONG64 a6,
                             PULONG64 value);
/* kernel memory to kernel memory, without the kernel lock when the caller holds it. */
void KiCopyUnlocked(void *to, const void *from, SIZE_T length);
void KiZeroUnlocked(void *to, SIZE_T length);
void HalInitialize(MimeBootInfo *boot);
void HalLog(const char *text, SIZE_T length);
DECLSPEC_NORETURN void HalPanic(const char *text);
ULONG64 HalPhysicalOf(const void *va);
/* the emulated microsoft hypervisor of arm64, by SMCCC function and hypercall input value. */
ULONG64 HalHyperVCall(ULONG64 input, ULONG64 in, ULONG64 out);
void *HalPhysmap(ULONG64 pa);
ULONG64 HalReadCounter(void);
void HalArmTimer(ULONG64 deadline_counter);
/* the system files mapped by the host, see MimeRomHeader. paths are relative to C:. */
const MimeRomEntry *HalRomFind(PCWSTR path, ULONG chars);
const MimeRomEntry *HalRomEntry(ULONG index); /* NULL past the last entry. */
ULONG64 HalRomFiletime(void);                 /* the time of every rom file. */
ULONG64 HalRomPhysical(const MimeRomEntry *entry);
BOOLEAN HalIsRomPhysical(ULONG64 pa);
ULONG HalAcknowledgeInterrupt(void); /* the interrupt id, 1020 or above when none is pending. */
void HalEndOfInterrupt(ULONG intid);
void HalInitializeArch(void);
void HalInitializeProcessor(void);
void HalSendIpi(ULONG processor);
void HalSendIpiMask(ULONG64 mask);
#ifdef __x86_64__
void HalSendFlushIpi(ULONG64 mask);
void HalSendGenericIpi(ULONG64 mask);
void KiHandleNmi(PKTRAP_FRAME frame);
#endif
void HalDisarmTimer(void);
ULONG64 HalCounterToHns(ULONG64 counter_delta);
ULONG64 HalHnsToCounter(ULONG64 hns);

void KiLogPrintf(const char *fmt, ...);
void KiTraceUserStack(ULONG64 pc, ULONG64 sp);
void KiTraceUserFrames(PKTRAP_FRAME frame);
PVOID KiIdleLoopAddress(void);
BOOLEAN KiDescribeUserAddress(ULONG_PTR va, char *out, ULONG size);
void KiFormatUserStack(PEPROCESS process, ULONG64 sp, char *out, ULONG size);

/* ------------------------------------------------------------------ ke */

typedef enum _KTHREAD_STATE {
    Initialized,
    Ready,
    Running,
    Standby,
    Terminated,
    Waiting,
    Transition,
    DeferredReady,
} KTHREAD_STATE;

typedef struct _KWAIT_BLOCK {
    LIST_ENTRY WaitListEntry;
    UCHAR WaitType;
    UCHAR BlockState;
    USHORT WaitKey;
    LONG SpareLong; /* never written: the thread keeps its own fields there, see KTHREAD. */
    struct _KTHREAD *Thread;
    PVOID Object;
    PVOID SparePtr; /* never written either. */
} KWAIT_BLOCK, *PKWAIT_BLOCK;
MIME_STATIC_ASSERT(sizeof(KWAIT_BLOCK) == 0x30, "KWAIT_BLOCK");

/* KWAIT_BLOCK.BlockState of windows, for the blocks of dpcs that wait, see ExQueueDpcEventWait. */
#define KI_WAIT_BLOCK_ACTIVE 4
#define KI_WAIT_BLOCK_INACTIVE 5
/* the dispatcher types of the timers of KeInitializeTimer2 and ExAllocateTimer, see ex/hrtimer.c. */
#define KI_TIMER2_NOTIFICATION_OBJECT 24
#define KI_TIMER2_SYNCHRONIZATION_OBJECT 25

#define THREAD_WAIT_OBJECTS 3
#define MAXIMUM_WAIT_OBJECTS 64
#define TIMER_WAIT_BLOCK 3
#define LOW_PRIORITY 0
#define LOW_REALTIME_PRIORITY 16
#define HIGH_PRIORITY 31
#define MAXIMUM_PRIORITY 32

/*
 * the thread as windows 11 lays it out, so drivers of other makers that read its fields find them: the fields at
 * windows' offsets mean what they mean there, the bytes between are left zero, and mime's own follow the region of
 * the executive's ETHREAD, which overlays this one.
 */
typedef struct _KAPC_STATE {
  LIST_ENTRY ApcListHead[2];
  struct _KPROCESS *Process;
  UCHAR InProgressFlags;
  BOOLEAN KernelApcPending;
  UCHAR UserApcPendingAll;
  UCHAR Reserved[5];
} KAPC_STATE, *PKAPC_STATE, *PRKAPC_STATE;
MIME_STATIC_ASSERT(sizeof(KAPC_STATE) == 0x30, "KAPC_STATE");

typedef struct _KTHREAD {
    DISPATCHER_HEADER Header;
    UCHAR Reserved018[0x10];
    PVOID InitialStack;
    PVOID StackLimit;
    PVOID StackBase; /* the top of the stack, which windows keeps beside InitialStack. */
    UCHAR Reserved040[0x8];
    ULONG64 CycleTime;
    UCHAR Reserved050[0x8];
    ULONG64 KernelSp; /* windows' KernelStack. */
    PVOID XSaveArea; /* x64: the extended state saved when switched out, NULL for system threads. */
    UCHAR Reserved068[0xa];
    BOOLEAN Alerted[2];
    ULONG MiscFlags;
    UCHAR Reserved078[0x8];
    /* the service the thread entered last and its first argument, which ThreadLastSystemCall tells of a waiting one. */
    ULONG SystemCallNumber;
    UCHAR Reserved084[0x4];
    ULONG_PTR FirstArgument;
    PKTRAP_FRAME TrapFrame;
    LIST_ENTRY ApcListHead[2]; /* kernel, user: the ApcState of windows. */
    struct _KPROCESS *ApcStateProcess; /* the attached process, or Process. */
    UCHAR KernelApcInProgress;
    volatile BOOLEAN KernelApcPending;
    volatile UCHAR UserApcPending; /* windows' ApcState.UserApcPendingAll: bit 0 special, bit 1 normal. */
    SCHAR Priority;
    UCHAR Reserved0C4[0x4];
    LONG_PTR WaitStatus;
    PKWAIT_BLOCK WaitBlockList; /* WaitBlockCount of them, then the timer's when WaitTimed. */
    LIST_ENTRY ReadyListEntry; /* windows' WaitListEntry. */
    UCHAR Reserved0E8[0x8];
    PTEB Teb;
    UCHAR Reserved0F8[0x8];
    KTIMER Timer;
    union {
        KWAIT_BLOCK WaitBlock[THREAD_WAIT_OBJECTS + 1];
        /* windows keeps these in the spare words of the wait blocks, which a wait never writes. */
        struct {
            UCHAR WaitBlockSpare0[0x14];
            ULONG ContextSwitches;
            UCHAR WaitBlockSpare1[0x184 - 0x158];
            volatile UCHAR State;
            UCHAR Spare13;
            UCHAR WaitIrql;
            KPROCESSOR_MODE WaitMode;
            UCHAR WaitBlockSpare2[0x1b4 - 0x188];
            ULONG WaitTime; /* the low tick count when the thread began its last wait. */
            UCHAR WaitBlockSpare3[0x1c8 - 0x1b8];
            PVOID Win32Thread;
            UCHAR WaitBlockSpare4[0x1e4 - 0x1d0];
            SHORT KernelApcDisable;
            SHORT SpecialApcDisable;
            UCHAR WaitBlockSpare5[0x200 - 0x1e8];
        };
    };
    UCHAR Reserved200[0x20];
    struct _KPROCESS *Process;
    UCHAR Reserved228[0xa];
    KPROCESSOR_MODE PreviousMode;
    SCHAR BasePriority;
    UCHAR Reserved234[0x16];
    UCHAR ApcStateIndex;
    UCHAR WaitBlockCount;
    ULONG IdealProcessor; /* recorded, nothing honours it. */
    UCHAR Reserved250[0x8];
    LIST_ENTRY SavedApcListHead[2];
    struct _KPROCESS *SavedApcProcess;
    UCHAR SavedInProgressFlags;
    BOOLEAN SavedKernelApcPending;
    UCHAR SavedUserApcPending;
    UCHAR WaitReason;
    UCHAR Reserved284[0x1];
    SCHAR Saturation; /* sign of a base priority set as a limit: -1 idle, 1 time critical. */
    UCHAR Reserved286[0x5a];
    KEVENT SuspendEvent;
    LIST_ENTRY ThreadListEntry;
    LIST_ENTRY MutantListHead;
    UCHAR Reserved318[0x1a8];
    UCHAR EthreadRegion[0x798 - 0x4c0]; /* the windows fields of ETHREAD. */
    /* ------------------------------------------------------------------ mime's own, past windows' ETHREAD */
    PVOID StackAllocation;
    SIZE_T StackAllocationSize;
    PVOID Teb32; /* the 32-bit teb of a wow64 thread, its fs base. */
    BOOLEAN Alertable;
    UCHAR ReservedTail0;
    volatile BOOLEAN Terminating;
    BOOLEAN DisableBoost;  /* recorded, nothing boosts. */
    BOOLEAN KernelLocked;  /* x64: switched away from with the kernel lock held, and goes on with it, see KiSwapThread. */
    BOOLEAN WaitIrqlRaised;
    UCHAR Processor; /* the processor it runs or last ran on. */
    BOOLEAN IdleThread;
    BOOLEAN WaitTimed; /* the wait has a timeout, the timer's block follows the objects'. */
    ULONG64 Affinity;      /* the processors it may run on. */
    ULONG64 UserAffinity;  /* what the thread goes back to when KeSetSystemAffinityThread is reverted. */
    BOOLEAN SystemAffinityActive;
    LONG Quantum;
    ULONG64 CallbackSp;
    ULONG CallbackDepth;
    ULONG CallbackResultLength;
    PVOID CallbackResult;
    KJUMP_BUFFER *FaultRecovery;
    NTSTATUS FaultStatus; /* the status of an unresolved fault that is not an access violation, see KiApplyFaultStatus. */
    BOOLEAN ForeignKept;  /* x64: a foreign driver's code without the lock left it held at dispatch level. */
    BOOLEAN ForeignUnlocked; /* x64: a foreign driver's system thread, whose code runs without the lock. */
    UCHAR ForeignCount;      /* x64: its frames that hold the lock for it, the first eight in ForeignFrames. */
    BOOLEAN GenuineIdt;      /* x64: runs a foreign driver's code, see KiShowGenuineIdt. */
    ULONG_PTR ForeignFrames[8];
    ULONG64 KernelTime;
    ULONG64 UserTime;
    ULONG SuspendCount;
    BOOLEAN SuspendApcActive;
    BOOLEAN Suspended;
    PVOID UserSuspendGate;
    /* ThreadEnableAlignmentFaultFixup: aligned packed moves that fault are rewritten, see fix_alignment_fault. */
    BOOLEAN AutoAlignment;
    /* another thread set the context while this one was in a system call, see KiSystemService: KI_CONTEXT_SET bits. */
    BOOLEAN ContextSetInService;
    /* the next return to user mode goes through the process's instrumentation callback, see KiExitToUserMode. */
    BOOLEAN InstrumentReturn;
    /* the process had an instrumentation callback when the thread entered its system service: its return goes there. */
    BOOLEAN ServiceInstrumented;
    /* the return to user mode is that of a system service, see KiExitToUserMode. */
    BOOLEAN ServiceExit;
    /* x64: in a system service that came without the kernel lock, see KiFastSystemService. */
    BOOLEAN FastService;
    KSEMAPHORE SuspendSemaphore;
    KAPC SuspendApc;
    KEVENT AlertByIdEvent; /* NtAlertThreadByThreadId, sticky until the next NtWaitForAlertByThreadId. */
    /* x64: the hardware breakpoints a context set, loaded while the thread runs, see KiSetThreadDebug. */
    ULONG64 UserDr[4];
    ULONG64 UserDr6, UserDr7;
    ULONG64 UserGsBase; /* the base of gs in user mode, which rd/wrgsbase may change. */
    ULONG64 ExceptionContext; /* the user context of the exception being dispatched. */
    /* x64: the breakpoints were loaded into the processor since they were set, see KiGetThreadDebug. */
    BOOLEAN UserDrLoaded;
    /* KeSetKernelStackSwapEnable: what the thread asked for, as kernel stacks are never swapped out here. */
    BOOLEAN StackSwapDisabled;
    /* the thread waits for changes of registry keys, see CmNotifyRunDown. */
    BOOLEAN RegistryNotify;
    BOOLEAN ApcRundownDone;
    /* x64: what r8 to r11 and xmm0 to xmm5 of the frame last held that a system service does not save. */
    ULONG64 ServiceStale[4];
    M128A ServiceStaleXmm[6];
#ifdef __x86_64__
    ULONG MaskedStackCount;
    struct {
      USHORT Offset;
      UCHAR CanonIdx;
      ULONG CanonRva;
      ULONG64 Value;
    } MaskedStack[48];
#endif
    ULONG ThreadTag;
    /* x64: the calls into foreign code on its stack, newest first. */
    struct _KI_FOREIGN_SCOPE *ForeignScope;
} KTHREAD;
MIME_STATIC_ASSERT(offsetof(KTHREAD, Header) == 0x0, "Header");
MIME_STATIC_ASSERT(offsetof(KTHREAD, InitialStack) == 0x28, "InitialStack");
MIME_STATIC_ASSERT(offsetof(KTHREAD, StackLimit) == 0x30, "StackLimit");
MIME_STATIC_ASSERT(offsetof(KTHREAD, StackBase) == 0x38, "StackBase");
MIME_STATIC_ASSERT(offsetof(KTHREAD, CycleTime) == 0x48, "CycleTime");
MIME_STATIC_ASSERT(offsetof(KTHREAD, KernelSp) == 0x58, "KernelSp");
MIME_STATIC_ASSERT(offsetof(KTHREAD, MiscFlags) == 0x74, "KTHREAD.MiscFlags");
MIME_STATIC_ASSERT(offsetof(KTHREAD, XSaveArea) == 0x60, "XSaveArea");
MIME_STATIC_ASSERT(offsetof(KTHREAD, Alerted) == 0x72, "Alerted");
MIME_STATIC_ASSERT(offsetof(KTHREAD, FirstArgument) == 0x88, "FirstArgument");
MIME_STATIC_ASSERT(offsetof(KTHREAD, TrapFrame) == 0x90, "TrapFrame");
MIME_STATIC_ASSERT(offsetof(KTHREAD, ApcListHead) == 0x98, "ApcListHead");
MIME_STATIC_ASSERT(offsetof(KTHREAD, ApcStateProcess) == 0xb8, "ApcStateProcess");
MIME_STATIC_ASSERT(offsetof(KTHREAD, KernelApcPending) == 0xc1, "KernelApcPending");
MIME_STATIC_ASSERT(offsetof(KTHREAD, UserApcPending) == 0xc2, "UserApcPending");
MIME_STATIC_ASSERT(offsetof(KTHREAD, Priority) == 0xc3, "Priority");
MIME_STATIC_ASSERT(offsetof(KTHREAD, WaitStatus) == 0xc8, "WaitStatus");
MIME_STATIC_ASSERT(offsetof(KTHREAD, WaitBlockList) == 0xd0, "WaitBlockList");
MIME_STATIC_ASSERT(offsetof(KTHREAD, ReadyListEntry) == 0xd8, "ReadyListEntry");
MIME_STATIC_ASSERT(offsetof(KTHREAD, Teb) == 0xf0, "Teb");
MIME_STATIC_ASSERT(offsetof(KTHREAD, Timer) == 0x100, "Timer");
MIME_STATIC_ASSERT(offsetof(KTHREAD, Process) == 0x220, "Process");
MIME_STATIC_ASSERT(offsetof(KTHREAD, PreviousMode) == 0x232, "PreviousMode");
MIME_STATIC_ASSERT(offsetof(KTHREAD, BasePriority) == 0x233, "BasePriority");
MIME_STATIC_ASSERT(offsetof(KTHREAD, ApcStateIndex) == 0x24a, "ApcStateIndex");
MIME_STATIC_ASSERT(offsetof(KTHREAD, WaitBlockCount) == 0x24b, "WaitBlockCount");
MIME_STATIC_ASSERT(offsetof(KTHREAD, IdealProcessor) == 0x24c, "IdealProcessor");
MIME_STATIC_ASSERT(offsetof(KTHREAD, SavedApcListHead) == 0x258, "SavedApcListHead");
MIME_STATIC_ASSERT(offsetof(KTHREAD, SavedApcProcess) == 0x278, "SavedApcProcess");
MIME_STATIC_ASSERT(offsetof(KTHREAD, WaitReason) == 0x283, "WaitReason");
MIME_STATIC_ASSERT(offsetof(KTHREAD, Saturation) == 0x285, "Saturation");
MIME_STATIC_ASSERT(offsetof(KTHREAD, SuspendEvent) == 0x2e0, "SuspendEvent");
MIME_STATIC_ASSERT(offsetof(KTHREAD, ThreadListEntry) == 0x2f8, "ThreadListEntry");
MIME_STATIC_ASSERT(offsetof(KTHREAD, MutantListHead) == 0x308, "MutantListHead");
MIME_STATIC_ASSERT(offsetof(KTHREAD, ContextSwitches) == 0x154, "ContextSwitches");
MIME_STATIC_ASSERT(offsetof(KTHREAD, State) == 0x184, "State");
MIME_STATIC_ASSERT(offsetof(KTHREAD, WaitIrql) == 0x186, "WaitIrql");
MIME_STATIC_ASSERT(offsetof(KTHREAD, WaitMode) == 0x187, "WaitMode");
MIME_STATIC_ASSERT(offsetof(KTHREAD, WaitTime) == 0x1b4, "WaitTime");
MIME_STATIC_ASSERT(offsetof(KTHREAD, Win32Thread) == 0x1c8, "Win32Thread");
MIME_STATIC_ASSERT(offsetof(KTHREAD, KernelApcDisable) == 0x1e4, "KernelApcDisable");
MIME_STATIC_ASSERT(offsetof(KTHREAD, SpecialApcDisable) == 0x1e6, "SpecialApcDisable");
MIME_STATIC_ASSERT(offsetof(KTHREAD, StackAllocation) == 0x798, "KTHREAD private");
#ifdef __x86_64__
MIME_STATIC_ASSERT(sizeof(((PKTHREAD)0)->MaskedStack[0]) == 16, "MaskedStack entry");
#endif

/* the process as windows lays it out, the same way as KTHREAD: mime's own fields follow windows' EPROCESS. */
typedef struct _KPROCESS {
    DISPATCHER_HEADER Header;
    UCHAR Reserved018[0x10];
    ULONG64 DirectoryTableBase; /* the root table's physical address, with the asid in bits 63:48 on arm64. */
    LIST_ENTRY ThreadListHead;
    UCHAR Reserved040[0x50];
    SCHAR BasePriority;
    UCHAR Reserved091[0x137];
    UCHAR EprocessRegion[0x840 - 0x1c8]; /* the windows fields of EPROCESS. */
    /* ------------------------------------------------------------------ mime's own */
    ULONG64 *PageDirectory; /* physmap address of the root table. */
    USHORT Asid;
    ULONG64 Affinity;
    volatile LONG ActiveThreads;
} KPROCESS;
MIME_STATIC_ASSERT(offsetof(KPROCESS, Header) == 0x0, "Header");
MIME_STATIC_ASSERT(offsetof(KPROCESS, DirectoryTableBase) == 0x28, "DirectoryTableBase");
MIME_STATIC_ASSERT(offsetof(KPROCESS, ThreadListHead) == 0x30, "ThreadListHead");
MIME_STATIC_ASSERT(offsetof(KPROCESS, BasePriority) == 0x90, "BasePriority");
/* the size of windows' EPROCESS, which drivers may write to its end. */
MIME_STATIC_ASSERT(offsetof(KPROCESS, PageDirectory) == 0x840, "KPROCESS private");

#define MAXIMUM_PROCESSORS 64

/* PROCESSOR_NUMBER: one group of processors, as windows has under 64. */
typedef struct _PROCESSOR_NUMBER {
    USHORT Group;
    UCHAR Number;
    UCHAR Reserved;
} PROCESSOR_NUMBER, *PPROCESSOR_NUMBER;

/* a set of processors by group: Size words of the bitmap are there, Count of them are in use. */
typedef struct _KAFFINITY_EX {
    USHORT Count;
    USHORT Size;
    ULONG Reserved;
    KAFFINITY Bitmap[];
} KAFFINITY_EX, *PKAFFINITY_EX;

typedef struct _KSPIN_LOCK_QUEUE {
    struct _KSPIN_LOCK_QUEUE *volatile Next;
    PKSPIN_LOCK volatile Lock;
} KSPIN_LOCK_QUEUE, *PKSPIN_LOCK_QUEUE;

typedef struct _KLOCK_QUEUE_HANDLE {
    KSPIN_LOCK_QUEUE LockQueue;
    KIRQL OldIrql;
} KLOCK_QUEUE_HANDLE, *PKLOCK_QUEUE_HANDLE;

typedef enum _KSPIN_LOCK_QUEUE_NUMBER {
    LockQueueVacbLock = 4,
    LockQueueMasterLock = 5,
    LockQueueNonPagedPoolLock = 6,
    LockQueueIoCancelLock = 7,
    LockQueueIoVpbLock = 9,
    LockQueueIoDatabaseLock = 10,
    LockQueueIoCompletionLock = 11,
    LockQueueNtfsStructLock = 12,
    LockQueueAfdWorkQueueLock = 13,
    LockQueueBcbLock = 14,
    LockQueueMaximumLock = 17,
} KSPIN_LOCK_QUEUE_NUMBER;

void KiInitializeLockQueue(PKSPIN_LOCK_QUEUE queue);
void KiAdoptQueuedLocks(void);
void KiAdoptQueuedLocksTo(PVOID backing, SIZE_T size);
KIRQL FASTCALL KeAcquireQueuedSpinLock(ULONG number);
void FASTCALL KeReleaseQueuedSpinLock(ULONG number, KIRQL irql);

/* an idle processor runs a thread or leaves, spins on its flags, or is halted. */
#define KI_IDLE_RUNNING 0
#define KI_IDLE_POLLING 1
#define KI_IDLE_HALTED 2

typedef struct _CACHE_DESCRIPTOR {
  UCHAR Level;
  UCHAR Associativity;
  USHORT LineSize;
  ULONG Size;
  ULONG Type;
} CACHE_DESCRIPTOR, *PCACHE_DESCRIPTOR;
MIME_STATIC_ASSERT(sizeof(CACHE_DESCRIPTOR) == 12, "CACHE_DESCRIPTOR");

typedef struct _KTIMER_TABLE_ENTRY {
  ULONG64 Lock;
  LIST_ENTRY Entry;
  ULARGE_INTEGER Time;
} KTIMER_TABLE_ENTRY, *PKTIMER_TABLE_ENTRY;
MIME_STATIC_ASSERT(sizeof(KTIMER_TABLE_ENTRY) == 0x20, "KTIMER_TABLE_ENTRY");

typedef struct _KTIMER_TABLE {
  ULONG64 TimerExpiry[64];
  KTIMER_TABLE_ENTRY TimerEntries[2][256];
} KTIMER_TABLE, *PKTIMER_TABLE;
MIME_STATIC_ASSERT(sizeof(KTIMER_TABLE) == 0x4200, "KTIMER_TABLE");

#ifdef __x86_64__
/* the processor block as windows lays it out on x64, mime's own fields after its region. */
typedef struct _KPRCB {
    UCHAR Reserved000[0x4];
    UCHAR LegacyNumber;
    UCHAR Reserved005[0x3];
    struct _KTHREAD *CurrentThread;
    struct _KTHREAD *NextThread;
    struct _KTHREAD *IdleThread;
    UCHAR Reserved020[0x4];
    ULONG Number;
  ULONG64 RspBase;
  UCHAR Reserved030[0x10];
  UCHAR CpuType;
  UCHAR CpuID;
  USHORT CpuStep;
  ULONG MHz;
  ULONG64 HalReserved[8];
  USHORT MinorVersion;
  USHORT MajorVersion;
  UCHAR BuildType;
  UCHAR CpuVendor;
  UCHAR CoresPerPhysicalProcessor;
  UCHAR LogicalProcessorsPerCore;
  UCHAR Reserved090[0x40];
  UCHAR Group;
  UCHAR GroupIndex;
  UCHAR Reserved0D2[0x2];
  ULONG InitialApicId;
  UCHAR Reserved0D8[0x618];
  KSPIN_LOCK_QUEUE LockQueue[LockQueueMaximumLock];
  UCHAR Reserved800[0x30A0];
  PVOID DpcStack;
  UCHAR Reserved38A8[0x12];
  volatile BOOLEAN DpcRoutineActive;
  UCHAR Reserved38BB;
  volatile USHORT DpcRequestSummary;
  UCHAR Reserved38BE[0x842];
  KTIMER_TABLE TimerTable;
  UCHAR Reserved8300[0x330];
  volatile ULONG WinKernelTime;
  volatile ULONG WinDpcTime;
  volatile ULONG WinInterruptTime;
  volatile ULONG WinUserTime;
  volatile ULONG InterruptCount;
  UCHAR Reserved8644[0x514];
  CACHE_DESCRIPTOR Cache[5];
  ULONG CacheCount;
  UCHAR Reserved8B98[0x3F8];
  UCHAR VendorString[13];
  UCHAR Reserved8F9D[3];
  ULONG64 FeatureBits;
  ULONG64 UpdateSignature;
  UCHAR Reserved8FB0[0x28];
  PVOID IsrStack;
  UCHAR Reserved8FE0[0x3F20];
    /* ------------------------------------------------------------------ mime's own */
    ULONG64 TickTime; /* interrupt time of the last clock tick charged on this processor. */
    volatile BOOLEAN DispatchPending;
    volatile BOOLEAN DpcPending;
    volatile UCHAR IdleState; /* KI_IDLE_*: whether an idle processor looks for work itself or must be interrupted. */
    BOOLEAN InDpc;
    BOOLEAN IdleWaiting; /* x64: inside KiIdleWait, where an interrupt leaves dpcs and the switch to the idle loop. */
    SINGLE_LIST_ENTRY DpcHead;
    PSINGLE_LIST_ENTRY *DpcTail;
    ULONG64 ReservedPrivateInterruptCount;
    ULONG64 ContextSwitches;
    ULONG64 DpcCount;
    ULONG64 IdleTicks;
    ULONG64 KernelTime, UserTime; /* charged with the threads' at each clock tick, in 100ns. */
    ULONG64 InterruptTime, DpcTime; /* time in interrupt handlers and dpcs, part of KernelTime. */
    ULONG64 PendingSince; /* interrupt time an idle processor was asked to dispatch, 0 when not. */
    ULONG64 TimerArmed;   /* counter value the timer is set to, 0 when unset. on x64 it fires once. */
    ULONG64 DeferredIpis; /* processors to interrupt once this one lets go of the kernel lock, see KiSendIpi. */
    ULONG64 IdlePoll;     /* counter ticks an idle processor watches its flags before it halts, see KiIdleWait. */
    ULONG64 HaltedSince;  /* counter value at the start of the idle wait that halted, 0 once an interrupt ended it. */
    ULONG DispatcherDepth;        /* times this processor took the dispatcher lock and has not let go. */
    UCHAR UnlockWork;             /* KI_UNLOCK_*: exits to the host put off until the dispatcher lock is let go. */
    UCHAR EfficiencyClass;
    UCHAR CacheShareBits[5];
    BOOLEAN CacheShared[5];
    ULONG64 StartCycles;
    ULONG64 ActiveTimerBuckets[4];
    ULONG64 UserGsBase; /* what the last user thread left in the user gs base, 0 while one runs. */
    volatile ULONG64 ActiveCr3;
} KPRCB, *PKPRCB;
MIME_STATIC_ASSERT(offsetof(KPRCB, LegacyNumber) == 0x4, "LegacyNumber");
MIME_STATIC_ASSERT(offsetof(KPRCB, CurrentThread) == 0x8, "CurrentThread");
MIME_STATIC_ASSERT(offsetof(KPRCB, NextThread) == 0x10, "NextThread");
MIME_STATIC_ASSERT(offsetof(KPRCB, IdleThread) == 0x18, "IdleThread");
MIME_STATIC_ASSERT(offsetof(KPRCB, Number) == 0x24, "Number");
MIME_STATIC_ASSERT(offsetof(KPRCB, CpuType) == 0x40, "CpuType");
MIME_STATIC_ASSERT(offsetof(KPRCB, CpuID) == 0x41, "CpuID");
MIME_STATIC_ASSERT(offsetof(KPRCB, CpuStep) == 0x42, "CpuStep");
MIME_STATIC_ASSERT(offsetof(KPRCB, MHz) == 0x44, "MHz");
MIME_STATIC_ASSERT(offsetof(KPRCB, HalReserved) == 0x48, "HalReserved");
MIME_STATIC_ASSERT(offsetof(KPRCB, MinorVersion) == 0x88, "MinorVersion");
MIME_STATIC_ASSERT(offsetof(KPRCB, MajorVersion) == 0x8a, "MajorVersion");
MIME_STATIC_ASSERT(offsetof(KPRCB, CpuVendor) == 0x8d, "CpuVendor");
MIME_STATIC_ASSERT(offsetof(KPRCB, CoresPerPhysicalProcessor) == 0x8e,
                   "CoresPerPhysicalProcessor");
MIME_STATIC_ASSERT(offsetof(KPRCB, LogicalProcessorsPerCore) == 0x8f,
                   "LogicalProcessorsPerCore");
MIME_STATIC_ASSERT(offsetof(KPRCB, Group) == 0xd0, "Group");
MIME_STATIC_ASSERT(offsetof(KPRCB, GroupIndex) == 0xd1, "GroupIndex");
MIME_STATIC_ASSERT(offsetof(KPRCB, InitialApicId) == 0xd4, "InitialApicId");
MIME_STATIC_ASSERT(offsetof(KPRCB, LockQueue) == 0x6f0, "LockQueue");
MIME_STATIC_ASSERT(offsetof(KPRCB, DpcStack) == 0x38a0, "DpcStack");
MIME_STATIC_ASSERT(offsetof(KPRCB, DpcRoutineActive) == 0x38ba,
                   "DpcRoutineActive");
MIME_STATIC_ASSERT(offsetof(KPRCB, DpcRequestSummary) == 0x38bc,
                   "DpcRequestSummary");
MIME_STATIC_ASSERT(offsetof(KPRCB, TimerTable) == 0x4100, "TimerTable");
MIME_STATIC_ASSERT(offsetof(KPRCB, TimerTable.TimerEntries) == 0x4300,
                   "TimerEntries");
MIME_STATIC_ASSERT(offsetof(KPRCB, WinKernelTime) == 0x8630,
                   "WinKernelTime");
MIME_STATIC_ASSERT(offsetof(KPRCB, InterruptCount) == 0x8640,
                   "InterruptCount");
MIME_STATIC_ASSERT(offsetof(KPRCB, Cache) == 0x8b58, "Cache");
MIME_STATIC_ASSERT(offsetof(KPRCB, CacheCount) == 0x8b94, "CacheCount");
MIME_STATIC_ASSERT(offsetof(KPRCB, VendorString) == 0x8f90, "VendorString");
MIME_STATIC_ASSERT(offsetof(KPRCB, FeatureBits) == 0x8fa0, "FeatureBits");
MIME_STATIC_ASSERT(offsetof(KPRCB, UpdateSignature) == 0x8fa8,
                   "UpdateSignature");
MIME_STATIC_ASSERT(offsetof(KPRCB, IsrStack) == 0x8fd8, "IsrStack");
MIME_STATIC_ASSERT(offsetof(KPRCB, TickTime) == 0xcf00, "KPRCB private");
#else
typedef struct _KPRCB {
    ULONG Number;
    ULONG Pad;
    struct _KTHREAD *CurrentThread;
    struct _KTHREAD *NextThread;
    struct _KTHREAD *IdleThread;
    ULONG64 TickTime; /* interrupt time of the last clock tick charged on this processor. */
    volatile BOOLEAN DispatchPending;
    volatile BOOLEAN DpcPending;
    volatile UCHAR IdleState; /* KI_IDLE_*: whether an idle processor looks for work itself or must be interrupted. */
    BOOLEAN InDpc;
    BOOLEAN IdleWaiting; /* x64: inside KiIdleWait, where an interrupt leaves dpcs and the switch to the idle loop. */
    SINGLE_LIST_ENTRY DpcHead;
    PSINGLE_LIST_ENTRY *DpcTail;
    ULONG64 InterruptCount;
    ULONG64 ContextSwitches;
    ULONG64 DpcCount;
    ULONG64 IdleTicks;
    ULONG64 KernelTime, UserTime; /* charged with the threads' at each clock tick, in 100ns. */
    ULONG64 InterruptTime, DpcTime; /* time in interrupt handlers and dpcs, part of KernelTime. */
    ULONG64 PendingSince; /* interrupt time an idle processor was asked to dispatch, 0 when not. */
    ULONG64 TimerArmed;   /* counter value the timer is set to, 0 when unset. on x64 it fires once. */
    ULONG64 DeferredIpis; /* processors to interrupt once this one lets go of the kernel lock, see KiSendIpi. */
    ULONG64 IdlePoll;     /* counter ticks an idle processor watches its flags before it halts, see KiIdleWait. */
    ULONG64 HaltedSince;  /* counter value at the start of the idle wait that halted, 0 once an interrupt ended it. */
    ULONG DispatcherDepth;        /* times this processor took the dispatcher lock and has not let go. */
    UCHAR UnlockWork;             /* KI_UNLOCK_*: exits to the host put off until the dispatcher lock is let go. */
    ULONG InitialApicId;
    CACHE_DESCRIPTOR Cache[5];
    ULONG CacheCount;
    UCHAR EfficiencyClass;
    UCHAR CacheShareBits[5];
    BOOLEAN CacheShared[5];
    ULONG64 StartCycles;
    volatile ULONG64 ActiveCr3;
} KPRCB, *PKPRCB;
#endif

#define KI_UNLOCK_TIMER 1 /* the timer is to be set to TimerArmed. */
#define KI_UNLOCK_IPI 2   /* DeferredIpis are to be sent, when the kernel lock is not held too. */

#ifdef __x86_64__
/* the processor region as windows lays it out on x64, its descriptor tables after the processor block. */
typedef struct _KPCR {
    ULONG64 *GdtBase;
    PUCHAR TssBase;
    ULONG64 UserRsp; /* scratch for the system call entry. */
    struct _KPCR *Self;
    PKPRCB CurrentPrcb;
    PKSPIN_LOCK_QUEUE LockArray;
    struct _KPCR *UsedSelf;
    PVOID IdtBase;
    UCHAR Reserved040[0x10];
    volatile KIRQL Irql;
    UCHAR Reserved051[0xf];
  USHORT MajorVersion;
  USHORT MinorVersion;
  ULONG StallScaleFactor;
  UCHAR Reserved068[0x18];
    /* mime's own in the words windows reserves for its kernel: the system call entry reads them through gs. */
    ULONG64 KernelRsp; /* top of the trap frame of the thread in user mode. */
    volatile UCHAR UserMode; /* set while the processor runs user mode, see entry.S. */
    volatile UCHAR IdleSleeping; /* in the idle wait without the kernel lock, see KiIdleWait. */
    UCHAR Reserved08A;
    volatile UCHAR FlushAck;
    ULONG ApicId;
    ULONG64 SavedInterruptState; /* interrupt flag before irql rose above DISPATCH_LEVEL. */
    volatile UCHAR GenericPending; /* a KeIpiGenericCall this processor has not joined yet, see KiJoinGenericCall. */
    volatile UCHAR HostAway; /* in a hypercall: the processor runs nothing and takes no interrupt until the host is done. */
    UCHAR GenuineIdt; /* the interrupt table it has loaded, see KiShowGenuineIdt. */
    volatile UCHAR GenericActive; /* running inside KiJoinGenericCall while caller may hold KiKernelLock. */
    UCHAR Reserved09C[0x4];
  PVOID GenericXSave;
  union {
    volatile ULONG64 FlushRequest; /* KPCR_FLUSH_*, what the processor owes before using translations again. */
    volatile UCHAR FlushPending;   /* its low byte: whether there is any. */
  };
  UCHAR Reserved0B0[0x10];
  ULONG HalReserved[16];
  UCHAR Reserved100[0x80];
    KPRCB Prcb;
    ULONG64 Gdt[12];
    UCHAR Tss[0x68];
} KPCR, *PKPCR;
MIME_STATIC_ASSERT(offsetof(KPCR, GdtBase) == 0x0, "GdtBase");
MIME_STATIC_ASSERT(offsetof(KPCR, TssBase) == 0x8, "TssBase");
MIME_STATIC_ASSERT(offsetof(KPCR, UserRsp) == 0x10, "UserRsp");
MIME_STATIC_ASSERT(offsetof(KPCR, Self) == 0x18, "Self");
MIME_STATIC_ASSERT(offsetof(KPCR, CurrentPrcb) == 0x20, "CurrentPrcb");
MIME_STATIC_ASSERT(offsetof(KPCR, LockArray) == 0x28, "LockArray");
MIME_STATIC_ASSERT(offsetof(KPCR, UsedSelf) == 0x30, "UsedSelf");
MIME_STATIC_ASSERT(offsetof(KPCR, IdtBase) == 0x38, "IdtBase");
MIME_STATIC_ASSERT(offsetof(KPCR, Irql) == 0x50, "Irql");
MIME_STATIC_ASSERT(offsetof(KPCR, MajorVersion) == 0x60, "MajorVersion");
MIME_STATIC_ASSERT(offsetof(KPCR, MinorVersion) == 0x62, "MinorVersion");
MIME_STATIC_ASSERT(offsetof(KPCR, StallScaleFactor) == 0x64,
                   "StallScaleFactor");
MIME_STATIC_ASSERT(offsetof(KPCR, HalReserved) == 0xc0, "HalReserved");
MIME_STATIC_ASSERT(offsetof(KPCR, Prcb) == KPCR_PRCB, "pcr prcb");
MIME_STATIC_ASSERT(offsetof(KPCR, Prcb.MHz) == 0x1c4, "KPRCB.MHz");
MIME_STATIC_ASSERT(offsetof(KPCR, Prcb.DpcRoutineActive) == 0x3a3a,
                   "KPRCB.DpcRoutineActive");
MIME_STATIC_ASSERT(offsetof(KPCR, Prcb.InterruptCount) == 0x87c0,
                   "KPRCB.InterruptCount");
MIME_STATIC_ASSERT(offsetof(KPCR, Self) == KPCR_SELF, "KPCR_SELF");
MIME_STATIC_ASSERT(offsetof(KPCR, KernelRsp) == KPCR_KERNEL_RSP, "KPCR_KERNEL_RSP");
MIME_STATIC_ASSERT(offsetof(KPCR, Irql) == KPCR_IRQL, "KPCR_IRQL");
MIME_STATIC_ASSERT(offsetof(KPCR, UserMode) == KPCR_USER_MODE, "KPCR_USER_MODE");
MIME_STATIC_ASSERT(offsetof(KPCR, IdleSleeping) == KPCR_IDLE_SLEEPING, "KPCR_IDLE_SLEEPING");
MIME_STATIC_ASSERT(offsetof(KPCR, FlushPending) == KPCR_FLUSH_PENDING, "KPCR_FLUSH_PENDING");
MIME_STATIC_ASSERT(offsetof(KPCR, FlushAck) == KPCR_FLUSH_ACK, "KPCR_FLUSH_ACK");
MIME_STATIC_ASSERT(offsetof(KPCR, GenericPending) == KPCR_GENERIC_PENDING, "KPCR_GENERIC_PENDING");
MIME_STATIC_ASSERT(offsetof(KPCR, HostAway) == KPCR_HOST_AWAY, "KPCR_HOST_AWAY");
MIME_STATIC_ASSERT(offsetof(KPCR, GenericActive) == KPCR_GENERIC_ACTIVE, "KPCR_GENERIC_ACTIVE");
MIME_STATIC_ASSERT(offsetof(KPCR, FlushRequest) == KPCR_FLUSH_REQUEST, "KPCR_FLUSH_REQUEST");
MIME_STATIC_ASSERT(offsetof(KPCR, TssBase) == KPCR_TSS, "KPCR_TSS");
MIME_STATIC_ASSERT(offsetof(KPCR, UserRsp) == KPCR_USER_RSP, "KPCR_USER_RSP");
MIME_STATIC_ASSERT(offsetof(KPCR, Prcb.Number) == KPCR_NUMBER, "KPCR_NUMBER");
MIME_STATIC_ASSERT(offsetof(KPCR, Prcb.CurrentThread) == KPCR_CURRENT_THREAD, "KPCR_CURRENT_THREAD");
MIME_STATIC_ASSERT(offsetof(KPCR, Prcb.RspBase) == 0x1A8, "KPRCB.RspBase");
MIME_STATIC_ASSERT(offsetof(KPCR, Prcb.DeferredIpis) == KPCR_DEFERRED_IPIS, "KPCR_DEFERRED_IPIS");
#else
typedef struct _KPCR {
    struct _KPCR *Self;
    PKPRCB CurrentPrcb;
    volatile KIRQL Irql;
    volatile UCHAR UserMode; /* set while the processor runs user mode, see vectors.S. */
    UCHAR Pad[6];
    ULONG64 SavedInterruptState; /* interrupt mask before irql rose above DISPATCH_LEVEL. */
    volatile UCHAR *Redistributor;
    KPRCB Prcb;
} KPCR, *PKPCR;
#endif

#ifndef __x86_64__
/* with interrupts off, so the thread cannot move between finding its processor and reading the level. */
FORCEINLINE UCHAR KiCurrentIrql(void)
{
    ULONG64 state = KiDisableInterrupts();
    UCHAR irql = KeGetPcr()->Irql;
    KiRestoreInterrupts(state);
    return irql;
}

FORCEINLINE void KiSetIrql(PKPCR pcr, KIRQL irql)
{
    pcr->Irql = irql;
}
#endif

MIME_STATIC_ASSERT(offsetof(KPCR, Prcb.Number) == KPCR_NUMBER, "pcr number");
MIME_STATIC_ASSERT(offsetof(KPCR, Prcb.DeferredIpis) == KPCR_DEFERRED_IPIS, "pcr deferred ipis");
MIME_STATIC_ASSERT(offsetof(KPCR, UserMode) == KPCR_USER_MODE, "pcr user mode");

extern KPCR KiBootPcr;
extern PKPRCB KiProcessorBlock[MAXIMUM_PROCESSORS];
extern ULONG KeNumberProcessors;

/* ready threads are shared by all processors, under the dispatcher lock. */
extern LIST_ENTRY KiReadyListHead[MAXIMUM_PRIORITY];
extern ULONG KiReadySummary;

FORCEINLINE PKPRCB KeGetCurrentPrcb(void)
{
    return KeGetPcr()->CurrentPrcb;
}

/*
 * one gs relative load on x64: reading the processor block first and its thread after could give another processor's
 * thread to code that was moved in between.
 */
FORCEINLINE PKTHREAD KiCurrentThread(void)
{
#ifdef __x86_64__
    PKTHREAD thread;
    __asm__ volatile("movq %%gs:%c1, %0" : "=r"(thread) : "i"(KPCR_CURRENT_THREAD));
    return thread;
#else
    ULONG64 state = KiDisableInterrupts();
    PKTHREAD thread = KeGetPcr()->CurrentPrcb->CurrentThread;
    KiRestoreInterrupts(state);
    return thread;
#endif
}

/*
 * the kernel lock: held whenever a processor runs mime's kernel code with interrupts enabled, the code of a
 * foreign driver's system thread aside on x64, see arch/x64/foreign.c. entering the
 * kernel from user mode takes it and returning releases it, see vectors.S, and the idle loop drops it
 * only around wfi. user mode runs on every processor at once, while kernel code keeps uniprocessor
 * rules: masking interrupts excludes every other kernel path.
 *
 * x64 has the dispatcher lock for the scheduler, and there an idle processor has no kernel lock at all:
 * see idle_loop and KiSwapThread. the one place it opens interrupts without it is KiIdleWait.
 */
/* the lock word first, then the KI_LOCK_* words: owner and sleepers in the host. */
extern volatile ULONG KiKernelLock[32];
extern ULONG64 KiKernelLockPhys;
extern UCHAR KiUseMwaitx;
void KiAcquireKernelLock(void);
void KiReleaseKernelLock(void);

/* arch/x64/foreign.c: the drivers mime did not build. */
void KiForeignRun(PKSTART_ROUTINE routine, PVOID context);
ULONG64 KiForeignEnter(ULONG64 *to, const ULONG64 *from);
void KiForeignLeave(ULONG64 took);
#ifdef __x86_64__
BOOLEAN KiForeignUnlock(PVOID routine);
void KiForeignRelock(BOOLEAN unlocked);
#else
static inline BOOLEAN KiForeignUnlock(PVOID routine)
{
  (void)routine;
  return FALSE;
}

static inline void KiForeignRelock(BOOLEAN unlocked)
{
  (void)unlocked;
}
#endif
BOOLEAN KiIsForeignCaller(ULONG_PTR return_address);
void KiForeignTrapTaken(PKTRAP_FRAME frame);
void KiForeignRestore(PCONTEXT context);
void KiNoteForeignImage(PVOID base, SIZE_T size, BOOLEAN rom_file);
void KiForgetForeignImage(PVOID base, SIZE_T size);
BOOLEAN KiForeignDriverLoaded(void);
BOOLEAN KiIsForeignCode(ULONG_PTR pc);
PVOID KiForeignImport(PVOID target, const char *name);
PVOID KiForeignStubTarget(ULONG_PTR pc);
BOOLEAN KiForeignTakeKept(void);
void KiForeignGiveKept(BOOLEAN kept);
void KiForeignRaiseIrql(void);
void KiForeignLowerIrql(void);
void KiForeignCheckKept(ULONG_PTR rip);

/*
 * a real lock, held with interrupts off for a few instructions and never across a wait: what the services that run
 * without the kernel lock share with the rest of the kernel is changed under one.
 */
FORCEINLINE ULONG64 KiAcquireRawLock(volatile LONG *lock)
{
    ULONG64 state = KiDisableInterrupts();
    while (__atomic_exchange_n(lock, 1, __ATOMIC_ACQUIRE))
        while (__atomic_load_n(lock, __ATOMIC_RELAXED))
            KiPause();
    return state;
}

FORCEINLINE void KiReleaseRawLock(volatile LONG *lock, ULONG64 state)
{
    __atomic_store_n(lock, 0, __ATOMIC_RELEASE);
    KiRestoreInterrupts(state);
}

#ifdef __x86_64__
/*
 * the dispatcher lock guards what the scheduler works on: thread states, ready queues, wait lists and timers.
 * it is a spin lock taken with interrupts off, which the processor that holds it may take again. it stays held
 * across a thread switch, and the thread switched to lets go of it. it is taken after the kernel lock, never
 * before. the exits to the host its holder would make, to set the timer or to interrupt a processor, wait
 * until it is let go.
 */
extern volatile ULONG KiDispatcherLock;
void KiDispatcherLockContended(void);
void KiDispatcherUnlockWork(PKPRCB prcb);
void KiSettleTlbFlush(void);
void KiJoinGenericCall(void);
/* arch/x64/entry.S: KiJoinGenericCall with every register and the extended state kept. */
void KiGenericJoin(void);
void KiWakePushLock(PEX_PUSH_LOCK lock);
extern UCHAR KiHostAwayReady;

FORCEINLINE ULONG64 KiAcquireDispatcherLock(void)
{
    ULONG64 state = KiDisableInterrupts();
    PKPCR pcr = KeGetPcr();
    if (pcr->Prcb.DispatcherDepth++ == 0) {
        if (__atomic_exchange_n(&KiDispatcherLock, 1, __ATOMIC_ACQUIRE))
            KiDispatcherLockContended();
        /* what the lock guards is read through translations another processor may have changed meanwhile. */
        if (pcr->FlushPending)
            KiSettleTlbFlush();
    }
    return state;
}

FORCEINLINE void KiReleaseDispatcherLock(ULONG64 state)
{
    PKPRCB prcb = KeGetCurrentPrcb();
    if (--prcb->DispatcherDepth == 0) {
        __atomic_store_n(&KiDispatcherLock, 0, __ATOMIC_RELEASE);
        if (prcb->UnlockWork)
            KiDispatcherUnlockWork(prcb);
    }
    KiRestoreInterrupts(state);
}

/* whether this processor holds the lock. asked with interrupts off, or the answer is another processor's. */
FORCEINLINE BOOLEAN KiDispatcherLockHeld(void)
{
    return KeGetCurrentPrcb()->DispatcherDepth != 0;
}
#else
/* interrupts off under the kernel lock: nothing else runs kernel code meanwhile. */
FORCEINLINE ULONG64 KiAcquireDispatcherLock(void)
{
    return KiDisableInterrupts();
}

FORCEINLINE void KiReleaseDispatcherLock(ULONG64 state)
{
    KiRestoreInterrupts(state);
}

FORCEINLINE BOOLEAN KiDispatcherLockHeld(void)
{
    return FALSE;
}
#endif

void KiInitializeKernel(MimeBootInfo *boot);
void KiInitializeProcessor(PKPCR pcr);
#ifdef __x86_64__
void KiMigrateBootProcessor(void);
void KiCompleteContextSwitch(void);
void KiCanonicalizeSleepingStacks(void);
#endif
void KiStartProcessors(void);
void KiSecondaryStartup(void);
void KiRequestDispatch(ULONG processor);
BOOLEAN KiFasterProcessorIdle(PKPRCB prcb);
void KiPullFromSlower(PKPRCB prcb);
/* interrupts a processor, once the kernel lock is let go when this one holds it: it would only wait for it. */
void KiSendIpi(ULONG processor);
void KiInitializeScheduler(void);
void KiInitializeThread(PKTHREAD thread, PKPROCESS process, PVOID stack_top, PVOID stack_limit,
                        PKSTART_ROUTINE routine, PVOID context);
void KiReadyThread(PKTHREAD thread);
ULONG64 KiAllProcessors(void);
ULONG64 KiProcessAffinity(PKPROCESS process);
void KiSetAffinityThread(PKTHREAD thread, ULONG64 mask);
void KiSetAffinityProcess(PKPROCESS process, ULONG64 mask);
LONG KiQueryBasePriorityThread(PKTHREAD thread);
void KiSetBasePriorityThread(PKTHREAD thread, LONG increment);
void KiSetDynamicPriorityThread(PKTHREAD thread, int priority);
void KiSetPriorityThread(PKTHREAD thread, int priority);
void KiSetBasePriorityProcess(PKPROCESS process, int base);
void KiInsertReadyThread(PKTHREAD thread);
void KiInterruptThread(PKTHREAD thread);
void KiStartThread(PKTHREAD thread);
void KiSwapThread(void);
void KiDispatchPendingWork(void);
void KiDeliverDpcs(void);
void KiChargeServiceTime(PKPRCB prcb, ULONG64 start_counter, BOOLEAN dpc);
void KiCheckPreemption(void);
NTSTATUS KiWaitObjects(ULONG count, PVOID objects[], WAIT_TYPE type, KWAIT_REASON reason, KPROCESSOR_MODE mode,
                       BOOLEAN alertable, PLARGE_INTEGER timeout, PKWAIT_BLOCK blocks);
void KiSignalWaiters(PDISPATCHER_HEADER object, KPRIORITY increment);
void KiUnwaitThread(PKTHREAD thread, LONG_PTR status);
void NTAPI KeInitializeQueue(PRKQUEUE queue, ULONG count);
LONG NTAPI KeInsertQueue(PRKQUEUE queue, PLIST_ENTRY entry);
LONG NTAPI KeReadStateQueue(PRKQUEUE queue);
void KiInitializeTimers(void);
void KiInitializeProcessorTimerTable(PKPRCB prcb);
void KiRemoveTimer(PKTIMER timer);
void KiAdjustAbsoluteTimers(LONGLONG delta_hns);
void ExpInitializeWorkers(void);
PKDPC KiEncodeTimerDpc(PKTIMER timer, PKDPC dpc);
PKDPC KiDecodeTimerDpc(PKTIMER timer, PKDPC encoded);
void KiClockInterrupt(PKTRAP_FRAME frame);
ULONG64 KiQueryInterruptTime(void);
ULONG64 KiQueryTickSystemTime(void);
ULONG64 KiQpcFrequency(void);
void KiProgramNextTimer(void);
DECLSPEC_NORETURN void KiTerminateCurrentThread(NTSTATUS status);
void KiInitializeProcess(PKPROCESS process, ULONG64 ttbr0, ULONG64 *pgd, USHORT asid);
void KiAttachProcess(PKPROCESS process);

/* arch/<processor>/context.c: the processor specific half of threads, contexts and user mode entry. */
void KiSwitchAddressSpace(PKPROCESS process);
void KiSwapContext(PKTHREAD old, PKTHREAD next);
/*
 * called and returns with interrupts masked. arm64 has the kernel lock on both sides. x64 comes without it, and
 * returns with it when an interrupt took it meanwhile.
 */
void KiIdleWait(void);
void KiIdleHaltEnded(PKPRCB prcb, ULONG64 now, BOOLEAN by_request);
void KiInitializeSwitchFrame(PKTHREAD thread, PKSTART_ROUTINE routine, PVOID context);
void KiInitializeUserFrame(PKTRAP_FRAME frame, ULONG64 pc, ULONG64 sp, ULONG64 arg0, ULONG64 arg1, ULONG64 teb);
void KiInitializeUserContext(PCONTEXT context, ULONG64 pc, ULONG64 sp, ULONG64 arg0, ULONG64 arg1, ULONG64 teb);
#define KI_USER_APC_SPECIAL 0x01u
#define KI_USER_APC_NORMAL  0x02u

/* KAPC_STATE.InProgressFlags. */
#define KI_APC_NORMAL_IN_PROGRESS  0x01u
#define KI_APC_SPECIAL_IN_PROGRESS 0x02u

/* KTHREAD.MiscFlags: windows' ApcQueueable. */
#define KI_THREAD_APC_QUEUEABLE (1u << 14)

#define KI_USER_APC_FLAG_TEST_ALERT    0x01u
#define KI_USER_APC_FLAG_SPECIAL       0x02u
#define KI_USER_APC_FLAG_CALLBACK_DATA 0x04u

BOOLEAN KiSetupUserApc(PKTRAP_FRAME frame, PVOID dispatcher,
                       PKNORMAL_ROUTINE routine, PVOID context, PVOID arg1,
                       PVOID arg2, ULONG flags);
BOOLEAN KiSetupUserException(PKTRAP_FRAME frame, PVOID dispatcher, PEXCEPTION_RECORD record);
#ifdef __x86_64__
/* the extended state beyond sse a user context carries behind it, x87, sse and avx-512 at the most. */
#define KI_XSTATE_MAXIMUM 0x800
ULONG KiXstateSize(void);
void KiCaptureXstate(PKTHREAD thread, ULONG64 asked, PUCHAR out);
void KiRestoreXstate(PKTHREAD thread, const UCHAR *in);
/* the extended state area of a user context: where it is, its length, the features it is laid out for and its mask. */
typedef struct KI_USER_XSTATE {
    PUCHAR Area;
    ULONG Length;
    ULONG64 Layout;
    ULONG64 Mask;
} KI_USER_XSTATE;
/* what the flags of a context ask for: the parts, the extended state, the flags it answers with. */
typedef struct KI_CONTEXT_REQUEST {
    ULONG Parts;
    ULONG Out;
    BOOLEAN Xstate;
    BOOLEAN Report;
} KI_CONTEXT_REQUEST;
#define CONTEXT_EXCEPTION_ACTIVE 0x08000000u
#define CONTEXT_SERVICE_ACTIVE 0x10000000u
#define CONTEXT_UNWOUND_TO_CALL 0x20000000u
#define CONTEXT_EXCEPTION_REQUEST 0x40000000u
#define CONTEXT_EXCEPTION_REPORTING 0x80000000u
#ifndef STATUS_SET_CONTEXT_DENIED
#define STATUS_SET_CONTEXT_DENIED ((NTSTATUS)0xC000060A)
#endif
#define KI_CONTEXT_SET_ANY 1
#define KI_CONTEXT_SET_INTEGER 2
extern ULONG KiMxcsrMask;
NTSTATUS KiProbeUserXstate(PCONTEXT context, KI_USER_XSTATE *where);
BOOLEAN KiUserXstateDenied(const KI_USER_XSTATE *where);
NTSTATUS KiStoreUserXstate(const KI_USER_XSTATE *where, const UCHAR *buffer);
NTSTATUS KiLoadUserXstate(const KI_USER_XSTATE *where, PUCHAR buffer);
void KiResetXstate(PKTHREAD thread);
NTSTATUS KiContextRequest(ULONG flags, KI_CONTEXT_REQUEST *request);
void KiCaptureThreadContext(PKTHREAD thread, PKTRAP_FRAME frame, BOOLEAN in_service, CONTEXT *context);
void KiApplyThreadContext(PKTHREAD thread, PKTRAP_FRAME frame, BOOLEAN in_service, const CONTEXT *context, ULONG parts);
void KiNativeCodeSegment(PKTHREAD thread, PKTRAP_FRAME frame, ULONG parts);
void KiNoteUserTrap(PKTHREAD thread, const KTRAP_FRAME *frame);
void KiSetExtendedState(XSTATE_CONFIGURATION *x);
#endif
BOOLEAN KiSetupUserCallback(PKTRAP_FRAME frame, const KTRAP_FRAME *trap, PVOID dispatcher, ULONG api,
                            const void *input, ULONG input_length);
void KiDumpTrapFrame(const char *what, const KTRAP_FRAME *frame);
void KiFlushInstructionCache(void);
void KiInitializeProcessorArch(void);
void KiDeliverApcs(KPROCESSOR_MODE mode, PKTRAP_FRAME frame);
static inline BOOLEAN KiHasDeliverableKernelApc(PKTHREAD thread)
{
  if (!thread->KernelApcPending || thread->SpecialApcDisable ||
      IsListEmpty(&thread->ApcListHead[KernelMode]))
    return FALSE;
  PKAPC apc = CONTAINING_RECORD(thread->ApcListHead[KernelMode].Flink, KAPC,
                                ApcListEntry);
  if (!apc->NormalRoutine)
    return TRUE;
  return !thread->KernelApcDisable && !thread->KernelApcInProgress;
}
void PspCheckForSuspendApc(PKTHREAD thread);
NTSTATUS PspWaitForSuspension(PETHREAD thread);
NTSTATUS PspSuspendThread(PETHREAD thread);
/* every thread of the process but the caller stopped before user mode, or let go again. */
void PspFreezeOtherThreads(PEPROCESS process, BOOLEAN freeze);
void PspResumeThread(PETHREAD thread);
NTSTATUS PsGetUserContextThread(PETHREAD thread, CONTEXT *ctx, PULONG report);
NTSTATUS PsSetUserContextThread(PETHREAD thread, const CONTEXT *ctx, ULONG parts);
NTSTATUS PspWow64GetContextThread(PETHREAD thread, PVOID context, ULONG length);
NTSTATUS PspWow64SetContextThread(PETHREAD thread, PVOID context, ULONG length);
BOOLEAN KiInsertQueueApc(PKAPC apc, KPRIORITY increment);
void KeInitializeApc(PKAPC apc, PKTHREAD thread, KAPC_ENVIRONMENT env, PKKERNEL_ROUTINE kernel_routine,
                     PKRUNDOWN_ROUTINE rundown, PKNORMAL_ROUTINE normal, KPROCESSOR_MODE mode, PVOID context);
BOOLEAN KeInsertQueueApc(PKAPC apc, PVOID arg1, PVOID arg2, KPRIORITY increment);
void KiRundownThreadApcs(PKTHREAD thread);
BOOLEAN NTAPI KeTestAlertThread(KPROCESSOR_MODE mode);
void NTAPI KeSpecialUserApcKernelRoutine(PKAPC apc, PKNORMAL_ROUTINE *normal,
                                         PVOID *context, PVOID *arg1,
                                         PVOID *arg2);
void KiExitToUserMode(PKTRAP_FRAME frame);
void KiSystemService(PKTRAP_FRAME frame);
#ifdef __x86_64__
/* 0 when the service goes the usual way, 1 when it is done without the kernel lock, 2 when it is done and took it. */
ULONG KiFastSystemService(PKTRAP_FRAME frame);
ULONG KiFastUserInterrupt(PKTRAP_FRAME frame);
/* interrupts off: the thread takes the kernel lock and goes on as in any other service, with interrupts on. */
void KiLeaveFastService(PKTHREAD thread);
/* one access to user memory that fails where it would fault, see KiTrapCommon. */
BOOLEAN KiFastReadUser64(const void *address, ULONG64 *value);
BOOLEAN KiFastWriteUser32(void *address, ULONG value);
BOOLEAN KiFastWriteUser64(void *address, ULONG64 value);
/* writes back what is there, as ProbeForWriteLong does. */
BOOLEAN KiFastProbeUser32(void *address);
#endif
NTSTATUS KiUserCallback(ULONG api, PVOID input, ULONG input_length, PVOID *output, PULONG output_length);
NTSTATUS KiCallbackReturn(PVOID result, ULONG result_length, NTSTATUS status);
void KiContextToTrapFrame(const CONTEXT *context, PKTRAP_FRAME frame, ULONG flags, KPROCESSOR_MODE mode);
void KiMergeContext(CONTEXT *to, const CONTEXT *from, ULONG flags);
void KiTrapFrameToContext(const KTRAP_FRAME *frame, CONTEXT *context, ULONG flags);
void KiSetThreadDebug(PKTHREAD thread, const CONTEXT *context);
void KiGetThreadDebug(PKTHREAD thread, CONTEXT *context);
BOOLEAN KiDispatchUserException(PEXCEPTION_RECORD record, PKTRAP_FRAME frame);
NTSTATUS KeRegisterSystemServices(ULONG table, PKSERVICE_DESCRIPTOR services, ULONG count);
void KiRegisterService(ULONG number, PVOID routine, UCHAR stack_args);
ULONG KiGetNtServiceCount(void);
PVOID KiGetNtServiceRoutine(ULONG number, PCSTR *name_out);
PVOID KiGetWin32kServiceRoutine(ULONG index, BOOLEAN filter);
NTSTATUS PsWin32ProcessCallout(PEPROCESS process, BOOLEAN initialize);
void PsWin32ProcessStarting(PEPROCESS process, BOOLEAN feedback);
NTSTATUS PsWin32ThreadCallout(PETHREAD thread, BOOLEAN initialize);
void PsWin32GpuInterrupt(void);
ULONG PsWin32ShutdownProcess(PEPROCESS process, const MX_SHUTDOWN_CONTEXT *context);
/* ps/shutdown.c. */
void PsShutdownInitialize(void);
DECLSPEC_NORETURN void PsShutdownSystem(ULONG action);

/* arch/<processor>/cpu.c: boot processor identification. */
void KiReadProcessorIds(void);
BOOLEAN KiQueryHypervisorLeaves(ULONG leaves[][4], ULONG count);

typedef enum _KBUGCHECK_CALLBACK_REASON {
    KbCallbackInvalid,
    KbCallbackReserved1,
    KbCallbackSecondaryDumpData,
    KbCallbackDumpIo,
    KbCallbackAddPages,
} KBUGCHECK_CALLBACK_REASON;

/* KBUGCHECK_REASON_CALLBACK_RECORD as the wdk lays it out, the driver's own memory. */
typedef struct _KBUGCHECK_REASON_CALLBACK_RECORD {
    LIST_ENTRY Entry;
    PVOID CallbackRoutine;
    PUCHAR Component;
    ULONG_PTR Checksum;
    KBUGCHECK_CALLBACK_REASON Reason;
    UCHAR State;
} KBUGCHECK_REASON_CALLBACK_RECORD, *PKBUGCHECK_REASON_CALLBACK_RECORD;

BOOLEAN NTAPI KeRegisterBugCheckReasonCallback(PKBUGCHECK_REASON_CALLBACK_RECORD record, PVOID routine,
                                               KBUGCHECK_CALLBACK_REASON reason, PUCHAR component);
PVOID NTAPI KeRegisterNmiCallback(PVOID routine, PVOID context);
NTSTATUS NTAPI KeDeregisterNmiCallback(PVOID handle);
void KeAdoptNmiCallbackHead(PVOID *head);
void KeAdoptBugCheckCallbackList(PKSPIN_LOCK lock, PLIST_ENTRY head);
void KeAdoptBugCheckReasonLists(PKSPIN_LOCK lock, PLIST_ENTRY reason_head,
                                PLIST_ENTRY pages_head);
void NTAPI HalSendNMI(PKAFFINITY_EX affinity);
NTSTATUS NTAPI RtlQueryFeatureConfiguration(ULONG id, ULONG type, PULONG64 change_stamp, PVOID configuration);
/* arch/x64/crashdump.S and ke/hvcrash.c: the areas are two page counts, then two physical addresses. */
NTSTATUS HvlpInitializeHvCrashdump(PVOID areas);
NTSTATUS HvlpRegisterCrashdump(void);
/* arch/x64/hvl.S and ke/hvl.c: releases a processor's hypervisor assist and cached hypercall pages. */
void HvlDeleteProcessor(PKPRCB prcb);
ULONG64 HvlpGetRegister64(ULONG name, PULONG64 value);
ULONG64 HvlpSetRegister64(ULONG name, ULONG64 value);
void HvlpFreeOverlayPages(PVOID base);
void KiIdentifyToHypervisor(void);
void KiPrepareHypervisor(void);
PVOID KiHypercallCodeVa(void);
void HvlInitializeVsm(void);
BOOLEAN VslIsVsmEnabled(void);
BOOLEAN VslIsHvciEnabled(void);
BOOLEAN VslIsSecureKernelRunning(void);
BOOLEAN VslIsEncryptionKeyAvailable(void);
ULONG VslGetNestedPageProtectionFlags(void);
static inline ULONG SeComputeCiOptions(void)
{
  ULONG ci_opts = 0x00000006u;
  ULONG npp = VslGetNestedPageProtectionFlags();
  if (npp & 0x00000002u)
    ci_opts |= 0x00004000u;
  if (npp & 0x00000020u)
    ci_opts |= 0x00008000u;
  if (npp & 0x00000004u)
    ci_opts |= 0x00010000u;
  return ci_opts;
}
void SeNotifyImageVerificationDriverInfo(PCUNICODE_STRING path, PVOID base,
                                         SIZE_T size, PFILE_OBJECT file,
                                         UCHAR sig_level, UCHAR sig_type);
void SeNotifyImageVerificationBlockInfo(PFILE_OBJECT file, NTSTATUS status);
BOOLEAN SeCiComputePeHash(PFILE_OBJECT file, PUCHAR hash_out, PULONG hash_len,
                          PULONG hash_alg);
void EtwQueryLastBranchInfo(PULONG stack_size, PULONG supported_options);
ULONG_PTR VslRegisterSecureSystemProcess(PEPROCESS process);
NTSTATUS VslProtectPhysicalPages(ULONG64 start_pfn, SIZE_T page_count,
                                 ULONG vtl0_perms);
void HvlQueryEnlightenmentInfo(PSYSTEM_HYPERVISOR_QUERY_INFORMATION out);
void HvlQueryVsmProtectionInfo(UCHAR out[4]);
NTSTATUS SeCiCheckHvciCompliance(const UCHAR *image, ULONG size);
NTSTATUS SeCiQueryPoliciesFull(BOOLEAN signed_only, PVOID buffer, ULONG length,
                               PULONG returned);
ULONG SeCiQueryHvciPolicyOptions(void);
BOOLEAN MmIsNonPagedPoolNx(PVOID address);
void KiSetProcessorFeatures(BOOLEAN *features);
UCHAR KiVirtualizationFlags(void);
USHORT KiMeasureCyclesPerYield(void);
PCSTR KiProcessorVendor(void);
PCSTR KiProcessorBrand(void);
ULONG KiProcessorMhz(void);
USHORT KiProcessorModel(void);
USHORT KiProcessorLevel(void);
USHORT KiProcessorRevision(void);
ULONG KiProcessorFeatureBits(void);
ULONG KiProcessorFeatureBitsHigh(void);
BOOLEAN KiHasCetShadowStack(void);
void KiFormatProcessorIdentifier(PWCHAR text, ULONG chars); /* "ARMv8 (64-bit) Family 8 Model...". */
typedef void (*KI_SET_REGISTRY_VALUE)(PCWSTR key, PCWSTR name, ULONG type, const void *data, ULONG length);
void KiSetProcessorRegistryValues(PCWSTR key, KI_SET_REGISTRY_VALUE set); /* the processor's own CentralProcessor values. */
UCHAR KiProcessorSmbiosType(void);
PCSTR KiProcessorSmbiosManufacturer(void);
ULONG64 KiProcessorSmbiosId(void);
/* a cache of a core as the processor describes it. Type is a PROCESSOR_CACHE_TYPE, Shared a cache of the package. */
typedef struct KI_CACHE {
    UCHAR Level, Associativity;
    USHORT LineSize;
    ULONG Size;
    ULONG Type;
    BOOLEAN Shared;
    UCHAR ShareBits; /* the low bits of the apic id that number the processors sharing it; 0 with Shared is everyone. */
} KI_CACHE;
ULONG KiQueryCaches(KI_CACHE *caches, ULONG room);
ULONG KiProcessorSmtBits(void); /* the low bits of the apic id that number the threads of a core. */
ULONG KiProcessorModuleBits(void);
ULONG KiProcessorMaxPmcCounters(void);
/* SystemKernelVaShadowInformation and the two words of SystemSpeculationControlInformation for this processor. */
ULONG KiKernelVaShadowFlags(void);
void KiSpeculationControlFlags(ULONG flags[2]);

/* user memory access with recovery from faults. */
/* a copy made while another is under way, by the fault the other took, gives the other its recovery back. */
#define KI_TRY_USER(buf)                                                                                               \
    ((buf).Outer = KiCurrentThread()->FaultRecovery, KiCurrentThread()->FaultRecovery = &(buf),                       \
     KiSetJump(&(buf)) == 0)
#define KI_END_TRY_USER(buf) (KiCurrentThread()->FaultRecovery = (buf).Outer)
NTSTATUS KiCopyFromUser(void *dst, const void *user_src, SIZE_T length);
/* the fault's status, or an access violation when it was just that. */
NTSTATUS KiFaultResult(void);
void KiApplyFaultStatus(PEXCEPTION_RECORD record);
NTSTATUS KiCopyToUser(void *user_dst, const void *src, SIZE_T length);
BOOLEAN KiIsUserRange(const void *address, SIZE_T length);
NTSTATUS KiCaptureUnicodeString(PUNICODE_STRING kernel_copy, PCUNICODE_STRING user_string);
/* captures the buffer of a string whose descriptor is already in kernel memory. */
NTSTATUS KiCaptureUnicodeStringValue(PUNICODE_STRING kernel_copy, UNICODE_STRING string);
NTSTATUS KiProbeReturnLength(PULONG returned);
NTSTATUS KiProbeQueryBuffer(PVOID info, ULONG length, ULONG alignment, BOOLEAN range);
void KiFreeCapturedString(PUNICODE_STRING s);

typedef enum _KI_CLOCK {
    KI_CLOCK_TICK_HNS = 156250, /* 15.625 ms, the Windows default. */
} KI_CLOCK;

/* ------------------------------------------------------------------ mm */

#define MM_PFN_FREE 0x1
#define MM_PFN_ALLOCATED 0x2
#define MM_PFN_PAGE_TABLE 0x4
#define MM_PFN_POOL 0x8
#define MM_PFN_RESERVED 0x10
#define MM_PFN_DISCARDED 0x20 /* free block head already handed back to the host. */
#define MM_PFN_HVCI_EXEC 0x40
#define MM_PFN_CACHED 0x80 /* free single page sitting in a per-CPU page cache. */

#define MM_PFN_LOC_ZEROED 0u
#define MM_PFN_LOC_FREE 2u
#define MM_PFN_LOC_ACTIVE 6u
#define MM_PFN_LOC_MASK 0x07u

typedef struct _MMPFN {
  union {
    LIST_ENTRY ListEntry; /* while MM_PFN_FREE: free-list links at +0x00 and +0x08. */
    struct {
      ULONG64 WsIndex;
      ULONG64 PteAddress; /* +0x08: self-map PTE address, matching Windows _MMPFN.PteAddress. */
    };
  };
  ULONG Flags;              /* +0x10 */
  union {
    UCHAR Order; /* +0x14 */
    ULONG Span;  /* +0x14: of a page table, the block of its pages, see MmSpanBlock. */
  };
  ULONG ShareCount;         /* +0x18 */
  ULONG Pad2;               /* +0x1C */
  volatile USHORT RefCount; /* +0x20 */
  UCHAR PfnEntry1;          /* +0x22: bits 0..2 PageLocation, matching Windows _MMPFN.u3.e1. */
  UCHAR PfnEntry3;          /* +0x23 */
  ULONG Pad3;               /* +0x24 */
  ULONG64 PteFrame;         /* +0x28: containing page-table PFN, matching Windows _MMPFN.u4.PteFrame. */
} MMPFN, *PMMPFN;
MIME_STATIC_ASSERT(sizeof(MMPFN) == 0x30, "MMPFN size matches Windows 26300");
MIME_STATIC_ASSERT(offsetof(MMPFN, PteAddress) == 0x08, "MMPFN.PteAddress offset");
MIME_STATIC_ASSERT(offsetof(MMPFN, ShareCount) == 0x18, "MMPFN.ShareCount offset");
MIME_STATIC_ASSERT(offsetof(MMPFN, RefCount) == 0x20, "MMPFN.RefCount offset");
MIME_STATIC_ASSERT(offsetof(MMPFN, PfnEntry1) == 0x22, "MMPFN.PfnEntry1 offset");
MIME_STATIC_ASSERT(offsetof(MMPFN, PfnEntry3) == 0x23, "MMPFN.PfnEntry3 offset");
MIME_STATIC_ASSERT(offsetof(MMPFN, PteFrame) == 0x28, "MMPFN.PteFrame offset");

static inline UCHAR MiGetPfnLocation(const MMPFN *pfn)
{
  return (UCHAR)(pfn->PfnEntry1 & MM_PFN_LOC_MASK);
}

static inline void MiSetPfnLocation(PMMPFN pfn, UCHAR loc)
{
  pfn->PfnEntry1 = (UCHAR)((pfn->PfnEntry1 & ~MM_PFN_LOC_MASK) |
                           (loc & MM_PFN_LOC_MASK));
}

typedef enum _MI_VAD_TYPE {
    MiVadPrivate,
    MiVadMapped,
    MiVadImage,
    MiVadShared, /* kernel provided shared memory, such as the desktop heap. */
} MI_VAD_TYPE;

struct _SECTION;

/* MMVAD.Flags. */
#define MM_VAD_PLACEHOLDER 0x1 /* a reservation holding nothing, to be replaced by an allocation or a view. */
#define MM_VAD_REPLACED 0x2    /* replaced a placeholder, so it can become one again. */
#define MM_VAD_WRITE_WATCH 0x4 /* pages written since the last reset are tracked. */
#define MM_VAD_RELOCATED 0x8        /* an image view away from its base: pages are relocated on first touch. */
#define MM_VAD_RELOCATED_SHARED 0x10 /* the relocated pages are the section's, shared by views at the same base. */
#define MM_VAD_NO_CHANGE 0x20 /* a view mapped with SEC_NO_CHANGE, or of a section made with it. */
#define MM_VAD_GENUINE_SHADOW 0x40
#define MM_VAD_SHADOW_BACKING 0x80

struct _EPROCESS;
typedef struct _MMVAD {
  RTL_BALANCED_NODE VadNode;
  ULONG StartingVpn;
  ULONG EndingVpn;
  UCHAR StartingVpnHigh;
  UCHAR EndingVpnHigh;
  UCHAR CommitChargeHigh;
  UCHAR SpareNT64VadUChar;
  LONG ReferenceCount;
  ULONG_PTR PushLock;
  ULONG VadFlags;
  ULONG VadFlags1;
  PVOID EventList;
  ULONG VadFlags2;
  ULONG VadPad44;
  PVOID Subsection;
  PVOID FirstPrototypePte;
  PVOID LastContiguousPte;
  LIST_ENTRY ViewLinks;
  struct _EPROCESS *VadsProcess;
  PVOID u4;
  PVOID FileObject;
  ULONG_PTR StartVa;
  ULONG_PTR EndVa; /* exclusive. */
  ULONG Type;
  ULONG InitialProtect;
  struct _SECTION *Section;
  ULONG64 SectionOffset;
  ULONG Flags;
  LONG64 RelocDelta; /* MM_VAD_RELOCATED: distance from the preferred base. */
  BOOLEAN InVadTree;
} MMVAD, *PMMVAD;
MIME_STATIC_ASSERT(offsetof(MMVAD, VadNode) == 0x00, "MMVAD.VadNode");
MIME_STATIC_ASSERT(offsetof(MMVAD, StartingVpn) == 0x18, "MMVAD.StartingVpn");
MIME_STATIC_ASSERT(offsetof(MMVAD, EndingVpn) == 0x1c, "MMVAD.EndingVpn");
MIME_STATIC_ASSERT(offsetof(MMVAD, StartingVpnHigh) == 0x20,
                   "MMVAD.StartingVpnHigh");
MIME_STATIC_ASSERT(offsetof(MMVAD, EndingVpnHigh) == 0x21,
                   "MMVAD.EndingVpnHigh");
MIME_STATIC_ASSERT(offsetof(MMVAD, ReferenceCount) == 0x24,
                   "MMVAD.ReferenceCount");
MIME_STATIC_ASSERT(offsetof(MMVAD, VadFlags) == 0x30, "MMVAD.VadFlags");
MIME_STATIC_ASSERT(offsetof(MMVAD, VadFlags1) == 0x34, "MMVAD.VadFlags1");
MIME_STATIC_ASSERT(offsetof(MMVAD, Subsection) == 0x48, "MMVAD.Subsection");
MIME_STATIC_ASSERT(offsetof(MMVAD, VadsProcess) == 0x70, "MMVAD.VadsProcess");

typedef struct _MMVAD_SPAN {
    ULONG_PTR Start;
    ULONG_PTR End;
} MMVAD_SPAN;

#define MM_FAULT_STREAMS 32

/*
 * vads sorted by address in two parallel arrays: lookup is a binary search and free space search scans
 * a dense array of ranges. inserting moves the tail, which is cheap even for the thousands of vads a
 * browser makes.
 */
typedef struct _MMADDRESS_SPACE {
    MMVAD_SPAN *Spans;
    PMMVAD *Vads;
    ULONG VadCount;
    ULONG VadCapacity;
    PMMVAD Hint;
    FAST_MUTEX Lock;
    PEX_PUSH_LOCK CreationLock;
    ULONG64 *Root; /* physmap pointer to the l0 table. */
    ULONG64 RootPhys;
    USHORT Asid;
    SIZE_T CommittedPages;       /* private pages backed by memory, the working set. */
    SIZE_T PeakCommittedPages;
    SIZE_T CommitCharge;         /* private pages committed, backed or not. */
    SIZE_T PeakCommitCharge;
    SIZE_T PeakVirtualSize;
    SIZE_T PageFaults;
    ULONG_PTR AllocationLimit;
    /* where a search from below starts and where stacks, the peb and the tebs go, see MiRandomizeAddressSpace. zero: the bottom. */
    ULONG_PTR BottomUpBase;
    ULONG_PTR StackBase;
    ULONG_PTR LowBase; /* where a search that has to end below BottomUpBase starts. */
    ULONG_PTR TopDownStart; /* where a search from above starts, see MiRandomizeTopDown. */
    /* the reservations the peb and the tebs sit in, see MiAllocatePebOrTeb. */
    struct _MI_TEB_REGION *TebRegions;
    FAST_MUTEX TebLock;
    ULONG_PTR LastFaultEnd[MM_FAULT_STREAMS]; /* ends of recent demand zero windows, to spot sequential touching by several threads. */
    ULONG NextFaultStream;
    /* counts lock-free faults in progress. the Lock holder sets the writer bit and waits for them to leave. */
    volatile ULONG FaultGate;
    MIME_CODE_LOG *CodeLog; /* the written code pages xta64 reads, see MIME_VM_CODE_WATCH. */
    ULONG64 CodeLogPage;
    ULONG_PTR CodeLogVa;
    struct _MI_SHADOW_TABLE *ShadowTable;
    struct _MI_SHADOW_MODULE *ShadowModules;
    FAST_MUTEX ShadowLock;
    PVOID ShadowLockOwner;
    ULONG ShadowLockDepth;
    ULONG_PTR ShadowStubVa;
    ULONG_PTR ShadowThunkVa;
    ULONG ShadowThunkNext;
    ULONG ShadowThunkCap;
    volatile BOOLEAN ShadowExePending;
} MMADDRESS_SPACE, *PMMADDRESS_SPACE;

#define MI_GATE_WRITER 0x80000000u
#define MI_GATE_READER 1u

/*
 * every change to an address space's vads and tables happens under this lock, and so does every fault
 * except the plain ones MmFastFault resolves while the gate's writer bit is clear.
 */
typedef struct DECLSPEC_ALIGN(64) _MI_FAULT_GATE_SLOT {
    volatile PVOID As;
} MI_FAULT_GATE_SLOT;

extern MI_FAULT_GATE_SLOT MiFaultGateSlots[MAXIMUM_PROCESSORS];

void MiWaitFaultGate(PMMADDRESS_SPACE as);

FORCEINLINE void MiEnterFaultGateWriter(PMMADDRESS_SPACE as)
{
  __atomic_store_n(&as->FaultGate, MI_GATE_WRITER, __ATOMIC_SEQ_CST);
  ULONG self = KeGetCurrentPrcb()->Number;
  ULONG count = KeNumberProcessors;
  for (ULONG i = 0; i < count; i++) {
    if (i != self &&
        __atomic_load_n(&MiFaultGateSlots[i].As, __ATOMIC_ACQUIRE) == as) {
      MiWaitFaultGate(as);
      return;
    }
  }
}

FORCEINLINE void MiLeaveFaultGateWriter(PMMADDRESS_SPACE as)
{
    __atomic_store_n(&as->FaultGate, 0, __ATOMIC_RELEASE);
}

FORCEINLINE void MiLockAddressSpace(PMMADDRESS_SPACE as)
{
    if (as->CreationLock)
        ExfAcquirePushLockExclusive(as->CreationLock);
    ExAcquireFastMutex(&as->Lock);
    MiEnterFaultGateWriter(as);
}

FORCEINLINE void MiUnlockAddressSpace(PMMADDRESS_SPACE as)
{
    MiLeaveFaultGateWriter(as);
    ExReleaseFastMutex(&as->Lock);
    if (as->CreationLock)
        ExfReleasePushLockExclusive(as->CreationLock);
}

BOOLEAN MmFastFault(ULONG_PTR va, BOOLEAN write, BOOLEAN execute);
BOOLEAN MmFastQueryVirtual(PEPROCESS process, PVOID base, PMEMORY_BASIC_INFORMATION info);


typedef struct _MI_IMAGE_INFO {
    ULONG_PTR ImageBase; /* preferred. */
    ULONG SizeOfImage;
    ULONG EntryPoint;
    ULONG SizeOfHeaders;
    USHORT Machine;
    USHORT Subsystem;
    USHORT SubsystemMajor;
    USHORT SubsystemMinor;
    USHORT DllCharacteristics;
    USHORT Characteristics;
    USHORT OsMajor, OsMinor;
    ULONG LoaderFlags, CheckSum;
    ULONG FileSize; /* of the file the image was made of, 0 when not known. */
    ULONG64 StackReserve;
    ULONG64 StackCommit;
    BOOLEAN Relocatable;
    BOOLEAN ContainsCode;
    UCHAR BaseFieldWidth; /* the bytes the headers keep the base in, at BaseFieldRva. */
    ULONG BaseFieldRva;
} MI_IMAGE_INFO;


#define MI_SECTION_PHYSICAL 0x00000001 /* Flags: the pages belong to the creator. */
#define MI_SECTION_SHARE_SOURCE 0x00000002 /* Flags: read-only data section whose pages are the file's own. */
#define MI_SECTION_WRITABLE_WINDOW 0x00000004 /* Flags: the pages are the file's own and views write them, see IoGetFileWindowEx. */
#define MI_SECTION_WRITE_COMBINE 0x00000010 /* Flags: the pages are memory of a device, past ram. */
#define MI_SECTION_WRITE_BACK 0x00000008 /* Flags: the pages are a copy of a file that views write, see MiSectionWriteBack. */

typedef struct _MI_SEGMENT {
  PVOID ControlArea;
  ULONG TotalNumberOfPtes;
  ULONG SegmentFlags;
  ULONG64 NumberOfCommittedPages;
  ULONG64 SizeOfSegment;
  PVOID BasedAddress;
  ULONG64 SegmentLock;
  ULONG64 u1;
  PVOID ImageInformation;
} MI_SEGMENT;
MIME_STATIC_ASSERT(offsetof(MI_SEGMENT, SegmentFlags) == 0x0C,
                   "MI_SEGMENT.SegmentFlags");

typedef struct _MI_SUBSECTION {
  PVOID ControlArea;
  ULONG64 Reserved[6];
} MI_SUBSECTION;

typedef struct _MI_CONTROL_AREA {
  PVOID Segment;
  LIST_ENTRY ListHead;
  ULONG64 NumberOfSectionReferences;
  ULONG64 NumberOfPfnReferences;
  ULONG64 NumberOfMappedViews;
  ULONG64 NumberOfUserReferences;
  ULONG Flags;
  ULONG Flags2;
  ULONG64 FilePointer;
  LONG ControlAreaLock;
  ULONG ModifiedWriteCount;
  ULONG64 Reserved[6];
} MI_CONTROL_AREA;

typedef struct _SECTION {
    RTL_BALANCED_NODE SectionNode;
    ULONG64 StartingVpn;
    ULONG64 EndingVpn;
    PVOID WinControlArea;
    ULONG64 WinSizeOfSection;
    ULONG WinSectionFlags;
    ULONG WinInitialProtect;
    ULONG Flags;   /* SEC_IMAGE, SEC_COMMIT, ... */
    ULONG Protect; /* maximum protection of views. */
    ULONG64 Size;
    ULONG PageCount;
    ULONG SystemPages;
    ULONG64 *Pages;       /* physical address of every prototype page. */
    UCHAR *PageProtect;   /* image sections: protection per page, copy on write told as read-write. */
    PVOID SystemVa;       /* kernel mapping when mapped in system space. */
    PFILE_OBJECT File;
    UNICODE_STRING FileName;
    UNICODE_STRING DeviceName; /* the volume of the file, which the name of a mapped file starts with. */
    MI_IMAGE_INFO Image;
    ULONG RelocRva;
    ULONG RelocSize;
    ULONG64 SourcePa;   /* read-only file data the pages are built from: rom or host window. */
    ULONG64 SourceSize; /* file bytes at SourcePa. */
    PVOID SourceRef;    /* the window reference, see IoGetFileWindow. */
    LIST_ENTRY WindowLinks; /* links sections on a host window, see mm/winlost.c. empty when not on one. */
    volatile ULONG64 LostBegin, LostEnd; /* window pages the host took away, as guest physical addresses. */
    /*
     * images: per page, the offset of the relocation block that fixes it, flagged when the previous
     * page's block reaches into it. built with the first view away from the base.
     */
    ULONG *RelocIndex;
    ULONG RelocIndexState; /* 0 not tried, 1 built, 2 the table is one the index cannot describe. */
    ULONG_PTR RelocBase;   /* the base the relocated pages are for: BasedAddress, or where the first view away from the preferred base went. */
    ULONG64 *RelocPages;   /* relocated pages of the views at RelocBase, built on touch. */
    /*
     * images: the base views go to and a view is at its base at. the preferred one, or the one drawn for the image
     * when it was made, see MiSelectImageBase.
     */
    ULONG_PTR BasedAddress;
    BOOLEAN SystemImage; /* images: of a file the system came with, which windows signs itself. */
    BOOLEAN BaseBelow4gb; /* images: the base was drawn below 4 GiB for a 64-bit dll, see MI_IMAGE_BASE_BELOW_4GB. */
    BOOLEAN SignatureMiss;
    const void *SourceRom; /* images: the entry of that file, which names the one image all its opens share. */
    ULONG BaseRange; /* one plus the range of dll bases BaseSlot counts in, 0 when the base holds no slots. */
    ULONG BaseSlot;
    ULONG BaseSlots;
    ULONG ImageSlot;       /* file images: one plus the slot in the table of images processes share. */
    ULONG ExtensionRva;    /* a guard-cf image: the rva of the stub page the kernel maps after it, 0 when none. */
    ULONG64 *PageHash;     /* MI_SECTION_WRITE_BACK: a hash of each page as the file has it. */
    LIST_ENTRY WriteBackLinks; /* MI_SECTION_WRITE_BACK: among the sections reads and writes of their file look at. */
    ULONG FileVolume;      /* a data section of a host file: what names the file, see IoFileIdentity. */
    ULONG64 FileId;
    PSECTION_OBJECT_POINTERS Sop;
    MI_SEGMENT Segment;
    MI_CONTROL_AREA ControlArea;
    MI_SUBSECTION Subsection;
    /*
     * a section of the file's own pages, once views write a copy of the file: its views show the pages of the copy,
     * as every section of a file shows the same pages on windows. referenced.
     */
    struct _SECTION *volatile Redirect;
    struct _SECTION *ShadowBacking;
    struct _MI_SHADOW_META *ShadowMeta;
} SECTION, *PSECTION;
MIME_STATIC_ASSERT(offsetof(SECTION, WinControlArea) == 0x28,
                   "SECTION.WinControlArea");
MIME_STATIC_ASSERT(offsetof(SECTION, WinSizeOfSection) == 0x30,
                   "SECTION.WinSizeOfSection");

/* mm/winlost.c: the sections that show a file's own pages show those of the copy from now on. */
void MmWindowRedirect(ULONG volume, ULONG64 file_id, PSECTION copy);

/* writes the pages of the range that views changed to the file of a MI_SECTION_WRITE_BACK section. */
void MiSectionWriteBack(PSECTION s, ULONG64 offset, ULONG64 length);
/*
 * a file that views write a copy of stays one with its handles: before a read or a write of the file its views'
 * changes in the range reach the file, and after a write the views see what was written.
 */
extern volatile LONG MmWriteBackSections;
void MmSyncMappedFile(ULONG volume, ULONG64 file_id, ULONG64 offset, ULONG64 length);
void MmMappedFileWritten(ULONG volume, ULONG64 file_id, ULONG64 offset, const void *data, ULONG64 length);
/* io/mimefs.c: what names a host file whatever handle opened it, false for a file that is not one. */
BOOLEAN IoFileIdentity(PFILE_OBJECT file, PULONG volume, PULONG64 file_id);

ULONG64 MiSectionPage(PSECTION s, ULONG index);
/* what the first touch of a view page maps. shared says the page belongs to the section. */
BOOLEAN MiSectionFaultPage(PMMVAD vad, ULONG_PTR page, ULONG protect, ULONG64 *pa, BOOLEAN *shared);
/* the page a view would map without building or copying anything, or 0. */
ULONG64 MiSectionReadyPage(PMMVAD vad, ULONG64 index, ULONG protect);
ULONG64 MiSectionSwPte(ULONG protect);

/* winlost.c: file window pages the host took away. */
#define MmWindowPageLost(s, pa) ((pa) >= __atomic_load_n(&(s)->LostBegin, __ATOMIC_ACQUIRE) && (pa) < __atomic_load_n(&(s)->LostEnd, __ATOMIC_ACQUIRE))
void MmWindowSectionAttach(PSECTION s);
void MmWindowSectionDetach(PSECTION s);
void MmWindowLostInitialize(void);
void MmTrimInitialize(void);
void MmTrimInterrupt(void); /* the host asked for memory back or no longer does, see mm/trim.c. */
void MmWindowLostInterrupt(void);
void MmWindowLostFault(void);
void FsCacheWindowLost(ULONG64 ipa, ULONG64 end);
ULONG64 MiSectionPteAttrs(PSECTION s, ULONG protect, ULONG64 pa, BOOLEAN shared);

void MmInitialize(MimeBootInfo *boot);
void MmInitializePhase1(void);
ULONG64 MmAllocatePage(void);           /* zeroed. returns the physical address, 0 on failure. */
ULONG64 MmAllocatePageNoZero(void);
void MmFreePage(ULONG64 pa);
void MmReferencePage(ULONG64 pa);
void MmDereferencePage(ULONG64 pa);
void MmFreePages(const ULONG64 *pages, ULONG count);
void MmFreePagesQuiet(const ULONG64 *pages, ULONG count);
void MmFreeZeroedPagesQuiet(const ULONG64 *pages, ULONG count);
#define MM_BATCH_PAGES 128
ULONG MmAllocateZeroedPages(ULONG count, ULONG64 *pages, BOOLEAN write);
ULONG64 MmTryAllocateLargePage(BOOLEAN write);
ULONG64 MmSpanBlock(const ULONG64 *table, BOOLEAN *fresh);
ULONG64 MmReserveSpan(const ULONG64 *table);
void MmRefuseSpan(const ULONG64 *table);
void MmAdoptSpan(const ULONG64 *table, ULONG64 block);
ULONG MmKeepSpanPages(const ULONG64 *table, ULONG64 *pages, ULONG count);
BOOLEAN MmTakeSpanPage(ULONG64 block, ULONG at, ULONG64 *page);
BOOLEAN MmSpanTaken(ULONG64 block); /* whether no page of it is left. */
void MmReleaseSpan(const ULONG64 *table);
void MmReleaseSpans(BOOLEAN quiet); /* all of them, or those nobody took a page of for a while. */
void MmInitializeSpans(void);
ULONG64 MmAllocateContiguous(SIZE_T pages); /* zeroed run. */
ULONG64 MmAllocateContiguousNoZero(SIZE_T pages);
void MmFreeContiguous(ULONG64 pa, SIZE_T pages);
PVOID MiAllocateContiguousMemory(SIZE_T size, PHYSICAL_ADDRESS lowest,
                                 PHYSICAL_ADDRESS highest,
                                 PHYSICAL_ADDRESS boundary,
                                 MEMORY_CACHING_TYPE cache, BOOLEAN executable);
PMMPFN MiGetPfn(ULONG64 pa);
SIZE_T MmGetFreePages(void);
/* free pages a program could have now, counting only what the host would back of the memory it holds nothing for. */
SIZE_T MmGetAvailablePages(void);
void MiAddResident(LONG64 pages); /* private pages of processes that memory backs, for the commit figures. */
SIZE_T MmGetUnbackablePages(void);
ULONG64 MmGetAllocationFailures(void);
void MmReturnCredit(void);
void MmDiscardIdle(void); /* idle loop, interrupts disabled: hands freed memory back to the host. */
BOOLEAN MmDiscardIdleDue(void); /* whether MmDiscardIdle has work, asked without the kernel lock. */
void MmReleaseFreeMemory(ULONG share);
void MmKeepWholeBlocks(BOOLEAN make);
SIZE_T MmFreedSinceSweep(void);    /* pages freed since every free page was last handed back. */
ULONG64 MmGetReleasedBytes(void);  /* the total of what the host dropped since boot. */
SIZE_T MmGetTotalPages(void);
/*
 * the page microsoft's hypervisor shares with user mode, HYPERVISOR_SHARED_USER_DATA in ntdll: the performance
 * counter is the high half of the tsc times the multiplier, plus the bias. windows maps it read only among the
 * pages after KUSER_SHARED_DATA, at an address it draws at boot; here it stays where the reference machine had it.
 */
typedef struct MIME_HYPERVISOR_SHARED_PAGE {
    volatile ULONG TimeUpdateLock;
    ULONG Reserved;
    volatile ULONGLONG QpcMultiplier;
    volatile ULONGLONG QpcBias;
} MIME_HYPERVISOR_SHARED_PAGE;
#define MIME_HYPERVISOR_SHARED_PAGE_VA 0x7FFEE000ull
/* SHARED_GLOBAL_FLAGS_QPC_BYPASS_*: the counter is read in user mode, through the hypervisor's page, with rdtscp. */
#define MIME_QPC_BYPASS_ENABLED 0x01
#define MIME_QPC_BYPASS_USE_HV_PAGE 0x02
#define MIME_QPC_BYPASS_USE_RDTSCP 0x80
void MiSetHypervisorSharedPage(ULONG64 pa); /* the page every new address space maps read only. */
ULONG_PTR MmHypervisorSharedPageVa(void);   /* where user mode sees it, 0 when the kernel made none. */

ULONG64 *MiWalk(ULONG64 *root, ULONG_PTR va, BOOLEAN create, int level);
ULONG64 *MiFindPte(ULONG64 *root, ULONG_PTR va); /* only to be read. */
ULONG64 MiLargePageTable(ULONG64 *entry, ULONG64 e, BOOLEAN split);
void MiMakeLargePage(ULONG64 *root, ULONG_PTR va, ULONG64 pa, ULONG64 attrs);
BOOLEAN MiMapPage(ULONG64 *root, ULONG_PTR va, ULONG64 pa, ULONG64 attrs);
BOOLEAN MiMapPageView(ULONG64 *root, ULONG_PTR va, ULONG64 pa, ULONG64 attrs);
ULONG64 MiUnmapPage(ULONG64 *root, ULONG_PTR va, USHORT asid);
ULONG64 MiReadPte(ULONG64 *root, ULONG_PTR va);
BOOLEAN MiTranslateLargePte(ULONG64 *root, ULONG_PTR va, ULONG64 *pa_out,
                            ULONG64 *pte_out);
NTSTATUS MiCheckSecuredProtect(PEPROCESS process, PMMADDRESS_SPACE as,
                               ULONG_PTR start, ULONG_PTR end,
                               ULONG new_protect);
NTSTATUS MiCheckSecuredDelete(PEPROCESS process, ULONG_PTR start,
                              ULONG_PTR end);
void MiPurgeSecuredRanges(PEPROCESS process);
void MiWritePte(ULONG64 *root, ULONG_PTR va, ULONG64 pte, USHORT asid);
void MiFlushTlbPage(ULONG_PTR va, USHORT asid, BOOLEAN global);
void MiFlushTlbRange(ULONG_PTR va, SIZE_T pages, USHORT asid);
void MiRewritePtes(ULONG64 *pte, ULONG_PTR va, SIZE_T count, const ULONG64 *values, USHORT asid);
void MiClearPtes(ULONG64 *pte, ULONG_PTR va, SIZE_T count, USHORT asid, ULONG64 *old);
void MiUpgradePte(ULONG64 *root, ULONG_PTR va, ULONG64 value, USHORT asid);
void MiInvalidateLocalPage(ULONG_PTR va);
void MiFlushTlbAddressSpace(PMMADDRESS_SPACE as);
void MiFlushTlbAddressSpaceRange(PMMADDRESS_SPACE as, ULONG_PTR va,
                                 SIZE_T pages);
void MiFlushTlbLocalAddressSpaceRange(PMMADDRESS_SPACE as, ULONG_PTR va,
                                      SIZE_T pages);
void MiFlushTlbKernelRange(ULONG_PTR va, SIZE_T pages, BOOLEAN global);
BOOLEAN MiPteNeedsShootdown(ULONG64 old, ULONG64 nv);
void MiFlushTlbAsid(USHORT asid);
void MiFlushTlbAll(void);
ULONG64 MiProtectToPte(ULONG protect, BOOLEAN user);
ULONG MiPteToProtect(ULONG64 pte);
ULONG64 *MiKernelRoot(void);
#ifdef __x86_64__
extern ULONG64 MmPteBase;
BOOLEAN MiUnmapPhysmapPageNoFlush(ULONG64 pa);
void MiUnmapPhysmapPage(ULONG64 pa);
void MiUnmapPhysmapRange(ULONG64 pa, ULONG64 size);
void MiUnmapAllBackingImagesFromPhysmap(void);
void MiEnableBackingImagePhysmapUnmap(void);
#endif
void KiCacheFirmwareDirectory(void);
ULONG KiFirmwareAcpiCount(void);
const UCHAR *KiFirmwareAcpi(ULONG index, PULONG signature, PULONG size);
ULONG64 KiFirmwareAcpiPhys(ULONG index);
const UCHAR *KiFirmwareSmbios(PULONG length_out);
ULONG64 MiCreateSystemRoot(void);
void MiInitializeProcessRoot(ULONG64 *root);
ULONG64 MiDirectoryTableBase(PMMADDRESS_SPACE as);
void MiRecordLeafPfn(ULONG64 pa, ULONG_PTR va, ULONG64 *pte);
void MiResetPfnMapping(PMMPFN pfn, ULONG64 pa);
void MiForgetLeafPfn(ULONG64 old, ULONG_PTR va);
ULONG64 MiPteEntryVa(ULONG_PTR va);

PVOID MmAllocateSystemVa(SIZE_T pages);
void MmFreeSystemVa(PVOID va, SIZE_T pages);
PVOID MiAllocateSystemPages(SIZE_T pages, ULONG64 attrs, BOOLEAN zero);
void MiFreeSystemPages(PVOID va, SIZE_T pages);
PVOID MmMapPagesInSystem(const ULONG64 *pages, SIZE_T count, ULONG64 attrs);
/* pages of their own outside the pools, as MmAllocateIndependentPages gives them; the node is not looked at. */
PVOID MmAllocateIndependentPages(SIZE_T bytes, ULONG node);
void MmFreeIndependentPages(PVOID va, SIZE_T bytes);
NTSTATUS NTAPI MmSetBankedSection(HANDLE process, PVOID address, ULONG bank_length, BOOLEAN read_write,
                                  PVOID bank_routine, PVOID context);
PVOID NTAPI MmMapIoSpaceEx(ULONG64 address, SIZE_T size, ULONG protect);
PVOID NTAPI MmAllocateMappingAddress(SIZE_T bytes, ULONG tag);
/*
 * the room of a kernel stack is reserved at once and mapped from the top as it is used: size bytes now, the rest as nested
 * user mode callbacks need it. limit is the lowest mapped address, top the stack's top.
 */
PVOID MmAllocateKernelStack(SIZE_T size, SIZE_T reserve, PVOID *limit, PVOID *top);
BOOLEAN MmGrowKernelStack(PKTHREAD thread, SIZE_T bytes);
void MmFreeKernelStack(PVOID allocation, PVOID limit, SIZE_T reserve);
BOOLEAN MmHasCachedKernelStacks(void);
void MmTrimKernelStackCache(void);
BOOLEAN MmHasCachedBigPool(void);
void MmTrimBigPoolCache(void);

void ExInitializePool(void);
SIZE_T ExQueryPoolUsage(void);
ULONG ExQueryPoolTags(PVOID out, ULONG room);
ULONG ExQueryBigPool(PVOID out, ULONG room, BOOLEAN include_va);
ULONG ExQueryResourceCount(void);

BOOLEAN MiIsCodeAddress(ULONG_PTR address);
void MiDescribeCodeAddress(ULONG_PTR address, char *out, SIZE_T size);

NTSTATUS MmCreateAddressSpace(PMMADDRESS_SPACE as);
NTSTATUS MiMapSharedPages(PMMADDRESS_SPACE as);
void MmDeleteAddressSpace(PMMADDRESS_SPACE as);
void MmFreeAddressSpaceRoot(PMMADDRESS_SPACE as);
PMMVAD MiFindVad(PMMADDRESS_SPACE as, ULONG_PTR va);
NTSTATUS MiInsertVad(PMMADDRESS_SPACE as, PMMVAD vad);
NTSTATUS MiFindFreeRange(PMMADDRESS_SPACE as, SIZE_T size, ULONG_PTR alignment, BOOLEAN top_down,
                         ULONG_PTR *out);
NTSTATUS MiFindFreeRangeEx(PMMADDRESS_SPACE as, SIZE_T size, ULONG_PTR alignment, ULONG_PTR lowest,
                           ULONG_PTR highest, BOOLEAN top_down, ULONG_PTR *out);
BOOLEAN MiRangeIsFree(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end);
void MiRemoveVad(PMMADDRESS_SPACE as, PMMVAD vad);
PVOID MiMapMdlInUserSpace(PMDL mdl, const ULONG64 *pfns, SIZE_T pages,
                          MEMORY_CACHING_TYPE cache, PVOID address,
                          ULONG priority);
void MiUnmapMdlInUserSpace(PVOID base, SIZE_T pages);
/* what an allocation's or view's extended parameters ask for. */
typedef struct _MI_EXTENDED {
    ULONG_PTR Lowest;
    ULONG_PTR Highest;
    ULONG_PTR Alignment;
    ULONG Node; /* the preferred node plus one, or 0. */
    ULONG Present; /* one bit per parameter type given. */
    ULONG64 Attributes;
    HANDLE Partition;
    HANDLE PhysicalHandle;
    USHORT Machine;
    BOOLEAN OnDemand; /* a program's view of data: its pages come in as they are touched, as on windows. */
    BOOLEAN AsSection; /* a program's view of an image it wants at the image's base: moved, it still shows the image there. */
    BOOLEAN NoNotify; /* initial process mappings notify in user_thread_startup instead. */
} MI_EXTENDED;

BOOLEAN MiProtectionIsValid(ULONG protect);
BOOLEAN MiProtectionCompatible(ULONG granted, ULONG wanted);
NTSTATUS MiCaptureExtendedParameters(const MEM_EXTENDED_PARAMETER *parameters, ULONG count, ULONG allowed,
                                     BOOLEAN user, MI_EXTENDED *out);
NTSTATUS MiAllocateVirtualEx(PEPROCESS process, PVOID *base, SIZE_T *size, ULONG type, ULONG protect,
                             ULONG_PTR zero_bits, const MI_EXTENDED *extended);
ULONG MmQueryVmCounters(PEPROCESS process, PVOID out, ULONG length);
SIZE_T MmGetCommittedPages(void);
SIZE_T MmGetPeakCommittedPages(void);
SIZE_T MmGetCommitLimitPages(void);
NTSTATUS MiAllocateVirtual(PEPROCESS process, PVOID *base, SIZE_T *size, ULONG type, ULONG protect);
void MiRandomizeAddressSpace(PMMADDRESS_SPACE as);
void MiRandomizeTopDown(PMMADDRESS_SPACE as);
ULONG64 MiRandom(void);
NTSTATUS MiAllocateThreadMemory(PEPROCESS process, PVOID *base, SIZE_T *size, ULONG type, ULONG protect);
NTSTATUS MiAllocatePebOrTeb(PEPROCESS process, SIZE_T size, BOOLEAN peb, PVOID *out);
BOOLEAN MiFreeTeb(PEPROCESS process, PVOID teb, SIZE_T size);
NTSTATUS MiFreeVirtual(PEPROCESS process, PVOID *base, SIZE_T *size, ULONG type);
NTSTATUS MiProtectVirtual(PEPROCESS process, PVOID *base, SIZE_T *size, ULONG protect, PULONG old);
NTSTATUS MmPatchUserCode(PVOID address, UCHAR value);
void KiCaptureDebugStatus(PKTHREAD thread);
struct _KTRAP_FRAME;
void KiRestoreHeldBreakpoint(PKTHREAD thread, struct _KTRAP_FRAME *frame);
BOOLEAN KiServiceSingleStep(PKTHREAD thread, PKTRAP_FRAME frame, PEXCEPTION_RECORD record);
NTSTATUS MiQueryVirtual(PEPROCESS process, PVOID base, PMEMORY_BASIC_INFORMATION info);
BOOLEAN MmAccessFault(ULONG_PTR va, BOOLEAN write, BOOLEAN execute, KPROCESSOR_MODE mode);
NTSTATUS MiCreateImageSection(PFILE_OBJECT file, PSECTION *out);
/* a dll whose base is drawn below 4 GiB like a 32-bit one, which windows gives the known dlls named with a leading _. */
#define MI_IMAGE_BASE_BELOW_4GB 0x1
NTSTATUS MiCreateImageSectionEx(PFILE_OBJECT file, ULONG flags, PSECTION *out);
NTSTATUS MiCreateDataSection(PFILE_OBJECT file, ULONG64 size, ULONG protect, ULONG flags, PSECTION *out);
NTSTATUS MiMapViewOfSection(PSECTION section, PEPROCESS process, PVOID *base, ULONG64 offset, SIZE_T *view_size,
                            ULONG protect, ULONG allocation_type);
NTSTATUS MiMapViewOfSectionEx(PSECTION section, PEPROCESS process, PVOID *base, ULONG64 offset, SIZE_T *view_size,
                              ULONG protect, ULONG allocation_type, ULONG_PTR zero_bits, const MI_EXTENDED *ext);
NTSTATUS MiUnmapViewOfSection(PEPROCESS process, PVOID base);
NTSTATUS MiUnmapViewOfSectionEx(PEPROCESS process, PVOID base, ULONG flags);
SIZE_T MiReleasePages(PMMADDRESS_SPACE as, ULONG_PTR start, ULONG_PTR end);
void MiSwapVad(PMMADDRESS_SPACE as, PMMVAD old, PMMVAD fresh);
void MiSyncVadFields(PEPROCESS process, PMMVAD vad);
void NTAPI RtlAvlInsertNodeEx(PRTL_AVL_TREE tree, PRTL_BALANCED_NODE parent,
                              BOOLEAN right, PRTL_BALANCED_NODE node);
void NTAPI RtlAvlRemoveNode(PRTL_AVL_TREE tree, PRTL_BALANCED_NODE node);
NTSTATUS MiZeroBitsHighest(ULONG_PTR zero_bits, ULONG_PTR *highest);
NTSTATUS MiParseImageHeaders(const void *headers, SIZE_T length, MI_IMAGE_INFO *info);
ULONG MiImageRawSize(const IMAGE_NT_HEADERS64 *nt, const IMAGE_SECTION_HEADER *sec);
BOOLEAN MiImageIsPortableIl(PSECTION s);
/* the record of a loaded kernel image, in windows' layout, which drivers read through DriverSection. */
typedef struct _KLDR_DATA_TABLE_ENTRY {
    LIST_ENTRY InLoadOrderLinks;
    PVOID ExceptionTable;
    ULONG ExceptionTableSize;
    PVOID GpValue;
    PVOID NonPagedDebugInfo;
    PVOID DllBase;
    PVOID EntryPoint;
    ULONG SizeOfImage;
    UNICODE_STRING FullDllName;
    UNICODE_STRING BaseDllName;
    ULONG Flags;
    USHORT LoadCount;
    USHORT SignatureInfo;
    PVOID SectionPointer;
    ULONG CheckSum;
    ULONG CoverageSectionSize;
    PVOID CoverageSection;
    PVOID LoadedImports;
    PVOID Spare;
    ULONG SizeOfImageNotRounded;
    ULONG TimeDateStamp;
} KLDR_DATA_TABLE_ENTRY, *PKLDR_DATA_TABLE_ENTRY;
MIME_FIELD_AT(KLDR_DATA_TABLE_ENTRY, DllBase, 0x30);
MIME_FIELD_AT(KLDR_DATA_TABLE_ENTRY, FullDllName, 0x48);
MIME_FIELD_AT(KLDR_DATA_TABLE_ENTRY, Flags, 0x68);
MIME_FIELD_AT(KLDR_DATA_TABLE_ENTRY, SectionPointer, 0x70);
MIME_FIELD_AT(KLDR_DATA_TABLE_ENTRY, TimeDateStamp, 0x9C);
MIME_STATIC_ASSERT(sizeof(KLDR_DATA_TABLE_ENTRY) == 0xA0, "KLDR_DATA_TABLE_ENTRY");

extern LIST_ENTRY PsLoadedModuleList;
PLIST_ENTRY MiLoadedModuleList(void);
PERESOURCE MiLoadedModuleResource(void);
void MiAdoptLoadedModuleList(PLIST_ENTRY list_head, PERESOURCE resource);
void MiInitializeLoadedModules(void);
PKLDR_DATA_TABLE_ENTRY MiKernelModule(void);
PKLDR_DATA_TABLE_ENTRY MiBackingKernelModule(void);
PKLDR_DATA_TABLE_ENTRY MiLookupModule(ULONG_PTR address);
NTSTATUS MmLoadSystemImage(PCUNICODE_STRING path, PKLDR_DATA_TABLE_ENTRY *out);
NTSTATUS MmLoadExportDriver(const char *name);
void MiBindKernelImports(void);
PKLDR_DATA_TABLE_ENTRY MiFindLoadedImage(const char *name);
void ExpInitializeLibraries(void);
void ExpCompleteLibraries(void);
void MiFreeKernelInitialization(void);
void MiInitializePartitions(void);
void MiInitializeDumpWindows(void);
UCHAR SeGetFileSigningLevel(PFILE_OBJECT file);
BOOLEAN SeGetFileSignatureInfo(PFILE_OBJECT file, PUCHAR level_out,
                               PUCHAR type_out, PBOOLEAN section_miss);
void SepVerifyKernelSignature(void);
const ULONG64 *SeGetCiCallbacks(PULONG size_out);
void KiInitializePatchGuard(void);
#define DOE_UNLOAD_PENDING 0x00000001u
#define DOE_DELETE_PENDING 0x00000002u
#define DOE_REMOVE_PENDING 0x00000004u
#define DRVO_UNLOAD_INVOKED 0x00000001u
#define DRVO_BUILTIN_DRIVER 0x00000004u
#define DRVO_BASE_FILESYSTEM_DRIVER_ 0x00000080u

NTSTATUS IopCreateDriverObject(PCUNICODE_STRING name, PCUNICODE_STRING registry, PCUNICODE_STRING service,
                               PKLDR_DATA_TABLE_ENTRY module, PDRIVER_OBJECT *out);
void IopDeleteDriverObject(PVOID object);
BOOLEAN IopCheckUnloadDriver(PDRIVER_OBJECT driver);
void IopCompleteDriverUnload(PDRIVER_OBJECT driver);
BOOLEAN KiDispatchKernelTrap(struct _KTRAP_FRAME *frame);
#ifdef __x86_64__
BOOLEAN KiDispatchKernelDebugTrap(struct _KTRAP_FRAME *frame,
                                  const ULONG64 dr[6]);
void KiLogLastSehFault(void);
BOOLEAN MmIsAddressMappedNoFault(PVOID va);
BOOLEAN KiVirtualUnwindBounded(ULONG type, ULONG64 base, ULONG64 pc,
                               PVOID function, PCONTEXT context,
                               PVOID *handler_data, PULONG64 establisher_frame,
                               ULONG64 low, ULONG64 high);
#endif
NTSTATUS NTAPI IopInvalidDeviceRequest(PDEVICE_OBJECT device, PIRP irp);
PDRIVER_DISPATCH MiKernelInvalidDeviceRequest(void);
ULONG_PTR MiKernelDriverEntryReturn(void);
ULONG_PTR MiKernelCallbackReturn(void);
PVOID MiKernelGenuineExport(PCSTR name);
ULONG MiKernelGenuineKdbgRva(void);
BOOLEAN MiKernelGenuineKdbgFieldRva(ULONG offset, ULONG *rva_out);
ULONG MiKernelGenuineKdbgListHeadRva(void);
PVOID MiGenuineShadowSsdt(void);
ULONG64 MiGetPhysicalAddressRaw(PVOID va);
#ifdef __x86_64__
NTSTATUS KiCallDriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry,
                           PDRIVER_INITIALIZE init, ULONG_PTR genuine_ret);
void KiDriverEntryReturn(void);
ULONG_PTR KiCallForeign4(PVOID target, ULONG_PTR genuine_ret, ULONG_PTR a1,
                         ULONG_PTR a2, ULONG_PTR a3, ULONG_PTR a4);
ULONG_PTR KiCallForeign5(PVOID target, ULONG_PTR genuine_ret, ULONG_PTR a1,
                         ULONG_PTR a2, ULONG_PTR a3, ULONG_PTR a4,
                         ULONG_PTR a5);
void KiForeignCallbackReturn(void);
ULONG_PTR KiRunForeignCallback(PVOID target, ULONG_PTR genuine_ret,
                               ULONG_PTR a1, ULONG_PTR a2, ULONG_PTR a3,
                               ULONG_PTR a4);
ULONG_PTR KiRunForeignCallback5(PVOID target, ULONG_PTR genuine_ret,
                                ULONG_PTR a1, ULONG_PTR a2, ULONG_PTR a3,
                                ULONG_PTR a4, ULONG_PTR a5);
void KiInstallGenuineTraps(PVOID *gates, ULONG64 lstar, ULONG64 cstar,
                           ULONG64 kvas_start, ULONG64 kvas_size,
                           BOOLEAN trapped);
void KiLoadIdt(BOOLEAN genuine);
BOOLEAN KiShowGenuineIdt(BOOLEAN show);
PVOID MiDirectCallTarget(PVOID target);

static inline BOOLEAN KiUseForeignCallbackTrampoline(PVOID target,
                                                     BOOLEAN all_external)
{
  ULONG_PTR pc = (ULONG_PTR)target;
  if (!pc)
    return FALSE;
  if (KiIsForeignCode(pc))
    return TRUE;
  if (!all_external)
    return FALSE;
  if (HalBootInfo && HalBootInfo->kernel_virt && HalBootInfo->kernel_size &&
      pc >= HalBootInfo->kernel_virt &&
      pc < HalBootInfo->kernel_virt + HalBootInfo->kernel_size) {
    return FALSE;
  }
  return TRUE;
}

static inline ULONG_PTR KiInvokeCallback4(PVOID target, BOOLEAN all_external,
                                          ULONG_PTR a1, ULONG_PTR a2,
                                          ULONG_PTR a3, ULONG_PTR a4)
{
  if (KiUseForeignCallbackTrampoline(target, all_external))
    return KiRunForeignCallback(target, MiKernelCallbackReturn(), a1, a2, a3,
                                a4);
  return ((ULONG_PTR(NTAPI *)(ULONG_PTR, ULONG_PTR, ULONG_PTR,
                              ULONG_PTR))MiDirectCallTarget(target))(a1, a2,
                                                                     a3, a4);
}

static inline ULONG_PTR KiInvokeCallback5(PVOID target, BOOLEAN all_external,
                                          ULONG_PTR a1, ULONG_PTR a2,
                                          ULONG_PTR a3, ULONG_PTR a4,
                                          ULONG_PTR a5)
{
  if (KiUseForeignCallbackTrampoline(target, all_external)) {
    return KiRunForeignCallback5(target, MiKernelCallbackReturn(), a1, a2, a3,
                                 a4, a5);
  }
  return ((ULONG_PTR(NTAPI *)(ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR,
                              ULONG_PTR))MiDirectCallTarget(target))(a1, a2, a3,
                                                                     a4, a5);
}
#else
static inline ULONG_PTR KiInvokeCallback4(PVOID target, BOOLEAN all_external,
                                          ULONG_PTR a1, ULONG_PTR a2,
                                          ULONG_PTR a3, ULONG_PTR a4)
{
  (void)all_external;
  return ((ULONG_PTR(NTAPI *)(ULONG_PTR, ULONG_PTR, ULONG_PTR,
                              ULONG_PTR))target)(a1, a2, a3, a4);
}

static inline ULONG_PTR KiInvokeCallback5(PVOID target, BOOLEAN all_external,
                                          ULONG_PTR a1, ULONG_PTR a2,
                                          ULONG_PTR a3, ULONG_PTR a4,
                                          ULONG_PTR a5)
{
  (void)all_external;
  return ((ULONG_PTR(NTAPI *)(ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR,
                              ULONG_PTR))target)(a1, a2, a3, a4, a5);
}
#endif

void MmUnloadSystemImage(PKLDR_DATA_TABLE_ENTRY module);
typedef void (*MI_SYSTEM_IMAGE_CALLBACK)(PVOID context, ULONG index, PKLDR_DATA_TABLE_ENTRY module);
ULONG MiEnumerateSystemImages(MI_SYSTEM_IMAGE_CALLBACK callback, PVOID context);
/* the images of microsoft's files that the list of loaded modules names, see mm/sysimage.c. */
void MiInitializeSystemImages(void);
void MiSyncSystemImages(void);
void MiSyncSystemGlobals(void);
PVOID *NTAPI MiGetWin32kLeaveCritCallback(PVOID base_api_set_table);
void MiInstallKernelTraps(void);
PVOID MiBindPatchGuardDpcRoutine(ULONG index, PVOID backing_routine);
PVOID MiBindKernelDpcRoutine(ULONG slot, PVOID backing_routine);
PVOID MiFindGenuineKernelExport(const char *name);
PVOID MiResolveGenuineExport(PKLDR_DATA_TABLE_ENTRY backing_mod,
                             const char *name, PVOID backing_target);
PVOID MiGenuineKernelThreadStart(PVOID routine, BOOLEAN idle);
ULONG64 MiCanonicalizeKernelFrame(ULONG64 rip);
BOOLEAN MiBackingCanonicalTable(ULONG64 out[7]);
void PspNormalizeKernelThreadStarts(void);
typedef void(NTAPI *MI_INVOKE_CALLBACK4)(
  PVOID arg1, PVOID arg2, PVOID arg3, PVOID arg4, PVOID target);
PVOID MiAllocateSystemImageCallback(PCWSTR image_name, PVOID target,
                                    PCSTR name);
MI_INVOKE_CALLBACK4 MiAllocateSystemImageInvoke4(PCWSTR image_name);
void MiBindDriverObject(PDRIVER_OBJECT driver);
BOOLEAN MiIsSystemImageRecord(PKLDR_DATA_TABLE_ENTRY module);
BOOLEAN MiIsBackingModule(PKLDR_DATA_TABLE_ENTRY module);
BOOLEAN MiEnsureSystemImage(PCUNICODE_STRING base_name, PULONG flags_out,
                            PUSHORT load_count_out);
PKLDR_DATA_TABLE_ENTRY MiEnsureKernelImage(PULONG flags_out,
                                           PUSHORT load_count_out);
PKLDR_DATA_TABLE_ENTRY MiShadowForBackingModule(PKLDR_DATA_TABLE_ENTRY backing);
PVOID MiSysImageTranslateAddress(PVOID addr);
void MiRegisterBackingImage(PKLDR_DATA_TABLE_ENTRY backing);
BOOLEAN MiIsBackingImagePhysical(ULONG64 pa);
BOOLEAN MiIsHiddenPhysical(ULONG64 pa);
BOOLEAN MiIsHiddenPhysicalRange(ULONG64 pa, SIZE_T size);
void MiPiDDBCacheInit(PERESOURCE lock, PLIST_ENTRY list, PVOID avl_table,
                      PVOID cmp_fn, PVOID alloc_fn, PVOID free_fn);
void MiPiDDBCacheInsert(PCUNICODE_STRING driver_name, ULONG timestamp,
                        NTSTATUS status);
void NTAPI RtlInitializeGenericTableAvl(PRTL_AVL_TABLE table,
                                        PRTL_AVL_COMPARE_ROUTINE compare,
                                        PRTL_AVL_ALLOCATE_ROUTINE allocate,
                                        PRTL_AVL_FREE_ROUTINE free_routine,
                                        PVOID context);
PVOID NTAPI RtlInsertElementGenericTableAvl(PRTL_AVL_TABLE table, PVOID buffer,
                                            ULONG size, PBOOLEAN new_element);
void ExAdoptPoolTables(PVOID *big_table_slot, SIZE_T *big_size_slot,
                       PVOID *track_table_slot);
PVOID ExGetWinPoolTrackTable(void);
PVOID ExGetWinBigPoolTable(SIZE_T *size_out);
void KdSetGenuineMmGlobals(const ULONG rvas[7]);
void KdQueryMmGlobals(ULONG *paging_files, ULONG_PTR *lowest_page,
                      ULONG_PTR *highest_page, ULONG_PTR *num_pages,
                      SIZE_T *max_np, ULONG64 *np_start, SIZE_T *peak_commit);
BOOLEAN MiSystemImageFault(ULONG_PTR va);
BOOLEAN MiSelfMapFault(ULONG_PTR va);
void MiMarkKernelTables(void);
void MiRegisterSystemImageCalls(const MIME_SYSIMAGE_CALL *calls, ULONG count);
void MiRegisterWin32kState(const WIN32_CALLOUTS *callouts);
ULONG_PTR MiSystemImageCallTarget(ULONG_PTR pc);
ULONG_PTR MiResolveUnbackedSystemImageCall(ULONG_PTR pc, ULONG_PTR caller);
NTSTATUS MiCreateSourceImageSection(PFILE_OBJECT file, ULONG64 pa, ULONG64 size,
                                    PVOID ref, ULONG flags, PSECTION *out);
NTSTATUS MiTryCreateShadowImageSection(PFILE_OBJECT file,
                                       const MimeRomEntry *rom, ULONG flags,
                                       PSECTION *out);
void MiFreeShadowMeta(struct _MI_SHADOW_META *meta);
void MiHideVadFromAvl(PMMADDRESS_SPACE as, PMMVAD vad);
BOOLEAN KiFastUserShadowFault(PKTRAP_FRAME frame);
BOOLEAN MiUserShadowFault(PKTRAP_FRAME frame);
void MiUserShadowUnmap(PEPROCESS process, ULONG_PTR genuine_base);
void MiUserShadowDestroyAddressSpace(PMMADDRESS_SPACE as);
NTSTATUS MiUserShadowPrepareExe(PEPROCESS process);
BOOLEAN MiUserShadowExePending(PEPROCESS process);
BOOLEAN MiUserShadowIsBackingVa(PEPROCESS process, ULONG_PTR va);
ULONG_PTR MiUserShadowBackingToGenuine(PEPROCESS process, ULONG_PTR va);
ULONG_PTR MiUserShadowGenuineToBacking(PEPROCESS process, ULONG_PTR va);
ULONG_PTR MiUserShadowBindBackingTarget(PEPROCESS process, ULONG_PTR va);
BOOLEAN MiUserShadowInstrumentR10Fast(PEPROCESS process, ULONG64 rip,
                                      ULONG64 *r10_out);
void MiUserShadowSanitizeContext64(PEPROCESS process, PCONTEXT ctx);
void MiUserShadowSanitizeThreadContext64(PETHREAD thread, PCONTEXT ctx);
ULONG_PTR MiUserShadowSanitizeRip64(PEPROCESS process, ULONG_PTR rip);
ULONG_PTR MiUserShadowRestoreRip64(PETHREAD thread, ULONG_PTR current_rip,
                                   ULONG_PTR requested_rip);
void MiUserShadowSanitizeContext32(PEPROCESS process, PETHREAD thread,
                                   PVOID wow64_ctx);
ULONG MiUserShadowRestoreEip32(PETHREAD thread, ULONG current_eip,
                               ULONG requested_eip);
BOOLEAN MiUserShadowIsHiddenVa(PEPROCESS process, ULONG_PTR va);
void MiUserShadowSanitizeUserStackRead(PEPROCESS process, ULONG_PTR base_va,
                                       PVOID kernel_buf, SIZE_T size);
PCWSTR PspResolveApiSetHost(PCSTR name, PCSTR importer);
PLIST_ENTRY MiPlaceLoadedModule(PKLDR_DATA_TABLE_ENTRY module);
void MiForgetLoadedModule(PKLDR_DATA_TABLE_ENTRY module);
void MiLockLoadedModules(void);
void MiUnlockLoadedModules(void);
PVOID MiFindKernelExport(PVOID image_base, const char *name);
PVOID MiFindModuleExport(const char *module, const char *name);
NTSTATUS MiReadFileBytes(PFILE_OBJECT file, ULONG64 offset, PVOID buffer, ULONG length, PULONG read);

/* ------------------------------------------------------------------ ob */

typedef struct _WINDOWS_OBJECT_TYPE_INITIALIZER {
  USHORT Length;
  UCHAR ObjectTypeFlags;
  UCHAR ObjectTypeFlags2;
  ULONG ObjectTypeCode;
  ULONG InvalidAttributes;
  ULONG GenericMapping[4];
  ULONG ValidAccessMask;
  ULONG RetainAccess;
  ULONG PoolType;
  ULONG DefaultPagedPoolCharge;
  ULONG DefaultNonPagedPoolCharge;
  PVOID DumpProcedure;
  PVOID OpenProcedure;
  PVOID CloseProcedure;
  PVOID DeleteProcedure;
  PVOID ParseProcedure;
  PVOID SecurityProcedure;
  PVOID QueryNameProcedure;
  PVOID OkayToCloseProcedure;
  ULONG WaitObjectFlagMask;
  USHORT WaitObjectFlagOffset;
  USHORT WaitObjectPointerOffset;
} WINDOWS_OBJECT_TYPE_INITIALIZER;
MIME_STATIC_ASSERT(sizeof(WINDOWS_OBJECT_TYPE_INITIALIZER) == 0x78,
                   "WINDOWS_OBJECT_TYPE_INITIALIZER");

typedef struct _OBJECT_TYPE {
  LIST_ENTRY TypeList;
  UNICODE_STRING Name;
  PVOID DefaultObject;
  UCHAR TypeIndex;
  UCHAR Reserved29[3];
  volatile LONG TotalObjects;
  volatile LONG TotalHandles;
  volatile LONG HighWaterObjects;
  volatile LONG HighWaterHandles;
  ULONG Reserved3C;
  WINDOWS_OBJECT_TYPE_INITIALIZER TypeInfo;
  ULONG64 TypeLock;
  ULONG Key;
  ULONG ReservedC4;
  LIST_ENTRY CallbackList;
  OBJECT_TYPE_INITIALIZER Init;
  ULONG Index;
  WCHAR NameBuffer[32];
} OBJECT_TYPE;
MIME_STATIC_ASSERT(offsetof(OBJECT_TYPE, Name) == 0x10, "OBJECT_TYPE.Name");
MIME_STATIC_ASSERT(offsetof(OBJECT_TYPE, TypeIndex) == 0x28,
                   "OBJECT_TYPE.TypeIndex");
MIME_STATIC_ASSERT(offsetof(OBJECT_TYPE, TotalObjects) == 0x2C,
                   "OBJECT_TYPE.TotalObjects");
MIME_STATIC_ASSERT(offsetof(OBJECT_TYPE, TypeInfo) == 0x40,
                   "OBJECT_TYPE.TypeInfo");
MIME_STATIC_ASSERT(offsetof(OBJECT_TYPE, TypeInfo.ObjectTypeFlags) == 0x42,
                   "OBJECT_TYPE.ObjectTypeFlags");
MIME_STATIC_ASSERT(offsetof(OBJECT_TYPE, CallbackList) == 0xC8,
                   "OBJECT_TYPE.CallbackList");

/* replaces the generic rights in a mask with the type's own. */
ACCESS_MASK ObMapGenericAccess(POBJECT_TYPE type, ACCESS_MASK mask);
NTSTATUS ObQueryAllTypesInformation(PVOID info, ULONG length, PULONG returned);
NTSTATUS ObQueryTypeInformation(POBJECT_TYPE type, PVOID info, ULONG length, PULONG returned);

typedef struct _OBJECT_HEADER {
  POBJECT_TYPE Type;
  struct _OBJECT_DIRECTORY *Directory;
  UNICODE_STRING Name;
  ULONG Flags;
  ULONG Pad;
  ULONG64 Pad2;
  /* Windows 11 _OBJECT_HEADER at object - 0x30. */
  volatile LONG_PTR PointerCount;
  volatile LONG_PTR HandleCount;
  ULONG64 Lock;
  UCHAR TypeIndex;
  UCHAR TraceFlags;
  UCHAR InfoMask;
  UCHAR WinFlags;
  ULONG Spare;
  PVOID QuotaBlockCharged;
  ULONG64 Reserved;
} OBJECT_HEADER;
MIME_STATIC_ASSERT(sizeof(OBJECT_HEADER) == 96, "OBJECT_HEADER");
MIME_STATIC_ASSERT(sizeof(OBJECT_HEADER) -
                     offsetof(OBJECT_HEADER, PointerCount) ==
                   0x30,
                   "OBJECT_HEADER.PointerCount");
MIME_STATIC_ASSERT(sizeof(OBJECT_HEADER) -
                     offsetof(OBJECT_HEADER, HandleCount) ==
                   0x28,
                   "OBJECT_HEADER.HandleCount");
MIME_STATIC_ASSERT(sizeof(OBJECT_HEADER) -
                     offsetof(OBJECT_HEADER, TypeIndex) ==
                   0x18,
                   "OBJECT_HEADER.TypeIndex");
MIME_STATIC_ASSERT(sizeof(OBJECT_HEADER) -
                     offsetof(OBJECT_HEADER, Reserved) ==
                   0x08,
                   "OBJECT_HEADER.SecurityDescriptor");

#define OB_FLAG_PERMANENT 0x1
#define OB_FLAG_KERNEL 0x2
#define OB_FLAG_SD_PENDING 0x4 /* created, no security descriptor assigned yet. */
#define OB_FLAG_BOOT 0x8       /* put in the namespace by the kernel, so it gets the descriptor of the system's own objects. */
#define OB_FLAG_EXCLUSIVE 0x10

#define OBJECT_TO_HEADER(o) ((OBJECT_HEADER *)((PUCHAR)(o) - sizeof(OBJECT_HEADER)))
#define HEADER_TO_OBJECT(h) ((PVOID)((PUCHAR)(h) + sizeof(OBJECT_HEADER)))

#define OB_DIRECTORY_BUCKETS 37

typedef struct _OBJECT_DIRECTORY_ENTRY {
    struct _OBJECT_DIRECTORY_ENTRY *Next;
    PVOID Object;
} OBJECT_DIRECTORY_ENTRY;

typedef struct _OBJECT_DIRECTORY {
    OBJECT_DIRECTORY_ENTRY *Buckets[OB_DIRECTORY_BUCKETS];
    struct OB_NAMESPACE *Namespace; /* the boundary of a private namespace, which the directory is the root of. */
} OBJECT_DIRECTORY, *POBJECT_DIRECTORY;

typedef struct _OBJECT_SYMBOLIC_LINK {
    UNICODE_STRING Target;
    LARGE_INTEGER CreationTime;
} OBJECT_SYMBOLIC_LINK, *POBJECT_SYMBOLIC_LINK;

typedef struct _HANDLE_TABLE_ENTRY {
    PVOID Object; /* object body. */
    ACCESS_MASK GrantedAccess;
    ULONG Attributes;
} HANDLE_TABLE_ENTRY, *PHANDLE_TABLE_ENTRY;

typedef struct _HANDLE_TABLE {
  /* Windows 11 _HANDLE_TABLE layout at +0x00..+0x3F. */
  ULONG NextHandleNeedingPool;
  LONG ExtraInfoPages;
  ULONG64 TableCode;
  struct _EPROCESS *QuotaProcess;
  LIST_ENTRY HandleTableList;
  ULONG UniqueProcessId;
  ULONG Flags;
  ULONG64 HandleContentionEvent;
  ULONG64 HandleTableLock;
  UCHAR FreeLists[0x40];
  PVOID DebugInfo;
  /* Mime handle table fields. */
  PHANDLE_TABLE_ENTRY Entries;
  ULONG Capacity;
  ULONG Count;
  ULONG FirstFree;
  KSPIN_LOCK Lock;
  BOOLEAN RaiseOnInvalidClose; /* class 71 of the process, see invalid_close. */
  ULONG64 *WinL1;
  ULONG WinPageCount;
} HANDLE_TABLE, *PHANDLE_TABLE;
MIME_STATIC_ASSERT(offsetof(HANDLE_TABLE, NextHandleNeedingPool) == 0x00,
                   "HANDLE_TABLE.NextHandleNeedingPool");
MIME_STATIC_ASSERT(offsetof(HANDLE_TABLE, TableCode) == 0x08,
                   "HANDLE_TABLE.TableCode");
MIME_STATIC_ASSERT(offsetof(HANDLE_TABLE, QuotaProcess) == 0x10,
                   "HANDLE_TABLE.QuotaProcess");
MIME_STATIC_ASSERT(offsetof(HANDLE_TABLE, HandleTableList) == 0x18,
                   "HANDLE_TABLE.HandleTableList");
MIME_STATIC_ASSERT(offsetof(HANDLE_TABLE, UniqueProcessId) == 0x28,
                   "HANDLE_TABLE.UniqueProcessId");
MIME_STATIC_ASSERT(offsetof(HANDLE_TABLE, HandleContentionEvent) == 0x30,
                   "HANDLE_TABLE.HandleContentionEvent");
MIME_STATIC_ASSERT(offsetof(HANDLE_TABLE, DebugInfo) == 0x80,
                   "HANDLE_TABLE.DebugInfo");

/*
 * a real lock, held with interrupts off for a few instructions: the services that run without the kernel lock
 * look their handles up under it. nothing is waited for with it held.
 */
FORCEINLINE ULONG64 ObLockHandleTable(PHANDLE_TABLE table)
{
    ULONG64 state = KiDisableInterrupts();
    while (__atomic_exchange_n(&table->Lock, 1, __ATOMIC_ACQUIRE))
        while (__atomic_load_n(&table->Lock, __ATOMIC_RELAXED))
            KiPause();
    return state;
}

FORCEINLINE void ObUnlockHandleTable(PHANDLE_TABLE table, ULONG64 state)
{
    __atomic_store_n(&table->Lock, 0, __ATOMIC_RELEASE);
    KiRestoreInterrupts(state);
}

extern POBJECT_TYPE ObDirectoryType;
void ObAdoptWinTypeTable(POBJECT_TYPE *table, PUCHAR cookie_slot);
void ObpForgetNamespace(POBJECT_DIRECTORY directory);
/* the signing level cached for a file goes with the file, as the extended attribute windows keeps it in. */
void SeForgetSigningLevel(ULONG64 file_id);
extern POBJECT_TYPE ObSymbolicLinkType;
extern POBJECT_TYPE ObTypeType;
extern POBJECT_DIRECTORY ObRootDirectory;

void ObInitialize(void);
void ObpInitializeSecurity(void);
void ObpFreeSecurity(PVOID header);

/*
 * kernel copies of security descriptors, always self relative and shared by reference count: an object's,
 * the stored one of a file or key, a token's default. a blob never changes once made.
 */
typedef struct _SD_BLOB {
    volatile LONG Refs;
    ULONG Length;
    ULONG64 Serial; /* unique per blob, so a result cached for one blob never matches another. */
    UCHAR Data[1];
} SD_BLOB;

#define SD_MAX_LENGTH 0x10000
#define ACCESS_SYSTEM_SECURITY 0x01000000

/* the rights an object's type grants for generic read, write, execute and all. */
typedef const ULONG *SD_MAPPING;

SD_BLOB *SeSdAllocate(ULONG length);
SD_BLOB *SeSdReference(SD_BLOB *sd);
void SeSdDereference(SD_BLOB *sd);
/* checks a caller's descriptor, absolute or self relative. fails with STATUS_INVALID_SECURITY_DESCR. */
NTSTATUS SeSdCapture(const void *descriptor, KPROCESSOR_MODE mode, SD_BLOB **out);
/* the bytes must be a valid self relative descriptor. */
NTSTATUS SeSdFromBytes(const void *descriptor, ULONG length, SD_BLOB **out);
/* the descriptor a new object of the calling thread gets from its parent and its creator, both optional. */
NTSTATUS SeSdAssign(const SD_BLOB *parent, const SD_BLOB *creator, SD_MAPPING mapping, BOOLEAN container,
                    KPROCESSOR_MODE mode, SD_BLOB **out);
ULONG SeSdIntegrityLevel(const SD_BLOB *sd);
ULONG64 SeSessionTokenStamp(void);
NTSTATUS SeSdAddInheritedLabel(SD_BLOB *sd, ULONG rid, SD_BLOB **out);
/* a child as the machine's user would have made it, which is how an untouched file or key shows. */
NTSTATUS SeSdDerive(const SD_BLOB *parent, SD_MAPPING mapping, BOOLEAN container, SD_BLOB **out);
/* whether the calling thread creates objects the way the machine's user does, with nothing to record. */
BOOLEAN SeSdSubjectIsDefault(void);
/* the descriptor with no creator or parent input, cached per token. */
NTSTATUS SeSdDefault(SD_MAPPING mapping, BOOLEAN container, SD_BLOB **out);
/* adds an allow entry for a sid unless the list already has one for it. */
NTSTATUS SeSdAppendAllowAce(const SD_BLOB *sd, const UCHAR *sid, ACCESS_MASK mask, UCHAR flags, SD_BLOB **out);
/* descriptors of the objects the kernel makes at boot, see sd.c. */
#define SE_BOOT_PLAIN 0
#define SE_BOOT_CREATABLE 1
#define SE_BOOT_INTERACTIVE 2
#define SE_BOOT_PLAIN_SYSTEM 3 /* the system and the administrators only. */
#define SE_BOOT_RPC_CONTROL 4  /* \RPC Control, whose entries pass to the endpoints made in it. */
NTSTATUS SeSdBootDefault(SD_MAPPING mapping, BOOLEAN container, ULONG kind, SD_BLOB **out);
/* the descriptor of an object the shell of the user made at the start of the session, see ob/security.c. */
NTSTATUS ObSetSessionSecurity(PVOID object, const UCHAR *user);
/* for an object nobody gave a descriptor: the system and the administrators own it. */
NTSTATUS SeSdSystemDefault(SD_MAPPING mapping, BOOLEAN container, SD_BLOB **out);
/* applies the parts named by information, with the kernel's checks for a user mode caller. */
NTSTATUS SeSdSet(ULONG information, const SD_BLOB *modification, const SD_BLOB *old, SD_MAPPING mapping,
                 KPROCESSOR_MODE mode, SD_BLOB **out);
/* the parts named by information in NtQuerySecurityObject's layout. *length is the room in, the size needed out. */
NTSTATUS SeSdQuery(ULONG information, const SD_BLOB *sd, PVOID buffer, PULONG length);
/* the rights a handle needs to read or change the parts named by information. */
ACCESS_MASK SeSdReadRights(ULONG information);
ACCESS_MASK SeSdWriteRights(ULONG information);

/* builds a descriptor from parts, for the kernel's defaults. the dacl entries are allow aces. */
typedef struct _SD_ACE {
    UCHAR Flags;
    ULONG Mask;
    const UCHAR *Sid;
} SD_ACE;
NTSTATUS SeSdBuild(const UCHAR *owner, const UCHAR *group, USHORT control, const SD_ACE *dacl, ULONG dacl_count,
                   SD_BLOB **out);
/* the well known sids, 12 to 28 bytes each. */
extern const UCHAR SeSidSystem[12], SeSidAdministrators[16], SeSidUsers[16], SeSidEveryone[12],
    SeSidAuthenticatedUsers[12], SeSidCreatorOwner[12], SeSidTrustedInstaller[32], SeSidAllAppPackages[16],
    SeSidRestrictedPackages[16];

/*
 * access checks against descriptors, se/access.c. the subject is the token the calling thread acts with,
 * or the primary one with SE_ACCESS_AS_SELF. kernel mode callers are not checked, they decide for themselves.
 */
#define SE_ACCESS_AS_SELF 0x1       /* the process's token, like OpenThreadToken with OpenAsSelf. */
#define SE_ACCESS_BACKUP_INTENT 0x2 /* a file or key opened for backup or restore, which those privileges open up. */
#ifndef SE_BACKUP_PRIVILEGE
#define SE_BACKUP_PRIVILEGE 17
#define SE_RESTORE_PRIVILEGE 18
#define SE_DEBUG_PRIVILEGE 20
#endif
/*
 * fails with STATUS_ACCESS_DENIED, the status of a missing privilege, or STATUS_BAD_IMPERSONATION_LEVEL for
 * a thread that may only identify a client. desired may hold MAXIMUM_ALLOWED and generic rights. *granted
 * is what a handle gets, previous included. a NULL descriptor and the system's own token always pass.
 */
NTSTATUS SeCheckAccess(const SD_BLOB *sd, SD_MAPPING mapping, ACCESS_MASK desired, ACCESS_MASK previous, ULONG flags,
                       ACCESS_MASK *granted);
/* false when checks are turned off in the kernel, and for the system's own token. */
BOOLEAN SeAccessCheckRequired(void);
/* true for an enabled privilege of this luid, or the system token. */
BOOLEAN SeThreadHasPrivilege(ULONG luid);
/* whether the token may skip traverse checks on the directories leading to an object. */
BOOLEAN SeThreadBypassesTraverse(void);
/* the integrity level of the thread's token and of its process, as a rid. */
ULONG SeThreadIntegrityRid(void);
ULONG SeTokenIntegrityRid(PVOID token);
NTSTATUS SeSdAddObjectLabel(SD_BLOB *sd, ULONG rid, ULONG policy, SD_BLOB **out);

/* descriptors of mimefs files, io/mimefs_sec.c. */
void MimeUserSid(UCHAR sid[28]);
NTSTATUS MimeFsRomSecurity(SD_BLOB **out);
NTSTATUS MimeFsEffectiveSecurity(ULONG volume, ULONG64 host, PCUNICODE_STRING path, ULONG up, BOOLEAN directory,
                                 SD_BLOB **out);
NTSTATUS MimeFsStoreSecurity(ULONG64 host, SD_BLOB *sd);
void MimeFsSecurityChanged(void);
#ifndef STATUS_MORE_PROCESSING_REQUIRED
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#endif
/* the stored descriptor facts the host reported when opening a file: MimeFsOpen's sd_ fields. */
typedef struct _MIMEFS_STORED {
    ULONG Status, Length, Distance;
    const UCHAR *Data;
} MIMEFS_STORED;
/* counts the stored descriptors written and the names moved, after which what was known of them is not. */
ULONG64 MimeFsSecurityEpoch(void);
NTSTATUS MimeFsCheckOpen(ULONG volume, ULONG64 host, PCUNICODE_STRING path, BOOLEAN directory, ACCESS_MASK desired,
                         ULONG options, ULONG disposition, BOOLEAN created, const MIMEFS_STORED *known, ACCESS_MASK *granted);
NTSTATUS MimeFsCheckRomOpen(ACCESS_MASK desired, ULONG options, ACCESS_MASK *granted);
NTSTATUS MimeFsCheckRight(ULONG volume, ULONG64 host, PCUNICODE_STRING path, BOOLEAN directory, ACCESS_MASK want);
ACCESS_MASK MimeFsMaximumAccess(ULONG volume, ULONG64 host, PCUNICODE_STRING path, BOOLEAN directory);
NTSTATUS MimeFsPinSecurity(ULONG volume, ULONG64 host, PCUNICODE_STRING path);
NTSTATUS MimeFsAssignNewFile(ULONG volume, ULONG64 host, PCUNICODE_STRING path, BOOLEAN directory, SD_BLOB *creator,
                             KPROCESSOR_MODE mode);

/* computed before the object exists, so a refusal creates nothing. */
NTSTATUS ObComputeSecurity(POBJECT_TYPE type, const OBJECT_ATTRIBUTES *attributes, PVOID parent, KPROCESSOR_MODE mode,
                           SD_BLOB **sd);
void ObAttachSecurity(PVOID object, SD_BLOB *sd);
/* from the creation attributes and the directory the object joins. */
NTSTATUS ObAssignSecurity(PVOID object, const OBJECT_ATTRIBUTES *attributes, PVOID parent, KPROCESSOR_MODE mode);
NTSTATUS ObAssignBootSecurity(PVOID object);
/* checks a user mode open of an existing object against its descriptor. *granted is what the handle gets. */
NTSTATUS ObCheckOpenAccess(PVOID object, ACCESS_MASK desired, KPROCESSOR_MODE mode, ACCESS_MASK *granted);
NTSTATUS ObCheckOpenAccessEx(PVOID object, ACCESS_MASK desired, KPROCESSOR_MODE mode, ULONG flags, ACCESS_MASK *granted);
NTSTATUS ObCheckCreateAccess(PVOID directory, KPROCESSOR_MODE mode);
/* the whole descriptor in its own blob, from the object or its file system. */
NTSTATUS ObReferenceSecurity(PVOID object, SD_BLOB **sd);
NTSTATUS ObStoreSecurity(PVOID object, SD_BLOB *sd);
NTSTATUS ObCreateHandle(PEPROCESS process, PVOID object, ACCESS_MASK access, ULONG attributes, PHANDLE handle);
NTSTATUS ObpQueryNameString(PVOID object, PUNICODE_STRING name, PWSTR buffer, ULONG buffer_chars);
#define OB_MAX_CALL_CONTEXTS 16
typedef struct OB_CALL_STATE {
    ULONG Count;
    PVOID Entries[OB_MAX_CALL_CONTEXTS];
    PVOID Contexts[OB_MAX_CALL_CONTEXTS];
} OB_CALL_STATE;

BOOLEAN ObpObjectCallbacksPresent(PVOID object);
ACCESS_MASK ObpCallPreCallbacks(PVOID object, ACCESS_MASK access, BOOLEAN duplicate, BOOLEAN kernel_handle,
                                PEPROCESS source, PEPROCESS target, OB_CALL_STATE *state);
void ObpCallPostCallbacks(PVOID object, ACCESS_MASK granted, NTSTATUS result, BOOLEAN duplicate, BOOLEAN kernel_handle,
                          const OB_CALL_STATE *state);
NTSTATUS ObInheritHandles(PEPROCESS parent, PEPROCESS child);
NTSTATUS ObInheritHandleList(PEPROCESS parent, PEPROCESS child, const HANDLE *list, ULONG count);
NTSTATUS ObCloseHandle(HANDLE handle, KPROCESSOR_MODE mode);
NTSTATUS ObLookupObjectName(PUNICODE_STRING name, HANDLE root, ULONG attributes, POBJECT_TYPE type,
                            KPROCESSOR_MODE mode, PVOID parse_context, PVOID *object);
NTSTATUS ObInsertIntoDirectory(POBJECT_DIRECTORY dir, PVOID object, PCUNICODE_STRING name);
BOOLEAN ObDirectoryHasName(POBJECT_DIRECTORY dir, PCUNICODE_STRING name);
NTSTATUS ObCreateDirectory(PCWSTR path, POBJECT_DIRECTORY *out);
NTSTATUS ObCreateSymbolicLink(PCWSTR link, PCWSTR target);
BOOLEAN ObRefuseOpenLink(POBJECT_ATTRIBUTES attributes);
void ExCreateKnownDlls(void);
NTSTATUS ObInitializeHandleTable(PHANDLE_TABLE table);
void ObKillProcessHandles(PEPROCESS process);
NTSTATUS ObQueryProcessHandleInformation(PEPROCESS process, PVOID info,
                                         ULONG length, PULONG returned);
NTSTATUS ObDuplicateHandle(PEPROCESS source_process, HANDLE source, PEPROCESS target_process, PHANDLE target,
                           ACCESS_MASK access, ULONG attributes, ULONG options);
PDISPATCHER_HEADER ObGetWaitObject(PVOID object);
/* the object of one of two types behind a handle of the calling process, or none. needs no kernel lock. */
PVOID ObReferenceHandleFast(HANDLE handle, ACCESS_MASK access, POBJECT_TYPE type, POBJECT_TYPE other);
/* lets go of a reference unless it is the last one, which takes the kernel lock to let go of. */
BOOLEAN ObDereferenceObjectFast(PVOID object);
BOOLEAN ObReferenceObjectSafe(PVOID object); /* FALSE once the last reference went. */
NTSTATUS ObCreateSymbolicLinkObject(PCUNICODE_STRING link, PCUNICODE_STRING target, BOOLEAN permanent);
void ObpDeleteNameCheck(PVOID object);
void ObMakeTemporaryObject(PVOID object);

/* ------------------------------------------------------------------ ps */

typedef struct _ETHREAD {
    union {
        KTHREAD Tcb;
        struct {
            UCHAR TcbRegion[0x4c0];
            ULONG64 CreateTime;
            ULONG64 ExitTime;
            UCHAR Reserved4D0[0x10];
            PVOID StartAddress;
            UCHAR Reserved4E8[0x20];
            CLIENT_ID Cid;
            UCHAR Reserved518[0x28];
            LIST_ENTRY IrpList;
            PVOID TopLevelIrp; /* IoSetTopLevelIrp's, for file systems and filters. */
            UCHAR Reserved558[0x8];
            PVOID Win32StartAddress;
            UCHAR Reserved568[0x10];
            LIST_ENTRY ThreadListEntry; /* in EPROCESS. */
            ULONG_PTR RundownProtect;
            UCHAR Reserved590[0x10];
            ULONG CrossThreadFlags;
            UCHAR Reserved5A4[0x34];
            NTSTATUS ExitStatus;
            UCHAR Reserved5DC[0x1bc];
        };
    };
    /* ------------------------------------------------------------------ mime's own, past the thread's */
    PVOID SharedSlot; /* the slot of the process's shared page this thread asked for. */
    BOOLEAN SystemThread;
    BOOLEAN HasTerminated;
    BOOLEAN Initialized;
    BOOLEAN DeadThread;
    ULONG64 ListSequence;       /* the order of the list. */
    LIST_ENTRY DeadLinks;       /* in the list of the reaper once it ended. */
    PVOID UserStackAllocation;
    SIZE_T UserStackSize;
    ULONG_PTR UserStackGuard; /* the stack guard page, whose first touch is a stack overflow. */
    PVOID NativeStackAllocation; /* the translator's own stack in x86 and x64 processes. */
    /* until the thread first runs, where its start context goes and where LdrInitializeThunk then runs from. */
    ULONG_PTR FirstEntryContext;
    ULONG_PTR FirstEntryStack;
    SIZE_T NativeStackSize;
    LONG_PTR SameThreadApcFlags;
    struct _TOKEN *ImpersonationToken; /* referenced, NULL when the thread acts as its process. */
    UCHAR ImpersonationLevel;
    BOOLEAN CopyOnOpen;
    BOOLEAN EffectiveOnly;
    UCHAR CreateQos;            /* impersonation level the file being created asks for, plus one. 0 for none. */
    BOOLEAN CreateQosEffective;
    BOOLEAN DynamicCodeAllowed; /* ThreadDynamicCodePolicyInfo: this thread may opt out of a dynamic code ban. */
    PVOID ParseRootObject;      /* the handle object a name is looked up from. ParseRootAccess holds its rights. */
    ACCESS_MASK ParseRootAccess;
    BOOLEAN HideFromDebugger;
    NTSTATUS PendingException;  /* raised as the system call returns, for a failed strict handle check. */
    PVOID CreateEa;             /* the extended attributes of the file being created, a kernel copy. */
    ULONG CreateEaLength;
    PVOID WorkerFactory;        /* the worker factory that started the thread, compared and never followed. */
    BOOLEAN WorkerReady;        /* it said it was ready. */
    BOOLEAN WorkerWaited;       /* it waited for work once. */
    UCHAR IoCountKind;          /* the kind of the file service running whose answer counts its bytes, plus one. */
    struct EJOB *AttachedSilo;  /* PsAttachSiloToCurrentThread's, never followed: mime runs no server silo. */
    PDEVICE_OBJECT DeviceToVerify; /* IoSetHardErrorOrVerifyDevice's, for the file system above. */
    BOOLEAN HardErrorsAreDisabled; /* IoSetThreadHardErrorMode. */
    UCHAR IoPriority;              /* an IO_PRIORITY_HINT, nothing schedules by it yet. */
    UCHAR PagePriority;            /* the memory priority of the pages it touches, 5 normal. */
    BOOLEAN Prefetching;           /* PsSetCurrentThreadPrefetching's. */
    PVOID Properties;              /* PsSetThreadProperty's, ps/psmore.c. */
    PVOID TlsSlots;                /* PsTlsSetValue's, ps/psmore.c. */
    const GUID *ActivityId;        /* IoSetActivityIdThread's, the caller's memory. */
    BOOLEAN BreakOnTermination;
    UNICODE_STRING ThreadName;
    ULONG Load; /* the share of a processor it took lately, of 1024. */
    ULONG64 LoadCounter, LoadCycles; /* the counter and its CycleTime when that was measured. */
} ETHREAD;
MIME_STATIC_ASSERT(offsetof(ETHREAD, CreateTime) == 0x4c0, "CreateTime");
MIME_STATIC_ASSERT(offsetof(ETHREAD, ExitTime) == 0x4c8, "ExitTime");
MIME_STATIC_ASSERT(offsetof(ETHREAD, StartAddress) == 0x4e0, "StartAddress");
MIME_STATIC_ASSERT(offsetof(ETHREAD, Cid) == 0x508, "Cid");
MIME_STATIC_ASSERT(offsetof(ETHREAD, IrpList) == 0x540, "IrpList");
MIME_STATIC_ASSERT(offsetof(ETHREAD, TopLevelIrp) == 0x550, "TopLevelIrp");
MIME_STATIC_ASSERT(offsetof(ETHREAD, Win32StartAddress) == 0x560, "Win32StartAddress");
MIME_STATIC_ASSERT(offsetof(ETHREAD, ThreadListEntry) == 0x578, "ThreadListEntry");
MIME_STATIC_ASSERT(offsetof(ETHREAD, RundownProtect) == 0x588, "RundownProtect");
MIME_STATIC_ASSERT(offsetof(ETHREAD, ExitStatus) == 0x5d8, "ExitStatus");
MIME_STATIC_ASSERT(offsetof(ETHREAD, SharedSlot) == sizeof(KTHREAD), "ETHREAD private");

#define MIME_IMAGE_NAME_CHARS 260

/*
 * the dll the kernel maps into every process and enters user mode through: ntdll.dll for arm64 programs,
 * the xta64.dll translator for x86 and x64 ones. its exports are cached when loaded at boot.
 */
typedef struct _PSP_SYSTEM_DLL {
    PSECTION Section;
    PVOID Base;
    PVOID LdrInitializeThunk;
    PVOID RtlUserThreadStart;
    PVOID KiUserExceptionDispatcher;
    PVOID KiUserApcDispatcher;
    PVOID KiUserCallbackDispatcher;
} PSP_SYSTEM_DLL, *PPSP_SYSTEM_DLL;

typedef struct _EWOW64PROCESS {
  PVOID Peb;
  USHORT Machine;
  USHORT Pad;
  ULONG NtdllType;
} EWOW64PROCESS, *PEWOW64PROCESS;

typedef struct _EPROCESS {
    union {
        KPROCESS Pcb;
        struct {
            UCHAR PcbRegion0[0x168];
            PVOID InstrumentationCallback; /* ProcessInstrumentationCallback, where returns to user mode go first. */
            ULONG_PTR SecureState;
            UCHAR PcbRegion1[0x1c8 - 0x178];
            UCHAR Reserved1C8[0x8];
            HANDLE UniqueProcessId;
            LIST_ENTRY ActiveProcessLinks;
            ULONG_PTR RundownProtect; /* EX_RUNDOWN_REF at +0x1e8, matching Windows _EPROCESS.RundownProtect. */
            UCHAR Reserved1F0[0x8];
            ULONG64 CreateTime;
            UCHAR Reserved200[0x18];
            EX_PUSH_LOCK AddressCreationLock;
            UCHAR Reserved220[0x28];
            struct _TOKEN *Token; /* the primary token, referenced: an EX_FAST_REF with no cached references. */
            UCHAR Reserved250[0x48];
            PVOID Win32Process;
            struct EJOB *Job; /* ps/job.c. */
            PSECTION ImageSection; /* windows' SectionObject. */
            PVOID SectionBaseAddress;
            UCHAR Reserved2B8[0x10];
            HANDLE Win32WindowStation; /* the handle win32k last made the process's window station. */
            HANDLE InheritedFromUniqueProcessId;
            UCHAR Reserved2D8[0x8];
            PPEB Peb;
            PVOID Session;
            UCHAR Reserved2F0[0x10];
            PVOID ObjectTable; /* the handle table below, whose layout is mime's. */
            /* dbgk/debug.c: the debug object that debugs it, referenced. */
            PVOID DebugPort;
            PVOID WoW64Process;
            UCHAR Reserved318[0x20];
            CHAR ImageFileName[15]; /* at most 14 characters and a nul, as windows cuts the name. */
            UCHAR PriorityClass;   /* PROCESS_PRIORITY_CLASS_*, ps/priority.c. */
            PVOID SecurityPort; /* the local security authority's, never set: mime's lsass takes no such port. */
            PUNICODE_STRING SeAuditProcessCreationInfo;
            LIST_ENTRY JobLinks;
            UCHAR Reserved368[0x8];
            LIST_ENTRY ThreadListHead;
            volatile LONG ThreadCount; /* windows' ActiveThreads. */
            UCHAR Reserved384[0x4];
            ULONG DefaultHardErrorMode; /* SetErrorMode, with the bits a job forces. */
            UCHAR Reserved38C[0x14];
            /* the read, write and other file operations, then the bytes of each, as GetProcessIoCounters tells them. */
            volatile LONG64 IoCounts[6];
            UCHAR Reserved3D0[0x184];
            NTSTATUS ExitStatus;
            RTL_AVL_TREE VadRoot;
            PVOID VadHint;
            ULONG64 VadCount;
            UCHAR Reserved570[0x50];
            ULONG64 ExitTime;
            UCHAR Reserved5C8[0x30];
            UCHAR SignatureLevel;
            UCHAR SectionSignatureLevel;
            UCHAR Protection; /* PS_PROTECTION: the type in the low three bits, the signer in the high four. */
            UCHAR Reserved5FB[0x7d];
            ULONG64 SequenceNumber; /* how many processes were made before this one, plus one. */
            UCHAR Reserved680[0x60];
            PVOID DxgProcess; /* what the graphics kernel keeps of the process. */
            UCHAR Reserved6E8[0x4];
            USHORT Machine;             /* of the program image. */
            UCHAR Reserved6EE[0x152];
        };
    };
    /* ------------------------------------------------------------------ mime's own, past the process's */
    /* the page thread information class 57 hands out in slots of 64 bytes, and how many it gave. */
    PVOID ThreadSharedPage;
    ULONG ThreadSharedSlots;
    ULONG64 GoneKernelTime, GoneUserTime; /* of the threads whose objects went, in whole ticks. */
    ULONG64 GoneCycleTime;
    HANDLE_TABLE HandleTable;
    MMADDRESS_SPACE AddressSpace;
    /* the page ranges NtLockVirtualMemory locked, start and end pairs: MmLockedRanges of them. */
    ULONG_PTR *MmLockedRanges;
    ULONG MmLockedCount, MmLockedCapacity;
    PVOID NtdllBase;            /* base of the system dll. */
    PPSP_SYSTEM_DLL SystemDll;
    USHORT Subsystem;           /* of the program image, kept after the image section is let go at exit. */
    PVOID Wow64Peb;             /* the 32-bit peb of a wow64 process. */
    EWOW64PROCESS Wow64ProcessData;
    /* what the manifest of the image says of the systems it knows, which CreateProcess asks csrss for. */
    USHORT SxsSupportedOsMajor, SxsSupportedOsMinor;
    ULONG64 SxsMaxVersionTested;
    ULONG SxsRunLevel, SxsUiAccess; /* requestedExecutionLevel of the manifest, 0 without one. */
    /* the features on demand the process asked for, and the ones a thread of it is asking for now: see ex/feature.c. */
    UCHAR FeaturesAsked, FeaturesAsking;
    WCHAR ImagePathBuffer[MIME_IMAGE_NAME_CHARS];
    UNICODE_STRING ImagePath;
    BOOLEAN Terminating;
    BOOLEAN Exited;
    /* the exit status is known once the last thread ends, before the handles close. */
    BOOLEAN ExitStatusReady;
    BOOLEAN SystemProcess;
    BOOLEAN ParametersInitialized;
    PVOID KernelCallbackTable;
    ULONG64 MimeRequestId; /* the host run request that created the process. */
    ULONG64 MimeDebugRequest; /* the one whose terminal gets its debug output: its own, or that of its ancestors. */
    BOOLEAN MimeUserProgram; /* a run started it or its ancestors, counted in MimeSharedPage.user_processes. */
    struct _MIME_CONSOLE *Console; /* the attached console, io/console.c. */
    PVOID ConsoleCtrlRoutine;      /* kernelbase's, started on a new thread for each ctrl event. */
    ULONG ConsoleGroup;            /* process group of GenerateConsoleCtrlEvent. */
    struct _MIME_CONSOLE *ConsoleHint; /* the terminal of the run the process descends from, which AllocConsole may take. */
    BOOLEAN ConsoleShared;             /* the console is its creator's, so kernelbase connects through a reference. */
    ULONG TimerResolution; /* what NtSetTimerResolution asked for, 0 when nothing, ex/sysinfo.c. */
    BOOLEAN Foreground;
    BOOLEAN DisableBoost;
    KEVENT ExitEvent;
    BOOLEAN TokenFrozen;  /* the first thread has run, so the token can no longer change. */
    /* ps/mitigation.c. */
    ULONG64 MitigationMap[3];                     /* the creation options, in the kernel's layout. */
    ULONG64 MitigationFlags[2];                   /* the same as PROCESS_CREATION_MITIGATION_POLICY and POLICY2. */
    ULONG MitigationPolicy[MIME_POLICY_COUNT];    /* the flag word of each PROCESS_MITIGATION_POLICY class. */
    ULONG ChildProcessPolicy;                     /* PROCESS_CREATION_CHILD_PROCESS_*. */
    ULONG Win32kFilter[2];
    ULONG AllApplicationPackagesPolicy, DesktopAppPolicy, ComponentFilter;
    /* ps/shutdown.c. */
    ULONG ShutdownLevel; /* SetProcessShutdownParameters, 0x280 until it is called. */
    ULONG ShutdownFlags; /* SHUTDOWN_NORETRY. */
    LONG ShutdownState;  /* PS_SHUTDOWN_* of the shutdown in progress. */
    BOOLEAN ServiceController; /* services.exe, which shutdown gives the services' time. */
    ULONG SessionId;           /* from the creation token, 0 for the services and the system. */
    BOOLEAN CsrConnected;      /* it holds its connection to the api port, and a second one is refused. */
    /* dbgk/debug.c: whether its children escape the debugger, whether its creation was told. */
    BOOLEAN NoDebugInherit;
    BOOLEAN DebugCreateReported;
    UCHAR ExecuteOptions;
    BOOLEAN ExecuteOptionsSet;
    BOOLEAN BreakOnTermination;
    ULONG64 SecurityDomain;
    ULONG HandleCheckingMode;
    ULONG CheckStackExtentsMode;
    BOOLEAN InitialImageNotified;
    BOOLEAN WorkingSetWatchEnabled;
    BOOLEAN CreateNotifyReported;
} EPROCESS;
MIME_STATIC_ASSERT(offsetof(EPROCESS, UniqueProcessId) == 0x1d0, "UniqueProcessId");
MIME_STATIC_ASSERT(offsetof(EPROCESS, ActiveProcessLinks) == 0x1d8, "ActiveProcessLinks");
MIME_STATIC_ASSERT(offsetof(EPROCESS, CreateTime) == 0x1f8, "CreateTime");
MIME_STATIC_ASSERT(offsetof(EPROCESS, Token) == 0x248, "Token");
MIME_STATIC_ASSERT(offsetof(EPROCESS, Win32Process) == 0x298, "Win32Process");
MIME_STATIC_ASSERT(offsetof(EPROCESS, Job) == 0x2a0, "Job");
MIME_STATIC_ASSERT(offsetof(EPROCESS, ImageSection) == 0x2a8, "ImageSection");
MIME_STATIC_ASSERT(offsetof(EPROCESS, SectionBaseAddress) == 0x2b0, "SectionBaseAddress");
MIME_STATIC_ASSERT(offsetof(EPROCESS, InheritedFromUniqueProcessId) == 0x2d0, "InheritedFromUniqueProcessId");
MIME_STATIC_ASSERT(offsetof(EPROCESS, Protection) == 0x5fa, "Protection");
MIME_STATIC_ASSERT(offsetof(EPROCESS, Peb) == 0x2e0, "Peb");
MIME_STATIC_ASSERT(offsetof(EPROCESS, Session) == 0x2e8, "Session");
MIME_STATIC_ASSERT(offsetof(ETHREAD, CrossThreadFlags) == 0x5a0,
                   "ETHREAD.CrossThreadFlags");
MIME_STATIC_ASSERT(offsetof(ETHREAD, ExitStatus) == 0x5d8,
                   "ETHREAD.ExitStatus");
PVOID PsSessionSpaceForId(ULONG session_id);
MIME_STATIC_ASSERT(offsetof(EPROCESS, ObjectTable) == 0x300, "ObjectTable");
MIME_STATIC_ASSERT(offsetof(EPROCESS, AddressCreationLock) == 0x218,
                   "AddressCreationLock");
MIME_STATIC_ASSERT(offsetof(EPROCESS, WoW64Process) == 0x310, "WoW64Process");
MIME_STATIC_ASSERT(offsetof(EPROCESS, ImageFileName) == 0x338, "ImageFileName");
MIME_STATIC_ASSERT(offsetof(EPROCESS, PriorityClass) == 0x347, "PriorityClass");
MIME_STATIC_ASSERT(offsetof(EPROCESS, JobLinks) == 0x358, "JobLinks");
MIME_STATIC_ASSERT(offsetof(EPROCESS, ThreadListHead) == 0x370, "ThreadListHead");
MIME_STATIC_ASSERT(offsetof(EPROCESS, ThreadCount) == 0x380, "ThreadCount");
MIME_STATIC_ASSERT(offsetof(EPROCESS, DefaultHardErrorMode) == 0x388, "DefaultHardErrorMode");
MIME_STATIC_ASSERT(offsetof(EPROCESS, ExitStatus) == 0x554, "ExitStatus");
MIME_STATIC_ASSERT(offsetof(EPROCESS, VadRoot) == 0x558, "VadRoot");
MIME_STATIC_ASSERT(offsetof(EPROCESS, VadHint) == 0x560, "VadHint");
MIME_STATIC_ASSERT(offsetof(EPROCESS, VadCount) == 0x568, "VadCount");
MIME_STATIC_ASSERT(offsetof(EPROCESS, ExitTime) == 0x5c0, "ExitTime");
MIME_STATIC_ASSERT(offsetof(EPROCESS, SequenceNumber) == 0x678, "SequenceNumber");
MIME_STATIC_ASSERT(offsetof(EPROCESS, Machine) == 0x6ec, "Machine");
MIME_STATIC_ASSERT(offsetof(EPROCESS, InstrumentationCallback) == 0x168, "InstrumentationCallback");
MIME_STATIC_ASSERT(offsetof(EPROCESS, SecureState) == 0x170, "SecureState");
MIME_STATIC_ASSERT(offsetof(EPROCESS, ThreadSharedPage) == sizeof(KPROCESS), "EPROCESS private");

extern LIST_ENTRY PsActiveProcessHead;
PLIST_ENTRY PsActiveProcessList(void);
void PsAdoptActiveProcessHead(PLIST_ENTRY head);
PVOID PsWinCidTable(void);
void PspClearWinCid(HANDLE id);
BOOLEAN PsEnumWinCidTable(PVOID routine, PVOID context, PHANDLE found);
void ExReleaseTimerResolution(PEPROCESS process);
void ExInitializeTimerResolution(void);
/* the finest resolution asked for, and whether it counts for every process. */
extern ULONG ExTimerResolution;
extern BOOLEAN KiGlobalTimerResolutionRequests;
NTSTATUS ExpSetTimerResolution(ULONG desired, BOOLEAN set, PULONG current);
/* ps/job.c: what a process's jobs impose on it. */
ULONG PspJobForcedErrorMode(PEPROCESS process);
PVOID *PspJobAtomTableSlot(PEPROCESS process);
BOOLEAN PspJobChargeCommit(PEPROCESS process, SIZE_T held_pages, SIZE_T pages);
void PspJobReturnCommit(PEPROCESS process, SIZE_T pages);
void ExpFreeAtomTable(PVOID table);
extern PEPROCESS PsIdleProcess;
extern POBJECT_TYPE PsProcessTypeObject;
extern POBJECT_TYPE PsThreadTypeObject;

/* like Windows, a 32-bit program on x64 runs natively on the 64-bit ntdll and wow64.dll. arm64 translates it. */
FORCEINLINE BOOLEAN PspIsWow64Process(PEPROCESS process)
{
    return MIME_NATIVE_MACHINE == IMAGE_FILE_MACHINE_AMD64 && process->Machine == IMAGE_FILE_MACHINE_I386;
}

FORCEINLINE PEPROCESS PsCurrentProcess(void)
{
    PKTHREAD thread = KiCurrentThread();
    return (PEPROCESS)(thread->ApcStateProcess ? thread->ApcStateProcess : thread->Process);
}

FORCEINLINE PETHREAD PsCurrentThread(void)
{
    return (PETHREAD)KiCurrentThread();
}

void PsInitialize(void);
void PsInitializeIdleThread(void);
PVOID PsCreateIdleThread(PKPRCB prcb);
HANDLE PsIdleSynthesizedTid(ULONG cpu);
NTSTATUS NTAPI PsAcquireProcessExitSynchronization(PEPROCESS process);
void NTAPI PsReleaseProcessExitSynchronization(PEPROCESS process);
NTSTATUS PspCreateThread(PEPROCESS process, BOOLEAN system, PKSTART_ROUTINE routine, PVOID context,
                         PETHREAD *out);
NTSTATUS PspCreateUserThread(PEPROCESS process, PVOID start, PVOID parameter, ULONG flags,
                             SIZE_T stack_reserve, SIZE_T stack_commit, PETHREAD *out);
/* the PS_ATTRIBUTE_LIST of NtCreateThreadEx, captured before the thread exists and answered after. */
NTSTATUS PspCaptureThreadAttributes(PVOID user, PVOID *captured);
void PspReturnThreadAttributes(PVOID captured, PEPROCESS process, PETHREAD thread);
void PspFreeThreadAttributes(PVOID captured);
typedef struct _MIME_CONSOLE MIME_CONSOLE;
NTSTATUS PsCreateUserProcess(PCUNICODE_STRING image_dos_path, PCUNICODE_STRING command_line,
                             PCUNICODE_STRING current_directory, ULONG64 request_id, MIME_CONSOLE *console,
                             BOOLEAN elevated, PEPROCESS *out);
/* the service control manager, a system process the host never asked for. */
NTSTATUS PsStartServiceController(void);
NTSTATUS PsStartBootProcess(PCWSTR image_path, PCWSTR cmdline, PEPROCESS parent,
                            struct _TOKEN *token, UCHAR protection,
                            SCHAR base_priority, UCHAR priority_class,
                            BOOLEAN suspended, PEPROCESS *out_process,
                            PETHREAD *out_thread);
DECLSPEC_NORETURN void PspExitThread(NTSTATUS status);
NTSTATUS PspNotifyProcessCreate(PEPROCESS process, PCUNICODE_STRING image, PCUNICODE_STRING command_line);
void PspNotifyProcess(PEPROCESS process, BOOLEAN create);
void PspInitializePebBlocks(void);
NTSTATUS PspMapPebBlocks(PEPROCESS process, PPEB peb);
NTSTATUS PspCsrSharedSection(ULONG session, PVOID *section, ULONG64 *server, ULONG64 *static_data);
NTSTATUS PspCsrNlsUserInfo(ULONG session, PVOID buffer, ULONG length);
void ExInitializeCsr(void);
void PspNotifyThread(PETHREAD thread, BOOLEAN create);
void PspNotifyImage(PCUNICODE_STRING name, PEPROCESS process, PVOID base, SIZE_T size, PFILE_OBJECT file);
BOOLEAN PspImageNotifyRegistered(void);
void PspSyncProcessNotify(PVOID routine, ULONG flags, BOOLEAN remove);
void PspSyncThreadNotify(PVOID routine, ULONG flags, BOOLEAN remove);
void PspSyncImageNotify(PVOID routine, ULONG flags, BOOLEAN remove);
NTSTATUS PspSuspendResumeProcess(PEPROCESS process, BOOLEAN suspend);
NTSTATUS PspTerminateProcess(PEPROCESS process, NTSTATUS status);
NTSTATUS PspSetPriorityClass(PEPROCESS process, UCHAR klass);
/* ps/mitigation.c. */
void PspApplyMitigationOptions(PEPROCESS process, PEPROCESS parent, const ULONG64 requested[3]);
void PspApplyChildProcessPolicy(PEPROCESS process, ULONG policy);
NTSTATUS PspSetMitigationPolicy(HANDLE handle, PVOID info, ULONG length);
NTSTATUS PspQueryMitigationPolicy(PEPROCESS process, PVOID info, ULONG length);
NTSTATUS PspSetThreadDynamicCodePolicy(HANDLE handle, PVOID info, ULONG length);
BOOLEAN PsDynamicCodeBlocked(PEPROCESS target);
#define PROCESS_CREATE_FLAGS_BREAKAWAY 0x00000001
void PspInitializeJobs(void);
NTSTATUS PspInheritJob(PEPROCESS process, PEPROCESS parent, ULONG flags);
NTSTATUS PspReferenceJobForCreation(const HANDLE *list, ULONG count, struct EJOB **job);
NTSTATUS PspSetProperty(PVOID *set, ULONG_PTR key, PVOID value);
PVOID PspGetProperty(PVOID *set, ULONG_PTR key);
void PspDeleteProperties(PVOID *set);
void PspTlsRundown(PETHREAD thread);
NTSTATUS PspAssignNewProcessToJob(struct EJOB *job, PEPROCESS process);
void PspJobProcessExit(PEPROCESS process);
void PsDumpThreads(void);
void NpfsDumpState(void);
PVOID KiSatisfiedWaitObject(PKTHREAD thread);
extern POBJECT_TYPE IoCompletionObjectType;
PEPROCESS PspLookupProcess(HANDLE pid);
PETHREAD PspLookupThread(HANDLE tid);
PETHREAD PsGetNextProcessThread(PEPROCESS process, PETHREAD previous);
NTSTATUS PsEnumProcessThreads(PEPROCESS process, NTSTATUS (*callback)(PEPROCESS, PETHREAD, PVOID), PVOID context);
NTSTATUS IopQueueCompletion(PVOID port, PVOID key, PVOID apc_context, NTSTATUS status, ULONG_PTR information);
BOOLEAN IopRemoveCompletionPacket(PVOID port, ULONG64 values[4]);
NTSTATUS PspAllocateId(PVOID object, PHANDLE id);
void PspFreeId(HANDLE id);
void PspReserveId(HANDLE id);
NTSTATUS PsReferenceProcessHandle(HANDLE handle, ACCESS_MASK access, PEPROCESS *process);
/* features on demand: a name that was not found may be the one a feature is used by. TRUE says to try the name again. */
BOOLEAN ExFeatureFileFault(PCUNICODE_STRING name, BOOLEAN look);
BOOLEAN ExFeatureDirectoryFault(PFILE_OBJECT dir, PCUNICODE_STRING pattern);
BOOLEAN ExFeatureKeyFault(HANDLE root, PCUNICODE_STRING name);
/* the activation context of a new process, from the manifest of its image: see sxs/process.c. */
void PspSxsInitialize(void);
NTSTATUS PspSxsCreateProcessContext(PEPROCESS process, PCUNICODE_STRING image);

/* a manifest or a configuration as kernel32 found it: bytes of the client at an address, or a section it holds. */
typedef struct BASE_SXS_STREAM {
    UCHAR FileType, PathType, HandleType;
    UNICODE_STRING Path;
    HANDLE FileHandle;
    HANDLE Handle;
    ULONG64 Offset, Size;
} BASE_SXS_STREAM;

#define BASE_SXS_HANDLE_PROCESS 1
#define BASE_SXS_HANDLE_SECTION 3

#define BASE_SXS_MANIFEST_PRESENT 0x1
#define BASE_SXS_POLICY_PRESENT 0x2
#define BASE_SXS_SYSTEM_DEFAULT_IDENTITY 0x4
#define BASE_SXS_TEXTUAL_IDENTITY 0x8

/*
 * request 0x1e of basesrv, which CreateActCtx sends, read from BaseSrvSxsCreateActivationContextFromMessage of
 * sxssrv. a 32-bit client sends the same layout. the tail is what the generator tells csrss, which kernel32
 * does not read.
 */
typedef struct BASE_SXS_CREATE_ACTIVATION_CONTEXT {
    ULONG Flags;
    USHORT ProcessorArchitecture;
    UNICODE_STRING CultureFallbacks;
    BASE_SXS_STREAM Manifest;
    BASE_SXS_STREAM Policy;
    UNICODE_STRING AssemblyDirectory;
    UNICODE_STRING TextualAssemblyIdentity;
    LARGE_INTEGER FileTime;
    ULONG_PTR ResourceName;
    PVOID ActivationContextData; /* where the address of the view is written, 8 bytes in any client. */
    PVOID NativeData;            /* where it is written again, at the width of the client. */
    UCHAR Generated[0x130];
} BASE_SXS_CREATE_ACTIVATION_CONTEXT;
MIME_STATIC_ASSERT(sizeof(BASE_SXS_CREATE_ACTIVATION_CONTEXT) == 0x1F8, "sxs message");

NTSTATUS PspSxsCreateClientContext(const BASE_SXS_CREATE_ACTIVATION_CONTEXT *message);
NTSTATUS PsReferenceThreadHandle(HANDLE handle, ACCESS_MASK access, PETHREAD *thread);
void PspReapDeadThreads(void);
void PspStartReaper(void);
extern PSP_SYSTEM_DLL PspNativeSystemDll;
extern PSP_SYSTEM_DLL PspX86SystemDll;
NTSTATUS PspInitializeSystemDll(void);
PPSP_SYSTEM_DLL PspSystemDllForMachine(USHORT machine);
extern PSECTION PspWow64NtdllSection;
ULONG PspWow64NtdllExport(const char *name);
NTSTATUS PspPrepareSystemDllInitBlocks(PEPROCESS process, PVOID ntdll32);
extern PSECTION PspX64NtdllSection;

/* ------------------------------------------------------------------ se */

/* se/token.c: a process's primary token and a thread's identity. */
void SepInitialize(void);
NTSTATUS SepAssignProcessToken(PEPROCESS child, PEPROCESS parent);
void SepSetProcessToken(PEPROCESS process, struct _TOKEN *token);
struct _TOKEN *SepCreateSystemToken(ULONG session);
struct _TOKEN *SepCreateServiceControllerToken(void);
struct _TOKEN *SepCreateFontDriverToken(ULONG session);
struct _TOKEN *SepCreateDwmToken(ULONG session);
struct _TOKEN *SepCreateElevatedUserToken(void);
void SepAssignSystemToken(PEPROCESS process, ULONG session);
NTSTATUS SepAssignNewProcessSecurity(PEPROCESS process, PETHREAD thread, SD_BLOB *process_offer, SD_BLOB *thread_offer,
                                     KPROCESSOR_MODE mode);
ULONG SepTokenSessionId(PEPROCESS process);
ULONG64 SepTokenAuthenticationId(PEPROCESS process);
void SepFreeProcessToken(PEPROCESS process);
void SepFreeThreadToken(PETHREAD thread);
struct _TOKEN *SepReferenceEffectiveToken(PETHREAD thread);
NTSTATUS SepImpersonateClient(PETHREAD thread, struct _TOKEN *token, BOOLEAN copy_on_open, BOOLEAN effective_only,
                              ULONG level);
NTSTATUS SepSetThreadToken(HANDLE thread_handle, PVOID info, ULONG length);
NTSTATUS SepSetProcessAccessToken(HANDLE process_handle, PVOID info, ULONG length);
NTSTATUS SepReferenceTokenForNewProcess(HANDLE handle, struct _TOKEN **out);
struct _TOKEN *SepDuplicateForPipe(struct _TOKEN *token, ULONG level, BOOLEAN effective_only);

/* ------------------------------------------------------------------ io */

extern POBJECT_TYPE IoDeviceObjectType;
extern POBJECT_TYPE IoDriverObjectType;
extern POBJECT_TYPE IoFileObjectTypeObject;

void IoInitialize(void);
NTSTATUS IoCreateDriver(PCWSTR name, PDRIVER_INITIALIZE init, PDRIVER_OBJECT *out);
void IopLinkThreadIrp(PIRP irp);
void IopUnlinkThreadIrp(PIRP irp);
NTSTATUS IopCreateFile(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                       ULONG file_attributes, ULONG share, ULONG disposition, ULONG options, KPROCESSOR_MODE mode);
NTSTATUS IopCreateFileEx(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                         ULONG file_attributes, ULONG share, ULONG disposition, ULONG options, KPROCESSOR_MODE mode,
                         BOOLEAN stat_only);
NTSTATUS IopCreateFileChecked(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                              ULONG share, ULONG disposition, ULONG options);
NTSTATUS IopOpenFileObject(PCUNICODE_STRING path, ACCESS_MASK access, ULONG options, PFILE_OBJECT *out);
/* io/pnp.c and io/pnpapi.c: the device interfaces drivers see. */
extern KSPIN_LOCK IopDatabaseLock;
BOOLEAN IopIsPciEcamAddress(ULONG64 pa);
void KiInitGenericCallAreas(void);
void IopPnpInterfaceChanged(const GUID *klass, PCWSTR path, BOOLEAN arrival);
NTSTATUS IopPnpReportVolumeEvent(PDEVICE_OBJECT volume, PVOID notification, BOOLEAN wait);
ULONG IopPnpInterfaceList(const GUID *klass, PWSTR out, ULONG capacity);
#define DEVICE_INTERFACE_INCLUDE_NONACTIVE 0x1
ULONG IopPnpInterfaceListForPdo(const GUID *klass, PDEVICE_OBJECT pdo,
                                ULONG flags, PWSTR out, ULONG capacity);
void IopPnpEachInterface(const GUID *klass, NTSTATUS(NTAPI *visit)(PVOID context, PCWSTR path), PVOID context);
/* an interface path is a link, then a backslash and a reference string. */
#define IOP_LINK_CHARS 260
#define IOP_REFERENCE_CHARS 260
#define IOP_INTERFACE_CHARS (IOP_LINK_CHARS + IOP_REFERENCE_CHARS)
NTSTATUS IopPnpRegisterInterface(PDEVICE_OBJECT pdo, const GUID *klass,
                                 PCWSTR reference, PUNICODE_STRING link);
NTSTATUS IopPnpSetInterfaceState(PCUNICODE_STRING link, BOOLEAN enable);
NTSTATUS IopPnpOpenInterfaceKey(PCUNICODE_STRING link, ACCESS_MASK access,
                                PHANDLE key);
void IopPnpAttachDeviceNode(PDEVICE_OBJECT device, PCUNICODE_STRING name);
void IopPnpDetachDeviceNode(PDEVICE_OBJECT device);
void IopPnpBindInstanceToDevice(PCWSTR instance, PDEVICE_OBJECT device);
/* the stacks of the drivers that have an AddDevice routine. */
void IopPnpStartDriver(PDRIVER_OBJECT driver);
BOOLEAN IopPnpStopDriver(PDRIVER_OBJECT driver, PKTHREAD requester);
void IopPnpDeviceClosed(void);
void IopPnpQueryBusRelations(PDEVICE_OBJECT device);
BOOLEAN IopPnpIsPhysicalDevice(PDEVICE_OBJECT device);
NTSTATUS NTAPI IopPnpBusDispatch(PDEVICE_OBJECT device, PIRP irp);
NTSTATUS IopPnpGetDeviceProperty(PDEVICE_OBJECT pdo, ULONG property,
                                 ULONG length, PVOID buffer, PULONG result);
NTSTATUS IopPnpGetDevicePropertyData(PDEVICE_OBJECT pdo, const void *key,
                                     ULONG lcid, ULONG flags, ULONG size,
                                     PVOID data, PULONG required, PULONG type);
void PoRunDownDeviceObject(PDEVICE_OBJECT device);
void ExpRaiseInformationalHardError(NTSTATUS status, PCUNICODE_STRING string);
void IopCompleteThreadedIrp(PIRP irp, CCHAR boost);
NTSTATUS IopSynchronousRequestMode(PFILE_OBJECT file, UCHAR major, UCHAR minor,
                                   PVOID buffer, ULONG length,
                                   PIO_STACK_LOCATION params,
                                   KPROCESSOR_MODE mode, PIO_STATUS_BLOCK iosb);
NTSTATUS IopSynchronousRequest(PFILE_OBJECT file, UCHAR major, UCHAR minor, PVOID buffer, ULONG length,
                               PIO_STACK_LOCATION params, PIO_STATUS_BLOCK iosb);
NTSTATUS IoRenameFileObject(PFILE_OBJECT file, PCWSTR new_name, BOOLEAN replace);
BOOLEAN IoCopyRenamedFileName(PFILE_OBJECT file, PWCHAR *out_buf,
                              USHORT *out_len);
const MimeRomEntry *IoGetRomFile(PFILE_OBJECT file);
BOOLEAN IoGetFileWindow(PFILE_OBJECT file, PULONG64 pa, PULONG64 size, PVOID *ref);
/* the same for an image section, whose file then cannot be deleted. */
BOOLEAN IoGetImageFileWindow(PFILE_OBJECT file, PULONG64 pa, PULONG64 size, PVOID *ref);
BOOLEAN IoGetGenuineFileWindow(PFILE_OBJECT file, PULONG64 pa, PULONG64 size,
                               PVOID *ref);
/*
 * for a data file section: a window that is the file's own pages both ways. writable asks for one the guest
 * may write, which first extends the file to minimum_size, as Windows does for a section.
 */
BOOLEAN IoGetFileWindowEx(PFILE_OBJECT file, BOOLEAN writable, ULONG64 minimum_size, PULONG64 pa, PULONG64 size, PVOID *ref);
void IoReleaseFileWindow(PVOID ref);

NTSTATUS PspBuildEnvironment(USHORT machine, PWCHAR *block, SIZE_T *bytes);
NTSTATUS PspAdaptEnvironment(USHORT machine, const WCHAR *in, SIZE_T in_bytes, PWCHAR *block, SIZE_T *bytes);

/* cm, the configuration manager. */
extern POBJECT_TYPE CmKeyType;
ULONG CmQueryKeyObjectName(PVOID key, PWCHAR out, ULONG capacity);
void CmInitSystem1(void);
/* answers the thread's pending registry notifications with the clean up status. */
void CmNotifyRunDown(PETHREAD thread);
/* makes the registry journal durable before power off. */
void CmpJournalShutdown(void);
NTSTATUS CmQueryValue(PCWSTR key_path, PCWSTR name, PULONG type, PVOID data, PULONG length);
ULONG64 CmChildrenStamp(PCWSTR key_path);
NTSTATUS CmQueryValueUnlessBusy(PCWSTR key_path, PCWSTR name, PULONG type, PVOID data, PULONG length);
NTSTATUS CmSetValue(PCWSTR key_path, PCWSTR name, ULONG type, const void *data, ULONG length);
NTSTATUS CmDeleteValue(PCWSTR key_path, PCWSTR name);
NTSTATUS CmDeleteKey(PCWSTR key_path);
NTSTATUS CmCheckAccess(PCWSTR key_path, ACCESS_MASK access);
NTSTATUS CmEnumerateValues(PCWSTR key_path,
                           void (*fn)(PVOID ctx, PCWSTR name, ULONG name_chars, ULONG type, const void *data, ULONG length),
                           PVOID ctx);
NTSTATUS CmEnumerateSubkeys(PCWSTR key_path, void (*fn)(PVOID ctx, PCWSTR name, ULONG name_chars), PVOID ctx);

/* io/fscache.c: the file data cache of the host backed volumes. */
typedef struct _MIMEFS_CACHE MIMEFS_CACHE;
void FsCacheInitialize(void);
ULONG FsCacheAge(ULONG64 now_100ns); /* closes the windows of big files idle for a while, returns how many. */
ULONG FsCacheTrim(ULONG keep); /* closes the idle file windows down to keep entries, returns how many. */
MIMEFS_CACHE *FsCacheOpen(ULONG volume, const MimeFsInfo *info);
void FsCacheClose(MIMEFS_CACHE *cache);
void FsCacheInvalidate(ULONG volume, ULONG64 file_id);
BOOLEAN FsCacheRead(MIMEFS_CACHE *cache, ULONG64 host_handle, ULONG64 offset, PUCHAR out, ULONG length, PULONG done);
BOOLEAN FsCacheGetWindow(MIMEFS_CACHE *cache, ULONG64 host_handle, PULONG64 pa, PULONG64 size);
/* a private, unshared window of a host handle. unmap it with FsCacheUnmapPrivate. */
BOOLEAN FsCacheMapPrivate(ULONG64 host_handle, BOOLEAN writable, PULONG64 pa);
void FsCacheUnmapPrivate(ULONG64 pa);
/* mm/virtual.c: copies through the target's present pages and returns how much it copied. */
SIZE_T MmCopyToProcessFast(PEPROCESS process, PVOID dst, const void *src, SIZE_T length);
/* the process may be the current one or another, from any thread. */
NTSTATUS IopCopyToProcess(PEPROCESS process, PVOID dst, const void *src, SIZE_T length);

/* io/fswrite.c: small writes to a host backed file, buffered in the guest and sent to the host together. */
typedef struct _FS_WB {
    LIST_ENTRY Links;    /* on the kept buffers list while this one holds one. */
    PUCHAR Buffer;
    ULONG64 Start;       /* the file offset of Buffer[0]. */
    ULONG Length;        /* buffered bytes the host does not have yet. */
    ULONG Idle;          /* flusher ticks that found it clean. */
    ULONG Volume;
    ULONG64 FileId;
    ULONG64 Host;        /* the host handle flushes write to. */
    PCUNICODE_STRING Name;
    NTSTATUS Failed;     /* the first failed flush, returned by every later write and flush so nothing lands past the gap. */
    BOOLEAN Kept;
} FS_WB;
NTSTATUS MimeFsHostStatus(ULONG64 host_status, BOOLEAN path_missing);
void FsWbInitialize(void);
void FsWbOpen(FS_WB *wb, ULONG volume, ULONG64 file_id, ULONG64 host, PCUNICODE_STRING name);
/* FALSE when the write must go straight to the host. */
BOOLEAN FsWbWrite(FS_WB *wb, ULONG64 offset, const void *data, ULONG length, NTSTATUS *status);
/* flushes this handle's buffer and those of the file's other handles. */
NTSTATUS FsWbSync(FS_WB *wb);
/* the end of what this handle buffered and the host has not got yet, 0 when nothing. */
ULONG64 FsWbPendingEnd(FS_WB *wb);
/* flushes only the file's other handles. */
void FsWbSyncOthers(FS_WB *wb);
/* flushes buffers for the file of this name, or for every file below it when it is a directory. */
void FsWbSyncPath(ULONG volume, PCUNICODE_STRING path, BOOLEAN directory);
/* held while a file object's name is replaced, since matching by name reads it. */
void FsWbNameLock(void);
void FsWbNameUnlock(void);
/* flushes the handle's buffer and releases it. */
void FsWbClose(FS_WB *wb);
/* flushes everything, for shutdown. */
void FsWbFlushAll(void);
void FsWbFlushVolume(ULONG volume);
/* a file with a section or window in use buffers no writes, see io/fswrite.c. */
void FsWbMapped(ULONG volume, ULONG64 file_id, LONG delta);
/* the file has more than one name, so a look by any name flushes what its handles buffered by the others. */
void FsWbNoteLinked(ULONG volume, ULONG64 file_id);
BOOLEAN FsWbIsMapped(ULONG volume, ULONG64 file_id);
/* a file whose image section is in use cannot be deleted, as in windows. */
void FsWbImageMapped(ULONG volume, ULONG64 file_id, LONG delta);
BOOLEAN FsWbIsImageMapped(ULONG volume, ULONG64 file_id);
BOOLEAN FsWbAnyMapped(void);
NTSTATUS IoReadFileObject(PFILE_OBJECT file, PVOID buffer, ULONG length, ULONG64 offset, PULONG read);
NTSTATUS IoWriteFileObject(PFILE_OBJECT file, const void *buffer, ULONG length, ULONG64 offset, PULONG written);
void IopInitializeCompletion(void);
NTSTATUS IopRemoveCompletionPackets(PVOID port, PVOID out, ULONG count, PULONG removed, PLARGE_INTEGER timeout);
LONG IopCompletionDepth(PVOID port);
void IopBindCompletionFactory(PVOID port, PVOID factory, BOOLEAN bind);
PVOID ExWorkerFactoryPacketQueued(PVOID factory);
void ExWorkerFactoryCheck(PVOID factory);
void ExInitializeWorkerFactory(void);
void IopInitializeWaitPackets(void);
void IopInitializeNull(void);
void IopInitializeTpm(void);
void IopInitializeFwp(void);
void IopInitializeNamedPipes(void);
void IopQueueCompletionApc(PETHREAD thread, PVOID routine, PVOID context, PIO_STATUS_BLOCK iosb);
/* wow64 flags a 32-bit status block with bit 0 of the apc routine. internally bit 0 of the block's address carries it. */
void IopTakeIosb32(PVOID *apc_routine, PIO_STATUS_BLOCK *iosb);
void IopTakeWow64Iosb(PFILE_OBJECT file, PVOID *apc_routine, PIO_STATUS_BLOCK *iosb);
ULONG IopIosbImage(PIO_STATUS_BLOCK iosb, NTSTATUS status, ULONG_PTR information, PVOID *address, ULONG64 image[2]);
BOOLEAN IopIsNamedPipe(PFILE_OBJECT file);
NTSTATUS NpfsReadWrite(PFILE_OBJECT file, BOOLEAN write, HANDLE event, PVOID apc_routine, PVOID apc_context,
                       PIO_STATUS_BLOCK iosb, PVOID buffer, ULONG length);
NTSTATUS NpfsFsControl(PFILE_OBJECT file, HANDLE event, PVOID apc_routine, PVOID apc_context, PIO_STATUS_BLOCK iosb,
                       ULONG code, PVOID input, ULONG in_len, PVOID output, ULONG out_len);
NTSTATUS NpfsCancel(PFILE_OBJECT file, PEPROCESS process, BOOLEAN one, PVOID apc_context);
/* Returns true if a host pipe owns this socket. */
BOOLEAN NpfsHostEvent(ULONG sock);
void IopInitializeAfd(void);
void IopInitializeRedirector(void);
void AfdInterrupt(void);
LONG AfdHostBind(ULONG host_sock, const void *addr);
BOOLEAN IopIsAfd(PFILE_OBJECT file);
NTSTATUS AfdDeviceControl(PFILE_OBJECT file, HANDLE event, PVOID apc, PVOID context, PIO_STATUS_BLOCK iosb,
                          ULONG code, PVOID input, ULONG in_len, PVOID output, ULONG out_len);
NTSTATUS AfdReadWrite(PFILE_OBJECT file, BOOLEAN write, HANDLE event, PVOID apc, PVOID context, PIO_STATUS_BLOCK iosb,
                      PVOID buffer, ULONG length);
NTSTATUS AfdCancel(PFILE_OBJECT file, PETHREAD thread, PVOID iosb);
struct MIME_AFD_CONFIG;
struct MIME_AFD_SOCKET_INFO;
struct MIME_AFD_CONFIG *AfdCopyConfig(void);
ULONG AfdCopySockets(struct MIME_AFD_SOCKET_INFO **list);

/* nsi.c: the network store interface, \Device\Nsi. */
void IopInitializeNsi(void);
void IopInitializeDeviceApi(void);
BOOLEAN IopIsNsi(PFILE_OBJECT file);
NTSTATUS NsiDeviceControl(PFILE_OBJECT file, HANDLE event, PVOID apc, PVOID context, PIO_STATUS_BLOCK iosb,
                          ULONG code, PVOID input, ULONG in_len, PVOID output, ULONG out_len);
NTSTATUS NsiCancel(PFILE_OBJECT file, PETHREAD thread, PVOID iosb);

typedef struct NSI_ADAPTER_INFO {
    UCHAR Mac[8];
    ULONG MacLength;
    ULONG PhysicalMedium;
    ULONG Mtu;
    ULONG64 Speed;
    BOOLEAN Connected;
    char Description[64];
    WCHAR FriendlyName[96];
} NSI_ADAPTER_INFO;
BOOLEAN NsiNetAdapterInfo(NSI_ADAPTER_INFO *out);
BOOLEAN NsiNetAdapterInfoByGuid(const GUID *guid, NSI_ADAPTER_INFO *out);

/* netbt.c: netbios over tcp, \Device\NetBT_Tcpip_{guid}. */
void IopInitializeNetbt(void);
BOOLEAN IopIsNetbt(PFILE_OBJECT file);
NTSTATUS NetbtDeviceControl(PFILE_OBJECT file, HANDLE event, PVOID apc, PVOID context, PIO_STATUS_BLOCK iosb,
                            ULONG code, PVOID input, ULONG in_len, PVOID output, ULONG out_len);

/* request.c: a user mode request a driver answers itself, maybe later. */
typedef struct IO_USER_REQUEST {
    LIST_ENTRY Links;  /* for the driver's queues. */
    PFILE_OBJECT File;
    PEPROCESS Process;
    PETHREAD Thread;
    PKEVENT Event;
    PVOID ApcRoutine, ApcContext;
    PIO_STATUS_BLOCK Iosb;
    PVOID Buffer;      /* the caller's. */
    ULONG Length;
    BOOLEAN Waiter;    /* a synchronous caller sleeps on Done and frees the request. */
    BOOLEAN Immediate; /* completed before its call returned. */
    UCHAR CountKind;   /* the kind its bytes count as, plus one, or 0. */
    KEVENT Done;
    NTSTATUS Status;
    ULONG_PTR Information;
} IO_USER_REQUEST;

/* io/iocount.c: the io counters of the processes, counted as windows' i/o manager counts them. */
#define IO_COUNT_READ 0
#define IO_COUNT_WRITE 1
#define IO_COUNT_OTHER 2
void IopCountOperation(ULONG kind, BOOLEAN bytes);
void IopCountProcessOperation(PEPROCESS process, ULONG kind);
void IopCountBytes(PEPROCESS process, UCHAR kind, NTSTATUS status, ULONG_PTR information);
UCHAR IopTakeCountKind(void);
void IopCountDone(void);
IO_USER_REQUEST *IopNewUserRequest(PFILE_OBJECT file, HANDLE event, PVOID apc_routine, PVOID apc_context,
                                   PIO_STATUS_BLOCK iosb, PVOID buffer, ULONG length, NTSTATUS *status);
NTSTATUS IopCopyToRequester(IO_USER_REQUEST *r, PVOID dst, const void *src, SIZE_T length);
void IopCompleteUserRequest(IO_USER_REQUEST *r, NTSTATUS status, ULONG_PTR information);
NTSTATUS IopImmediateUserRequest(IO_USER_REQUEST *r, NTSTATUS status, ULONG_PTR information);
NTSTATUS IopPendUserRequest(IO_USER_REQUEST *r);
void FsLocksInitialize(void);
void FsLocksCleanup(PFILE_OBJECT file, PEPROCESS process);
NTSTATUS FsLocksCancel(PFILE_OBJECT file, PETHREAD thread, PVOID iosb);
NTSTATUS FsLocksCheck(PFILE_OBJECT file, BOOLEAN write, ULONG64 start, ULONG length, ULONG key);
BOOLEAN FsLocksHeld(PFILE_OBJECT file);
BOOLEAN MimeFsLockIdentity(PFILE_OBJECT file, PULONG volume, PULONG64 file_id);

/* fsnotify.c: file changes reported to watched directories. */
#define FILE_NOTIFY_CHANGE_FILE_NAME 0x00000001
#define FILE_NOTIFY_CHANGE_DIR_NAME 0x00000002
#define FILE_NOTIFY_CHANGE_ATTRIBUTES 0x00000004
#define FILE_NOTIFY_CHANGE_SIZE 0x00000008
#define FILE_NOTIFY_CHANGE_LAST_WRITE 0x00000010
#define FILE_NOTIFY_CHANGE_LAST_ACCESS 0x00000020
#define FILE_NOTIFY_CHANGE_CREATION 0x00000040
#define FILE_NOTIFY_CHANGE_SECURITY 0x00000100
#define FILE_NOTIFY_VALID_MASK 0x00000FFF
#define FILE_ACTION_ADDED 0x00000001
#define FILE_ACTION_REMOVED 0x00000002
#define FILE_ACTION_MODIFIED 0x00000003
#define FILE_ACTION_RENAMED_OLD_NAME 0x00000004
#define FILE_ACTION_RENAMED_NEW_NAME 0x00000005
void FsNotifyInitialize(void);
/* io/fsattr.c: a short-lived cache of name attributes. */
void FsAttrInitialize(void);
void FsAttrChanged(ULONG volume, const WCHAR *name, ULONG chars, BOOLEAN tree);
BOOLEAN FsAttrBegin(ULONG volume, PCUNICODE_STRING name, PLONG token);
BOOLEAN FsAttrLookup(ULONG volume, PCUNICODE_STRING name, PBOOLEAN missing, PBOOLEAN path_missing, MimeFsInfo *info,
                     MIMEFS_STORED *stored, PUCHAR data);
#define ATTR_KEEP_NOTHING 0
#define ATTR_KEEP_FILE 1
#define ATTR_KEEP_MISSING 2
void FsAttrKeep(ULONG volume, PCUNICODE_STRING name, ULONG kind, const MimeFsInfo *info, LONG token,
                const MIMEFS_STORED *stored, ULONG64 epoch);
void FsAttrHostChange(ULONG id, ULONG action, const WCHAR *name, ULONG chars, BOOLEAN overflow);
BOOLEAN FsAttrIsHostWatch(ULONG id);
BOOLEAN FsAttrWatched(ULONG volume, PCUNICODE_STRING name, PLONG token);
BOOLEAN FsAttrUnchanged(ULONG volume, PCUNICODE_STRING name, LONG token);
/* fsnotify.c: starts the thread that fetches changes made by host programs. */
void FsNotifyHostStart(void);
void FsNotifyReport(ULONG volume, PCUNICODE_STRING path, ULONG action, ULONG filter);
void FsNotifyRename(ULONG volume, PCUNICODE_STRING from, PCUNICODE_STRING to, BOOLEAN directory);
void FsNotifyCleanup(PFILE_OBJECT file);
/* the host has file changes in watched directories to fetch. */
void FsNotifyHostInterrupt(void);
NTSTATUS FsNotifyCancel(PFILE_OBJECT file, PETHREAD thread, PVOID iosb);
/* mimefs.c: whether a file object is on a host backed volume, and the volume of an open directory. */
BOOLEAN IopIsMimeFs(PFILE_OBJECT file);
BOOLEAN IopIsLoadedDriverDevice(PFILE_OBJECT file);
NTSTATUS IopDriverReadWrite(PFILE_OBJECT file, BOOLEAN write, PVOID buffer, ULONG length, LONGLONG offset, ULONG key,
                            KPROCESSOR_MODE mode, PIO_STATUS_BLOCK iosb);
NTSTATUS IopDriverControl(PFILE_OBJECT file, UCHAR major, ULONG code, PVOID input, ULONG in_len, PVOID output,
                          ULONG out_len, KPROCESSOR_MODE mode, ACCESS_MASK rights, PIO_STATUS_BLOCK iosb,
                          BOOLEAN async, HANDLE event, PVOID apc, PVOID apc_context, PIO_STATUS_BLOCK user_iosb);
NTSTATUS MimeFsDirectoryVolume(PFILE_OBJECT file, PULONG volume, PULONG64 host_handle);
/* the host's handle of an open file, with what programs wrote to it there. */
NTSTATUS MimeFsHostFile(PFILE_OBJECT file, PULONG64 host_handle);
/* \Device\HarddiskVolumeN of a host volume, its length in characters. */
ULONG MimeFsVolumeDeviceName(ULONG host_volume, PWCHAR out, ULONG capacity);
/* makes or updates the volume of a host drive in *device, the volume answers no open while gone. */
NTSTATUS MimeFsDriveVolume(const MimeFsDrive *drive, BOOLEAN gone, PDEVICE_OBJECT *device);
/* fsdrives.c: the letters of the host's drives, made at boot and followed while the machine runs. */
void IopInitializeDrives(void);
void IopStartDrives(void);
void IopStartPnpHostChanges(void);
/* makes the tree hold an endpoint for each audio device the host has now. */
void IopSyncAudioEndpoints(void);
void IopPnpHostChanged(void);
/* shows the devices of the tree to the visitor, which may add interfaces and devices. */
void IopPnpEachDevice(void (*visit)(PCWSTR instance, PCWSTR klass));
/* devlinks.c: the interfaces and dos names of the devices, made once the drivers have theirs. */
void IopPublishDeviceLinks(void);
/* io/driver.c: the boot and system start drivers programs installed, before the first session. */
void IopInitializeSystemDrivers(void);
BOOLEAN IopCallBootDriverReinitializationRoutines(void);
BOOLEAN IopCallDriverReinitializationRoutines(BOOLEAN system_start);

/* a function of the pci bus as pci.sys reports it, with what the inbox inf of its class installs. */
typedef struct IOP_PCI_DEVICE {
    UCHAR Bus, Devfn, Header, Secondary;
    UCHAR Class, Subclass, Interface, Revision;
    UCHAR PortType; /* the pcie device or port type, 0xFF on conventional pci. */
    BOOLEAN HasSerial;
    USHORT Segment, Vendor, Device;
    ULONG Subsystem; /* windows' SUBSYS_, the subsystem in the high half and its vendor in the low one. */
    LONG Parent;     /* the bridge above it, -1 on the root bus. */
    ULONG Level;     /* of its device node, the root complex being 3. */
    ULONG64 Serial;
    WCHAR Instance[128];
    WCHAR HardwareIds[320];
    WCHAR CompatibleIds[320];
    PCWSTR Desc, ClassName, ClassGuid, Manufacturer, Service; /* only Desc when no inf installs it. */
} IOP_PCI_DEVICE;

/* pcibus.c: the functions of the pci bus in the order pci.sys enumerates them, scanned once; none on arm64. */
ULONG IopPciDevices(const IOP_PCI_DEVICE **devices);
/* the prefix of the instances a device's children get from plug and play, "4&3740937b&0" for a level 4 parent. */
void IopParentIdPrefix(PCWSTR parent, ULONG level, PWCHAR out, ULONG chars);
void IopDrivesInterrupt(void);

/* http.c: the http server driver. */
void IopInitializeHttp(void);
BOOLEAN IopIsHttp(PFILE_OBJECT file);
NTSTATUS HttpDeviceControl(PFILE_OBJECT file, HANDLE event, PVOID apc, PVOID context, PIO_STATUS_BLOCK iosb, ULONG code,
                           PVOID input, ULONG in_len, PVOID output, ULONG out_len);
NTSTATUS HttpCancel(PFILE_OBJECT file, PETHREAD thread, PVOID iosb);
/* a socket the host raised that the socket driver does not know: true when this driver watches it. */
BOOLEAN HttpHostEvent(ULONG sock);

/* hid.c: game controller hid and xusb devices. */
BOOLEAN IopIsPad(PFILE_OBJECT file);
NTSTATUS PadReadWrite(PFILE_OBJECT file, BOOLEAN write, HANDLE event, PVOID apc, PVOID context, PIO_STATUS_BLOCK iosb,
                      PVOID buffer, ULONG length);
NTSTATUS PadDeviceControl(PFILE_OBJECT file, HANDLE event, PVOID apc, PVOID context, PIO_STATUS_BLOCK iosb, ULONG code,
                          PVOID input, ULONG in_len, PVOID output, ULONG out_len);
NTSTATUS PadCancel(PFILE_OBJECT file, PETHREAD thread, PVOID iosb);

/* hidparse.c: a report descriptor's top level collections with their preparsed data, and its report ids. */
typedef struct HIDP_COLLECTION {
    USHORT UsagePage, Usage;
    USHORT InputLength, OutputLength, FeatureLength; /* including the id byte. */
    USHORT PreparsedLength;
    PUCHAR Preparsed;
} HIDP_COLLECTION;

typedef struct HIDP_REPORT_ID {
    UCHAR ReportId, Collection;
    USHORT InputLength, OutputLength, FeatureLength;
} HIDP_REPORT_ID;

typedef struct HIDP_PARSE {
    ULONG Collections;
    HIDP_COLLECTION *Collection;
    ULONG ReportIds;
    HIDP_REPORT_ID *ReportId;
    ULONG BreakOffset, ErrorCode; /* where and why a descriptor was refused. */
} HIDP_PARSE;

NTSTATUS HidpParseDescriptor(const UCHAR *descriptor, ULONG length, HIDP_PARSE *out);
void HidpFreeParse(HIDP_PARSE *parse);
void IopInitializePads(void);
/* camera.c: the host's cameras, their devices and streams. */
void IopInitializeCameras(void);
void IopStartCameras(void);
NTSTATUS IopCreateFile(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK iosb,
                       ULONG file_attributes, ULONG share, ULONG disposition, ULONG options, KPROCESSOR_MODE mode);
void IopPostCompletion(PFILE_OBJECT file, PVOID apc_context, NTSTATUS status, ULONG_PTR information, BOOLEAN synchronous);
void IopSignalFile(PFILE_OBJECT file);
NTSTATUS IopSetCompletion(PFILE_OBJECT file, HANDLE port, PVOID key);
void IopReleaseCompletion(PFILE_OBJECT file);
NTSTATUS IoQueryFileSize(PFILE_OBJECT file, ULONG64 *size);
void NTAPI IoRegisterFileSystem(PDEVICE_OBJECT device);
NTSTATUS MimeFsDriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry);

/* ------------------------------------------------------------------ ex */

extern POBJECT_TYPE ExEventType;
extern POBJECT_TYPE ExMutantType;
extern POBJECT_TYPE ExSemaphoreType;
extern POBJECT_TYPE ExTimerType;
extern POBJECT_TYPE MmSectionType;
extern KUSER_SHARED_DATA *SharedUserData;
extern ULONG64 KeBootFiletime;
extern ULONG64 KiWaitNever, KiWaitAlways;
/* ke/debugger.c: the debugger data block, encoded as windows keeps it when it boots without a debugger. */
void KdInitializeDataBlock(void);
void KdCopyDataBlock(PVOID buffer);
#ifdef __x86_64__
ULONG64 MiPfnDatabaseAddress(void);
#endif
void MiAdoptUnloadedDrivers(PVOID *drivers_slot, PULONG last_slot);
void MiRememberUnloadedDriver(PCUNICODE_STRING name, PVOID base, ULONG size);
void KdCopyDataBlock(PVOID buffer);
/* ex/timezone.c: the clock offset follows the zone's daylight time rules. */
void ExInitializeTimeZone(void);
void ExInitializeBootSharedData(void);
NTSTATUS ExQueryTimeZoneInformation(BOOLEAN dynamic, PVOID info, ULONG length, PULONG returned);
ULONG PsGetDeviceImagePath(PEPROCESS process, PWCHAR out, ULONG capacity);
void MmGetSectionImageInformation(PSECTION s, SECTION_IMAGE_INFORMATION *image);
/* the guard below a thread's committed stack, three pages as RtlCreateUserStack makes it. */
#define MI_STACK_GUARD_SIZE (3 * PAGE_SIZE)
void PsWin32TimeChange(void);
/* cm/boot.c: copies the zone's rules for a year into the key the kernel reads. */
void CmRefreshTimeZoneRules(ULONG year);

void ExInitialize(void);
void ExpInitializeAtoms(void);
void ExpInitializeWnf(void);
/* ex/exobtypes.c: the exported pointer of a type windows exports, set as the type is made. */
void ExpNoteObjectType(POBJECT_TYPE type);
void ExpInitializeEtw(void);
void ExpStartEtw(void);
void EtwStartAutoLoggers(void);
/* dbgk/debug.c: user mode debugging. */
extern POBJECT_TYPE DbgkDebugObjectType;
extern const ULONG DbgkObjectSize;
void DbgkInitialize(void);
void DbgkInitializeObject(PVOID body, ULONG flags);
void DbgkCloseObject(PEPROCESS owner, PVOID object, ULONG handle_count);
void DbgkCreateThread(void);
void DbgkExitThread(NTSTATUS status, BOOLEAN last);
void DbgkMapViewOfSection(PVOID base);
void DbgkUnMapViewOfSection(PVOID base);
BOOLEAN DbgkForwardException(PEXCEPTION_RECORD record, BOOLEAN second_chance);
NTSTATUS DbgkSetProcessDebugObject(PEPROCESS process, HANDLE handle, BOOLEAN no_inherit);
void DbgkInheritDebugPort(PEPROCESS process, PEPROCESS parent);
void DbgkProcessDelete(PEPROCESS process);
/* ex/errorport.c: the event and the port name of windows error reporting. */
void ExpInitializeErrorPort(void);
NTSTATUS ExpSetErrorPort(PVOID info, ULONG length);
NTSTATUS ExpSetPoolLimits(PVOID info, ULONG length);
NTSTATUS ExpQueryElamCertInfo(HANDLE file_handle);
NTSTATUS EtwSetPerformanceTraceInformation(PVOID info, ULONG length);
NTSTATUS EtwQueryPerformanceGroupMasks(USHORT logger, ULONG masks[8]);
void EtwQueryPerformanceTraceDefaults(ULONG *profile_interval,
                                      ULONG spinlock[4], ULONG eresource[3]);
void EtwQueryLastBranchInfo(PULONG stack_size, PULONG supported_options);
BOOLEAN EtwSyscallPmcActive(void);
PVOID EtwTraceSystemCallEnter(PVOID genuine_routine, PVOID backing_routine);
void NTAPI MimeRandomBytes(PVOID out, ULONG length);
NTSTATUS EtwQueryStackTracing(USHORT logger, PULONG out_ids, ULONG cap,
                              PULONG out_count);
NTSTATUS EtwQueryPoolTagFilter(USHORT logger, PULONG out_tags, ULONG cap,
                               PULONG out_count);
ULONG EtwQueryPmcProfileSources(PULONG out_sources, ULONG cap);
NTSTATUS EtwQueryLoggerSecurity(USHORT logger, ULONG sec_info, PVOID out,
                                PULONG length);
NTSTATUS NTAPI IoQueryFileDosDeviceName(PFILE_OBJECT file,
                                        POBJECT_NAME_INFORMATION *out);
BOOLEAN NTAPI RtlIsSandboxedToken(PVOID context, KPROCESSOR_MODE mode);
NTSTATUS NTAPI SeGetCachedSigningLevel(PFILE_OBJECT file, PULONG flags,
                                       PUCHAR level, PUCHAR thumbprint,
                                       PULONG thumbprint_size,
                                       PULONG algorithm);
typedef struct CI_BLOB_ {
  ULONG Length;
  ULONG Pad;
  PUCHAR Data;
} CI_BLOB_;
MIME_STATIC_ASSERT(sizeof(CI_BLOB_) == 16, "CI_BLOB");

typedef struct CI_STRING_ {
  const UCHAR *Pointer;
  USHORT Length;
  UCHAR Tag;
  UCHAR Pad[5];
} CI_STRING_;
MIME_STATIC_ASSERT(sizeof(CI_STRING_) == 16, "CI_STRING");

typedef struct CI_CHAIN_MEMBER_ {
  ULONG DigestId;
  ULONG DigestSize;
  UCHAR DigestBuffer[64];
  CI_STRING_ SubjectName;
  CI_STRING_ IssuerName;
  CI_BLOB_ Certificate;
} CI_CHAIN_MEMBER_;
MIME_STATIC_ASSERT(sizeof(CI_CHAIN_MEMBER_) == 120, "CI_CHAIN_MEMBER");

typedef struct CI_CHAIN_INFO_HEADER_ {
  ULONG BufferSize;
  ULONG Pad04;
  CI_BLOB_ *PtrToPublicKeys;
  ULONG NumberOfPublicKeys;
  ULONG Pad14;
  CI_BLOB_ *PtrToEKUs;
  ULONG NumberOfEKUs;
  ULONG Pad24;
  CI_CHAIN_MEMBER_ *PtrToCertChainMembers;
  ULONG NumberOfCertChainMembers;
  ULONG RootPolicy;
  CI_BLOB_ SignerPolicy;
  UCHAR Reserved[32];
} CI_CHAIN_INFO_HEADER_;
MIME_STATIC_ASSERT(sizeof(CI_CHAIN_INFO_HEADER_) == 104, "CI_CHAIN_INFO_HEADER");

typedef struct CI_POLICY_INFO_ {
  ULONG StructSize;
  NTSTATUS VerificationStatus;
  ULONG Flags;
  ULONG Pad0C;
  CI_CHAIN_INFO_HEADER_ *CertChainInfo;
  LARGE_INTEGER RevocationTime;
  LARGE_INTEGER NotBeforeTime;
  LARGE_INTEGER NotAfterTime;
} CI_POLICY_INFO_;
MIME_STATIC_ASSERT(sizeof(CI_POLICY_INFO_) == 48, "CI_POLICY_INFO");

NTSTATUS NTAPI SeCiValidateFileObject(PFILE_OBJECT file, ULONG policy_flags,
                                      UCHAR requested_level,
                                      PVOID signer_policy_out,
                                      PVOID tsa_policy_out,
                                      PLARGE_INTEGER signing_time,
                                      PUCHAR thumbprint, PULONG thumbprint_size,
                                      PULONG thumbprint_algorithm);
/* the report of an exception no handler of the program took, to the error port of windows error reporting. */
void DbgkReportError(PEXCEPTION_RECORD record);
void EtwWriteProviderEvent(const GUID *provider);
/* ex/etw.c for ex/etwkm.c: the registrations of kernel providers and the events they write. */
PVOID EtwpRegisterKernelProvider(const GUID *provider, PVOID kernel);
void EtwpUnregisterKernelProvider(PVOID registration);
void EtwpLogKernelEvent(const UCHAR *record);
NTSTATUS EtwpEnableProvider(USHORT logger, const GUID *provider, ULONG control, UCHAR level, ULONG64 match_any,
                            ULONG64 match_all, ULONG property);
BOOLEAN EtwpHasSession(USHORT logger);
NTSTATUS EtwpLogSessionEvent(USHORT logger, const UCHAR *record);
NTSTATUS EtwpWriteTraceMessage(USHORT logger, const GUID *guid, USHORT number, const UCHAR *payload, ULONG payload_len);
void EtwpWakeLogger(void);
/* ex/etwkm.c for ex/etw.c: the enables of kernel providers, queued under its lock and delivered once it is released. */
void EtwpQueueKernelEnable(PVOID kernel, const GUID *source, ULONG control, USHORT logger, UCHAR level, ULONG property,
                           ULONG64 any, ULONG64 all);
void EtwpDeliverKernelEnables(void);
void EtwpDrainKernelEvents(void);
void EtwpCreateActivityId(GUID *id);
/* ex/firmware.c: the variable store of the firmware, and the firmware type system information reports. */
void KiBootIdentifier(GUID *out);
void ExpInitializeFirmware(void);
/* ex/power.c: the PowerRequest objects of NtPowerInformation. */
void ExpInitializePower(void);
/* the PowerRequest objects of drivers, for po/request.c. */
NTSTATUS PopCreatePowerRequest(PVOID *request);
NTSTATUS PopChangePowerRequest(PVOID request, ULONG kind, BOOLEAN set);
void PopClosePowerRequest(PVOID request);
void ExpInitializeCallbacks(void);
void ExpCreateCallbacks(void);
void IoNotifyShutdown(BOOLEAN last_chance);
extern ULONG ExpFirmwareType;
void ExUpdateSystemTime(void);
NTSTATUS ExWaitHandles(ULONG count, const HANDLE *handles, WAIT_TYPE type, BOOLEAN alertable,
                       PLARGE_INTEGER timeout, KPROCESSOR_MODE mode);

/* ------------------------------------------------------------------ mime session */

void MiSessionInitialize(void);
void MimeSessionInterrupt(ULONG bits);
void MimeSessionProcessExited(PEPROCESS process);
void MimeSessionUserProgram(PEPROCESS process, PEPROCESS parent);
void MimeSessionAdoptUserProgram(PEPROCESS process);
void ExStartupFinishRestart(void);
void ExStartupRunOnce(void);
void ExStartupShell(void);
void ExPopulateProcessHandles(PEPROCESS process, ULONG target);
ULONG64 NTAPI KeQueryTotalCycleTimeThread(PKTHREAD thread, PULONG64 timestamp);
extern HANDLE PsShellProcessId;
void MimeSessionUserProgramGone(PEPROCESS process);
void MimeSendDebugOutput(PEPROCESS process, const char *text, SIZE_T length);
void MimeSendConsole(ULONG type, ULONG64 request, ULONG value, const void *data, ULONG length);

/* io/console.c: the console driver. */
void IopInitializeConsole(void);
void IopInitializeKsec(void);
/* io/mountmgr.c: the mount manager, and the names of a volume of a letter it hands out. */
void IopInitializeMountManager(void);
void MountVolumeGuid(WCHAR letter, GUID *guid);
ULONG MountVolumeUniqueId(WCHAR letter, UCHAR out[24]);
void MimeGptDiskGuid(const MimeBootDrive *drive, uint8_t out[16]);
void MimeGptPartGuid(const MimeBootDrive *drive, uint32_t part_index,
                     uint8_t out[16]);
void IopInitializeConsoleDevice(void);
MIME_CONSOLE *ConsoleCreate(ULONG64 request, ULONG run_flags, ULONG size, ULONG cursor);
MIME_CONSOLE *ConsoleCreateNew(void);
/* what a console window starts with: the startup information of the process that asked for it. */
typedef struct CON_STARTUP {
    ULONG Flags; /* STARTF_ */
    ULONG ShowWindow;
    LONG X, Y;
    ULONG SizeX, SizeY;
    ULONG CountCharsX, CountCharsY;
    ULONG FillAttribute;
} CON_STARTUP;
MIME_CONSOLE *ConsoleCreateWindow(const CON_STARTUP *startup);
void ConsoleStartHost(MIME_CONSOLE *console, PEPROCESS parent);
NTSTATUS PsStartConsoleHost(PEPROCESS parent, ULONG64 console, PULONG pid);
/* the process that stands for the csrss of the session, ps/process.c. */
extern PEPROCESS PsSubsystemProcess;
extern PEPROCESS PsCsrssSession0Process;
extern PEPROCESS PsSmssProcess;
extern PEPROCESS PsWininitProcess;
extern PEPROCESS PsWinlogonProcess;
extern PEPROCESS PsDwmProcess;
extern PEPROCESS PsFontDrvHost0Process;
extern PEPROCESS PsFontDrvHost1Process;
extern PEPROCESS PsSecureSystemProcess;
extern PEPROCESS PsRegistryProcess;
extern PEPROCESS PsMemCompressionProcess;
extern ULONG64 VslSecureKernelPages;
extern ULONG64 PsRegistryWorkingSetPages;
BOOLEAN NTAPI PsTestProtectedProcessIncompatibility(KPROCESSOR_MODE mode,
                                                    PEPROCESS source,
                                                    PEPROCESS target);
NTSTATUS PsStartHardErrorBox(PVOID request, USHORT size, PEPROCESS *process, PETHREAD *thread);
void ConsoleSetHint(PEPROCESS process, MIME_CONSOLE *console);
void ConsoleInitialTitle(MIME_CONSOLE *console, PCUNICODE_STRING title);
MIME_CONSOLE *ConsoleOfPtyHandle(HANDLE handle);
void ConsoleDereference(MIME_CONSOLE *console);
NTSTATUS ConsoleAttach(PEPROCESS process, MIME_CONSOLE *console);
void ConsoleDetach(PEPROCESS process);
void ConsoleProcessExit(PEPROCESS process);
/* a handle of the process to \Reference of its console, what kernelbase connects with, and the redirected streams of a run. */
NTSTATUS ConsoleCreateReference(PEPROCESS process, PHANDLE handle);
NTSTATUS ConsoleCreateStreamHandles(PEPROCESS process, HANDLE handles[3]);
void ConsoleHostInput(ULONG64 request, const UCHAR *data, ULONG length);
void ConsoleHostEvent(ULONG64 request, ULONG event);
void ConsoleHostSize(ULONG64 request, ULONG size);
extern KEVENT MimeInputReadyEvent;
extern KEVENT MimeGpuEvent;

/* fsrtl/fsmore.c: filter manager pre/post dispatch hooks. */
NTSTATUS FsRtlFltPreIrp(PDEVICE_OBJECT device, PIRP irp, PVOID *post_ctx,
                        BOOLEAN *complete);
void FsRtlFltPostIrp(PDEVICE_OBJECT device, PIRP irp, PVOID post_ctx);
NTSTATUS FsRtlFltPreSectionSync(PFILE_OBJECT file, ULONG sync_type,
                                ULONG protect, ULONG alloc_attrs,
                                PVOID *post_ctx, BOOLEAN *complete);
void FsRtlFltPostSectionSync(PFILE_OBJECT file, NTSTATUS status,
                             PVOID post_ctx);
void FsRtlFltReleaseSectionSync(PFILE_OBJECT file);

/* system services. */
void KiInitializeSystemServices(void);

#endif
