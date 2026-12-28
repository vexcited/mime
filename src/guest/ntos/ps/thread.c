/* threads: creation, user mode entry, termination and reaping. */
#include "../ntos.h"
#include "classref.h"
#include "../se/se.h"
#include <mime/mx64.h>
#include <mime/wow32.h>

#define KERNEL_STACK_SIZE (64 * 1024)
/*
 * nested callbacks into user mode keep their kernel frames, about 5 KB for each level of a message sent to a window.
 * the room is address space only, enough for the user stack to be what ends a deep nest as on windows.
 */
#define KERNEL_STACK_RESERVE (4 * 1024 * 1024)
#define MIME_DEFAULT_STACK_RESERVE (1024 * 1024)

static LIST_ENTRY g_dead_threads;
static KEVENT g_reap_event;
static BOOLEAN g_reaper_started;
static HANDLE g_idle_synth_tids[MAXIMUM_PROCESSORS];

#define PSP_THREAD_INDEX_SLOTS 256u

typedef struct _PSP_THREAD_INDEX_SLOT {
  PEPROCESS Process;
  ULONG64 SequenceNumber;
  ULONG64 NextIndex;
} PSP_THREAD_INDEX_SLOT;

static PSP_THREAD_INDEX_SLOT g_thread_index_slots[PSP_THREAD_INDEX_SLOTS];

static ULONG64 alloc_thread_index_locked(PEPROCESS process)
{
  PSP_THREAD_INDEX_SLOT *free_slot = nullptr;
  for (ULONG i = 0; i < PSP_THREAD_INDEX_SLOTS; i++) {
    PSP_THREAD_INDEX_SLOT *s = &g_thread_index_slots[i];
    if (s->Process == process && s->SequenceNumber == process->SequenceNumber)
      return ++s->NextIndex;
    if (!free_slot && !s->Process)
      free_slot = s;
  }

  ULONG64 max_seq = 0;
  for (PLIST_ENTRY e = process->ThreadListHead.Flink;
       e != &process->ThreadListHead; e = e->Flink) {
    PETHREAD t = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
    if (t->ListSequence > max_seq)
      max_seq = t->ListSequence;
  }
  ULONG64 next = max_seq + 1ull;
  if (free_slot) {
    free_slot->Process = process;
    free_slot->SequenceNumber = process->SequenceNumber;
    free_slot->NextIndex = next;
  }
  return next;
}

static void release_thread_index_locked(PEPROCESS process)
{
  if (!(process->Terminating || process->Exited) ||
      !IsListEmpty(&process->ThreadListHead))
    return;
  for (ULONG i = 0; i < PSP_THREAD_INDEX_SLOTS; i++) {
    PSP_THREAD_INDEX_SLOT *s = &g_thread_index_slots[i];
    if (s->Process == process && s->SequenceNumber == process->SequenceNumber) {
      s->Process = nullptr;
      s->SequenceNumber = 0;
      s->NextIndex = 0;
      return;
    }
  }
}

HANDLE PsIdleSynthesizedTid(ULONG cpu)
{
  return cpu < RTL_NUMBER_OF(g_idle_synth_tids) ? g_idle_synth_tids[cpu]
                                                : nullptr;
}

static void initialize_idle_ab(PETHREAD idle)
{
    *(ULONG *)((UCHAR *)idle + 0x404) = 32; /* RealtimePriorityFloor, KeCleanupThreadState indexes by it. */
    InitializeListHead((PLIST_ENTRY)((UCHAR *)idle + 0x5f0)); /* BoostList. */
    InitializeListHead((PLIST_ENTRY)((UCHAR *)idle + 0x600)); /* DeboostList. */
    InitializeListHead((PLIST_ENTRY)((UCHAR *)idle + 0x6b8)); /* OwnerEntryListHead. */
    InitializeListHead((PLIST_ENTRY)((UCHAR *)idle + 0x6d0)); /* DisownedOwnerEntryListHead. */
}

static void initialize_idle(PETHREAD idle, PVOID stack_top, PVOID stack_limit, PKPRCB prcb)
{
    memset(idle, 0, sizeof(*idle));
    initialize_idle_ab(idle);
    PKTHREAD t = &idle->Tcb;
    t->Header.Type = ThreadObject;
    InitializeListHead(&t->Header.WaitListHead);
    InitializeListHead(&t->MutantListHead);
    InitializeListHead(&t->ApcListHead[0]);
    InitializeListHead(&t->ApcListHead[1]);
    InitializeListHead(&idle->IrpList);
    KeInitializeTimer(&t->Timer);
    t->Process = &PsInitialSystemProcess->Pcb;
    t->ApcStateProcess = t->Process;
    t->InitialStack = stack_top;
    t->StackBase = stack_top;
    t->StackLimit = stack_limit;
    t->State = Running;
    t->Priority = 0;
    t->BasePriority = 0;
    t->IdleThread = TRUE;
    t->Processor = (UCHAR)prcb->Number;
    idle->SystemThread = TRUE;
    t->MiscFlags = (1u << 10);
    idle->CrossThreadFlags = 0;
    idle->StartAddress = MiGenuineKernelThreadStart(KiIdleLoopAddress(), TRUE);
    idle->Win32StartAddress = idle->StartAddress;
    if (prcb->Number > 0 && prcb->Number < RTL_NUMBER_OF(g_idle_synth_tids)) {
      HANDLE tid = nullptr;
      if (NT_SUCCESS(PspAllocateId(PsInitialSystemProcess, &tid))) {
        PspFreeId(tid);
        PspReserveId(tid);
        g_idle_synth_tids[prcb->Number] = tid;
      }
    }
    prcb->CurrentThread = t;
#ifdef __x86_64__
    prcb->RspBase = (ULONG64)t->InitialStack;
#endif
    prcb->IdleThread = t;
}

void PsInitializeIdleThread(void)
{
    InitializeListHead(&g_dead_threads);
    KeInitializeEvent(&g_reap_event, SynchronizationEvent, FALSE);
    PETHREAD idle = nullptr;
    if (!NT_SUCCESS(ObCreateObject(PsThreadTypeObject, nullptr, KernelMode,
                                   sizeof(ETHREAD), (PVOID *)&idle)))
      return;
    initialize_idle(idle,
                    (PVOID)((ULONG_PTR)HalPhysmap(HalBootInfo->boot_stack_phys) +
                            HalBootInfo->boot_stack_size),
                    HalPhysmap(HalBootInfo->boot_stack_phys),
                    KeGetCurrentPrcb());
}

/* returns the top of the idle thread's stack, where the secondary processor starts. */
PVOID PsCreateIdleThread(PKPRCB prcb)
{
    PETHREAD idle = nullptr;
    if (!NT_SUCCESS(ObCreateObject(PsThreadTypeObject, nullptr, KernelMode,
                                   sizeof(ETHREAD), (PVOID *)&idle)))
      return nullptr;
    PVOID limit, top;
    PVOID alloc = MmAllocateKernelStack(KERNEL_STACK_SIZE, KERNEL_STACK_SIZE, &limit, &top);
    if (!alloc) {
        ObDereferenceObject(idle);
        return nullptr;
    }
    initialize_idle(idle, top, limit, prcb);
    idle->Tcb.StackAllocation = alloc;
    idle->Tcb.StackAllocationSize = KERNEL_STACK_SIZE;
    return top;
}

void PspThreadDelete(PVOID object)
{
    PETHREAD thread = object;
    if (thread->Tcb.IdleThread && thread->Tcb.Processor < RTL_NUMBER_OF(g_idle_synth_tids) &&
        g_idle_synth_tids[thread->Tcb.Processor]) {
        PspFreeId(g_idle_synth_tids[thread->Tcb.Processor]);
        g_idle_synth_tids[thread->Tcb.Processor] = nullptr;
    }
    if (thread->Cid.UniqueThread) {
        PspFreeId(thread->Cid.UniqueThread);
        thread->Cid.UniqueThread = nullptr;
    }
    if (thread->ThreadListEntry.Flink) {
      PEPROCESS process = CONTAINING_RECORD(thread->Tcb.Process, EPROCESS, Pcb);
      ULONG64 s = KiAcquireDispatcherLock();
      RemoveEntryList(&thread->ThreadListEntry);
      release_thread_index_locked(process);
      process->GoneKernelTime +=
        thread->Tcb.KernelTime - thread->Tcb.KernelTime % KI_CLOCK_TICK_HNS;
      process->GoneUserTime +=
        thread->Tcb.UserTime - thread->Tcb.UserTime % KI_CLOCK_TICK_HNS;
      process->GoneCycleTime += thread->Tcb.CycleTime;
      KiReleaseDispatcherLock(s);
    }
    extern void FASTCALL ExWaitForRundownProtectionRelease(PVOID ref);
    ExWaitForRundownProtectionRelease(&thread->RundownProtect);
    if (thread->Tcb.StackAllocation) {
        PVOID alloc = thread->Tcb.StackAllocation;
        PVOID limit = thread->Tcb.StackLimit;
        SIZE_T sz = thread->Tcb.StackAllocationSize;
        thread->Tcb.StackAllocation = nullptr;
        thread->Tcb.KernelSp = 0;
        thread->Tcb.InitialStack = nullptr;
        thread->Tcb.StackBase = nullptr;
        thread->Tcb.StackLimit = nullptr;
        MmFreeKernelStack(alloc, limit, sz);
    }
    SepFreeThreadToken(thread);
    if (thread->ThreadName.Buffer) {
      ExFreePool(thread->ThreadName.Buffer);
      thread->ThreadName.Buffer = nullptr;
    }
    PspDeleteProperties(&thread->Properties);
    PspTlsRundown(thread);
    if (thread->Tcb.Process && !thread->Tcb.IdleThread)
        ObDereferenceObject(thread->Tcb.Process);
}

/*
 * threads cannot free their own stack, so a system thread releases dead ones. the last reference to a thread can take
 * its process, sections and files with it, whose teardown waits on locks, which the idle loop must never do: an idle
 * thread that waits finds nothing else to run and goes on as if the wait were satisfied.
 */
static void NTAPI reaper(PVOID context)
{
    (void)context;
    for (;;) {
        LARGE_INTEGER timeout = {.QuadPart = -50000000ll};
        BOOLEAN cached = MmHasCachedKernelStacks() || MmHasCachedBigPool();
        KeWaitForSingleObject(&g_reap_event, Executive, KernelMode, FALSE,
                              cached ? &timeout : nullptr);
        for (;;) {
            ULONG64 s = KiAcquireDispatcherLock();
            if (IsListEmpty(&g_dead_threads)) {
                KiReleaseDispatcherLock(s);
                break;
            }
            PETHREAD t = CONTAINING_RECORD(RemoveHeadList(&g_dead_threads), ETHREAD, DeadLinks);
            KiReleaseDispatcherLock(s);
            ObDereferenceObject(t);
        }
        MmTrimKernelStackCache();
        MmTrimBigPoolCache();
    }
}

void PspStartReaper(void)
{
    if (NT_SUCCESS(PsCreateSystemThread(nullptr, 0, nullptr, nullptr, nullptr, reaper, nullptr)))
        __atomic_store_n(&g_reaper_started, TRUE, __ATOMIC_RELEASE);
}

/* the idle loop wakes the reaper when threads died. */
void PspReapDeadThreads(void)
{
    if (__atomic_load_n(&g_reaper_started, __ATOMIC_ACQUIRE) && !IsListEmpty(&g_dead_threads))
        KeSetEvent(&g_reap_event, 0, TRUE);
}

static NTSTATUS allocate_thread(PEPROCESS process, BOOLEAN system,
                                PKSTART_ROUTINE routine, PVOID context,
                                PETHREAD *out)
{
    PETHREAD thread;
    NTSTATUS status = ObCreateObject(PsThreadTypeObject, nullptr, KernelMode, sizeof(ETHREAD), (PVOID *)&thread);
    if (!NT_SUCCESS(status))
        return status;
    memset(thread, 0, sizeof(*thread));
    InitializeListHead(&thread->IrpList);
    /* KeyedWaitChain, a union with ExitTime until the thread ends. */
    InitializeListHead((PLIST_ENTRY)((UCHAR *)thread + 0x4c8));
    PVOID limit, top;
    PVOID alloc = MmAllocateKernelStack(KERNEL_STACK_SIZE, KERNEL_STACK_RESERVE, &limit, &top);
    if (!alloc) {
        ObDereferenceObject(thread);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    thread->Tcb.StackAllocation = alloc;
    thread->Tcb.StackAllocationSize = KERNEL_STACK_RESERVE;
    thread->Tcb.StackLimit = limit;
    ObReferenceObject(process);
    thread->Cid.UniqueProcess = process->UniqueProcessId;
    status = PspAllocateId(thread, &thread->Cid.UniqueThread);
    if (!NT_SUCCESS(status)) {
        thread->Tcb.Process = &process->Pcb;
        ObDereferenceObject(thread);
        return status;
    }
    thread->SystemThread = system;
    thread->Tcb.MiscFlags =
      KI_THREAD_APC_QUEUEABLE | (system ? (1u << 10) : 0u);
    if (system)
      thread->CrossThreadFlags |= 0x10u;
    PVOID visible_start =
      system ? MiGenuineKernelThreadStart((PVOID)routine, FALSE)
             : (PVOID)routine;
    thread->StartAddress = visible_start;
    if (system)
      thread->Win32StartAddress = visible_start;
    thread->CreateTime = KiQueryTickSystemTime();
    thread->IoPriority = 2; /* IoPriorityNormal. */
    thread->PagePriority = 5;
    KiInitializeThread(&thread->Tcb, &process->Pcb, top, limit, routine, context);
    *out = thread;
    return STATUS_SUCCESS;
}

static NTSTATUS insert_thread(PEPROCESS process, PETHREAD thread)
{
  ULONG64 s = KiAcquireDispatcherLock();

  if (process->Terminating) {
    KiReleaseDispatcherLock(s);
    return STATUS_PROCESS_IS_TERMINATING;
  }

  ObReferenceObject(thread);
  InsertTailList(&process->Pcb.ThreadListHead, &thread->Tcb.ThreadListEntry);
  process->Pcb.ActiveThreads++;
  thread->ListSequence = alloc_thread_index_locked(process);
  InsertTailList(&process->ThreadListHead, &thread->ThreadListEntry);
  process->ThreadCount++;
  KiReleaseDispatcherLock(s);
  return STATUS_SUCCESS;
}

NTSTATUS PspCreateThread(PEPROCESS process, BOOLEAN system,
                         PKSTART_ROUTINE routine, PVOID context, PETHREAD *out)
{
  PETHREAD thread;
  NTSTATUS status = allocate_thread(process, system, routine, context, &thread);
  if (!NT_SUCCESS(status))
    return status;

  status = insert_thread(process, thread);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(thread);
    return status;
  }

  if (system)
    PspNotifyThread(thread, TRUE);
  *out = thread;
  return STATUS_SUCCESS;
}

void PspNormalizeKernelThreadStarts(void)
{
  ULONG64 s = KiAcquireDispatcherLock();
  ULONG cpus = HalBootInfo ? HalBootInfo->cpu_count : 1u;
  if (cpus > MAXIMUM_PROCESSORS)
    cpus = MAXIMUM_PROCESSORS;
  for (ULONG i = 0; i < cpus; i++) {
    PKPRCB prcb = KiProcessorBlock[i];
    PETHREAD idle = prcb ? (PETHREAD)prcb->IdleThread : nullptr;
    if (!idle)
      continue;
    PVOID mapped = MiGenuineKernelThreadStart(idle->StartAddress, TRUE);
    idle->StartAddress = mapped;
    idle->Win32StartAddress = mapped;
  }
  if (PsInitialSystemProcess) {
    PLIST_ENTRY head = &PsInitialSystemProcess->ThreadListHead;
    for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
      PETHREAD t = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
      if (!t->SystemThread)
        continue;
      PVOID mapped = MiGenuineKernelThreadStart(t->StartAddress, FALSE);
      t->StartAddress = mapped;
      t->Win32StartAddress = mapped;
    }
  }
  KiReleaseDispatcherLock(s);
}

NTSTATUS NTAPI PsCreateSystemThread(PHANDLE handle, ULONG access, POBJECT_ATTRIBUTES attributes, HANDLE process,
                                    PCLIENT_ID client, PKSTART_ROUTINE routine, PVOID context)
{
    PETHREAD thread;
    NTSTATUS status = PspCreateThread(PsInitialSystemProcess, TRUE, routine, context, &thread);
    if (!NT_SUCCESS(status))
        return status;
    if (client)
        *client = thread->Cid;
    KiStartThread(&thread->Tcb);
    if (handle)
        return ObInsertObject(thread, access, OBJ_KERNEL_HANDLE, handle);
    ObDereferenceObject(thread);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI PsTerminateSystemThread(NTSTATUS status)
{
    PspExitThread(status);
}

/* enters user mode through the trap frame PspCreateUserThread built. */
static void notify_initial_images(PEPROCESS process)
{
    if (__atomic_exchange_n(&process->InitialImageNotified, TRUE, __ATOMIC_ACQ_REL) ||
        !PspImageNotifyRegistered())
        return;
    if (process->ImageSection && process->SectionBaseAddress) {
        PSECTION img = process->ImageSection;
        SIZE_T size = (SIZE_T)img->PageCount << PAGE_SHIFT;
        if (img->DeviceName.Length && img->FileName.Length) {
            USHORT total = (USHORT)(img->DeviceName.Length + img->FileName.Length);
            PWCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, total + sizeof(WCHAR), KI_TAG('P', 's', 'I', 'n'));
            if (buf) {
                memcpy(buf, img->DeviceName.Buffer, img->DeviceName.Length);
                memcpy((PUCHAR)buf + img->DeviceName.Length, img->FileName.Buffer, img->FileName.Length);
                buf[total / sizeof(WCHAR)] = 0;
                UNICODE_STRING full = {total, (USHORT)(total + sizeof(WCHAR)), buf};
                PspNotifyImage(&full, process, process->SectionBaseAddress, size, img->File);
                ExFreePool(buf);
            } else {
                PspNotifyImage(&img->FileName, process, process->SectionBaseAddress, size, img->File);
            }
        } else {
            PspNotifyImage(&img->FileName, process, process->SectionBaseAddress, size, img->File);
        }
    }
    if (process->SystemDll && process->SystemDll->Section && process->NtdllBase) {
        PSECTION ntdll = process->SystemDll->Section;
        PspNotifyImage(&ntdll->FileName, process, process->NtdllBase,
                       (SIZE_T)ntdll->PageCount << PAGE_SHIFT, ntdll->File);
    }
    if (process->Machine == IMAGE_FILE_MACHINE_I386 && PspWow64NtdllSection &&
        process->Peb && process->Peb->SparePointers[0]) {
        PspNotifyImage(&PspWow64NtdllSection->FileName, process, process->Peb->SparePointers[0],
                       (SIZE_T)PspWow64NtdllSection->PageCount << PAGE_SHIFT, PspWow64NtdllSection->File);
    }
}

static void user_thread_startup(PVOID context)
{
    PKTHREAD thread = KiCurrentThread();
    PKTRAP_FRAME frame = thread->TrapFrame;
    PEPROCESS process = (PEPROCESS)thread->Process;
    PETHREAD ethread = (PETHREAD)thread;
    process->TokenFrozen = TRUE;
    thread->PreviousMode = KernelMode;
    notify_initial_images(process);
    thread->PreviousMode = UserMode;
    if (ethread->FirstEntryContext) {
        CONTEXT start;
#ifdef __x86_64__
        /* like windows, a thread starts without the state beyond sse another thread may have set before it ran. */
        KiResetXstate(thread);
#endif
        KiTrapFrameToContext(frame, &start, CONTEXT_FULL);
        start.ContextFlags = CONTEXT_FULL;
        KiCopyToUser((PVOID)ethread->FirstEntryContext, &start, sizeof(start));
        KiInitializeUserFrame(frame, (ULONG64)process->SystemDll->LdrInitializeThunk, ethread->FirstEntryStack,
                              ethread->FirstEntryContext, (ULONG64)process->NtdllBase, (ULONG64)thread->Teb);
        ethread->FirstEntryContext = 0;
        /* like windows, a thread of a process with an instrumentation callback starts there, r10 the thunk. */
        thread->InstrumentReturn = TRUE;
    }
    DbgkCreateThread();
    KiExitToUserMode(frame);
    KiEnterUserMode(frame);
}

#define MIME_NATIVE_STACK_SIZE (1024 * 1024)

/* RtlpGetEntireXStateAreaLength2: the bytes an xsave of the features takes, as the shared page describes them. */
static ULONG xstate_area_length(ULONG64 features)
{
    const XSTATE_CONFIGURATION *x = &SharedUserData->XState;
    if (!(x->ControlFlags & 2))
        return x->Size;
    ULONG length = 576;
    for (ULONG i = 2; i < 64; i++) {
        if (!(features >> i & 1))
            continue;
        if (x->AlignedFeatures >> i & 1)
            length = (length + 63) & ~63u;
        length += x->AllFeatures[i];
    }
    return length;
}

/*
 * the cpu area of a 32-bit thread, read from PspWow64SetupCpuArea, PspWow64InitThread and PspWow64InitThreadGuestx86
 * of ntoskrnl and RtlInitializeExtendedContext2 of its ntdll: the flags and machine, the x86 context, a
 * CONTEXT_EX and, when the processor has extended state x86 code may use, an xsave area. it sits at the top of the
 * 64-bit stack, which ends below it. ntdll's RtlWow64GetCpuAreaInfo finds each part from the shared page the same way.
 */
#define WOW64_X86_FEATURES 0x40000000000009FCull
#define I386_CONTEXT_LENGTH 0x2CC

/* CONTEXT_EX, which ends with a chunk for the kernel's shadow stack. */
typedef struct {
    CONTEXT_CHUNK All, Legacy, XState, KernelCet;
} CONTEXT_EX_CHUNKS;

static ULONG64 wow64_cpu_features(ULONG *flags)
{
    ULONG64 features = SharedUserData->XState.EnabledFeatures & WOW64_X86_FEATURES;
    *flags = CONTEXT_I386 | (features ? 0x40 : 0); /* CONTEXT_XSTATE */
    return features;
}

/* RtlGetExtendedContextLength3 for an x86 context. */
static ULONG wow64_context_length(ULONG flags, ULONG64 features)
{
    ULONG length = I386_CONTEXT_LENGTH + sizeof(CONTEXT_EX_CHUNKS);
    if (flags & 0x40)
        length = xstate_area_length(features) + ((length + 3) & ~3u) - 4 - 448;
    return length + 3;
}

/* PspWow64SetupCpuArea: the area below the top of the 64-bit stack. */
static ULONG_PTR wow64_cpu_area(ULONG_PTR top)
{
    ULONG flags;
    ULONG64 features = wow64_cpu_features(&flags);
    ULONG_PTR below = ((((top - 4) & ~(ULONG_PTR)3) - 5) & ~(ULONG_PTR)7) - wow64_context_length(flags, features);
    return ((below & ~(ULONG_PTR)3) - 4) & ~(ULONG_PTR)15;
}

/* RtlInitializeExtendedContext2 for the x86 context of the area, which it returns. */
static I386_CONTEXT *init_wow64_context(PWOW64_CPURESERVED area)
{
    ULONG flags;
    ULONG64 features = wow64_cpu_features(&flags);
    PUCHAR context = (PUCHAR)(((ULONG_PTR)area + 4 + 3) & ~(ULONG_PTR)3);
    CONTEXT_EX_CHUNKS *ex = (CONTEXT_EX_CHUNKS *)(context + I386_CONTEXT_LENGTH);
    memset(context, 0, I386_CONTEXT_LENGTH + sizeof(*ex));
    *(PULONG)context = flags;
    ex->All.Offset = ex->Legacy.Offset = -I386_CONTEXT_LENGTH;
    ex->All.Length = I386_CONTEXT_LENGTH + sizeof(*ex);
    /* without the extended registers flag the legacy part of an x86 context ends before them. */
    ex->Legacy.Length = 0xCC;
    ex->XState.Offset = 0x21;
    if (flags & 0x40) {
        PUCHAR xsave = (PUCHAR)(((ULONG_PTR)ex + 95) & ~(ULONG_PTR)63);
        ULONG length = xstate_area_length(features) - 512;
        memset(xsave, 0, length);
        if (SharedUserData->XState.ControlFlags & 2)
            *(PULONG64)(xsave + 8) = features | 1ull << 63;
        ex->XState.Offset = (LONG)(xsave - (PUCHAR)ex);
        ex->XState.Length = length;
        ex->All.Length = (ULONG)(xsave + length - context);
    }
    return (I386_CONTEXT *)context;
}

/*
 * the 32-bit half of a wow64 thread, laid out like windows: the 32-bit teb sits 0x2000 bytes after the 64-bit one
 * and each points at the other. the 64-bit teb's exception list holds the 32-bit teb, its stack fields describe the
 * 64-bit stack, the 32-bit teb's the program's, and the cpu area is at the top of the 64-bit stack.
 */
static void setup_wow64_teb(PEPROCESS process, PETHREAD thread, PTEB teb, PVOID stack, PVOID stack_limit, SIZE_T stack_size,
                            ULONG_PTR native_top, ULONG_PTR *native_base, PVOID start, PVOID parameter)
{
    PUCHAR teb32 = (PUCHAR)teb + MIME_TEB_SIZE;
    PULONG t = (PULONG)teb32;
    ULONG_PTR cpu = wow64_cpu_area(native_top);
    PWOW64_CPURESERVED area = (PWOW64_CPURESERVED)cpu;
    area->Flags = 0;
    area->Machine = IMAGE_FILE_MACHINE_I386;
    I386_CONTEXT *c = init_wow64_context(area);
    /*
     * PspWow64InitThreadGuestx86: the thread starts in the 32-bit RtlUserThreadStart with the entry in eax and the
     * argument in ebx, on its stack less a random multiple of 4 bytes under 2 KiB, and with the floating point
     * state of a reset. the state is there before the thread runs, so another thread can read and change it while
     * this one is suspended.
     */
    ULONG ntdll32 = (ULONG)(ULONG_PTR)process->Peb->SparePointers[0], thread_start = PspWow64NtdllExport("RtlUserThreadStart");
    if (ntdll32 && thread_start) {
        ULONG argument = parameter == process->Peb ? (ULONG)(ULONG_PTR)process->Wow64Peb : (ULONG)(ULONG_PTR)parameter;
        ULONG top = (ULONG)((ULONG_PTR)stack + stack_size) - 4 * (ULONG)(MiRandom() & 0x1FF);
        c->ContextFlags |= CONTEXT_I386_FULL | CONTEXT_I386_FLOATING_POINT | CONTEXT_I386_DEBUG_REGISTERS |
                           CONTEXT_I386_EXTENDED_REGISTERS;
        c->FloatSave.ControlWord = 0x27F;
        c->FloatSave.TagWord = 0xFFFF;
        *(PUSHORT)&c->ExtendedRegisters[0] = 0x27F;
        *(PULONG)&c->ExtendedRegisters[0x18] = 0x1F80;
        *(PULONG)&c->ExtendedRegisters[0x1C] = 0xFFFF;
        c->Eip = ntdll32 + thread_start;
        c->Eax = (ULONG)(ULONG_PTR)start;
        c->Ebx = argument;
        c->Esp = top - 16;
        c->EFlags = 0x202;
        c->SegCs = 0x23;
        c->SegDs = c->SegEs = c->SegSs = c->SegGs = 0x2B;
        c->SegFs = 0x53;
    }
    teb->TlsSlots[WOW64_TLS_CPURESERVED] = area;
    teb->WowTebOffset = MIME_TEB_SIZE;
    teb->NtTib.ExceptionList = (PVOID)teb32;
    *native_base = cpu;

    t[MIME_TEB32_EXCEPTION_LIST / 4] = 0xFFFFFFFFu;
    t[MIME_TEB32_STACK_BASE / 4] = (ULONG)((ULONG_PTR)stack + stack_size);
    t[MIME_TEB32_STACK_LIMIT / 4] = (ULONG)(ULONG_PTR)stack_limit;
    t[MIME_TEB32_SELF / 4] = (ULONG)(ULONG_PTR)teb32;
    t[MIME_TEB32_CLIENT_ID / 4] = (ULONG)(ULONG_PTR)thread->Cid.UniqueProcess;
    t[MIME_TEB32_CLIENT_ID / 4 + 1] = (ULONG)(ULONG_PTR)thread->Cid.UniqueThread;
    t[MIME_TEB32_REAL_CLIENT_ID / 4] = (ULONG)(ULONG_PTR)thread->Cid.UniqueProcess;
    t[MIME_TEB32_REAL_CLIENT_ID / 4 + 1] = (ULONG)(ULONG_PTR)thread->Cid.UniqueThread;
    t[MIME_TEB32_PEB / 4] = (ULONG)(ULONG_PTR)process->Wow64Peb;
    t[MIME_TEB32_LOCALE / 4] = HalBootInfo->locale_lcid ? HalBootInfo->locale_lcid : 0x0409;
    t[MIME_TEB32_DEALLOCATION_STACK / 4] = (ULONG)(ULONG_PTR)stack;
    t[MIME_TEB32_WOW_TEB_OFFSET / 4] = (ULONG)-MIME_TEB_SIZE;
    MIME_STRING32 *string = (MIME_STRING32 *)(teb32 + MIME_TEB32_STATIC_STRING);
    string->MaximumLength = 522;
    string->Buffer = (ULONG)(ULONG_PTR)teb32 + MIME_TEB32_STATIC_BUFFER;
    t[MIME_TEB32_TLS_LINKS / 4] = t[MIME_TEB32_TLS_LINKS / 4 + 1] = (ULONG)(ULONG_PTR)teb32 + MIME_TEB32_TLS_LINKS;
    thread->Tcb.Teb32 = teb32;
}

extern FAST_MUTEX PspSharedSlotLock;

/*
 * the slot of 64 bytes each thread has in a page of zeros mapped once into its process, which the teb names in
 * SchedulerSharedDataSlot. called in the address space of the process.
 */
NTSTATUS PspAssignSharedSlot(PEPROCESS process, PETHREAD thread)
{
    NTSTATUS status = STATUS_SUCCESS;
    if (thread->SharedSlot)
        return status;
    ExAcquireFastMutex(&PspSharedSlotLock);
    if (!process->ThreadSharedPage) {
        PSECTION section;
        status = MiCreateDataSection(nullptr, PAGE_SIZE, PAGE_READWRITE, SEC_COMMIT, &section);
        if (NT_SUCCESS(status)) {
            PVOID base = nullptr;
            SIZE_T view = PAGE_SIZE;
            status = MiMapViewOfSection(section, process, &base, 0, &view, PAGE_READWRITE, 0);
            ObDereferenceObject(section);
            if (NT_SUCCESS(status))
                process->ThreadSharedPage = base;
        }
    }
    if (process->ThreadSharedPage && process->ThreadSharedSlots < PAGE_SIZE / 64)
        thread->SharedSlot = (PUCHAR)process->ThreadSharedPage + 64 * process->ThreadSharedSlots++;
    else if (NT_SUCCESS(status))
        status = STATUS_INSUFFICIENT_RESOURCES;
    ExReleaseFastMutex(&PspSharedSlotLock);
    return status;
}

#define THREAD_CREATE_FLAGS_CREATE_SUSPENDED 0x00000001
#define THREAD_CREATE_FLAGS_SKIP_THREAD_ATTACH 0x00000002
#define THREAD_CREATE_FLAGS_HIDE_FROM_DEBUGGER 0x00000004
#define THREAD_CREATE_FLAGS_LOADER_WORKER 0x00000010
#define THREAD_CREATE_FLAGS_SKIP_LOADER_INIT 0x00000020

static void free_user_regions(PEPROCESS process, PVOID stack,
                              PVOID native_stack, PVOID teb)
{
  if (teb && MiFreeTeb(process, teb, MIME_TEB_SIZE))
    teb = nullptr;

  PVOID regions[] = {stack, native_stack, teb};
  for (ULONG i = 0; i < RTL_NUMBER_OF(regions); i++) {
    SIZE_T size = 0;
    if (regions[i])
      MiFreeVirtual(process, &regions[i], &size, MEM_RELEASE);
  }
}

static NTSTATUS prepare_user_thread(PEPROCESS process, PVOID start,
                                    PVOID parameter, ULONG flags,
                                    SIZE_T stack_reserve, SIZE_T stack_commit,
                                    BOOLEAN first, PETHREAD *out)
{
    PPSP_SYSTEM_DLL dll = process->SystemDll;
    if (!dll)
        return STATUS_DLL_NOT_FOUND;
    PVOID user_start = dll->RtlUserThreadStart;
    BOOLEAN wow64 = PspIsWow64Process(process);
    /* a wow64 thread runs 64-bit code on a stack of its own too, like the translator. */
    BOOLEAN translated = process->Machine != MIME_NATIVE_MACHINE;
    /*
     * like RtlCreateUserStack: a size left zero is the image's, a commit of zero is 16 KB, a commit as large as the
     * reservation makes the reservation that commit rounded to a megabyte, and the reservation is 64 KB aligned. a
     * game whose image asks for 4 MB stacks gets them for every thread made without a size.
     */
    if (!stack_commit || !stack_reserve) {
        PSECTION image = process->ImageSection;
        SIZE_T image_reserve = image ? image->Image.StackReserve : MIME_DEFAULT_STACK_RESERVE;
        SIZE_T image_commit = image ? image->Image.StackCommit : 0;
        if (!stack_commit)
            stack_commit = image_commit;
        if (!stack_reserve)
            stack_reserve = image_reserve;
    }
    if (!stack_commit)
        stack_commit = 0x4000;
    if (stack_commit >= stack_reserve)
        stack_reserve = (stack_commit + 0xFFFFF) & ~(SIZE_T)0xFFFFF;
    stack_commit = ROUND_TO_PAGES(stack_commit);
    stack_reserve = (stack_reserve + 0xFFFF) & ~(SIZE_T)0xFFFF;

    PKPROCESS saved = KiCurrentThread()->ApcStateProcess;
    KiAttachProcess(&process->Pcb);

    if (process->Peb) {
      SIZE_T min_commit = 0;
      if (NT_SUCCESS(KiCopyFromUser(&min_commit,
                                    &process->Peb->MinimumStackCommit,
                                    sizeof(min_commit))) &&
          min_commit > stack_commit && min_commit < (SIZE_T)-0x100000) {
        stack_commit = ROUND_TO_PAGES(min_commit);
        if (stack_commit >= stack_reserve)
          stack_reserve = (stack_commit + 0xFFFFF) & ~(SIZE_T)0xFFFFF;
        stack_reserve = (stack_reserve + 0xFFFF) & ~(SIZE_T)0xFFFF;
      }
    }

    PVOID stack = nullptr, teb_va = nullptr;
    SIZE_T size = stack_reserve;
    NTSTATUS status = process->Machine == IMAGE_FILE_MACHINE_I386
                          ? MiAllocateVirtual(process, &stack, &size, MEM_RESERVE, PAGE_READWRITE)
                          : MiAllocateThreadMemory(process, &stack, &size, MEM_RESERVE, PAGE_READWRITE);
    /*
     * the 32-bit teb that follows a wow64 thread's must be reachable from 32-bit code. every other teb sits with the
     * peb, like on windows, see MiAllocatePebOrTeb.
     */
    SIZE_T teb_size = MIME_TEB_SIZE + (wow64 ? MIME_TEB32_SIZE : 0);
    if (NT_SUCCESS(status)) {
        if (wow64)
            status = MiAllocateVirtual(process, &teb_va, &teb_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        else if (process->Machine == IMAGE_FILE_MACHINE_I386)
            status = MiAllocateThreadMemory(process, &teb_va, &teb_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        else
            status = MiAllocatePebOrTeb(process, teb_size, FALSE, &teb_va);
    }
    /* the translator runs on a stack of its own, the program keeps the thread stack. */
    PVOID native_stack = nullptr;
    SIZE_T native_size = MIME_NATIVE_STACK_SIZE;
    if (NT_SUCCESS(status) && translated)
        status = MiAllocateVirtual(process, &native_stack, &native_size, MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN,
                                   PAGE_READWRITE);
    if (!NT_SUCCESS(status)) {
        free_user_regions(process, stack, native_stack, teb_va);
        KiAttachProcess(saved);
        return status;
    }

    /*
     * Matches Windows RtlCreateUserStack and RtlpWow64CreateUserStack.
     * Commits the top region and places 3 guard pages on x64 or 2 on x86 below
     * it whenever enough uncommitted space remains.
     */
    SIZE_T guard_size = wow64 || process->Machine == IMAGE_FILE_MACHINE_I386
                          ? 2 * PAGE_SIZE
                          : MI_STACK_GUARD_SIZE;
    ULONG_PTR stack_top = (ULONG_PTR)stack + stack_reserve;
    SIZE_T commit = stack_commit;
    if (commit > stack_reserve)
      commit = stack_reserve;
    ULONG_PTR committed = stack_top - commit;
    SIZE_T remaining = stack_reserve - commit;
    SIZE_T initial_guard = remaining >= guard_size ? guard_size : 0;
    struct {
      ULONG_PTR Start;
      SIZE_T Size;
      ULONG Protect;
    } parts[] = {
      {committed, commit, PAGE_READWRITE},
      {committed - initial_guard, initial_guard, PAGE_READWRITE | PAGE_GUARD},
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(parts) && NT_SUCCESS(status); i++) {
        PVOID at = (PVOID)parts[i].Start;
        SIZE_T part = parts[i].Size;
        if (part)
            status = MiAllocateVirtual(process, &at, &part, MEM_COMMIT, parts[i].Protect);
    }
    PETHREAD thread;
    if (NT_SUCCESS(status))
      status = allocate_thread(process, FALSE, user_thread_startup, nullptr,
                               &thread);
    if (!NT_SUCCESS(status)) {
        free_user_regions(process, stack, native_stack, teb_va);
        KiAttachProcess(saved);
        return status;
    }
    thread->UserStackAllocation = stack;
    thread->UserStackSize = stack_reserve;
    thread->UserStackGuard = (ULONG_PTR)stack + PAGE_SIZE;
    PVOID stack_limit = (PVOID)committed;
    thread->NativeStackAllocation = native_stack;
    thread->NativeStackSize = native_stack ? native_size : 0;
    start = (PVOID)MiUserShadowBindBackingTarget(process, (ULONG_PTR)start);
    thread->StartAddress =
      (PVOID)MiUserShadowBackingToGenuine(process, (ULONG_PTR)user_start);
    thread->Win32StartAddress =
      (PVOID)MiUserShadowBackingToGenuine(process, (ULONG_PTR)start);
    thread->Tcb.Teb = teb_va;

    PTEB teb = teb_va;
    ULONG_PTR stack_base = (ULONG_PTR)stack + stack_reserve;
    teb->NtTib.StackBase = (PVOID)stack_base;
    teb->NtTib.StackLimit = stack_limit;
    teb->NtTib.Self = &teb->NtTib;
    teb->DeallocationStack = stack;
    teb->ClientId = thread->Cid;
    teb->RealClientId = thread->Cid;
    teb->ProcessEnvironmentBlock = process->Peb;
    teb->CurrentLocale = HalBootInfo->locale_lcid ? HalBootInfo->locale_lcid : 0x0409;
    teb->StaticUnicodeString.MaximumLength = sizeof(teb->StaticUnicodeBuffer);
    teb->StaticUnicodeString.Buffer = teb->StaticUnicodeBuffer;
    /* a 64-bit kernelbase leaves TlsLinks empty, like windows. a 32-bit one links the tebs through it. */
    if (process->Machine == IMAGE_FILE_MACHINE_I386)
        InitializeListHead(&teb->TlsLinks);
    /* like MmCreateTeb: the OS/2 version of the tib, no transaction context, and a state for RtlRandom. */
    teb->NtTib.FiberData = (PVOID)0x1e00;
    teb->TxFsContext = 0xfffe;
    teb->RngState[0] = MiRandom();
    teb->RngState[1] = MiRandom();
    teb->HeapData = (ULONG)MiRandom() & 0xffff0000;
    if (process->Machine != IMAGE_FILE_MACHINE_I386 && NT_SUCCESS(PspAssignSharedSlot(process, thread)))
        teb->SchedulerSharedDataSlot = thread->SharedSlot;
    *(PULONG64)teb->PrimaryGroupAffinity = KiProcessAffinity(&process->Pcb);
    /*
     * like PspAllocateThread, the creation flags the loader reads become teb flags: SkipThreadAttach, LoaderWorker and
     * SkipLoaderInit. a thread that skips the loader's initialization never takes the loader lock, so its creator may
     * suspend it at once.
     */
    USHORT same = (flags & THREAD_CREATE_FLAGS_SKIP_THREAD_ATTACH ? 0x0008 : 0) |
                  (flags & THREAD_CREATE_FLAGS_LOADER_WORKER ? 0x2000 : 0) |
                  (flags & THREAD_CREATE_FLAGS_SKIP_LOADER_INIT ? 0x4000 : 0) |
                  (first ? 0x0400 : 0); /* InitialThread. */
    teb->SameTebFlags = same;
    if (flags & THREAD_CREATE_FLAGS_HIDE_FROM_DEBUGGER) {
        thread->HideFromDebugger = TRUE;
        thread->CrossThreadFlags |= 0x4u;
    }

    /*
     * initial context consumed by LdrInitializeThunk, then NtContinue'd into RtlUserThreadStart. windows 11 starts a
     * thread 0x28 bytes under the top of its stack and a random number of 16 byte steps more, 0 to 127. the context
     * goes under that.
     */
    ULONG64 start_sp = stack_base - 0x20 - ((ULONG64)(MiRandom() & 127) << 4);
    ULONG64 ctx_va = (start_sp - sizeof(CONTEXT)) & ~15ull;
    ULONG64 sp = native_stack ? (ULONG64)native_stack + native_size : ctx_va;
    if (wow64) {
        /* the 64-bit teb describes the 64-bit stack, which holds the cpu area and the 64-bit start context. */
        ULONG_PTR native_base;
        setup_wow64_teb(process, thread, teb, stack, stack_limit, stack_reserve, (ULONG_PTR)native_stack + native_size,
                        &native_base, start, parameter);
        *(PUSHORT)((PUCHAR)teb + MIME_TEB_SIZE + 0xFCA) = same;
        teb->NtTib.StackBase = (PVOID)native_base;
        teb->NtTib.StackLimit = native_stack;
        teb->DeallocationStack = native_stack;
        ctx_va = (native_base - sizeof(CONTEXT)) & ~15ull;
        sp = start_sp = ctx_va;
    }
    /*
     * as on windows the trap frame holds the RtlUserThreadStart state until the thread runs, so the context another
     * thread reads or changes meanwhile is that one. the first entry to user mode saves it for LdrInitializeThunk.
     */
    KiInitializeUserFrame(thread->Tcb.TrapFrame, (ULONG64)user_start, start_sp, (ULONG64)start, (ULONG64)parameter,
                          (ULONG64)teb_va);
    thread->FirstEntryContext = ctx_va;
    thread->FirstEntryStack = sp;
    KiAttachProcess(saved);

    if (flags & THREAD_CREATE_FLAGS_CREATE_SUSPENDED)
        thread->Tcb.SuspendCount = 1;
    *out = thread;
    return STATUS_SUCCESS;
}

NTSTATUS PspCreateUserThread(PEPROCESS process, PVOID start, PVOID parameter,
                             ULONG flags, SIZE_T stack_reserve,
                             SIZE_T stack_commit, PETHREAD *out)
{
  NTSTATUS status = PsAcquireProcessExitSynchronization(process);
  if (!NT_SUCCESS(status))
    return status;

  ULONG64 s = KiAcquireDispatcherLock();
  BOOLEAN terminating = process->Terminating;
  BOOLEAN first = process->ThreadCount == 0;
  KiReleaseDispatcherLock(s);

  PETHREAD thread = nullptr;
  if (terminating)
    status = STATUS_PROCESS_IS_TERMINATING;
  else
    status = prepare_user_thread(process, start, parameter, flags,
                                 stack_reserve, stack_commit, first, &thread);
  if (NT_SUCCESS(status))
    status = insert_thread(process, thread);
  PsReleaseProcessExitSynchronization(process);

  if (!NT_SUCCESS(status)) {
    if (thread)
      ObDereferenceObject(thread);
    return status;
  }

  if (!first ||
      __atomic_load_n(&process->CreateNotifyReported, __ATOMIC_ACQUIRE)) {
    PspNotifyThread(thread, TRUE);
  }
  if (!(flags & THREAD_CREATE_FLAGS_CREATE_SUSPENDED))
    KiStartThread(&thread->Tcb);
  *out = thread;
  return STATUS_SUCCESS;
}

/* temporarily switches the current thread to another address space. */
void KiAttachProcess(PKPROCESS process)
{
    PKTHREAD t = KiCurrentThread();
    ULONG64 s = KiAcquireDispatcherLock();
    t->ApcStateProcess = process;
    if (process->DirectoryTableBase)
        KiSwitchAddressSpace(process);
    KiReleaseDispatcherLock(s);
    if (process == t->Process)
        PspCheckForSuspendApc(t);
}

static void move_apc_list(PLIST_ENTRY dst, PLIST_ENTRY src)
{
  if (IsListEmpty(src)) {
    InitializeListHead(dst);
    return;
  }
  dst->Flink = src->Flink;
  dst->Blink = src->Blink;
  dst->Flink->Blink = dst;
  dst->Blink->Flink = dst;
  InitializeListHead(src);
}

/* a nested attach keeps the state of the one around it in the caller's. */
void NTAPI KeStackAttachProcess(PRKPROCESS process, PVOID state)
{
  PKTHREAD t = KiCurrentThread();
  PKAPC_STATE s = (PKAPC_STATE)state;
  memset(s, 0, sizeof(*s));
  if (t->ApcStateProcess == process) {
    s->Process = (PKPROCESS)(ULONG_PTR)1;
    return;
  }
  ULONG64 ds = KiAcquireDispatcherLock();
  if (t->ApcStateIndex == 0) {
    move_apc_list(&t->SavedApcListHead[KernelMode],
                  &t->ApcListHead[KernelMode]);
    move_apc_list(&t->SavedApcListHead[UserMode], &t->ApcListHead[UserMode]);
    t->SavedApcProcess = t->ApcStateProcess;
    t->SavedInProgressFlags = t->KernelApcInProgress;
    t->SavedKernelApcPending = t->KernelApcPending;
    t->SavedUserApcPending = t->UserApcPending;
    t->ApcStateIndex = 1;
  }
  else {
    move_apc_list(&s->ApcListHead[KernelMode], &t->ApcListHead[KernelMode]);
    move_apc_list(&s->ApcListHead[UserMode], &t->ApcListHead[UserMode]);
    s->Process = t->ApcStateProcess;
    s->InProgressFlags = t->KernelApcInProgress;
    s->KernelApcPending = t->KernelApcPending;
    s->UserApcPendingAll = t->UserApcPending;
  }
  t->KernelApcInProgress = 0;
  t->KernelApcPending = FALSE;
  t->UserApcPending = 0;
  t->ApcStateProcess = process;
  if (process->DirectoryTableBase)
    KiSwitchAddressSpace(process);
  KiReleaseDispatcherLock(ds);
  if (process == t->Process)
    PspCheckForSuspendApc(t);
}

void NTAPI KeUnstackDetachProcess(PVOID state)
{
  PKTHREAD t = KiCurrentThread();
  PKAPC_STATE s = (PKAPC_STATE)state;
  if (s->Process == (PKPROCESS)(ULONG_PTR)1)
    return;
  BOOLEAN passive = KiInterruptsEnabled() && KiCurrentIrql() == PASSIVE_LEVEL;
  ULONG64 ds = KiAcquireDispatcherLock();
  /* what was queued for the attached process runs in it. */
  while (passive && KiHasDeliverableKernelApc(t)) {
    KiReleaseDispatcherLock(ds);
    KiDeliverApcs(KernelMode, nullptr);
    ds = KiAcquireDispatcherLock();
  }
  /* INVALID_PROCESS_DETACH_ATTEMPT: not attached, or apcs are left. */
  if (t->ApcStateIndex == 0 ||
      (t->KernelApcInProgress & KI_APC_NORMAL_IN_PROGRESS) ||
      !IsListEmpty(&t->ApcListHead[KernelMode]) ||
      !IsListEmpty(&t->ApcListHead[UserMode]))
    KeBugCheckEx(0x00000006, (ULONG_PTR)t->ApcStateProcess, t->ApcStateIndex,
                 t->KernelApcInProgress, (ULONG_PTR)t);
  PKPROCESS target;
  if (!s->Process) {
    target = t->SavedApcProcess;
    move_apc_list(&t->ApcListHead[KernelMode],
                  &t->SavedApcListHead[KernelMode]);
    move_apc_list(&t->ApcListHead[UserMode], &t->SavedApcListHead[UserMode]);
    t->KernelApcInProgress = t->SavedInProgressFlags;
    t->UserApcPending = t->SavedUserApcPending;
    t->SavedApcProcess = nullptr;
    t->SavedInProgressFlags = 0;
    t->SavedKernelApcPending = FALSE;
    t->SavedUserApcPending = 0;
    t->ApcStateIndex = 0;
  }
  else {
    target = s->Process;
    move_apc_list(&t->ApcListHead[KernelMode], &s->ApcListHead[KernelMode]);
    move_apc_list(&t->ApcListHead[UserMode], &s->ApcListHead[UserMode]);
    t->KernelApcInProgress = s->InProgressFlags;
    t->UserApcPending = s->UserApcPendingAll;
  }
  t->KernelApcPending = !IsListEmpty(&t->ApcListHead[KernelMode]);
  if (IsListEmpty(&t->ApcListHead[UserMode]))
    t->UserApcPending = 0;
  BOOLEAN deliver = passive && KiHasDeliverableKernelApc(t);
  t->ApcStateProcess = target;
  if (target->DirectoryTableBase)
    KiSwitchAddressSpace(target);
  KiReleaseDispatcherLock(ds);
  if (target == t->Process)
    PspCheckForSuspendApc(t);
  if (deliver)
    KiDeliverApcs(KernelMode, nullptr);
}

void PspProcessExit(PEPROCESS process);

/* a list link in the program: 8 bytes, or 4 for wow64. */
static ULONG64 link_get(const UCHAR *raw, ULONG width)
{
    return width == 4 ? *(const ULONG *)raw : *(const ULONG64 *)raw;
}

static void link_put(ULONG64 user, ULONG64 value, ULONG width)
{
    ULONG narrow = (ULONG)value;
    KiCopyToUser((PVOID)(ULONG_PTR)user, width == 4 ? (PVOID)&narrow : (PVOID)&value, width);
}

/*
 * kernelbase links the tebs of a process through TlsLinks. a terminated thread never unlinks itself, and the next
 * thread to join would write through its teb, freed below.
 */
static void unlink_tls_links(PVOID links, ULONG width)
{
    UCHAR raw[16];
    if (!links || !NT_SUCCESS(KiCopyFromUser(raw, links, 2 * width)))
        return;
    ULONG64 self = (ULONG64)(ULONG_PTR)links, next = link_get(raw, width), previous = link_get(raw + width, width);
    if (!next || !previous || next == self || !KiIsUserRange((PVOID)(ULONG_PTR)previous, 2 * width) ||
        !KiIsUserRange((PVOID)(ULONG_PTR)next, 2 * width))
        return;
    link_put(previous, next, width);
    link_put(next + width, previous, width);
    link_put(self, self, width);
    link_put(self + width, self, width);
}

/*
 * the program cannot free the stacks and teb it runs on, so the kernel does, from the thread's own process while
 * it is still whole.
 */
static void release_user_memory(PEPROCESS process, PETHREAD thread)
{
    if (thread->Tcb.Teb) {
        unlink_tls_links(&((PTEB)thread->Tcb.Teb)->TlsLinks, sizeof(ULONG64));
        if (thread->Tcb.Teb32)
            unlink_tls_links((PUCHAR)thread->Tcb.Teb32 + MIME_TEB32_TLS_LINKS, sizeof(ULONG));
    }
    free_user_regions(process, thread->UserStackAllocation,
                      thread->NativeStackAllocation, thread->Tcb.Teb);
    thread->UserStackAllocation = nullptr;
    thread->NativeStackAllocation = nullptr;
}

/*
 * the other threads of the process are on their way out by now, and use its
 * address space until they have ended. the last one waits for them before it
 * takes the space down.
 */
static void wait_for_siblings(PEPROCESS process, PETHREAD self)
{
  for (;;) {
    PETHREAD sibling = nullptr;
    ULONG64 s = KiAcquireDispatcherLock();
    for (PLIST_ENTRY e = process->ThreadListHead.Flink;
         e != &process->ThreadListHead; e = e->Flink) {
      PETHREAD t = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
      if (t != self && !t->HasTerminated && ObReferenceObjectSafe(t)) {
        sibling = t;
        break;
      }
    }
    KiReleaseDispatcherLock(s);
    if (!sibling)
      return;
    KeWaitForSingleObject(sibling, Executive, KernelMode, FALSE, nullptr);
    ObDereferenceObject(sibling);
  }
}

/* terminates the current thread; the last thread also ends its process. */
void PspExitThread(NTSTATUS status)
{
    PETHREAD thread = PsCurrentThread();
    PEPROCESS process = CONTAINING_RECORD(thread->Tcb.Process, EPROCESS, Pcb);
    /* INVALID_PROCESS_ATTACH_ATTEMPT: the thread ends attached to another. */
    if (thread->Tcb.ApcStateIndex ||
        thread->Tcb.ApcStateProcess != thread->Tcb.Process)
        KeBugCheckEx(0x00000005, (ULONG_PTR)thread->Tcb.Process,
                     (ULONG_PTR)thread->Tcb.ApcStateProcess,
                     thread->Tcb.ApcStateIndex, (ULONG_PTR)thread);
    KiSetIrql(KeGetPcr(), PASSIVE_LEVEL);
    KiEnableInterrupts();
    /* KERNEL_APC_PENDING_DURING_EXIT: a critical region was never left. */
    if (thread->Tcb.KernelApcDisable || thread->Tcb.SpecialApcDisable)
        KeBugCheckEx(0x00000020, 0,
                     (USHORT)thread->Tcb.KernelApcDisable |
                       (ULONG)(USHORT)thread->Tcb.SpecialApcDisable << 16,
                     0, 1);

    thread->Tcb.Terminating = TRUE;
    extern void FASTCALL ExWaitForRundownProtectionRelease(PVOID ref);
    ExWaitForRundownProtectionRelease(&thread->RundownProtect);
    thread->ExitStatus = status;
    /* no normal kernel apc comes from here to KiRundownThreadApcs. */
    KeEnterCriticalRegion();
    /* the routines may look the thread up by its id. */
    PspNotifyThread(thread, FALSE);
    if (thread->Cid.UniqueThread)
        PspClearWinCid(thread->Cid.UniqueThread);
    if (thread->Tcb.Win32Thread)
        PsWin32ThreadCallout(thread, FALSE);
    CmNotifyRunDown(thread);

    /* abandon owned mutants. */
    while (!IsListEmpty(&thread->Tcb.MutantListHead)) {
        PLIST_ENTRY first = thread->Tcb.MutantListHead.Flink;
        PKMUTANT m = CONTAINING_RECORD(first, KMUTANT, MutantListEntry);
        KeReleaseMutant(m, 0, TRUE, FALSE);
        /* an entry the release did not take away would keep the thread from ever ending. */
        if (!IsListEmpty(&thread->Tcb.MutantListHead) && thread->Tcb.MutantListHead.Flink == first)
            RemoveEntryList(first);
    }

    /*
     * like PspExitThread of ntoskrnl, the stacks and teb stay while the process is ended: its other threads
     * may still run and reach them, the thread pool keeps its workers in a list on their stacks, and the address
     * space goes with the process.
     */
    if (!process->SystemProcess && !process->Terminating)
        release_user_memory(process, thread);

    /* as on windows the thread stays in the list of its process until its object goes. */
    ULONG64 s = KiAcquireDispatcherLock();
    BOOLEAN last = --process->ThreadCount == 0;
    if (last && !process->Terminating) {
        process->Terminating = TRUE;
        process->ExitStatus = status;
    }
    KiReleaseDispatcherLock(s);
    if (last && !process->SystemProcess)
        wait_for_siblings(process, thread);

    /* the debugger hears of the end of a thread, or of the process from its last thread, as DbgkExitThread does. */
    if (!process->SystemProcess && process->DebugPort)
        DbgkExitThread(status, last);
    if (last && !process->SystemProcess)
        PspProcessExit(process);

    KiRundownThreadApcs(&thread->Tcb);

    thread->ExitTime = KiQueryTickSystemTime();
    s = KiAcquireDispatcherLock();
    RemoveEntryList(&thread->Tcb.ThreadListEntry);
    thread->Tcb.Process->ActiveThreads--;
    thread->HasTerminated = TRUE;
    thread->CrossThreadFlags |= 0x1u;
    thread->Tcb.Header.SignalState = 1;
    KiSignalWaiters(&thread->Tcb.Header, 0);
    InsertTailList(&g_dead_threads, &thread->DeadLinks);
    thread->Tcb.State = Terminated;
    KiSwapThread();
    KeBugCheckEx(0x00000001, (ULONG_PTR)thread, 0, 0, 0);
}

void KiTerminateCurrentThread(NTSTATUS status)
{
    PspExitThread(status);
}

NTSTATUS NTAPI NtTerminateThread(HANDLE handle, NTSTATUS exit_status)
{
    if (!handle || handle == NtCurrentThread())
        PspExitThread(exit_status);
    PETHREAD thread;
    NTSTATUS status = PsReferenceThreadHandle(handle, THREAD_TERMINATE, &thread);
    if (!NT_SUCCESS(status))
        return status;
    if (thread == PsCurrentThread()) {
        ObDereferenceObject(thread);
        PspExitThread(exit_status);
    }
    ULONG64 s = KiAcquireDispatcherLock();
    thread->Tcb.Terminating = TRUE;
    thread->ExitStatus = exit_status;
    if (thread->Tcb.State == Waiting)
        KiUnwaitThread(&thread->Tcb, STATUS_KERNEL_APC);
    else if (thread->Tcb.State == Initialized)
        KiReadyThread(&thread->Tcb);
    else
        KiInterruptThread(&thread->Tcb);
    KiReleaseDispatcherLock(s);
    ObDereferenceObject(thread);
    return STATUS_SUCCESS;
}


NTSTATUS NTAPI NtCreateThreadEx(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, HANDLE process_handle,
                                PVOID start, PVOID parameter, ULONG flags, SIZE_T zero_bits, SIZE_T stack_size,
                                SIZE_T max_stack_size, PVOID attribute_list)
{
    PEPROCESS process;
    NTSTATUS status = PsReferenceProcessHandle(process_handle, PROCESS_CREATE_THREAD, &process);
    if (!NT_SUCCESS(status))
        return status;
    /* the descriptor and the attribute list are worked out first, so a refused one starts no thread. */
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    SD_BLOB *sd = nullptr;
    PVOID list = nullptr;
    status = ObCaptureObjectAttributes(attributes, &oa, &name);
    if (NT_SUCCESS(status))
        status = ObComputeSecurity(PsThreadTypeObject, attributes ? &oa : nullptr, nullptr, KeGetPreviousMode(), &sd);
    KiFreeCapturedString(&name);
    if (NT_SUCCESS(status))
        status = PspCaptureThreadAttributes(attribute_list, &list);
    if (!NT_SUCCESS(status)) {
        if (sd)
            SeSdDereference(sd);
        ObDereferenceObject(process);
        return status;
    }
    PETHREAD thread;
    status = PspCreateUserThread(process, start, parameter, flags,
                                 max_stack_size, stack_size, &thread);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(process);
        PspFreeThreadAttributes(list);
        if (sd)
            SeSdDereference(sd);
        return status;
    }
    ObAttachSecurity(thread, sd);
    PspReturnThreadAttributes(list, process, thread);
    ObDereferenceObject(process);
    PspFreeThreadAttributes(list);
    HANDLE h;
    status = ObInsertObject(thread, access ? access : THREAD_ALL_ACCESS, 0, &h);
    if (NT_SUCCESS(status))
        status = ObStoreHandle(handle, h);
    return status;
}

typedef struct _INITIAL_TEB {
  PVOID OldStackBase;
  PVOID OldStackLimit;
  PVOID StackBase;
  PVOID StackLimit;
  PVOID StackAllocationBase;
} INITIAL_TEB, *PINITIAL_TEB;

NTSTATUS NTAPI NtCreateThread(PHANDLE handle, ACCESS_MASK access,
                              POBJECT_ATTRIBUTES attributes,
                              HANDLE process_handle, PCLIENT_ID client_id,
                              PCONTEXT thread_context,
                              PINITIAL_TEB initial_teb,
                              BOOLEAN create_suspended)
{
  if (!handle || !thread_context || !initial_teb)
    return STATUS_INVALID_PARAMETER;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  CONTEXT ctx = {};
  INITIAL_TEB iteb = {};
  if (mode == UserMode) {
    if (!NT_SUCCESS(KiCopyFromUser(&ctx, thread_context, sizeof(ctx))) ||
        !NT_SUCCESS(KiCopyFromUser(&iteb, initial_teb, sizeof(iteb))))
      return STATUS_ACCESS_VIOLATION;
  }
  else {
    ctx = *thread_context;
    iteb = *initial_teb;
  }

  PEPROCESS process;
  NTSTATUS status =
      PsReferenceProcessHandle(process_handle, PROCESS_CREATE_THREAD, &process);
  if (!NT_SUCCESS(status))
    return status;

  OBJECT_ATTRIBUTES oa;
  UNICODE_STRING name;
  SD_BLOB *sd = nullptr;
  status = ObCaptureObjectAttributes(attributes, &oa, &name);
  if (NT_SUCCESS(status)) {
    status = ObComputeSecurity(PsThreadTypeObject,
                               attributes ? &oa : nullptr, nullptr, mode, &sd);
  }
  KiFreeCapturedString(&name);
  if (!NT_SUCCESS(status)) {
    if (sd)
      SeSdDereference(sd);
    ObDereferenceObject(process);
    return status;
  }

  SIZE_T stack_reserve = 0;
  SIZE_T stack_commit = 0;
  if (iteb.StackBase && iteb.StackAllocationBase &&
      (ULONG_PTR)iteb.StackBase > (ULONG_PTR)iteb.StackAllocationBase) {
    stack_reserve = (ULONG_PTR)iteb.StackBase -
                    (ULONG_PTR)iteb.StackAllocationBase;
  }
  if (iteb.StackBase && iteb.StackLimit &&
      (ULONG_PTR)iteb.StackBase > (ULONG_PTR)iteb.StackLimit) {
    stack_commit = (ULONG_PTR)iteb.StackBase - (ULONG_PTR)iteb.StackLimit;
  }
  if (!stack_reserve && iteb.OldStackBase && iteb.OldStackLimit &&
      (ULONG_PTR)iteb.OldStackBase > (ULONG_PTR)iteb.OldStackLimit) {
    stack_reserve = (ULONG_PTR)iteb.OldStackBase -
                    (ULONG_PTR)iteb.OldStackLimit;
    stack_commit = stack_reserve;
  }

#ifdef __x86_64__
  ctx.Rip = (ULONG64)MiUserShadowBindBackingTarget(process, (ULONG_PTR)ctx.Rip);
  ctx.Rcx = (ULONG64)MiUserShadowBindBackingTarget(process, (ULONG_PTR)ctx.Rcx);
  PVOID start = (PVOID)(ULONG_PTR)ctx.Rip;
  PVOID param = (PVOID)(ULONG_PTR)ctx.Rcx;
#else
  PVOID start = (PVOID)(ULONG_PTR)ctx.Pc;
  PVOID param = (PVOID)(ULONG_PTR)ctx.X0;
#endif

  PETHREAD thread = nullptr;
  status = PspCreateUserThread(process, start, param,
                               THREAD_CREATE_FLAGS_CREATE_SUSPENDED,
                               stack_reserve, stack_commit, &thread);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(process);
    if (sd)
      SeSdDereference(sd);
    return status;
  }

  KiContextToTrapFrame(&ctx, thread->Tcb.TrapFrame,
                       ctx.ContextFlags ? ctx.ContextFlags : CONTEXT_FULL,
                       mode);
  if (iteb.StackBase && iteb.StackLimit && thread->Tcb.Teb) {
    PKPROCESS saved = KiCurrentThread()->ApcStateProcess;
    KiAttachProcess(&process->Pcb);
    PTEB teb = (PTEB)thread->Tcb.Teb;
    teb->NtTib.StackBase = iteb.StackBase;
    teb->NtTib.StackLimit = iteb.StackLimit;
    if (iteb.StackAllocationBase)
      teb->DeallocationStack = iteb.StackAllocationBase;
    KiAttachProcess(saved);
  }

  ObAttachSecurity(thread, sd);
  CLIENT_ID cid = thread->Cid;
  ObDereferenceObject(process);

  if (client_id) {
    status = mode == UserMode ? KiCopyToUser(client_id, &cid, sizeof(cid))
                              : (*client_id = cid, STATUS_SUCCESS);
    if (!NT_SUCCESS(status)) {
      ObDereferenceObject(thread);
      return status;
    }
  }

  HANDLE h;
  status = ObInsertObject(thread, access ? access : THREAD_ALL_ACCESS, 0, &h);
  if (NT_SUCCESS(status)) {
    status = ObStoreHandle(handle, h);
    if (NT_SUCCESS(status) && !create_suspended) {
      thread->Tcb.SuspendCount = 0;
      KiStartThread(&thread->Tcb);
    }
  }
  return status;
}

NTSTATUS NTAPI NtResumeThread(HANDLE handle, PULONG previous)
{
    PETHREAD thread;
    NTSTATUS status = PsReferenceThreadHandle(handle, THREAD_RESUME, &thread);
    if (!NT_SUCCESS(status))
        return status;
    if (previous) {
        ULONG zero = 0;
        status = KiCopyToUser(previous, &zero, sizeof(zero));
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(thread);
            return status;
        }
    }
    ULONG64 s = KiAcquireDispatcherLock();
    ULONG old = thread->Tcb.SuspendCount;
    if (old) {
        thread->Tcb.SuspendCount--;
        if (old == 1)
            KeSetEvent(&thread->Tcb.SuspendEvent, 0, FALSE);
        if (old == 1 && thread->Tcb.State == Initialized)
            KiReadyThread(&thread->Tcb);
        else if (old == 1 && thread->Tcb.Suspended)
            KeReleaseSemaphore(&thread->Tcb.SuspendSemaphore, 0, 1, FALSE);
    }
    KiReleaseDispatcherLock(s);
    if (previous)
        status = KiCopyToUser(previous, &old, sizeof(old));
    ObDereferenceObject(thread);
    return status;
}

static void NTAPI suspend_kernel_routine(PKAPC apc, PKNORMAL_ROUTINE *normal, PVOID *context, PVOID *a1, PVOID *a2)
{
}

static void NTAPI suspend_normal_routine(PVOID context, PVOID arg1, PVOID arg2)
{
    PKTHREAD thread = KiCurrentThread();
    ULONG64 state = KiAcquireDispatcherLock();
    if (thread->SuspendApcActive || thread->Terminating ||
        thread->ApcStateProcess != thread->Process) {
        KiReleaseDispatcherLock(state);
        return;
    }
    thread->SuspendApcActive = TRUE;
    KiReleaseDispatcherLock(state);
    if (thread->UserSuspendGate) {
        MX_SUSPEND_GATE gate;
        NTSTATUS status = KiCopyFromUser(&gate, thread->UserSuspendGate, sizeof(gate));
        ULONG pending = NT_SUCCESS(status) && gate.Critical ? 1 : 0;
        if (NT_SUCCESS(status))
            status = KiCopyToUser((PVOID)&((MX_SUSPEND_GATE *)thread->UserSuspendGate)->Pending, &pending, sizeof(pending));
        if (!NT_SUCCESS(status) || pending) {
            thread->SuspendApcActive = FALSE;
            if (!NT_SUCCESS(status))
                PspExitThread(STATUS_ACCESS_VIOLATION);
            return;
        }
    }
    for (;;) {
        state = KiAcquireDispatcherLock();
        if (!thread->SuspendCount || thread->Terminating) {
            thread->Suspended = FALSE;
            thread->SuspendApcActive = FALSE;
            KiReleaseDispatcherLock(state);
            return;
        }
        thread->Suspended = TRUE;
        KeSetEvent(&thread->SuspendEvent, 0, FALSE);
        KiReleaseDispatcherLock(state);
        KeWaitForSingleObject(&thread->SuspendSemaphore, Suspended, UserMode, FALSE, nullptr);
    }
}

void PspCheckForSuspendApc(PKTHREAD thread)
{
    ULONG64 state = KiAcquireDispatcherLock();
    if (thread->SuspendCount && !thread->Terminating && thread->State != Initialized &&
        thread->ApcStateProcess == thread->Process &&
        !thread->SuspendApcActive && !thread->SuspendApc.Inserted) {
        KeInitializeApc(&thread->SuspendApc, thread, OriginalApcEnvironment, suspend_kernel_routine, nullptr,
                        suspend_normal_routine, KernelMode, nullptr);
        KeInsertQueueApc(&thread->SuspendApc, nullptr, nullptr, 0);
    }
    KiReleaseDispatcherLock(state);
}

NTSTATUS PspWaitForSuspension(PETHREAD thread)
{
    for (;;) {
        ULONG64 state = KiAcquireDispatcherLock();
        BOOLEAN terminated = thread->Tcb.Terminating;
        BOOLEAN ready = !thread->Tcb.SuspendCount || thread->Tcb.Suspended || thread->Tcb.State == Initialized ||
                        thread == PsCurrentThread();
        KiReleaseDispatcherLock(state);
        if (terminated) return STATUS_THREAD_IS_TERMINATING;
        if (ready) return STATUS_SUCCESS;
        PVOID objects[2] = {thread, &thread->Tcb.SuspendEvent};
        NTSTATUS status = KeWaitForMultipleObjects(2, objects, WaitAny, Executive, KernelMode, FALSE, nullptr, nullptr);
        if (status != STATUS_WAIT_0 && status != STATUS_WAIT_0 + 1)
            return status;
    }
}

/* PsSuspendThread for the kernel's own use, which a PspResumeThread undoes: the thread stops before user mode. */
NTSTATUS PspSuspendThread(PETHREAD thread)
{
    NTSTATUS status = STATUS_SUCCESS;
    ULONG64 state = KiAcquireDispatcherLock();
    ULONG old = thread->Tcb.SuspendCount;
    if (thread->Tcb.Terminating) {
        status = STATUS_THREAD_IS_TERMINATING;
    } else if (old == 127) {
        status = (NTSTATUS)0xC000004AL;
    } else {
        thread->Tcb.SuspendCount++;
        if (!old)
            KeClearEvent(&thread->Tcb.SuspendEvent);
        PspCheckForSuspendApc(&thread->Tcb);
    }
    KiReleaseDispatcherLock(state);
    return status;
}

void PspResumeThread(PETHREAD thread)
{
    ULONG64 state = KiAcquireDispatcherLock();
    ULONG old = thread->Tcb.SuspendCount;
    if (old) {
        thread->Tcb.SuspendCount--;
        if (old == 1)
            KeSetEvent(&thread->Tcb.SuspendEvent, 0, FALSE);
        if (old == 1 && thread->Tcb.State == Initialized)
            KiReadyThread(&thread->Tcb);
        else if (old == 1 && thread->Tcb.Suspended)
            KeReleaseSemaphore(&thread->Tcb.SuspendSemaphore, 0, 1, FALSE);
    }
    KiReleaseDispatcherLock(state);
}

NTSTATUS NTAPI NtSuspendThread(HANDLE handle, PULONG previous)
{
    PETHREAD thread;
    NTSTATUS status = PsReferenceThreadHandle(handle, THREAD_SUSPEND_RESUME, &thread);
    if (!NT_SUCCESS(status)) return status;
    if (previous) {
        ULONG zero = 0;
        status = KiCopyToUser(previous, &zero, sizeof(zero));
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(thread);
            return status;
        }
    }
    ULONG64 state = KiAcquireDispatcherLock();
    ULONG old = thread->Tcb.SuspendCount;
    if (thread->SystemThread)
        status = STATUS_ACCESS_DENIED;
    else if (thread->Tcb.Terminating)
        status = STATUS_THREAD_IS_TERMINATING;
    else if (old == 127)
        status = (NTSTATUS)0xC000004AL;
    else {
        thread->Tcb.SuspendCount++;
        if (!old)
            KeClearEvent(&thread->Tcb.SuspendEvent);
        PspCheckForSuspendApc(&thread->Tcb);
    }
    KiReleaseDispatcherLock(state);
    if (NT_SUCCESS(status) && previous)
        status = KiCopyToUser(previous, &old, sizeof(old));
    ObDereferenceObject(thread);
    return status;
}

void PspFreezeOtherThreads(PEPROCESS process, BOOLEAN freeze)
{
    PETHREAD self = PsCurrentThread();
    ULONG64 state = KiAcquireDispatcherLock();
    for (PLIST_ENTRY e = process->ThreadListHead.Flink; e != &process->ThreadListHead; e = e->Flink) {
        PETHREAD thread = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
        if (thread == self || thread->SystemThread)
            continue;
        ULONG old = thread->Tcb.SuspendCount;
        if (freeze) {
            if (old >= 127)
                continue;
            thread->Tcb.SuspendCount++;
            if (!old)
                KeClearEvent(&thread->Tcb.SuspendEvent);
            PspCheckForSuspendApc(&thread->Tcb);
        } else if (old) {
            thread->Tcb.SuspendCount--;
            if (old == 1) {
                KeSetEvent(&thread->Tcb.SuspendEvent, 0, FALSE);
                if (thread->Tcb.Suspended)
                    KeReleaseSemaphore(&thread->Tcb.SuspendSemaphore, 0, 1, FALSE);
            }
        }
    }
    KiReleaseDispatcherLock(state);
}

/* suspends or resumes every thread of a process once more, as debuggers do. */
/* every thread of the process, the caller holding a reference to it. */
NTSTATUS PspSuspendResumeProcess(PEPROCESS process, BOOLEAN suspend)
{
    if (process->SystemProcess)
        return STATUS_ACCESS_DENIED;
    if (process->Terminating)
        return STATUS_PROCESS_IS_TERMINATING;
    ULONG64 state = KiAcquireDispatcherLock();
    for (PLIST_ENTRY e = process->ThreadListHead.Flink; e != &process->ThreadListHead; e = e->Flink) {
        PETHREAD thread = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
        if (thread->Tcb.Terminating || thread->SystemThread)
            continue;
        ULONG old = thread->Tcb.SuspendCount;
        if (suspend) {
            if (old >= 127)
                continue;
            thread->Tcb.SuspendCount++;
            if (!old)
                KeClearEvent(&thread->Tcb.SuspendEvent);
            PspCheckForSuspendApc(&thread->Tcb);
        } else if (old) {
            thread->Tcb.SuspendCount--;
            if (old == 1) {
                KeSetEvent(&thread->Tcb.SuspendEvent, 0, FALSE);
                if (thread->Tcb.State == Initialized)
                    KiReadyThread(&thread->Tcb);
                else if (thread->Tcb.Suspended)
                    KeReleaseSemaphore(&thread->Tcb.SuspendSemaphore, 0, 1, FALSE);
            }
        }
    }
    KiReleaseDispatcherLock(state);
    return STATUS_SUCCESS;
}

static NTSTATUS suspend_or_resume_process(HANDLE handle, BOOLEAN suspend)
{
    PEPROCESS process;
    NTSTATUS status = PsReferenceProcessHandle(handle, PROCESS_SUSPEND_RESUME, &process);
    if (!NT_SUCCESS(status))
        return status;
    status = PspSuspendResumeProcess(process, suspend);
    ObDereferenceObject(process);
    return status;
}

NTSTATUS NTAPI PsSuspendProcess(PEPROCESS process)
{
    return PspSuspendResumeProcess(process, TRUE);
}

NTSTATUS NTAPI PsResumeProcess(PEPROCESS process)
{
    return PspSuspendResumeProcess(process, FALSE);
}

NTSTATUS NTAPI NtSuspendProcess(HANDLE handle)
{
    return suspend_or_resume_process(handle, TRUE);
}

NTSTATUS NTAPI NtResumeProcess(HANDLE handle)
{
    return suspend_or_resume_process(handle, FALSE);
}

static NTSTATUS query_thread(HANDLE handle, THREADINFOCLASS klass, PVOID info, ULONG length, PULONG returned);

/*
 * ThreadLastSystemCall, as PspQueryLastCallThread of windows 11 answers it: of another thread that waits in a
 * service it entered from user mode, the first argument and the number of that service, then in the longer form how
 * long it has waited. the wait chain traversal of advapi32 learns the numbers of the waits it knows from it.
 */
static NTSTATUS query_last_call(HANDLE handle, PVOID info, ULONG length, PULONG returned)
{
    PETHREAD thread;
    NTSTATUS status = PsReferenceThreadHandle(handle, THREAD_GET_CONTEXT, &thread);
    if (!NT_SUCCESS(status))
        return status;
    struct {
        ULONG_PTR FirstArgument;
        USHORT SystemCallNumber;
        USHORT Pad[3];
        ULONG64 WaitTime;
    } out = {};
    if (length != 16 && length != 24) {
        status = STATUS_INFO_LENGTH_MISMATCH;
    } else if (thread == PsCurrentThread()) {
        status = STATUS_INVALID_PARAMETER;
    } else {
        ULONG64 s = KiAcquireDispatcherLock();
        BOOLEAN waiting = thread->Tcb.State == Waiting && thread->Tcb.PreviousMode == UserMode;
        out.FirstArgument = thread->Tcb.FirstArgument;
        out.SystemCallNumber = thread->Tcb.SystemCallNumber;
        ULONG since = thread->Tcb.WaitTime;
        KiReleaseDispatcherLock(s);
        status = waiting ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
        out.WaitTime = (ULONG64)KI_CLOCK_TICK_HNS * (ULONG)((ULONG)(KiQueryInterruptTime() / KI_CLOCK_TICK_HNS) - since);
    }
    if (NT_SUCCESS(status)) {
        status = KiCopyToUser(info, &out, length);
        if (NT_SUCCESS(status) && returned)
            KiCopyToUser(returned, &length, sizeof(length));
    }
    ObDereferenceObject(thread);
    return status;
}

static NTSTATUS query_teb_information(HANDLE handle, PVOID info, ULONG length,
                                      PULONG returned)
{
  if (length != 16)
    return STATUS_INFO_LENGTH_MISMATCH;

  struct {
    PVOID TebInformation;
    ULONG TebOffset;
    ULONG BytesToRead;
  } req;
  NTSTATUS status = KiCopyFromUser(&req, info, sizeof(req));
  if (!NT_SUCCESS(status))
    return status;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode && req.BytesToRead) {
    if (!KiIsUserRange(req.TebInformation, req.BytesToRead))
      return STATUS_ACCESS_VIOLATION;
    UCHAR b;
    ULONG_PTR cur = (ULONG_PTR)req.TebInformation;
    ULONG_PTR end = cur + req.BytesToRead - 1;
    for (;;) {
      if (!NT_SUCCESS(KiCopyFromUser(&b, (PVOID)cur, 1)) ||
          !NT_SUCCESS(KiCopyToUser((PVOID)cur, &b, 1)))
        return STATUS_ACCESS_VIOLATION;
      ULONG_PTR next = (cur & ~(ULONG_PTR)(PAGE_SIZE - 1)) + PAGE_SIZE;
      if (next <= cur || next > end)
        break;
      cur = next;
    }
    if (end > (ULONG_PTR)req.TebInformation) {
      if (!NT_SUCCESS(KiCopyFromUser(&b, (PVOID)end, 1)) ||
          !NT_SUCCESS(KiCopyToUser((PVOID)end, &b, 1)))
        return STATUS_ACCESS_VIOLATION;
    }
  }

  PETHREAD thread;
  status = PsReferenceThreadHandle(
      handle, THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, &thread);
  if (!NT_SUCCESS(status))
    return status;

  if (thread->SystemThread || !thread->Tcb.Teb) {
    ObDereferenceObject(thread);
    return STATUS_INVALID_HANDLE;
  }

  PEPROCESS proc = (PEPROCESS)thread->Tcb.Process;
  ULONG max_teb = PspIsWow64Process(proc) ? 12344 : 6264;
  if (!req.BytesToRead || req.TebOffset >= max_teb ||
      req.BytesToRead > max_teb - req.TebOffset) {
    ObDereferenceObject(thread);
    return STATUS_INVALID_PARAMETER;
  }

  PVOID src = (PUCHAR)thread->Tcb.Teb + req.TebOffset;
  if (proc == PsCurrentProcess()) {
    UCHAR buf[256];
    ULONG done = 0;
    while (done < req.BytesToRead) {
      ULONG chunk = req.BytesToRead - done;
      if (chunk > sizeof(buf))
        chunk = sizeof(buf);
      status = KiCopyFromUser(buf, (PUCHAR)src + done, chunk);
      if (!NT_SUCCESS(status))
        break;
      status = KiCopyToUser((PUCHAR)req.TebInformation + done, buf, chunk);
      if (!NT_SUCCESS(status))
        break;
      done += chunk;
    }
  }
  else {
    SIZE_T copied = 0;
    status = MmCopyVirtualMemory(proc, src, PsCurrentProcess(),
                                 req.TebInformation, req.BytesToRead, mode,
                                 &copied);
  }

  ObDereferenceObject(thread);
  if (NT_SUCCESS(status) && returned)
    KiCopyToUser(returned, &req.BytesToRead, sizeof(req.BytesToRead));
  return status;
}

NTSTATUS NTAPI NtQueryInformationThread(HANDLE handle, THREADINFOCLASS klass,
                                        PVOID info, ULONG length,
                                        PULONG returned)
{
  ULONG alignment =
      (ULONG)klass == 38 ? 8 : (ULONG)klass == 49 || length >= 4 ? 4 : 1;
  NTSTATUS status = KiProbeQueryBuffer(info, length, alignment, FALSE);
  if (NT_SUCCESS(status))
    status = KiProbeReturnLength(returned);
  if (!NT_SUCCESS(status))
    return status;

  if ((ULONG)klass == 21)
    return query_last_call(handle, info, length, returned);
  if ((ULONG)klass == 26)
    return query_teb_information(handle, info, length, returned);
  if ((ULONG)klass == 29) {
    PETHREAD thread;
    status = PsReferenceThreadHandle(handle, THREAD_GET_CONTEXT, &thread);
    if (!NT_SUCCESS(status))
      return status;
    status = PspWow64GetContextThread(thread, info, length);
    ObDereferenceObject(thread);
    ULONG size = 0x2CC;
    if (NT_SUCCESS(status) && returned)
      KiCopyToUser(returned, &size, sizeof(size));
    return status;
  }

  PS_CLASS_ANSWER reference;
  if (!PspClassAnswer(PspThreadClassRuns, RTL_NUMBER_OF(PspThreadClassRuns),
                      (ULONG)klass, length, &reference))
    return query_thread(handle, klass, info, length, returned);
  if (reference.Decided) {
    if (returned && reference.Returned != PS_CLASS_NO_LENGTH)
      KiCopyToUser(returned, &reference.Returned, sizeof(ULONG));
    return reference.Status;
  }

  ULONG before = 0;
  BOOLEAN fixed = returned && !reference.Variable;
  if (fixed)
    KiCopyFromUser(&before, returned, sizeof(before));
  status = query_thread(handle, klass, info, length, returned);
  if (status == STATUS_INVALID_INFO_CLASS)
    return PspClassDefault(&reference, info, length, returned);
  if (fixed && NT_SUCCESS(status))
    KiCopyToUser(returned,
                 reference.Returned != PS_CLASS_NO_LENGTH ? &reference.Returned
                                                          : &before,
                 sizeof(ULONG));
  return status;
}

FAST_MUTEX PspSharedSlotLock;

typedef struct {
  KAFFINITY Mask;
  USHORT Group;
  USHORT Reserved[3];
} PS_GROUP_AFFINITY;

/* PsEnterPriorityRegion's in ps/psmore.c: depth, saved priority, saved flag. */
#define PS_THREAD_PRIORITY_REGION_OFFSET 0x5e0u
#define PS_THREAD_SAVED_IOPRIO_OFFSET 0x5e4u
#define PS_THREAD_IOPRIO_BOOSTED_OFFSET 0x5e5u
#define PS_IO_PRIORITY_NORMAL 2u

static ULONG base_io_priority(PETHREAD thread)
{
  const UCHAR *raw = (const UCHAR *)thread;
  return raw[PS_THREAD_IOPRIO_BOOSTED_OFFSET]
           ? raw[PS_THREAD_SAVED_IOPRIO_OFFSET]
           : thread->IoPriority;
}

/* as on windows, a priority region counts only for the thread that asks. */
static ULONG effective_io_priority(PETHREAD thread)
{
  ULONG priority = base_io_priority(thread);
  const volatile LONG *depth =
    (const volatile LONG *)((UCHAR *)thread + PS_THREAD_PRIORITY_REGION_OFFSET);
  if (priority < PS_IO_PRIORITY_NORMAL && thread == PsCurrentThread() && *depth)
    return PS_IO_PRIORITY_NORMAL;
  return priority;
}

static NTSTATUS query_thread(HANDLE handle, THREADINFOCLASS klass, PVOID info, ULONG length, PULONG returned)
{
    NTSTATUS status;
    /* what anyone who can see a thread may know, with the full or the limited right. */
    ACCESS_MASK rights = THREAD_QUERY_INFORMATION;
    switch ((ULONG)klass) {
      case ThreadBasicInformation:
      case ThreadTimes:
      case ThreadPriority:
      case ThreadPriorityBoost:
      case ThreadGroupInformation:
      case ThreadIdealProcessorEx:
      case ThreadIsTerminated:
      case 23:
      case 38:
      case ThreadDynamicCodePolicyInfo:
      case 45:
        rights = THREAD_QUERY_LIMITED_INFORMATION;
        break;
      default:
        break;
    }
    /* ThreadSuspendCount: like windows, an exact length is checked before the handle. */
    if ((ULONG)klass == 35 && length != sizeof(ULONG))
        return STATUS_INFO_LENGTH_MISMATCH;
    PETHREAD thread;
    status = PsReferenceThreadHandle(handle, rights, &thread);
    if (status == STATUS_ACCESS_DENIED && rights != THREAD_QUERY_INFORMATION)
        status = PsReferenceThreadHandle(handle, THREAD_QUERY_INFORMATION, &thread);
    if (!NT_SUCCESS(status))
        return status;
    union {
        THREAD_BASIC_INFORMATION basic;
        PS_GROUP_AFFINITY group;
        ULONG64 times[4];
        ULONG u32;
        PVOID ptr;
    } out;
    ULONG size = 0;
    memset(&out, 0, sizeof(out));
    switch ((ULONG)klass) {
    case ThreadBasicInformation:
        out.basic.ExitStatus = thread->HasTerminated ? thread->ExitStatus : STATUS_PENDING;
        out.basic.TebBaseAddress = thread->Tcb.Teb;
        out.basic.ClientId = thread->Cid;
        out.basic.AffinityMask = thread->Tcb.Affinity;
        out.basic.Priority = thread->Tcb.Priority;
        out.basic.BasePriority = KiQueryBasePriorityThread(&thread->Tcb);
        size = sizeof(out.basic);
        break;
    case ThreadTimes:
        out.times[0] = thread->CreateTime;
        out.times[1] = thread->HasTerminated ? thread->ExitTime : 0;
        /* windows charges whole clock ticks. */
        out.times[2] = thread->Tcb.KernelTime - thread->Tcb.KernelTime % KI_CLOCK_TICK_HNS;
        out.times[3] = thread->Tcb.UserTime - thread->Tcb.UserTime % KI_CLOCK_TICK_HNS;
        size = sizeof(out.times);
        break;
    case ThreadQuerySetWin32StartAddress: {
      PVOID addr = thread->Win32StartAddress;
      if (!thread->SystemThread && addr) {
        PEPROCESS proc = (PEPROCESS)thread->Tcb.Process;
        addr = (PVOID)MiUserShadowBackingToGenuine(proc, (ULONG_PTR)addr);
      }
      out.ptr = addr;
      size = sizeof(PVOID);
      break;
    }
    case ThreadPriority:
        out.u32 = (ULONG)thread->Tcb.BasePriority;
        size = sizeof(ULONG);
        break;
    case ThreadPriorityBoost:
        out.u32 = thread->Tcb.DisableBoost;
        size = sizeof(ULONG);
        break;
    case ThreadGroupInformation:
      out.group.Mask = thread->Tcb.Affinity;
      size = sizeof(out.group);
      break;
    case ThreadIdealProcessorEx:
        /* a processor number: the group, the processor and a reserved byte. */
        out.u32 = (ULONG)thread->Tcb.IdealProcessor << 16;
        size = sizeof(ULONG);
        break;
    case ThreadIsTerminated:
        out.u32 = thread->HasTerminated;
        size = sizeof(ULONG);
        break;
    case ThreadHideFromDebugger:
      out.u32 = thread->HideFromDebugger;
      size = 1;
      break;
    case 18:
      out.u32 = thread->BreakOnTermination ? 1 : 0;
      size = sizeof(ULONG);
      break;
    case 22: /* ThreadIoPriority */
        out.u32 = base_io_priority(thread);
        size = sizeof(ULONG);
        break;
    case 23: { /* ThreadCycleTime */
        if (length != 16) {
          status = STATUS_INFO_LENGTH_MISMATCH;
          break;
        }
        ULONG64 ts = 0;
        out.times[0] = KeQueryTotalCycleTimeThread(&thread->Tcb, &ts);
        out.times[1] = ts;
        size = 16;
        break;
    }
    case 24: /* ThreadPagePriority */
        out.u32 = thread->PagePriority;
        size = sizeof(ULONG);
        break;
    case 25: /* ThreadActualBasePriority */
        out.u32 = (ULONG)thread->Tcb.BasePriority;
        size = sizeof(ULONG);
        break;
    case 38: {
      ExAcquireFastMutex(&PspSharedSlotLock);
      USHORT nbytes = thread->ThreadName.Length;
      ULONG need = nbytes ? (ULONG)sizeof(UNICODE_STRING) + nbytes +
                                sizeof(WCHAR)
                          : (ULONG)sizeof(UNICODE_STRING);
      PWSTR copy = nullptr;
      if (nbytes && length >= need) {
        copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, nbytes + sizeof(WCHAR),
                               KI_TAG('P', 's', 'T', 'n'));
        if (copy) {
          memcpy(copy, thread->ThreadName.Buffer, nbytes);
          copy[nbytes / sizeof(WCHAR)] = 0;
        }
      }
      ExReleaseFastMutex(&PspSharedSlotLock);
      ObDereferenceObject(thread);

      if (returned)
        KiCopyToUser(returned, &need, sizeof(need));
      if (length < need) {
        if (copy)
          ExFreePool(copy);
        return STATUS_BUFFER_TOO_SMALL;
      }
      if (nbytes && !copy)
        return STATUS_INSUFFICIENT_RESOURCES;

      UNICODE_STRING us = {
          nbytes,
          nbytes ? (USHORT)(nbytes + sizeof(WCHAR)) : 0,
          (PWSTR)((PUCHAR)info + sizeof(UNICODE_STRING)),
      };
      status = KiCopyToUser(info, &us, sizeof(us));
      if (NT_SUCCESS(status) && copy)
        status = KiCopyToUser(us.Buffer, copy, nbytes + sizeof(WCHAR));
      if (copy)
        ExFreePool(copy);
      return status;
    }
    case ThreadDynamicCodePolicyInfo:
      out.u32 = thread->DynamicCodeAllowed ? 1 : 0;
      size = sizeof(ULONG);
      break;
    case 45:
      out.u32 = 0;
      size = sizeof(ULONG);
      break;
    case 54:
        out.u32 = effective_io_priority(thread);
        size = sizeof(ULONG);
        break;
    case 55: /* only a job caps it, and no job here has that limit. */
        out.u32 = thread->PagePriority;
        size = sizeof(ULONG);
        break;
    case 36: /* ThreadHeterogeneousCpuPolicy: dynamic. */
        out.u32 = 5;
        size = sizeof(ULONG);
        break;
    case 59: {
      ULONG64 seq = thread->ListSequence ? thread->ListSequence : 1ull;
      ULONG idx = (ULONG)seq;
      ULONG gen = (ULONG)(seq >> 32) + 1u;
      if (!idx)
        idx = 1u;
      out.times[0] = ((ULONG64)gen << 32) | (ULONG64)idx;
      size = sizeof(ULONG64);
      break;
    }
    case 35: /* ThreadSuspendCount */
        out.u32 = thread->Tcb.SuspendCount;
        size = sizeof(ULONG);
        break;
    case ThreadAmILastThread: {
        PEPROCESS process = (PEPROCESS)KiCurrentThread()->Process;
        out.u32 = process->ThreadCount <= 1;
        size = sizeof(ULONG);
        break;
    }
    case 57: {
        /* a thread asks for itself only, and gets a slot of 64 bytes in a page of
           zeros mapped once into its process, the same slot each time. */
        if (thread != PsCurrentThread()) {
            status = STATUS_NOT_SUPPORTED;
            break;
        }
        status = PspAssignSharedSlot(PsCurrentProcess(), thread);
        out.ptr = thread->SharedSlot;
        size = sizeof(PVOID);
        break;
    }
    default:
        status = STATUS_INVALID_INFO_CLASS;
        break;
    }
    if (NT_SUCCESS(status)) {
      if (length != size)
        status = STATUS_INFO_LENGTH_MISMATCH;
      else
        status = KiCopyToUser(info, &out, size);
      if (returned && NT_SUCCESS(status))
        KiCopyToUser(returned, &size, sizeof(size));
    }
    ObDereferenceObject(thread);
    return status;
}

#define TLS_MINIMUM_AVAILABLE 64
#define TLS_EXPANSION_SLOTS 1024

/* ThreadZeroTlsCell: TlsFree clears the slot it frees in the teb of every thread of the process. */
static NTSTATUS zero_tls_cell(PEPROCESS process, ULONG index)
{
    if (index >= TLS_MINIMUM_AVAILABLE + TLS_EXPANSION_SLOTS)
        return STATUS_INVALID_PARAMETER;
    if (process->Machine == IMAGE_FILE_MACHINE_I386)
        return STATUS_SUCCESS;
    ULONG capacity = (ULONG)process->ThreadCount + 16, count = 0;
    PVOID *tebs = ExAllocatePool2(POOL_FLAG_NON_PAGED, capacity * sizeof(PVOID), KI_TAG('P', 's', 'T', 'z'));
    if (!tebs)
        return STATUS_INSUFFICIENT_RESOURCES;
    ULONG64 state = KiAcquireDispatcherLock();
    for (PLIST_ENTRY e = process->ThreadListHead.Flink; e != &process->ThreadListHead && count < capacity; e = e->Flink) {
        PETHREAD thread = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
        if (thread->Tcb.Teb && !thread->Tcb.Terminating)
            tebs[count++] = thread->Tcb.Teb;
    }
    KiReleaseDispatcherLock(state);
    PVOID zero = nullptr;
    for (ULONG i = 0; i < count; i++) {
        PTEB teb = tebs[i];
        if (index < TLS_MINIMUM_AVAILABLE) {
            KiCopyToUser(&teb->TlsSlots[index], &zero, sizeof(zero));
            continue;
        }
        PVOID *expansion = nullptr;
        if (NT_SUCCESS(KiCopyFromUser(&expansion, &teb->TlsExpansionSlots, sizeof(expansion))) && expansion)
            KiCopyToUser(&expansion[index - TLS_MINIMUM_AVAILABLE], &zero, sizeof(zero));
    }
    ExFreePool(tebs);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtSetInformationThread(HANDLE handle, THREADINFOCLASS klass,
                                      PVOID info, ULONG length)
{
  if (klass == ThreadImpersonationToken)
    return SepSetThreadToken(handle, info, length);
  if (klass == ThreadDynamicCodePolicyInfo)
    return PspSetThreadDynamicCodePolicy(handle, info, length);
  if (klass == ThreadQuerySetWin32StartAddress)
    return STATUS_INVALID_PARAMETER;
  if (klass == ThreadHideFromDebugger && length != 0)
    return STATUS_INFO_LENGTH_MISMATCH;
  if ((ULONG)klass == 29) {
    PETHREAD thread;
    NTSTATUS status = PsReferenceThreadHandle(handle, THREAD_SET_CONTEXT,
                                              &thread);
    if (!NT_SUCCESS(status))
      return status;
    status = PspWow64SetContextThread(thread, info, length);
    ObDereferenceObject(thread);
    return status;
  }

  if ((ULONG)klass == 18) {
    ULONG flag;
    if (length != sizeof(flag))
      return STATUS_INFO_LENGTH_MISMATCH;
    NTSTATUS status = KiCopyFromUser(&flag, info, sizeof(flag));
    if (!NT_SUCCESS(status))
      return status;
    if (!SepSinglePrivilegeCheck(SE_DEBUG_PRIVILEGE, KeGetPreviousMode()))
      return STATUS_PRIVILEGE_NOT_HELD;
    PETHREAD thread;
    status = PsReferenceThreadHandle(handle, THREAD_SET_INFORMATION, &thread);
    if (!NT_SUCCESS(status))
      return status;
    thread->BreakOnTermination = flag != 0;
    ObDereferenceObject(thread);
    return STATUS_SUCCESS;
  }

  if ((ULONG)klass == 22) {
    ULONG64 io_prio = 0;
    if (length != sizeof(ULONG) && length != sizeof(ULONG64))
      return STATUS_INFO_LENGTH_MISMATCH;
    NTSTATUS status = KiCopyFromUser(&io_prio, info, length);
    if (!NT_SUCCESS(status))
      return status;
    ULONG val = (ULONG)io_prio;
    if (val >= 4)
      return STATUS_INVALID_PARAMETER;
    if (val >= 3 && !SepSinglePrivilegeCheck(SE_INC_BASE_PRIORITY_PRIVILEGE,
                                             KeGetPreviousMode()))
      return STATUS_PRIVILEGE_NOT_HELD;
    PETHREAD thread;
    status = PsReferenceThreadHandle(handle, THREAD_SET_INFORMATION, &thread);
    if (!NT_SUCCESS(status))
      return status;
    thread->IoPriority = (UCHAR)val;
    ObDereferenceObject(thread);
    return STATUS_SUCCESS;
  }

  if ((ULONG)klass == 24) {
    ULONG page_prio;
    if (length != sizeof(page_prio))
      return STATUS_INFO_LENGTH_MISMATCH;
    NTSTATUS status = KiCopyFromUser(&page_prio, info, sizeof(page_prio));
    if (!NT_SUCCESS(status))
      return status;
    if (page_prio > 5)
      return STATUS_INVALID_PARAMETER;
    PETHREAD thread;
    status = PsReferenceThreadHandle(handle, THREAD_SET_INFORMATION, &thread);
    if (!NT_SUCCESS(status))
      return status;
    thread->PagePriority = (UCHAR)page_prio;
    ObDereferenceObject(thread);
    return STATUS_SUCCESS;
  }

  if ((ULONG)klass == 38) {
    UNICODE_STRING us;
    if (length != sizeof(us))
      return STATUS_INFO_LENGTH_MISMATCH;
    NTSTATUS status = KiCopyFromUser(&us, info, sizeof(us));
    if (!NT_SUCCESS(status))
      return status;
    if ((us.Length & 1) || us.Length > us.MaximumLength)
      return STATUS_INVALID_PARAMETER;
    PWSTR copy = nullptr;
    if (us.Length) {
      copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, us.Length + sizeof(WCHAR),
                             KI_TAG('P', 's', 'T', 'n'));
      if (!copy)
        return STATUS_INSUFFICIENT_RESOURCES;
      status = KiCopyFromUser(copy, us.Buffer, us.Length);
      if (!NT_SUCCESS(status)) {
        ExFreePool(copy);
        return status;
      }
      copy[us.Length / sizeof(WCHAR)] = 0;
    }
    PETHREAD thread;
    status = PsReferenceThreadHandle(handle, THREAD_SET_LIMITED_INFORMATION,
                                     &thread);
    if (!NT_SUCCESS(status)) {
      if (copy)
        ExFreePool(copy);
      return status;
    }
    ExAcquireFastMutex(&PspSharedSlotLock);
    PWSTR old = thread->ThreadName.Buffer;
    thread->ThreadName.Buffer = copy;
    thread->ThreadName.Length = us.Length;
    thread->ThreadName.MaximumLength =
        copy ? (USHORT)(us.Length + sizeof(WCHAR)) : 0;
    ExReleaseFastMutex(&PspSharedSlotLock);
    if (old)
      ExFreePool(old);
    ObDereferenceObject(thread);
    return STATUS_SUCCESS;
  }

  ACCESS_MASK rights = THREAD_SET_INFORMATION;
  ULONG want = 0;
  switch ((ULONG)klass) {
    case ThreadPriority:
    case ThreadBasePriority:
    case ThreadPriorityBoost:
    case ThreadIdealProcessor:
    case ThreadIdealProcessorEx:
    case ThreadZeroTlsCell:
      want = sizeof(ULONG);
      break;
    case ThreadAffinityMask:
      want = sizeof(ULONG64);
      break;
    case ThreadGroupInformation:
      want = sizeof(PS_GROUP_AFFINITY);
      break;
    case ThreadEnableAlignmentFaultFixup:
      want = sizeof(BOOLEAN);
      break;
    case ThreadHideFromDebugger:
    case MX_THREAD_SUSPEND_GATE:
      break;
    default:
      return STATUS_INVALID_INFO_CLASS;
  }

  if (klass != ThreadIdealProcessor && klass != ThreadIdealProcessorEx &&
      klass != ThreadGroupInformation &&
      klass != ThreadEnableAlignmentFaultFixup && want)
    rights = THREAD_SET_LIMITED_INFORMATION;

  union {
    ULONG64 scalar;
    PS_GROUP_AFFINITY group;
  } input = {};
  if (want) {
    if (length != want)
      return STATUS_INFO_LENGTH_MISMATCH;
    if (!NT_SUCCESS(KiCopyFromUser(&input, info, want)))
      return STATUS_ACCESS_VIOLATION;
  }

  ULONG64 value = input.scalar;
  PETHREAD thread;
  NTSTATUS status = PsReferenceThreadHandle(handle, rights, &thread);
  if (status == STATUS_ACCESS_DENIED && rights != THREAD_SET_INFORMATION)
    status = PsReferenceThreadHandle(handle, THREAD_SET_INFORMATION, &thread);
  if (!NT_SUCCESS(status))
    return status;

  if ((ULONG)klass == MX_THREAD_SUSPEND_GATE) {
    PVOID gate = nullptr;
    MX_SUSPEND_GATE values;
    if (thread != PsCurrentThread()) {
      status = STATUS_ACCESS_DENIED;
    }
    else if (length != sizeof(gate)) {
      status = STATUS_INFO_LENGTH_MISMATCH;
    }
    else {
      status = KiCopyFromUser(&gate, info, sizeof(gate));
      if (NT_SUCCESS(status) && gate) {
        status = KiCopyFromUser(&values, gate, sizeof(values));
        ULONG pending = 0;
        if (NT_SUCCESS(status))
          status = KiCopyToUser((PVOID)&((MX_SUSPEND_GATE *)gate)->Pending,
                                &pending, sizeof(pending));
      }
      if (NT_SUCCESS(status))
        thread->Tcb.UserSuspendGate = gate;
    }
  }
  else if (klass == ThreadZeroTlsCell) {
    PEPROCESS process = CONTAINING_RECORD(thread->Tcb.Process, EPROCESS, Pcb);
    status = process == PsCurrentProcess()
                 ? zero_tls_cell(process, (ULONG)value)
                 : STATUS_ACCESS_DENIED;
  }
  else if (klass == ThreadHideFromDebugger) {
    thread->HideFromDebugger = TRUE;
    thread->CrossThreadFlags |= 0x4u;
  }
  else if (klass == ThreadPriority) {
    LONG priority = (LONG)(ULONG)value;
    if (priority < 1 || priority > 31)
      status = STATUS_INVALID_PARAMETER;
    else if (priority >= 16 &&
             !SepSinglePrivilegeCheck(SE_INC_BASE_PRIORITY_PRIVILEGE,
                                      KeGetPreviousMode()))
      status = STATUS_PRIVILEGE_NOT_HELD;
    else
      KiSetDynamicPriorityThread(&thread->Tcb, priority);
  }
  else if (klass == ThreadBasePriority) {
    LONG increment = (LONG)(ULONG)value;
    if ((increment < -2 || increment > 2) && increment != 16 &&
        increment != -16)
      status = STATUS_INVALID_PARAMETER;
    else
      KiSetBasePriorityThread(&thread->Tcb, increment);
  }
  else if (klass == ThreadPriorityBoost) {
    thread->Tcb.DisableBoost = (ULONG)value != 0;
  }
  else if (klass == ThreadEnableAlignmentFaultFixup) {
    thread->Tcb.AutoAlignment = (UCHAR)value != 0;
  }
  else if (klass == ThreadAffinityMask) {
    PEPROCESS process = (PEPROCESS)thread->Tcb.Process;
    value &= KiAllProcessors();
    if (!value || (value & ~KiProcessAffinity(&process->Pcb)))
      status = STATUS_INVALID_PARAMETER;
    else
      KiSetAffinityThread(&thread->Tcb, value);
  }
  else if (klass == ThreadGroupInformation) {
    PS_GROUP_AFFINITY *group = &input.group;
    KAFFINITY active = KiAllProcessors();
    if (group->Group || group->Reserved[0] || group->Reserved[1] ||
        group->Reserved[2] || (group->Mask & ~active)) {
      status = STATUS_INVALID_PARAMETER;
    }
    else {
      /* An empty group mask restores all active processors in the group. */
      KiSetAffinityThread(&thread->Tcb, group->Mask ? group->Mask : active);
    }
  }
  else if (klass == ThreadIdealProcessor) {
    ULONG ideal = (ULONG)value;
    if (ideal > 64) {
      status = STATUS_INVALID_PARAMETER;
    }
    else {
      status = (NTSTATUS)thread->Tcb.IdealProcessor;
      if (ideal < KeNumberProcessors)
        thread->Tcb.IdealProcessor = (UCHAR)ideal;
    }
  }
  else if (klass == ThreadIdealProcessorEx) {
    USHORT group = (USHORT)value;
    UCHAR number = (UCHAR)(value >> 16);
    if (group || number >= KeNumberProcessors) {
      status = STATUS_INVALID_PARAMETER;
    }
    else {
      ULONG previous = (ULONG)thread->Tcb.IdealProcessor << 16;
      thread->Tcb.IdealProcessor = number;
      status = KiCopyToUser(info, &previous, sizeof(previous));
    }
  }
  else {
    status = STATUS_INVALID_INFO_CLASS;
  }

  ObDereferenceObject(thread);
  return status;
}

NTSTATUS NTAPI NtYieldExecution(void)
{
    LARGE_INTEGER zero = {};
    return KeDelayExecutionThread(UserMode, FALSE, &zero);
}

NTSTATUS NTAPI NtDelayExecution(BOOLEAN alertable, PLARGE_INTEGER interval)
{
    LARGE_INTEGER t;
    if (!NT_SUCCESS(KiCopyFromUser(&t, interval, sizeof(t))))
        return STATUS_ACCESS_VIOLATION;
    NTSTATUS status = KeDelayExecutionThread(UserMode, alertable, &t);
    return status == STATUS_NO_YIELD_PERFORMED ? STATUS_SUCCESS : status;
}

NTSTATUS NTAPI NtAlertThread(HANDLE handle)
{
    PETHREAD thread;
    NTSTATUS status = PsReferenceThreadHandle(handle, 0, &thread);
    if (!NT_SUCCESS(status))
        return status;
    ULONG64 s = KiAcquireDispatcherLock();
    thread->Tcb.Alerted[UserMode] = TRUE;
    if (thread->Tcb.State == Waiting && thread->Tcb.Alertable)
        KiUnwaitThread(&thread->Tcb, STATUS_ALERTED);
    KiReleaseDispatcherLock(s);
    ObDereferenceObject(thread);
    return STATUS_SUCCESS;
}


/*
 * thread parking, as on windows 8 and later, which ntdll builds address waits, srw locks and condition variables
 * on. an alert sent before the wait is kept, so waking never races with going to sleep.
 */
NTSTATUS NTAPI NtAlertThreadByThreadId(HANDLE id)
{
    PETHREAD thread;
    NTSTATUS status = PsLookupThreadByThreadId(id, &thread);
    if (!NT_SUCCESS(status))
        return status;
    if (thread->Tcb.Process == KiCurrentThread()->Process)
        KeSetEvent(&thread->Tcb.AlertByIdEvent, 0, FALSE);
    else
        status = STATUS_ACCESS_DENIED;
    ObDereferenceObject(thread);
    return status;
}

/*
 * the locks of the ntdll of windows 11 wake with this one and name the lock. the pointer
 * is never read, not even a bad one, and the rest is NtAlertThreadByThreadId.
 */
NTSTATUS NTAPI NtAlertThreadByThreadIdEx(HANDLE id, PVOID lock)
{
    return NtAlertThreadByThreadId(id);
}

NTSTATUS NTAPI NtAlertResumeThread(HANDLE handle, PULONG previous)
{
  PETHREAD thread;
  NTSTATUS status = PsReferenceThreadHandle(handle, THREAD_SUSPEND_RESUME,
                                            &thread);
  if (!NT_SUCCESS(status))
    return status;

  ULONG64 s = KiAcquireDispatcherLock();
  thread->Tcb.Alerted[UserMode] = TRUE;
  if (thread->Tcb.State == Waiting && thread->Tcb.Alertable)
    KiUnwaitThread(&thread->Tcb, STATUS_ALERTED);
  ULONG old = thread->Tcb.SuspendCount;
  if (old) {
    thread->Tcb.SuspendCount--;
    if (old == 1)
      KeSetEvent(&thread->Tcb.SuspendEvent, 0, FALSE);
    if (old == 1 && thread->Tcb.State == Initialized)
      KiReadyThread(&thread->Tcb);
    else if (old == 1 && thread->Tcb.Suspended)
      KeReleaseSemaphore(&thread->Tcb.SuspendSemaphore, 0, 1, FALSE);
  }
  KiReleaseDispatcherLock(s);
  ObDereferenceObject(thread);

  if (previous) {
    if (KeGetPreviousMode() == UserMode)
      return KiCopyToUser(previous, &old, sizeof(old));
    *previous = old;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtAlertMultipleThreadByThreadId(HANDLE *thread_ids, ULONG count,
                                               PVOID lock, ULONG flags)
{
  (void)lock;
  if (flags)
    return STATUS_INVALID_PARAMETER;
  if (!count)
    return STATUS_SUCCESS;
  if (count > 1024 || !thread_ids)
    return STATUS_INVALID_PARAMETER;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  NTSTATUS status = STATUS_SUCCESS;
  for (ULONG i = 0; i < count; i++) {
    HANDLE tid = nullptr;
    if (mode == UserMode) {
      status = KiCopyFromUser(&tid, &thread_ids[i], sizeof(tid));
      if (!NT_SUCCESS(status))
        break;
    }
    else {
      tid = thread_ids[i];
    }
    NtAlertThreadByThreadId(tid);
  }
  return status;
}

typedef struct _THREAD_STATE_CHANGE {
  PETHREAD Thread;
  BOOLEAN Active;
} THREAD_STATE_CHANGE;

static POBJECT_TYPE g_thread_state_type;
static EX_PUSH_LOCK g_thread_state_lock;

static void thread_state_delete(PVOID obj)
{
  THREAD_STATE_CHANGE *sc = (THREAD_STATE_CHANGE *)obj;
  if (sc->Thread)
    ObDereferenceObject(sc->Thread);
}

static POBJECT_TYPE ensure_thread_state_type(void)
{
  POBJECT_TYPE t = __atomic_load_n(&g_thread_state_type, __ATOMIC_ACQUIRE);
  if (t)
    return t;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_thread_state_lock);
  t = g_thread_state_type;
  if (!t) {
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = STANDARD_RIGHTS_ALL | 0xFFFF;
    init.DeleteProcedure = thread_state_delete;
    ObSetGenericMapping(&init, STANDARD_RIGHTS_READ, STANDARD_RIGHTS_WRITE,
                        STANDARD_RIGHTS_EXECUTE, STANDARD_RIGHTS_ALL | 0xFFFF);
    t = ObCreateObjectType(L"ThreadStateChange", &init);
    __atomic_store_n(&g_thread_state_type, t, __ATOMIC_RELEASE);
  }
  ExfReleasePushLockExclusive(&g_thread_state_lock);
  KeLeaveCriticalRegion();
  return t;
}

NTSTATUS NTAPI NtCreateThreadStateChange(PHANDLE handle, ACCESS_MASK access,
                                         POBJECT_ATTRIBUTES attributes,
                                         HANDLE thread_handle, ULONG64 flags)
{
  if (!handle || flags)
    return STATUS_INVALID_PARAMETER;
  POBJECT_TYPE type = ensure_thread_state_type();
  if (!type)
    return STATUS_INSUFFICIENT_RESOURCES;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  PETHREAD thread = nullptr;
  NTSTATUS status = PsReferenceThreadHandle(thread_handle,
                                            THREAD_SUSPEND_RESUME, &thread);
  if (!NT_SUCCESS(status))
    return status;

  OBJECT_ATTRIBUTES oa;
  UNICODE_STRING name = {};
  status = ObCaptureObjectAttributes(attributes, &oa, &name);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(thread);
    return status;
  }

  THREAD_STATE_CHANGE *sc = nullptr;
  status = ObCreateObject(type, attributes ? &oa : nullptr, mode, sizeof(*sc),
                          (PVOID *)&sc);
  if (!NT_SUCCESS(status)) {
    KiFreeCapturedString(&name);
    ObDereferenceObject(thread);
    return status;
  }
  sc->Thread = thread;
  sc->Active = FALSE;

  HANDLE h = nullptr;
  ACCESS_MASK granted = access ? access : (STANDARD_RIGHTS_ALL | 0xFFFF);
  status = ObInsertObjectNamed(sc, attributes ? &oa : nullptr, granted, mode,
                               &h);
  KiFreeCapturedString(&name);
  if (NT_SUCCESS(status))
    status = ObStoreHandle(handle, h);
  return status;
}

NTSTATUS NTAPI NtChangeThreadState(HANDLE state_handle, HANDLE thread_handle,
                                   ULONG action, PVOID ext_info,
                                   SIZE_T ext_len, ULONG64 flags)
{
  (void)ext_info;
  (void)ext_len;
  if (flags)
    return STATUS_INVALID_PARAMETER;
  POBJECT_TYPE type = ensure_thread_state_type();
  if (!type)
    return STATUS_INVALID_HANDLE;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  THREAD_STATE_CHANGE *sc = nullptr;
  NTSTATUS status = ObReferenceHandleFor(state_handle, 0, type, mode,
                                         (PVOID *)&sc);
  if (!NT_SUCCESS(status))
    return status;

  PETHREAD target = nullptr;
  status = PsReferenceThreadHandle(thread_handle, THREAD_SUSPEND_RESUME,
                                   &target);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(sc);
    return status;
  }
  if (target != sc->Thread) {
    ObDereferenceObject(target);
    ObDereferenceObject(sc);
    return STATUS_INVALID_PARAMETER;
  }
  ObDereferenceObject(target);

  if (action == 0) {
    if (!sc->Active) {
      sc->Active = TRUE;
      status = NtSuspendThread(thread_handle, nullptr);
    }
  }
  else if (action == 1) {
    if (sc->Active) {
      sc->Active = FALSE;
      status = NtResumeThread(thread_handle, nullptr);
    }
  }
  else {
    status = STATUS_INVALID_PARAMETER;
  }

  ObDereferenceObject(sc);
  return status;
}

NTSTATUS NTAPI NtWaitForAlertByThreadId(PVOID hint, PLARGE_INTEGER timeout)
{
    LARGE_INTEGER t;
    if (timeout && !NT_SUCCESS(KiCopyFromUser(&t, timeout, sizeof(t))))
        return STATUS_ACCESS_VIOLATION;
    NTSTATUS status = KeWaitForSingleObject(&KiCurrentThread()->AlertByIdEvent, WrAlertByThreadId, UserMode, FALSE,
                                            timeout ? &t : nullptr);
    return status == STATUS_WAIT_0 ? STATUS_ALERTED : status;
}

static void NTAPI user_apc_rundown(PKAPC apc)
{
  ExFreePool(apc);
}

static void NTAPI user_apc_kernel_routine(PKAPC apc, PKNORMAL_ROUTINE *normal,
                                          PVOID *context, PVOID *a1, PVOID *a2)
{
  ExFreePool(apc);
}

#define QUEUE_USER_APC_FLAGS_SPECIAL_USER_APC       0x00000001u
#define QUEUE_USER_APC_FLAGS_CALLBACK_DATA_CONTEXT  0x00010000u

NTSTATUS NTAPI NtQueueApcThreadEx2(HANDLE handle, HANDLE reserve, ULONG flags,
                                   PPS_APC_ROUTINE routine, PVOID arg1,
                                   PVOID arg2, PVOID arg3)
{
  if (flags & ~(QUEUE_USER_APC_FLAGS_SPECIAL_USER_APC |
                QUEUE_USER_APC_FLAGS_CALLBACK_DATA_CONTEXT)) {
    return STATUS_INVALID_PARAMETER;
  }
  BOOLEAN special = (flags & QUEUE_USER_APC_FLAGS_SPECIAL_USER_APC) != 0;
  if (special && reserve)
    return STATUS_INVALID_PARAMETER;

  PETHREAD thread;
  NTSTATUS status = PsReferenceThreadHandle(handle, THREAD_SET_CONTEXT,
                                            &thread);
  if (!NT_SUCCESS(status))
    return status;
  if (thread->SystemThread || reserve) {
    ObDereferenceObject(thread);
    return STATUS_INVALID_HANDLE;
  }

  PKAPC apc = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(KAPC),
                              KI_TAG('P', 's', 'A', 'p'));
  if (!apc) {
    ObDereferenceObject(thread);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  KeInitializeApc(apc, &thread->Tcb, OriginalApcEnvironment,
                  special ? KeSpecialUserApcKernelRoutine
                          : user_apc_kernel_routine,
                  user_apc_rundown, (PKNORMAL_ROUTINE)routine,
                  special ? KernelMode : UserMode, arg1);
  if (flags & QUEUE_USER_APC_FLAGS_CALLBACK_DATA_CONTEXT)
    apc->SpareByte0 |= 1u;

  if (!KeInsertQueueApc(apc, arg2, arg3, 0)) {
    ExFreePool(apc);
    status = STATUS_UNSUCCESSFUL;
  }
  ObDereferenceObject(thread);
  return status;
}

NTSTATUS NTAPI NtQueueApcThread(HANDLE handle, PPS_APC_ROUTINE routine,
                                PVOID arg1, PVOID arg2, PVOID arg3)
{
  return NtQueueApcThreadEx2(handle, nullptr, 0, routine, arg1, arg2, arg3);
}

/* the second argument is a reserve object, or 1 for a special user apc. */
NTSTATUS NTAPI NtQueueApcThreadEx(HANDLE handle, HANDLE option, PPS_APC_ROUTINE routine, PVOID arg1, PVOID arg2,
                                  PVOID arg3)
{
    if ((ULONG_PTR)option == QUEUE_USER_APC_FLAGS_SPECIAL_USER_APC)
        return NtQueueApcThreadEx2(handle, nullptr, QUEUE_USER_APC_FLAGS_SPECIAL_USER_APC, routine, arg1, arg2, arg3);
    return NtQueueApcThreadEx2(handle, option, 0, routine, arg1, arg2, arg3);
}

typedef struct KCONTINUE_ARGUMENT {
    ULONG ContinueType; /* unwind, resume, long jump or set, which only the shadow stack tells apart. */
    ULONG ContinueFlags;
    ULONG64 Reserved[2];
} KCONTINUE_ARGUMENT;

#define KCONTINUE_LAST 4
#define KCONTINUE_FLAG_TEST_ALERT 0x1
#define KCONTINUE_FLAG_DELIVER_APC 0x2

/*
 * the argument is NtContinue's alert flag, or a KCONTINUE_ARGUMENT. KiUserApcDispatcher passes the one the kernel
 * left in its frame and starts over when this returns success with the next apc in that frame. here the next apc
 * gets a frame of its own from the same stack pointer as the thread returns to user mode, which comes to the same.
 */
NTSTATUS NTAPI NtContinueEx(PCONTEXT context, PVOID argument)
{
    if ((ULONG_PTR)argument < 0x10000)
        return NtContinue(context, (BOOLEAN)(ULONG_PTR)argument);
    KCONTINUE_ARGUMENT arg;
    if (!NT_SUCCESS(KiCopyFromUser(&arg, argument, sizeof(arg))))
        return STATUS_ACCESS_VIOLATION;
    if (arg.ContinueType >= KCONTINUE_LAST || (arg.ContinueFlags & ~(KCONTINUE_FLAG_TEST_ALERT | KCONTINUE_FLAG_DELIVER_APC)))
        return STATUS_INVALID_PARAMETER;
  return NtContinue(context,
                    (arg.ContinueFlags & KCONTINUE_FLAG_TEST_ALERT) != 0);
}

HANDLE NTAPI PsGetThreadId(PETHREAD thread)
{
    return thread->Cid.UniqueThread;
}

HANDLE NTAPI PsGetThreadProcessId(PETHREAD thread)
{
    return thread->Cid.UniqueProcess;
}

PEPROCESS NTAPI PsGetThreadProcess(PETHREAD thread)
{
    return (PEPROCESS)thread->Tcb.Process;
}

PVOID NTAPI PsGetThreadWin32Thread(PETHREAD thread)
{
    return thread->Tcb.Win32Thread;
}

PVOID NTAPI PsGetCurrentThreadWin32Thread(void)
{
    return KiCurrentThread()->Win32Thread;
}

PVOID NTAPI PsSetThreadWin32Thread(PETHREAD thread, PVOID win32, PVOID old_win32)
{
    PVOID old = thread->Tcb.Win32Thread;
    thread->Tcb.Win32Thread = win32;
    return old;
}

PVOID NTAPI PsGetThreadTeb(PETHREAD thread)
{
    return thread->Tcb.Teb;
}

PVOID NTAPI PsGetCurrentThreadTeb(void)
{
    return KiCurrentThread()->Teb;
}

BOOLEAN NTAPI PsIsThreadTerminating(PETHREAD thread)
{
    return thread->Tcb.Terminating;
}

/*
 * logs every thread of every process, for a hung machine: its state, what it waits for, where its user code entered
 * the kernel and the return address on top of the user stack there. passive level, since it attaches to each
 * process to read its stack.
 */
void PsDumpThreads(void)
{
    static const char *const states[] = {"initialized", "ready", "running", "standby", "terminated", "waiting"};
    enum { MAX = 4096 };
    static PETHREAD threads[MAX];
    static PVOID satisfied[MAX];
    ULONG n = 0;
    ULONG64 s = KiAcquireDispatcherLock();
    for (PLIST_ENTRY p = PsActiveProcessList()->Flink; p != PsActiveProcessList(); p = p->Flink) {
        PEPROCESS process = CONTAINING_RECORD(p, EPROCESS, ActiveProcessLinks);
        for (PLIST_ENTRY t = process->ThreadListHead.Flink; t != &process->ThreadListHead && n < MAX; t = t->Flink) {
            threads[n] = CONTAINING_RECORD(t, ETHREAD, ThreadListEntry);
            if (!ObReferenceObjectSafe(threads[n]))
                continue;
            satisfied[n] = KiSatisfiedWaitObject(&threads[n]->Tcb);
            n++;
        }
    }
    KiReleaseDispatcherLock(s);
    for (ULONG i = 0; i < n; i++) {
        PKTHREAD k = &threads[i]->Tcb;
        PEPROCESS process = CONTAINING_RECORD(k->Process, EPROCESS, Pcb);
        const char *state = k->State < RTL_NUMBER_OF(states) ? states[k->State] : "?";
        PVOID object = k->State == Waiting && k->WaitBlockList ? k->WaitBlockList->Object : nullptr;
        PKTRAP_FRAME frame = k->TrapFrame;
        ULONG64 pc = 0, sp = 0, top = 0;
        char chain[512];
        chain[0] = 0;
        if (frame && KI_TRAP_FROM_USER(frame) && !process->SystemProcess) {
            pc = KI_TRAP_PC(frame);
            sp = KI_TRAP_SP(frame);
            KAPC_STATE saved;
            KeStackAttachProcess(&process->Pcb, &saved);
            if (!NT_SUCCESS(KiCopyFromUser(&top, (PVOID)sp, sizeof(top))))
                top = 0;
            KiFormatUserStack(process, sp, chain, sizeof(chain));
            KeUnstackDetachProcess(&saved);
        }
        /* a wait that ends by itself says when, which tells a thread stuck for good from one that sleeps. */
        char due[32] = "";
        if (k->State == Waiting && k->Timer.TimerListEntry.Flink) {
            LONG64 left = (LONG64)(k->Timer.DueTime.QuadPart - KeQueryInterruptTime()) / 10000;
            _snprintf(due, sizeof(due), " timeout in %lld ms", (long long)left);
        }
        KiLogPrintf("%s %u thread %u %s reason %u object %p type %d pc %p sp %p return %p%s", process->ImageFileName,
                    (ULONG)(ULONG_PTR)process->UniqueProcessId, (ULONG)(ULONG_PTR)threads[i]->Cid.UniqueThread, state,
                    k->WaitReason, object, object ? ((DISPATCHER_HEADER *)object)->Type : -1, (PVOID)pc, (PVOID)sp,
                    (PVOID)top, due);
        if (chain[0])
            KiLogPrintf("  calls%s", chain);
        if (satisfied[i])
            KiLogPrintf("  lost wake: thread %u sleeps although object %p is signaled", (ULONG)(ULONG_PTR)threads[i]->Cid.UniqueThread,
                        satisfied[i]);
        ObDereferenceObject(threads[i]);
    }
    /* who holds the loader lock of each process. */
    for (PLIST_ENTRY p = PsActiveProcessList()->Flink; p != PsActiveProcessList(); p = p->Flink) {
        PEPROCESS process = CONTAINING_RECORD(p, EPROCESS, ActiveProcessLinks);
        if (!process->SystemProcess && process->Peb && !process->Terminating && !IsListEmpty(&process->ThreadListHead)) {
            KAPC_STATE saved;
            /* the critical section's LockCount, RecursionCount and OwningThread. */
            struct { PVOID DebugInfo; LONG LockCount, RecursionCount; HANDLE OwningThread; } lock = {0};
            PVOID at = nullptr;
            KeStackAttachProcess(&process->Pcb, &saved);
            if (NT_SUCCESS(KiCopyFromUser(&at, &process->Peb->LoaderLock, sizeof(at))) && at &&
                NT_SUCCESS(KiCopyFromUser(&lock, at, sizeof(lock))) && lock.OwningThread)
                KiLogPrintf("process %s %u loader lock owner %u count %d recursion %d", process->ImageFileName,
                            (ULONG)(ULONG_PTR)process->UniqueProcessId, (ULONG)(ULONG_PTR)lock.OwningThread, lock.LockCount,
                            lock.RecursionCount);
            KeUnstackDetachProcess(&saved);
        }
    }
    NpfsDumpState();
}
