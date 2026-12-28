#include "../ntos.h"

/* small kernel routines drivers use, which windows exports and mime's own code has no need of. */

#include <seh/x64seh.h>

void NTAPI RtlCaptureContext(PCONTEXT context);
PVOID NTAPI RtlLookupFunctionEntry(ULONG64 pc, PULONG64 image_base, PVOID history);
PEXCEPTION_ROUTINE NTAPI RtlVirtualUnwind(ULONG type, ULONG64 base, ULONG64 pc, PRUNTIME_FUNCTION function, PCONTEXT c,
                                          PVOID *handler_data, PULONG64 establisher_frame,
                                          PKNONVOLATILE_CONTEXT_POINTERS pointers);
NTSTATUS NTAPI NtOpenSymbolicLinkObject(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTSTATUS NTAPI NtQuerySymbolicLinkObject(HANDLE handle, PUNICODE_STRING target, PULONG returned);

#define MM_COPY_MEMORY_PHYSICAL 0x1

/* the free build marker over the build number, as windows exports it. */
ULONG NtBuildNumber = 0xF0000000u | MIME_NT_BUILD_NUMBER;

typedef struct _RTL_OSVERSIONINFOEXW {
    ULONG dwOSVersionInfoSize;
    ULONG dwMajorVersion;
    ULONG dwMinorVersion;
    ULONG dwBuildNumber;
    ULONG dwPlatformId;
    WCHAR szCSDVersion[128];
    USHORT wServicePackMajor;
    USHORT wServicePackMinor;
    USHORT wSuiteMask;
    UCHAR wProductType;
    UCHAR wReserved;
} RTL_OSVERSIONINFOEXW;

NTSTATUS NTAPI RtlGetVersion(RTL_OSVERSIONINFOEXW *info)
{
    ULONG size = info->dwOSVersionInfoSize;
    if (size != 0x114 && size != sizeof(RTL_OSVERSIONINFOEXW))
        return STATUS_INVALID_PARAMETER;
    memset((PUCHAR)info + sizeof(ULONG), 0, size - sizeof(ULONG));
    info->dwMajorVersion = MIME_NT_MAJOR_VERSION;
    info->dwMinorVersion = MIME_NT_MINOR_VERSION;
    info->dwBuildNumber = MIME_NT_BUILD_NUMBER;
    info->dwPlatformId = 2;
    if (size == sizeof(RTL_OSVERSIONINFOEXW)) {
        info->wSuiteMask = 0x100; /* VER_SUITE_SINGLEUSERTS */
        info->wProductType = 1;   /* VER_NT_WORKSTATION */
    }
    return STATUS_SUCCESS;
}

PIMAGE_NT_HEADERS64 NTAPI RtlImageNtHeader(PVOID base)
{
    PIMAGE_DOS_HEADER dos = base;
    if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE || (ULONG)dos->e_lfanew >= 0x10000000)
        return nullptr;
    PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)((PUCHAR)base + dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE ? nt : nullptr;
}

/* a multiplicative generator over 2^31 - 1 with a shuffle table, the kind RtlRandomEx is. */
ULONG NTAPI RtlRandomEx(PULONG seed)
{
    static ULONG table[128];
    static ULONG last;
    static LONG ready;
    ULONG s = *seed;
#define NEXT(x) ((ULONG)(((ULONG64)(x) * 16807u) % 0x7FFFFFFFu))
    if (!__atomic_exchange_n(&ready, 1, __ATOMIC_ACQ_REL)) {
        ULONG x = 0x7FFFFFED;
        for (ULONG i = 0; i < 128; i++)
            table[i] = x = NEXT(x);
        last = NEXT(x);
    }
    s = NEXT(s ? s : 1);
    ULONG index = last & 127;
    last = table[index];
    table[index] = s;
    *seed = s;
#undef NEXT
    return last;
}

/*
 * the return addresses of the current thread's kernel frames, past the first skip ones. with flag 1 the user mode
 * frames are asked for, which are not walked here. the arm64 kernel has no unwinder, so no frame is walked there.
 */
#ifdef __x86_64__
static BOOLEAN walk_stack_contains(ULONG64 sp)
{
  if (sp < 0xFFFF800000000000ull)
    return FALSE;
  PKTHREAD thread = KiCurrentThread();
  if ((ULONG64)thread >= 0xFFFF800000000000ull) {
    ULONG64 limit = (ULONG64)thread->StackLimit;
    ULONG64 top = (ULONG64)thread->InitialStack;
    if (limit && top > limit && sp >= limit && sp < top)
      return TRUE;
  }
  PKPCR pcr = KeGetPcr();
  if ((ULONG64)pcr >= 0xFFFF800000000000ull &&
      (ULONG64)pcr->TssBase >= 0xFFFF800000000000ull) {
    static const ULONG ist_off[4] = {0x24, 0x2C, 0x34, 0x3C};
    static const ULONG64 ist_size[4] = {8192, 1024, 8192, 4096};
    for (ULONG i = 0; i < 4; i++) {
      ULONG64 top = *(const ULONG64 *)(pcr->TssBase + ist_off[i]);
      if (top > ist_size[i] && sp >= top - ist_size[i] && sp < top)
        return TRUE;
    }
  }
  return FALSE;
}
#endif

ULONG NTAPI RtlWalkFrameChain(PVOID *callers, ULONG count, ULONG flags)
{
#ifdef __x86_64__
  if (flags & 1)
    return 0;
  CONTEXT context;
  RtlCaptureContext(&context);
  ULONG n = 0;
  for (ULONG depth = 0; depth < 256 && n < count; depth++) {
    ULONG64 base;
    PVOID function = RtlLookupFunctionEntry(context.Rip, &base, nullptr);
    if (!function)
      break;
    ULONG64 prev_rsp = context.Rsp;
    ULONG64 prev_rip = context.Rip;
    PVOID data;
    ULONG64 frame;
    RtlVirtualUnwind(0, base, context.Rip, function, &context, &data, &frame,
                     nullptr);
    if (!context.Rip || context.Rip <= MIME_USER_ADDRESS_LIMIT ||
        !walk_stack_contains(context.Rsp) || !MiIsCodeAddress(context.Rip) ||
        (context.Rsp == prev_rsp && context.Rip == prev_rip))
      break;
    if (depth)
      callers[n++] = MiSysImageTranslateAddress((PVOID)context.Rip);
  }
  return n;
#else
  return 0;
#endif
}

PEPROCESS NTAPI IoGetCurrentProcess(void)
{
    return PsGetCurrentProcess();
}

PEPROCESS NTAPI IoThreadToProcess(PETHREAD thread)
{
    return (PEPROCESS)thread->Tcb.Process;
}

PUCHAR NTAPI PsGetProcessImageFileName(PEPROCESS process)
{
    return (PUCHAR)process->ImageFileName;
}

HANDLE NTAPI PsGetProcessInheritedFromUniqueProcessId(PEPROCESS process)
{
    return process->InheritedFromUniqueProcessId;
}

BOOLEAN NTAPI PsIsProtectedProcess(PEPROCESS process)
{
    return (process->Protection & 7) != 0;
}

BOOLEAN NTAPI PsIsProtectedProcessLight(PEPROCESS process)
{
    return (process->Protection & 7) == 1;
}

ULONG NTAPI PsGetProcessSessionId(PEPROCESS process)
{
    return process->SessionId;
}

/* the 32-bit peb of a wow64 process, or null. */
PVOID NTAPI PsGetProcessWow64Process(PEPROCESS process)
{
    return process->Wow64Peb;
}

PVOID NTAPI PsGetCurrentProcessWow64Process(void)
{
    return PsCurrentProcess()->Wow64Peb;
}

USHORT NTAPI PsWow64GetProcessMachine(PEPROCESS process)
{
    return process->Wow64Peb ? process->Machine : IMAGE_FILE_MACHINE_AMD64;
}

PVOID NTAPI PsGetProcessDebugPort(PEPROCESS process)
{
    return process->DebugPort;
}

BOOLEAN NTAPI PsIsProcessBeingDebugged(PEPROCESS process)
{
    return process->DebugPort != nullptr;
}

BOOLEAN NTAPI PsGetProcessExitProcessCalled(PEPROCESS process)
{
    return process->Terminating || process->Exited;
}

LONGLONG NTAPI PsGetProcessCreateTimeQuadPart(PEPROCESS process)
{
    return (LONGLONG)process->CreateTime;
}

PVOID NTAPI PsGetProcessSectionBaseAddress(PEPROCESS process)
{
    return process->SectionBaseAddress;
}

UCHAR NTAPI PsGetProcessPriorityClass(PEPROCESS process)
{
    return process->PriorityClass;
}

UCHAR NTAPI PsGetProcessProtection(PEPROCESS process)
{
    return process->Protection;
}

UCHAR NTAPI PsGetProcessSignatureLevel(PEPROCESS process, PUCHAR section_level)
{
    if (section_level)
        *section_level = process->SectionSignatureLevel;
    return process->SignatureLevel;
}

ULONG64 NTAPI PsGetProcessSequenceNumber(PEPROCESS process)
{
    return process->SequenceNumber;
}

PVOID NTAPI PsGetProcessJob(PEPROCESS process)
{
    return process->Job;
}

ULONG NTAPI PsGetProcessActiveThreadCount(PEPROCESS process)
{
    return (ULONG)process->ThreadCount;
}

BOOLEAN NTAPI PsIsSystemProcess(PEPROCESS process)
{
    return process->SystemProcess;
}

ULONG NTAPI PsGetCurrentProcessSessionId(void)
{
    return PsCurrentProcess()->SessionId;
}

PVOID NTAPI PsGetCurrentProcessWin32Process(void)
{
    return PsCurrentProcess()->Win32Process;
}

PEPROCESS NTAPI PsGetCurrentThreadProcess(void)
{
    return PsCurrentProcess();
}

HANDLE NTAPI PsGetCurrentThreadProcessId(void)
{
    return PsCurrentThread()->Cid.UniqueProcess;
}

KPROCESSOR_MODE NTAPI PsGetCurrentThreadPreviousMode(void)
{
    return KiCurrentThread()->PreviousMode;
}

PVOID NTAPI PsGetCurrentThreadStackBase(void)
{
    return KiCurrentThread()->StackBase;
}

PVOID NTAPI PsGetCurrentThreadStackLimit(void)
{
    return KiCurrentThread()->StackLimit;
}

BOOLEAN NTAPI PsIsSystemThread(PETHREAD thread)
{
    return thread->SystemThread;
}

LONGLONG NTAPI PsGetThreadCreateTime(PETHREAD thread)
{
    return (LONGLONG)thread->CreateTime;
}

/* STATUS_PENDING while the thread runs, as windows answers before its exit. */
NTSTATUS NTAPI PsGetThreadExitStatus(PETHREAD thread)
{
    return thread->Tcb.State == Terminated ? thread->ExitStatus : STATUS_PENDING;
}

BOOLEAN NTAPI PsIsThreadImpersonating(PETHREAD thread)
{
    return thread->ImpersonationToken != nullptr;
}

/* a thread of the client id, and its process when it is the one the id names. */
NTSTATUS NTAPI PsLookupProcessThreadByCid(PCLIENT_ID cid, PEPROCESS *process, PETHREAD *thread)
{
    PETHREAD t;
    NTSTATUS status = PsLookupThreadByThreadId(cid->UniqueThread, &t);
    if (!NT_SUCCESS(status))
        return status;
    if (t->Cid.UniqueProcess != cid->UniqueProcess) {
        ObDereferenceObject(t);
        return STATUS_INVALID_CID;
    }
    if (process) {
        *process = (PEPROCESS)t->Tcb.Process;
        ObReferenceObject(*process);
    }
    *thread = t;
    return STATUS_SUCCESS;
}

/* a free build: FALSE, with the version of the kernel. */
BOOLEAN NTAPI PsGetVersion(PULONG major, PULONG minor, PULONG build, PUNICODE_STRING csd)
{
    if (major)
        *major = MIME_NT_MAJOR_VERSION;
    if (minor)
        *minor = MIME_NT_MINOR_VERSION;
    if (build)
        *build = MIME_NT_BUILD_NUMBER & 0xFFFF;
    if (csd)
        RtlInitUnicodeString(csd, L"");
    return FALSE;
}

BOOLEAN NTAPI KeIsAttachedProcess(void)
{
    PKTHREAD thread = KiCurrentThread();
    return thread->ApcStateProcess != thread->Process;
}

BOOLEAN NTAPI KeAreApcsDisabled(void)
{
    PKTHREAD thread = KiCurrentThread();
    return thread->KernelApcDisable != 0 || thread->SpecialApcDisable != 0;
}

BOOLEAN NTAPI KeIsExecutingDpc(void)
{
    return KeGetCurrentPrcb()->InDpc;
}

ULONGLONG NTAPI KeQueryUnbiasedInterruptTime(void)
{
    return KeQueryInterruptTime() - SharedUserData->InterruptTimeBias;
}

ULONGLONG NTAPI KeQueryInterruptTimePrecise(PULONG64 qpc)
{
    LARGE_INTEGER counter = KeQueryPerformanceCounter(nullptr);
    if (qpc)
        *qpc = (ULONG64)counter.QuadPart;
    return KiQueryInterruptTime();
}

ULONGLONG NTAPI KeQueryUnbiasedInterruptTimePrecise(PULONG64 qpc)
{
    return KeQueryInterruptTimePrecise(qpc) - SharedUserData->InterruptTimeBias;
}

LONG NTAPI KeReadStateMutant(PKMUTANT mutant)
{
    return mutant->Header.SignalState;
}

LONG NTAPI KeReadStateSemaphore(PKSEMAPHORE semaphore)
{
    return semaphore->Header.SignalState;
}

/* the extended state of a thread is the kernel's to keep on x64, so there is nothing to save. */
NTSTATUS NTAPI KeSaveFloatingPointState(PVOID state)
{
    (void)state;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI KeRestoreFloatingPointState(PVOID state)
{
    (void)state;
    return STATUS_SUCCESS;
}

/* a busy wait of the processor for a number of microseconds. */
void NTAPI KeStallExecutionProcessor(ULONG microseconds)
{
    LARGE_INTEGER frequency;
    LONGLONG start = KeQueryPerformanceCounter(&frequency).QuadPart;
    LONGLONG ticks = (LONGLONG)((ULONG64)microseconds * (ULONG64)frequency.QuadPart / 1000000);
    while (KeQueryPerformanceCounter(nullptr).QuadPart - start < ticks)
        KiPause();
}

BOOLEAN NTAPI ObIsKernelHandle(HANDLE handle)
{
    ULONG_PTR h = (ULONG_PTR)handle;
    return (h & 0xFFFFFFFF80000000ull) == 0xFFFFFFFF80000000ull && h <= 0xFFFFFFFFFFFFFFFDull;
}

/* the process stays until the release, or the acquisition fails when it is ending. */
NTSTATUS NTAPI PsAcquireProcessExitSynchronization(PEPROCESS process)
{
    extern BOOLEAN FASTCALL ExAcquireRundownProtection(PVOID ref);
    return ExAcquireRundownProtection(&process->RundownProtect) ? STATUS_SUCCESS : STATUS_PROCESS_IS_TERMINATING;
}

void NTAPI PsReleaseProcessExitSynchronization(PEPROCESS process)
{
    extern void FASTCALL ExReleaseRundownProtection(PVOID ref);
    ExReleaseRundownProtection(&process->RundownProtect);
}

NTSTATUS PspGetContextThreadDirect(PETHREAD thread, PCONTEXT context);
NTSTATUS PspSetContextThreadDirect(PETHREAD thread, PCONTEXT context);
NTSTATUS NTAPI NtGetContextThread(HANDLE handle, PCONTEXT context);
NTSTATUS NTAPI NtSetContextThread(HANDLE handle, PCONTEXT context);

#ifdef __x86_64__
__attribute__((section("PAGE")))
#endif
NTSTATUS NTAPI PspGetContextThreadInternal(PETHREAD thread, PCONTEXT context, KPROCESSOR_MODE buffer_mode,
                                           KPROCESSOR_MODE context_mode, BOOLEAN check)
{
    (void)context_mode, (void)check;
#ifdef __x86_64__
    ULONG64 took = KiForeignEnter(nullptr, nullptr);
    PKTHREAD current = KiCurrentThread();
    KPROCESSOR_MODE old = current->PreviousMode;
    current->PreviousMode = buffer_mode;
    NTSTATUS status = PspGetContextThreadDirect(thread, context);
    current->PreviousMode = old;
    KiForeignLeave(took);
    return status;
#else
    HANDLE handle;
    NTSTATUS status =
        ObOpenObjectByPointer(thread, OBJ_KERNEL_HANDLE, nullptr, THREAD_GET_CONTEXT, PsThreadTypeObject, KernelMode, &handle);
    if (NT_SUCCESS(status)) {
        PKTHREAD current = KiCurrentThread();
        KPROCESSOR_MODE old = current->PreviousMode;
        current->PreviousMode = buffer_mode;
        status = NtGetContextThread(handle, context);
        current->PreviousMode = old;
        ObCloseHandle(handle, KernelMode);
    }
    return status;
#endif
}

#ifdef __x86_64__
__attribute__((section("PAGE")))
#endif
NTSTATUS NTAPI PspSetContextThreadInternal(PETHREAD thread, PCONTEXT context, KPROCESSOR_MODE buffer_mode,
                                           KPROCESSOR_MODE context_mode, BOOLEAN check)
{
    (void)context_mode, (void)check;
#ifdef __x86_64__
    ULONG64 took = KiForeignEnter(nullptr, nullptr);
    PKTHREAD current = KiCurrentThread();
    KPROCESSOR_MODE old = current->PreviousMode;
    current->PreviousMode = buffer_mode;
    NTSTATUS status = PspSetContextThreadDirect(thread, context);
    current->PreviousMode = old;
    KiForeignLeave(took);
    return status;
#else
    HANDLE handle;
    NTSTATUS status =
        ObOpenObjectByPointer(thread, OBJ_KERNEL_HANDLE, nullptr, THREAD_SET_CONTEXT, PsThreadTypeObject, KernelMode, &handle);
    if (NT_SUCCESS(status)) {
        PKTHREAD current = KiCurrentThread();
        KPROCESSOR_MODE old = current->PreviousMode;
        current->PreviousMode = buffer_mode;
        status = NtSetContextThread(handle, context);
        current->PreviousMode = old;
        ObCloseHandle(handle, KernelMode);
    }
    return status;
#endif
}

#ifndef __x86_64__
NTSTATUS NTAPI PsGetContextThread(PETHREAD thread, PCONTEXT context, KPROCESSOR_MODE mode)
{
    return PspGetContextThreadInternal(thread, context, mode, mode, TRUE);
}

NTSTATUS NTAPI PsSetContextThread(PETHREAD thread, PCONTEXT context, KPROCESSOR_MODE mode)
{
    return PspSetContextThreadInternal(thread, context, mode, mode, TRUE);
}
#endif

PIRP NTAPI IoGetTopLevelIrp(void)
{
    return (PIRP)PsCurrentThread()->TopLevelIrp;
}

void NTAPI IoSetTopLevelIrp(PIRP irp)
{
    PsCurrentThread()->TopLevelIrp = irp;
}

/* a copy that a missing page ends, from a physical address of the machine's ram or a mapped virtual one. */
#define STATUS_INVALID_PARAMETER_4_ ((NTSTATUS)0xC00000F2L)

static BOOLEAN mmio_window_contains(ULONG64 pa, ULONG64 addr, ULONG64 size,
                                    ULONG64 ram_base, ULONG64 ram_end)
{
  if (addr < 0x100000ULL || addr > (1ULL << 48) - size)
    return FALSE;
  if (addr + size > ram_base && addr < ram_end)
    return FALSE;
  ULONG64 base = addr & ~0xFFFULL;
  return pa >= base && pa < base + size;
}

static BOOLEAN physical_range_safe_mmio(ULONG64 pa)
{
  if (IopIsPciEcamAddress(pa))
    return TRUE;
  if (pa >= 0xFED40000ULL && pa < 0xFED45000ULL)
    return TRUE;
  if ((pa & ~0x100FFFULL) == 0xFEC00000ULL)
    return TRUE;
  if (pa < 0x100000ULL)
    return TRUE;
  if ((pa & ~0xFFFULL) == 0xFEE00000ULL)
    return TRUE;
  if (!HalBootInfo)
    return FALSE;
  if (HalBootInfo->tpm_crb_phys) {
    ULONG64 base = HalBootInfo->tpm_crb_phys & ~0xFFFULL;
    if (pa >= base && pa < base + 0x5000ULL)
      return TRUE;
  }
  ULONG64 ram_base = HalBootInfo->ram_base;
  ULONG64 ram_end = ram_base + HalBootInfo->ram_size;
  ULONG acpi_count = KiFirmwareAcpiCount();
  for (ULONG i = 0; i < acpi_count; i++) {
    ULONG sig = 0, len = 0;
    const UCHAR *tbl = KiFirmwareAcpi(i, &sig, &len);
    if (!tbl)
      continue;
    if (sig == 0x324d5054u && len >= 0x34u) {
      ULONG64 ctrl = 0;
      memcpy(&ctrl, tbl + 0x28u, sizeof(ctrl));
      if (mmio_window_contains(pa, ctrl, 0x5000ULL, ram_base, ram_end))
        return TRUE;
    }
    else if (sig == 0x54455048u && len >= 0x34u) {
      ULONG64 hpet = 0;
      memcpy(&hpet, tbl + 0x2Cu, sizeof(hpet));
      if (mmio_window_contains(pa, hpet, 0x1000ULL, ram_base, ram_end))
        return TRUE;
    }
    else if (sig == 0x53525649u && len > 0x30u) {
      for (ULONG off = 0x30u; off + 4u <= len;) {
        UCHAR type = tbl[off];
        USHORT elen = 0;
        memcpy(&elen, tbl + off + 2u, sizeof(elen));
        if (elen < 4u || elen > len - off)
          break;
        if ((type == 0x10u || type == 0x11u || type == 0x40u) &&
            elen >= 0x10u) {
          ULONG64 iommu = 0;
          memcpy(&iommu, tbl + off + 8u, sizeof(iommu));
          if (mmio_window_contains(pa, iommu, 0x4000ULL, ram_base, ram_end))
            return TRUE;
        }
        off += elen;
      }
    }
    else if (sig == 0x52414D44u && len > 0x30u) {
      for (ULONG off = 0x30u; off + 4u <= len;) {
        USHORT type = 0, elen = 0;
        memcpy(&type, tbl + off, sizeof(type));
        memcpy(&elen, tbl + off + 2u, sizeof(elen));
        if (elen < 4u || elen > len - off)
          break;
        if (type == 0u && elen >= 0x10u) {
          ULONG64 drhd = 0;
          memcpy(&drhd, tbl + off + 8u, sizeof(drhd));
          if (mmio_window_contains(pa, drhd, 0x1000ULL, ram_base, ram_end))
            return TRUE;
        }
        off += elen;
      }
    }
    else if (sig == 0x43495041u && len > 0x2Cu) {
      for (ULONG off = 0x2Cu; len - off >= 2u;) {
        UCHAR type = tbl[off];
        UCHAR elen = tbl[off + 1u];
        if (elen < 2u || elen > len - off)
          break;
        if (type == 1u && elen >= 12u) {
          ULONG ioapic = 0;
          memcpy(&ioapic, tbl + off + 4u, sizeof(ioapic));
          if (mmio_window_contains(pa, ioapic, 0x1000ULL, ram_base, ram_end))
            return TRUE;
        }
        off += elen;
      }
    }
  }
  return FALSE;
}

static void copy_mmio(PUCHAR dst, const volatile UCHAR *src, SIZE_T len)
{
  SIZE_T i = 0;
  while (i < len && (((ULONG_PTR)(src + i) & 3u) != 0 || len - i < 4)) {
    dst[i] = src[i];
    i++;
  }
  while (len - i >= 4) {
    ULONG v = *(const volatile ULONG *)(src + i);
    memcpy(dst + i, &v, 4);
    i += 4;
  }
  while (i < len) {
    dst[i] = src[i];
    i++;
  }
}

PVOID NTAPI MmMapIoSpace(ULONG64 address, SIZE_T size,
                         MEMORY_CACHING_TYPE cache);
void NTAPI MmUnmapIoSpace(PVOID base, SIZE_T size);
BOOLEAN MiUserShadowIsHiddenVa(PEPROCESS process, ULONG_PTR va);
static BOOLEAN kernel_stack_overlaps(ULONG_PTR base_va, ULONG_PTR end_va)
{
  ULONG n = KeNumberProcessors;
  if (n > MAXIMUM_PROCESSORS)
    n = MAXIMUM_PROCESSORS;
  for (ULONG i = 0; i < n; i++) {
    PKPRCB prcb = KiProcessorBlock[i];
    if (!prcb)
      continue;
#ifdef __x86_64__
    PKPCR pcr = CONTAINING_RECORD(prcb, KPCR, Prcb);
    if ((ULONG64)pcr->TssBase > MIME_USER_ADDRESS_LIMIT) {
      static const ULONG ist_off[4] = {0x24, 0x2C, 0x34, 0x3C};
      static const ULONG64 ist_size[4] = {8192, 1024, 8192, 4096};
      for (ULONG k = 0; k < 4; k++) {
        ULONG_PTR top = (ULONG_PTR)*(const ULONG64 *)(pcr->TssBase + ist_off[k]);
        if (top > ist_size[k] && base_va < top && end_va > top - ist_size[k])
          return TRUE;
      }
    }
    if (prcb->DpcStack) {
      ULONG_PTR top = (ULONG_PTR)prcb->DpcStack;
      if (top > 0x6000u && base_va < top && end_va > top - 0x6000u)
        return TRUE;
    }
    if (prcb->IsrStack) {
      ULONG_PTR top = (ULONG_PTR)prcb->IsrStack;
      if (top > 0x6000u && base_va < top && end_va > top - 0x6000u)
        return TRUE;
    }
#endif
    PKTHREAD special[2] = {prcb->IdleThread, prcb->CurrentThread};
    for (ULONG k = 0; k < 2; k++) {
      PKTHREAD t = special[k];
      if (!t)
        continue;
      ULONG_PTR lo = (ULONG_PTR)t->StackLimit;
      ULONG_PTR hi = (ULONG_PTR)t->StackBase;
      if ((ULONG_PTR)t->InitialStack > hi)
        hi = (ULONG_PTR)t->InitialStack;
      if (lo && hi > lo && base_va < hi && end_va > lo)
        return TRUE;
    }
  }

  BOOLEAN found = FALSE;
  ULONG64 state = KiAcquireDispatcherLock();
  PLIST_ENTRY phead = PsActiveProcessList();
  for (PLIST_ENTRY pe = phead->Flink; pe != phead && !found; pe = pe->Flink) {
    PEPROCESS proc = CONTAINING_RECORD(pe, EPROCESS, ActiveProcessLinks);
    PLIST_ENTRY thead = &proc->Pcb.ThreadListHead;
    for (PLIST_ENTRY te = thead->Flink; te != thead; te = te->Flink) {
      PKTHREAD t = CONTAINING_RECORD(te, KTHREAD, ThreadListEntry);
      ULONG_PTR lo = (ULONG_PTR)t->StackLimit;
      ULONG_PTR hi = (ULONG_PTR)t->StackBase;
      if ((ULONG_PTR)t->InitialStack > hi)
        hi = (ULONG_PTR)t->InitialStack;
      if (lo && hi > lo && base_va < hi && end_va > lo) {
        found = TRUE;
        break;
      }
    }
  }
  KiReleaseDispatcherLock(state);
  return found;
}

void MiSanitizeKernelStackRead(ULONG_PTR base_va, PVOID kernel_buf, SIZE_T size)
{
  if (!kernel_buf || size < sizeof(ULONG64) ||
      base_va <= MIME_USER_ADDRESS_LIMIT) {
    return;
  }
  ULONG_PTR end_va = base_va + size;
  if (end_va < base_va)
    return;
  if (!kernel_stack_overlaps(base_va, end_va))
    return;

  PUCHAR buf = (PUCHAR)kernel_buf;
  SIZE_T off = (8u - (base_va & 7u)) & 7u;
  for (; off + 8u <= size; off += 8u) {
    ULONG64 val = 0;
    memcpy(&val, buf + off, sizeof(val));
    if (val <= MIME_USER_ADDRESS_LIMIT)
      continue;
    if ((ULONG64)((LONG64)(val << 16) >> 16) != val)
      continue;
    ULONG64 canon = MiCanonicalizeKernelFrame(val);
    if (canon && canon != val)
      memcpy(buf + off, &canon, sizeof(canon));
  }
}

void MiUserShadowSanitizeUserStackRead(PEPROCESS process, ULONG_PTR base_va,
                                       PVOID kernel_buf, SIZE_T size);

static BOOLEAN pa_in_range(ULONG64 pa, ULONG64 base, ULONG64 len)
{
  if (!base || !len)
    return FALSE;
  ULONG64 aligned_base = base & ~(ULONG64)(PAGE_SIZE - 1);
  ULONG64 end = ROUND_TO_PAGES(base + len);
  return end > aligned_base && pa >= aligned_base && pa < end;
}

BOOLEAN MiIsHiddenPhysical(ULONG64 pa)
{
  if (!HalBootInfo)
    return FALSE;
  if (HalIsRomPhysical(pa))
    return TRUE;
  ULONG64 rom_base =
    HalBootInfo->rom_phys ? HalBootInfo->rom_phys : MIME_ROM_BASE;
  if (HalBootInfo->rom_size && pa_in_range(pa, rom_base, HalBootInfo->rom_size))
    return TRUE;
  ULONG64 boot_pa =
    HalBootInfoPhys ? HalBootInfoPhys : HalPhysicalOf(HalBootInfo);
  ULONG64 boot_len = HalBootInfo->size > sizeof(MimeBootInfo)
                       ? HalBootInfo->size
                       : sizeof(MimeBootInfo);
  if (pa_in_range(pa, boot_pa, boot_len))
    return TRUE;
  if (pa_in_range(pa, HalBootInfo->boot_stack_phys,
                  HalBootInfo->boot_stack_size))
    return TRUE;
  if (pa_in_range(pa, HalBootInfo->shared_phys, sizeof(MimeSharedPage)))
    return TRUE;
  if (HalBootInfo->firmware_phys && HalBootInfo->firmware_size) {
    if (pa_in_range(pa, HalBootInfo->firmware_phys, HalBootInfo->firmware_size))
      return TRUE;
  }
  if (pa_in_range(pa, MIME_WINDOW_BASE, MIME_WINDOW_SIZE))
    return TRUE;
  if (pa_in_range(pa, HalBootInfo->kernel_phys, HalBootInfo->kernel_size))
    return TRUE;
  if (MiIsBackingImagePhysical(pa))
    return TRUE;
  return FALSE;
}

BOOLEAN MiIsHiddenPhysicalRange(ULONG64 pa, SIZE_T size)
{
  if (!HalBootInfo || !size)
    return FALSE;
  if (pa + size < pa)
    return TRUE;
  ULONG64 start = pa & ~(ULONG64)(PAGE_SIZE - 1);
  ULONG64 end = ROUND_TO_PAGES(pa + size);
  if (end < start)
    return TRUE;
  for (ULONG64 cur = start; cur < end; cur += PAGE_SIZE) {
    if (MiIsHiddenPhysical(cur))
      return TRUE;
  }
  return FALSE;
}

static ULONG64 reported_phys_ram_size(void)
{
  if (!HalBootInfo)
    return 0;
  if (HalBootInfo->phys_ram_size &&
      HalBootInfo->phys_ram_size <= HalBootInfo->ram_size)
    return HalBootInfo->phys_ram_size;
  return HalBootInfo->ram_size;
}

static BOOLEAN physical_range_low_or_acpi(ULONG64 pa, ULONG64 *seg_end)
{
  if (!HalBootInfo)
    return FALSE;
  if (HalBootInfo->low_base_size && pa >= HalBootInfo->low_base_phys &&
      pa < HalBootInfo->low_base_phys + HalBootInfo->low_base_size) {
    *seg_end = HalBootInfo->low_base_phys + HalBootInfo->low_base_size;
    return TRUE;
  }
  if (HalBootInfo->low_ram_size && pa >= HalBootInfo->low_ram_base &&
      pa < HalBootInfo->low_ram_base + HalBootInfo->low_ram_size) {
    *seg_end = HalBootInfo->low_ram_base + HalBootInfo->low_ram_size;
    return TRUE;
  }
  if (HalBootInfo->acpi_reclaim_size &&
      pa >= HalBootInfo->acpi_reclaim_base &&
      pa < HalBootInfo->acpi_reclaim_base + HalBootInfo->acpi_reclaim_size) {
    *seg_end = HalBootInfo->acpi_reclaim_base + HalBootInfo->acpi_reclaim_size;
    return TRUE;
  }
  return FALSE;
}

static NTSTATUS mm_copy_memory_impl(PVOID target, ULONG64 source, SIZE_T size,
                                    ULONG flags, PSIZE_T copied)
{
  if (!copied || (!target && size))
    return STATUS_INVALID_PARAMETER;
  *copied = 0;
  if (flags == 0 || (flags & ~3u) != 0 || ((flags - 1) & flags) != 0 ||
      KeGetCurrentIrql() > APC_LEVEL)
    return STATUS_INVALID_PARAMETER_4_;
  if (flags == MM_COPY_MEMORY_PHYSICAL) {
    if (!size)
      return STATUS_SUCCESS;
    if (source + size < source || source + size > (1ULL << 48))
      return STATUS_INVALID_ADDRESS;
    if (source < 0x10000000000ULL && source + size > 0xFD00000000ULL)
      return STATUS_INVALID_ADDRESS;
    ULONG64 ram_base = HalBootInfo->ram_base;
    ULONG64 ram_end = ram_base + reported_phys_ram_size();
    for (SIZE_T done = 0; done < size;) {
      ULONG64 pa = source + done;
      if (MiIsHiddenPhysical(pa))
        return done ? STATUS_PARTIAL_COPY : STATUS_INVALID_ADDRESS;
      SIZE_T chunk = PAGE_SIZE - (pa & (PAGE_SIZE - 1));
      if (chunk > size - done)
        chunk = size - done;
      ULONG64 low_end = 0;
      if (pa >= ram_base && pa < ram_end) {
        if (pa + chunk > ram_end)
          chunk = (SIZE_T)(ram_end - pa);
        memcpy((PUCHAR)target + done, HalPhysmap(pa), chunk);
      }
      else if (physical_range_low_or_acpi(pa, &low_end)) {
        if (pa + chunk > low_end)
          chunk = (SIZE_T)(low_end - pa);
        PVOID mapped = MmMapIoSpace(pa & ~(ULONG64)(PAGE_SIZE - 1), PAGE_SIZE,
                                    MmCached);
        if (!mapped)
          return done ? STATUS_PARTIAL_COPY : STATUS_INSUFFICIENT_RESOURCES;
        memcpy((PUCHAR)target + done,
               (const UCHAR *)mapped + (pa & (PAGE_SIZE - 1)), chunk);
        MmUnmapIoSpace(mapped, PAGE_SIZE);
      }
      else if (physical_range_safe_mmio(pa)) {
        PVOID mapped = MmMapIoSpace(pa & ~(ULONG64)(PAGE_SIZE - 1), PAGE_SIZE,
                                    MmNonCached);
        if (!mapped)
          return done ? STATUS_PARTIAL_COPY : STATUS_INSUFFICIENT_RESOURCES;
        copy_mmio((PUCHAR)target + done,
                  (const volatile UCHAR *)mapped + (pa & (PAGE_SIZE - 1)),
                  chunk);
        MmUnmapIoSpace(mapped, PAGE_SIZE);
      }
      else {
        return done ? STATUS_PARTIAL_COPY : STATUS_INVALID_ADDRESS;
      }
      done += chunk;
      *copied = done;
    }
    return STATUS_SUCCESS;
  }
  if (!size)
    return STATUS_SUCCESS;
  if (source + size < source)
    return STATUS_ACCESS_VIOLATION;
  for (SIZE_T done = 0; done < size;) {
    ULONG_PTR va = (ULONG_PTR)source + done;
    SIZE_T chunk = PAGE_SIZE - (va & (PAGE_SIZE - 1));
    if (chunk > size - done)
      chunk = size - done;
    if (va <= MIME_USER_ADDRESS_LIMIT) {
      PEPROCESS proc = (PEPROCESS)KiCurrentThread()->ApcStateProcess;
      if (MiUserShadowIsHiddenVa(proc, va))
        return done ? STATUS_PARTIAL_COPY : STATUS_ACCESS_VIOLATION;
      if (!NT_SUCCESS(KiCopyFromUser((PUCHAR)target + done, (PVOID)va, chunk)))
        return done ? STATUS_PARTIAL_COPY : STATUS_ACCESS_VIOLATION;
      MiUserShadowSanitizeUserStackRead(proc, va, (PUCHAR)target + done, chunk);
    }
    else {
      PKLDR_DATA_TABLE_ENTRY mod = MiLookupModule(va);
      if (mod && (mod == MiBackingKernelModule() || MiIsBackingModule(mod)))
        return done ? STATUS_PARTIAL_COPY : STATUS_ACCESS_VIOLATION;
      if (va >= KiPhysmapBase && va < KiPhysmapBase + 0x8000000000ull) {
        ULONG64 phys_va = va - KiPhysmapBase;
        if (MiIsHiddenPhysical(phys_va) ||
            (HalBootInfo &&
             (phys_va < HalBootInfo->first_free_phys ||
              phys_va >= HalBootInfo->ram_base + reported_phys_ram_size())))
          return done ? STATUS_PARTIAL_COPY : STATUS_ACCESS_VIOLATION;
      }
      if (!MmIsAddressValid((PVOID)va) &&
          !(va >= MIME_KVA_KERNEL && MiSystemImageFault(va)))
        return done ? STATUS_PARTIAL_COPY : STATUS_ACCESS_VIOLATION;
      LARGE_INTEGER pa = MmGetPhysicalAddress((PVOID)va);
      if (pa.QuadPart && MiIsHiddenPhysical((ULONG64)pa.QuadPart))
        return done ? STATUS_PARTIAL_COPY : STATUS_ACCESS_VIOLATION;
      memcpy((PUCHAR)target + done, (PVOID)va, chunk);
      MiSanitizeKernelStackRead(va, (PUCHAR)target + done, chunk);
    }
    done += chunk;
    *copied = done;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI MmCopyMemory(PVOID target, ULONG64 source, SIZE_T size,
                            ULONG flags, PSIZE_T copied)
{
  return mm_copy_memory_impl(target, source, size, flags, copied);
}

static PVOID map_io_attrs(ULONG64 address, SIZE_T size, ULONG64 attrs)
{
  if (!size || address + size < address || address + size > (1ULL << 48) ||
      size > (SIZE_T)0x10000u * PAGE_SIZE)
    return nullptr;
  if (MiIsHiddenPhysicalRange(address, size))
    return nullptr;
  SIZE_T pages = ADDRESS_AND_SIZE_TO_SPAN_PAGES(address, size);
  if (!pages || pages > 0x10000u)
    return nullptr;
  ULONG64 frames[64];
  ULONG64 *list = pages <= RTL_NUMBER_OF(frames)
                    ? frames
                    : ExAllocatePool2(POOL_FLAG_NON_PAGED, pages * 8,
                                      KI_TAG('M', 'm', 'I', 'o'));
  if (!list)
    return nullptr;
  for (SIZE_T i = 0; i < pages; i++)
    list[i] = (address & ~(ULONG64)(PAGE_SIZE - 1)) + i * PAGE_SIZE;
  PUCHAR va = MmMapPagesInSystem(list, pages, attrs);
  if (list != frames)
    ExFreePool(list);
  return va ? va + (address & (PAGE_SIZE - 1)) : nullptr;
}

void MiTrackIoSpaceMap(ULONG64 phys_addr, PVOID va, SIZE_T size);
void MiTrackIoSpaceUnmap(PVOID va, SIZE_T size);

PVOID NTAPI MmMapIoSpace(ULONG64 address, SIZE_T size,
                         MEMORY_CACHING_TYPE cache)
{
  if ((ULONG)cache >= 6u)
    return nullptr;
  ULONG64 attrs = MM_KERNEL_RW | (cache == MmCached ? 0 : MM_PTE_UNCACHED);
  PVOID va = map_io_attrs(address, size, attrs);
  if (va)
    MiTrackIoSpaceMap(address, va, size);
  return va;
}

PVOID NTAPI MmMapIoSpaceEx(ULONG64 address, SIZE_T size, ULONG protect)
{
  ULONG base = protect & 0xFFu;
  if (VslIsHvciEnabled() &&
      (base == PAGE_EXECUTE || base == PAGE_EXECUTE_READ ||
       base == PAGE_EXECUTE_READWRITE || base == PAGE_EXECUTE_WRITECOPY))
    return nullptr;
  ULONG64 attrs = base == PAGE_READONLY            ? MM_KERNEL_RO
                  : base == PAGE_READWRITE         ? MM_KERNEL_RW
                  : base == PAGE_EXECUTE_READ      ? MM_KERNEL_RX
                  : base == PAGE_EXECUTE_READWRITE ? MM_KERNEL_RWX
                                                   : 0;
  if (!attrs)
    return nullptr;
  if (protect & (PAGE_NOCACHE | PAGE_WRITECOMBINE))
    attrs |= MM_PTE_UNCACHED;
  PVOID va = map_io_attrs(address, size, attrs);
  if (va)
    MiTrackIoSpaceMap(address, va, size);
  return va;
}

void NTAPI MmUnmapIoSpace(PVOID base, SIZE_T size)
{
  if (!base || !size || (ULONG_PTR)base + size < (ULONG_PTR)base)
    return;
  MiTrackIoSpaceUnmap(base, size);
  PUCHAR va = PAGE_ALIGN(base);
  SIZE_T pages = ADDRESS_AND_SIZE_TO_SPAN_PAGES(base, size);
  if (!pages)
    return;
  ULONG64 *root = MiKernelRoot();
  ULONG_PTR cur = (ULONG_PTR)va;
  SIZE_T left = pages;
  while (left) {
    SIZE_T chunk = 512 - ((cur >> PAGE_SHIFT) & 0x1FF);
    if (chunk > left)
      chunk = left;
    ULONG64 *pte = MiWalk(root, cur, FALSE, 3);
    if (pte)
      MiClearPtes(pte, cur, chunk, 0, nullptr);
    cur += chunk << PAGE_SHIFT;
    left -= chunk;
  }
  MmFreeSystemVa(va, pages);
}

typedef struct _PHYSICAL_MEMORY_RANGE {
    LARGE_INTEGER BaseAddress;
    LARGE_INTEGER NumberOfBytes;
} PHYSICAL_MEMORY_RANGE, *PPHYSICAL_MEMORY_RANGE;

typedef struct _PHYS_SEG {
  ULONG64 Start;
  ULONG64 End;
} PHYS_SEG;

static void subtract_phys_range(PHYS_SEG *segs, ULONG *count, ULONG max_segs,
                                ULONG64 base, ULONG64 len)
{
  if (!base || !len)
    return;
  ULONG64 hide_start = base & ~(ULONG64)(PAGE_SIZE - 1);
  ULONG64 hide_end = ROUND_TO_PAGES(base + len);
  if (hide_end <= hide_start)
    return;
  ULONG i = 0;
  while (i < *count) {
    ULONG64 s = segs[i].Start;
    ULONG64 e = segs[i].End;
    if (hide_end <= s || hide_start >= e) {
      i++;
      continue;
    }
    if (hide_start <= s && hide_end >= e) {
      (*count)--;
      for (ULONG j = i; j < *count; j++)
        segs[j] = segs[j + 1];
      continue;
    }
    if (hide_start <= s) {
      segs[i].Start = hide_end;
      i++;
      continue;
    }
    if (hide_end >= e) {
      segs[i].End = hide_start;
      i++;
      continue;
    }
    if (*count < max_segs) {
      for (ULONG j = *count; j > i + 1; j--)
        segs[j] = segs[j - 1];
      segs[i].End = hide_start;
      segs[i + 1].Start = hide_end;
      segs[i + 1].End = e;
      (*count)++;
      i += 2;
    }
    else {
      segs[i].Start = hide_end;
      i++;
    }
  }
}

PPHYSICAL_MEMORY_RANGE NTAPI MmGetPhysicalMemoryRanges(void)
{
  ULONG64 phys_ram = reported_phys_ram_size();
  PHYS_SEG segs[16] = {};
  ULONG count = 0;
  if (HalBootInfo->low_base_size) {
    segs[count].Start = HalBootInfo->low_base_phys;
    segs[count].End = HalBootInfo->low_base_phys + HalBootInfo->low_base_size;
    count++;
  }
  if (HalBootInfo->low_ram_size) {
    segs[count].Start = HalBootInfo->low_ram_base;
    segs[count].End = HalBootInfo->low_ram_base + HalBootInfo->low_ram_size;
    count++;
  }
  if (phys_ram) {
    segs[count].Start = HalBootInfo->ram_base;
    segs[count].End = HalBootInfo->ram_base + phys_ram;
    count++;
  }
  if (HalBootInfo->first_free_phys > HalBootInfo->ram_base) {
    subtract_phys_range(segs, &count, RTL_NUMBER_OF(segs),
                        HalBootInfo->ram_base,
                        HalBootInfo->first_free_phys - HalBootInfo->ram_base);
  }
  ULONG64 rom_base =
    HalBootInfo->rom_phys ? HalBootInfo->rom_phys : MIME_ROM_BASE;
  if (HalBootInfo->rom_size) {
    subtract_phys_range(segs, &count, RTL_NUMBER_OF(segs), rom_base,
                        HalBootInfo->rom_size);
  }
  ULONG64 boot_pa =
    HalBootInfoPhys ? HalBootInfoPhys : HalPhysicalOf(HalBootInfo);
  ULONG64 boot_len = HalBootInfo->size > sizeof(MimeBootInfo)
                       ? HalBootInfo->size
                       : sizeof(MimeBootInfo);
  subtract_phys_range(segs, &count, RTL_NUMBER_OF(segs), boot_pa, boot_len);
  subtract_phys_range(segs, &count, RTL_NUMBER_OF(segs),
                      HalBootInfo->boot_stack_phys,
                      HalBootInfo->boot_stack_size);
  subtract_phys_range(segs, &count, RTL_NUMBER_OF(segs),
                      HalBootInfo->shared_phys, sizeof(MimeSharedPage));
  if (HalBootInfo->firmware_phys && HalBootInfo->firmware_size) {
    subtract_phys_range(segs, &count, RTL_NUMBER_OF(segs),
                        HalBootInfo->firmware_phys,
                        HalBootInfo->firmware_size);
  }
  subtract_phys_range(segs, &count, RTL_NUMBER_OF(segs),
                      HalBootInfo->kernel_phys, HalBootInfo->kernel_size);
  subtract_phys_range(segs, &count, RTL_NUMBER_OF(segs), MIME_WINDOW_BASE,
                      MIME_WINDOW_SIZE);

  PPHYSICAL_MEMORY_RANGE ranges = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, (SIZE_T)(count + 1u) * sizeof(*ranges),
    KI_TAG('M', 'm', 'P', 'h'));
  if (!ranges)
    return nullptr;
  for (ULONG i = 0; i < count; i++) {
    ranges[i].BaseAddress.QuadPart = (LONGLONG)segs[i].Start;
    ranges[i].NumberOfBytes.QuadPart = (LONGLONG)(segs[i].End - segs[i].Start);
  }
  return ranges;
}

PPHYSICAL_MEMORY_RANGE NTAPI MmGetPhysicalMemoryRangesEx(PVOID partition)
{
    return partition ? nullptr : MmGetPhysicalMemoryRanges();
}

PPHYSICAL_MEMORY_RANGE NTAPI MmGetPhysicalMemoryRangesEx2(PVOID partition, ULONG flags)
{
    return partition || (flags & ~3u) ? nullptr : MmGetPhysicalMemoryRanges();
}

PVOID NTAPI MmGetVirtualForPhysical(LARGE_INTEGER address)
{
  ULONG64 pa = (ULONG64)address.QuadPart;
  if (MiIsHiddenPhysical(pa))
    return nullptr;
  PMMPFN pfn = MiGetPfn(pa);
#ifdef __x86_64__
  if (pfn && !(pfn->Flags & (MM_PFN_FREE | MM_PFN_CACHED)) &&
      pfn->PteAddress >= MmPteBase &&
      pfn->PteAddress < MmPteBase + 0x8000000000ull &&
      (pfn->PteAddress & 7ull) == 0) {
    ULONG64 off = pfn->PteAddress - MmPteBase;
    ULONG64 va = (ULONG64)(((LONG64)(off << 25)) >> 16) + (pa & 0xFFF);
    if (va < KiPhysmapBase || va >= KiPhysmapBase + 0x8000000000ull)
      return (PVOID)va;
  }
#else
  (void)pfn;
#endif
  return nullptr;
}

BOOLEAN NTAPI MmIsNonPagedSystemAddressValid(PVOID address)
{
    return (ULONG_PTR)address > MIME_USER_ADDRESS_LIMIT && MmIsAddressValid(address);
}

NTSTATUS NTAPI MmUnmapViewOfSection(PEPROCESS process, PVOID base)
{
    return MiUnmapViewOfSection(process, base);
}

void FASTCALL ExfUnblockPushLock(PVOID lock, PVOID wait_block)
{
  (void)wait_block;
  if (!lock)
    return;
  __atomic_exchange_n(&((PEX_PUSH_LOCK)lock)->Value, 0, __ATOMIC_ACQ_REL);
}

/* the Zw services: the Nt ones with the previous mode kernel, so kernel buffers and handles are taken as they are. */
#define ZW_CALL(call)                                                                                                \
    do {                                                                                                             \
        PKTHREAD current_ = KiCurrentThread();                                                                       \
        KPROCESSOR_MODE old_ = current_->PreviousMode;                                                               \
        current_->PreviousMode = KernelMode;                                                                         \
        NTSTATUS status_ = (call);                                                                                   \
        current_->PreviousMode = old_;                                                                               \
        return status_;                                                                                              \
    } while (0)

NTSTATUS NTAPI NtDeviceIoControlFile(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context,
                                     PIO_STATUS_BLOCK iosb, ULONG code, PVOID in, ULONG in_length, PVOID out,
                                     ULONG out_length);
NTSTATUS NTAPI NtOpenDirectoryObject(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTSTATUS NTAPI NtOpenSection(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTSTATUS NTAPI NtOpenThread(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PCLIENT_ID cid);
NTSTATUS NTAPI NtQueryDirectoryObject(HANDLE handle, PVOID buffer, ULONG length, BOOLEAN single, BOOLEAN restart,
                                      PULONG context, PULONG returned);
NTSTATUS NTAPI NtQueryInformationThread(HANDLE handle, THREADINFOCLASS klass, PVOID info, ULONG length,
                                        PULONG returned);
NTSTATUS NTAPI NtTerminateProcess(HANDLE handle, NTSTATUS status);
NTSTATUS NTAPI NtTraceControl(ULONG code, PVOID in, ULONG in_len, PVOID out, ULONG out_len, PULONG returned);

NTSTATUS NTAPI ZwDeviceIoControlFile(HANDLE handle, HANDLE event, PIO_APC_ROUTINE apc, PVOID apc_context,
                                     PIO_STATUS_BLOCK iosb, ULONG code, PVOID in, ULONG in_length, PVOID out,
                                     ULONG out_length)
{
    ZW_CALL(NtDeviceIoControlFile(handle, event, apc, apc_context, iosb, code, in, in_length, out, out_length));
}

NTSTATUS NTAPI ZwOpenDirectoryObject(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes)
{
    ZW_CALL(NtOpenDirectoryObject(handle, access, attributes));
}

NTSTATUS NTAPI ZwOpenSection(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes)
{
    ZW_CALL(NtOpenSection(handle, access, attributes));
}

NTSTATUS NTAPI ZwOpenThread(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PCLIENT_ID cid)
{
    ZW_CALL(NtOpenThread(handle, access, attributes, cid));
}

NTSTATUS NTAPI ZwQueryDirectoryObject(HANDLE handle, PVOID buffer, ULONG length, BOOLEAN single, BOOLEAN restart,
                                      PULONG context, PULONG returned)
{
    ZW_CALL(NtQueryDirectoryObject(handle, buffer, length, single, restart, context, returned));
}

NTSTATUS NTAPI ZwQueryInformationThread(HANDLE handle, THREADINFOCLASS klass, PVOID info, ULONG length, PULONG returned)
{
    ZW_CALL(NtQueryInformationThread(handle, klass, info, length, returned));
}

NTSTATUS NTAPI ZwTerminateProcess(HANDLE handle, NTSTATUS exit_status)
{
    ZW_CALL(NtTerminateProcess(handle, exit_status));
}

NTSTATUS NTAPI ZwTraceControl(ULONG code, PVOID in, ULONG in_length, PVOID out, ULONG out_length, PULONG returned)
{
    ZW_CALL(NtTraceControl(code, in, in_length, out, out_length, returned));
}

/*
 * the DOS path of a file, as an OBJECT_NAME_INFORMATION from paged pool the caller frees: the drive letter whose
 * link names the file's volume, then the path in the volume.
 */
static NTSTATUS file_dos_name(PFILE_OBJECT file, POBJECT_NAME_INFORMATION *out);

NTSTATUS NTAPI IoQueryFileDosDeviceName(PFILE_OBJECT file, POBJECT_NAME_INFORMATION *out)
{
    ZW_CALL(file_dos_name(file, out));
}

static NTSTATUS file_dos_name(PFILE_OBJECT file, POBJECT_NAME_INFORMATION *out)
{
    WCHAR full[1024];
    UNICODE_STRING name;
    NTSTATUS status = ObpQueryNameString(file, &name, full, RTL_NUMBER_OF(full));
    if (!NT_SUCCESS(status))
        return status;
    WCHAR dos[1040];
    ULONG length = 0;
    for (WCHAR letter = L'A'; letter <= L'Z' && !length; letter++) {
        WCHAR link_text[] = L"\\GLOBAL??\\X:";
        link_text[10] = letter;
        UNICODE_STRING link_name;
        RtlInitUnicodeString(&link_name, link_text);
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa, &link_name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
        HANDLE link;
        if (!NT_SUCCESS(NtOpenSymbolicLinkObject(&link, GENERIC_READ, &oa)))
            continue;
        WCHAR target_text[256];
        UNICODE_STRING target = {0, sizeof(target_text) - sizeof(WCHAR), target_text};
        NTSTATUS queried = NtQuerySymbolicLinkObject(link, &target, nullptr);
        ZwClose(link);
        USHORT n = target.Length;
        if (!NT_SUCCESS(queried) || !n || name.Length <= n || memcmp(name.Buffer, target.Buffer, n) ||
            name.Buffer[n / sizeof(WCHAR)] != L'\\')
            continue;
        dos[0] = letter;
        dos[1] = L':';
        ULONG rest = (name.Length - n) / sizeof(WCHAR);
        if (rest + 2 >= RTL_NUMBER_OF(dos))
            return STATUS_NAME_TOO_LONG;
        memcpy(dos + 2, name.Buffer + n / sizeof(WCHAR), rest * sizeof(WCHAR));
        length = rest + 2;
    }
    if (!length)
        return STATUS_OBJECT_NAME_NOT_FOUND;
    POBJECT_NAME_INFORMATION info = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*info) + (length + 1) * sizeof(WCHAR),
                                                    KI_TAG('I', 'o', 'D', 'n'));
    if (!info)
        return STATUS_INSUFFICIENT_RESOURCES;
    info->Name.Buffer = (PWSTR)(info + 1);
    memcpy(info->Name.Buffer, dos, length * sizeof(WCHAR));
    info->Name.Buffer[length] = 0;
    info->Name.Length = (USHORT)(length * sizeof(WCHAR));
    info->Name.MaximumLength = (USHORT)((length + 1) * sizeof(WCHAR));
    *out = info;
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ the rest of what drivers of other vendors import */

#if defined(__x86_64__)
/* inline in the headers, a function of the kernel for drivers of x64, exported under its name. */
void NTAPI KiExportInitializeSpinLock(PKSPIN_LOCK lock)
{
    *lock = 0;
}
#endif

SIZE_T NTAPI RtlCompareMemory(const void *a, const void *b, SIZE_T length)
{
    const UCHAR *x = a, *y = b;
    SIZE_T i = 0;
    while (i < length && x[i] == y[i])
        i++;
    return i;
}

#define RTL_DUPLICATE_UNICODE_STRING_NULL_TERMINATE 1
#define RTL_DUPLICATE_UNICODE_STRING_ALLOCATE_NULL_STRING 2

NTSTATUS NTAPI RtlValidateUnicodeString(ULONG flags, PCUNICODE_STRING s);

NTSTATUS NTAPI RtlDuplicateUnicodeString(ULONG flags, PCUNICODE_STRING source,
                                         PUNICODE_STRING target)
{
  BOOLEAN terminate =
    (flags & RTL_DUPLICATE_UNICODE_STRING_NULL_TERMINATE) != 0;
  BOOLEAN always =
    (flags & RTL_DUPLICATE_UNICODE_STRING_ALLOCATE_NULL_STRING) != 0;
  if ((flags & ~3u) || !target || (always && !terminate))
    return STATUS_INVALID_PARAMETER;
  NTSTATUS status = RtlValidateUnicodeString(0, source);
  if (!NT_SUCCESS(status))
    return status;

  USHORT length = source ? source->Length : 0;
  if (terminate && length == 0xFFFE)
    return STATUS_NAME_TOO_LONG;
  if (!length && !always) {
    *target = (UNICODE_STRING){};
    return STATUS_SUCCESS;
  }

  USHORT size = length + (terminate ? sizeof(WCHAR) : 0);
  PWCHAR buffer = ExAllocatePool2(POOL_FLAG_PAGED, size,
                                  KI_TAG('S', 't', 'r', 'g'));
  if (!buffer)
    return STATUS_NO_MEMORY;
  if (length)
    memcpy(buffer, source->Buffer, length);
  if (terminate)
    buffer[length / sizeof(WCHAR)] = 0;
  target->Length = length;
  target->MaximumLength = size;
  target->Buffer = buffer;
  return STATUS_SUCCESS;
}

/* the image a pc of the kernel or a driver is in, its base also in *base; nullptr outside any. */
PVOID NTAPI RtlPcToFileHeader(PVOID pc, PVOID *base)
{
  PKLDR_DATA_TABLE_ENTRY m = MiLookupModule((ULONG64)pc);
  if (m && MiIsBackingModule(m))
    m = nullptr;
  PVOID out = m ? m->DllBase : nullptr;
  if (base)
    *base = out;
  return out;
}

void NTAPI RtlTimeToTimeFields(PLARGE_INTEGER time, PVOID out)
{
    PTIME_FIELDS fields = out;
    LONGLONG t = time->QuadPart;
    LONGLONG days = t / 864000000000ll, rest = t % 864000000000ll;
    fields->Milliseconds = (SHORT)(rest / 10000 % 1000);
    rest /= 10000000;
    fields->Second = (SHORT)(rest % 60);
    fields->Minute = (SHORT)(rest / 60 % 60);
    fields->Hour = (SHORT)(rest / 3600);
    /* 1601-01-01 was a monday. */
    fields->Weekday = (SHORT)((days + 1) % 7);
    LONGLONG year = 1601;
    for (;;) {
        BOOLEAN leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        LONGLONG length = leap ? 366 : 365;
        if (days < length)
            break;
        days -= length;
        year++;
    }
    static const UCHAR months[2][12] = {{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31},
                                        {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}};
    BOOLEAN leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    int month = 0;
    while (days >= months[leap][month])
        days -= months[leap][month++];
    fields->Year = (SHORT)year;
    fields->Month = (SHORT)(month + 1);
    fields->Day = (SHORT)(days + 1);
}

void NTAPI KeQuerySystemTimePrecise(PLARGE_INTEGER time)
{
    KeQuerySystemTime(time);
}

BOOLEAN NTAPI KeAreAllApcsDisabled(void)
{
    return KiCurrentIrql() >= APC_LEVEL || KiCurrentThread()->SpecialApcDisable != 0;
}

#define ALL_PROCESSOR_GROUPS 0xFFFF

ULONG NTAPI KeQueryActiveProcessorCountEx(USHORT group)
{
    return group == 0 || group == ALL_PROCESSOR_GROUPS ? KeNumberProcessors : 0;
}

ULONG NTAPI KeQueryActiveProcessorCount(PULONG64 affinity)
{
    if (affinity)
        *affinity = KeNumberProcessors >= 64 ? ~0ull : (1ull << KeNumberProcessors) - 1;
    return KeNumberProcessors;
}

ULONG NTAPI KeQueryMaximumProcessorCountEx(USHORT group)
{
    return KeQueryActiveProcessorCountEx(group);
}

ULONG NTAPI KeGetCurrentProcessorNumberEx(PPROCESSOR_NUMBER number)
{
    ULONG n = KeGetCurrentPrcb()->Number;
    if (number) {
        number->Group = 0;
        number->Number = (UCHAR)n;
        number->Reserved = 0;
    }
    return n;
}

typedef ULONG_PTR(NTAPI *PKIPI_BROADCAST_WORKER)(ULONG_PTR argument);

/*
 * KeIpiGenericCall: the routine on every processor at once at IPI_LEVEL, the answer the caller's own. as on windows
 * the processors meet first: each target counts itself in and waits, the caller waits until all are in, lets them
 * go and runs the routine itself, then waits until every target is done. drivers rely on that, a routine may hold
 * the others while it looks at the machine.
 *
 * the caller holds the kernel lock, so the targets join without it: from the interrupt, or from a spin for the
 * kernel or dispatcher lock with interrupts off, see KiGenericJoin. what the routine interrupted keeps its registers
 * and extended state, saved in the processor's own area.
 */
#define IPI_LEVEL 14
#define SYNCH_LEVEL 12

#ifdef __x86_64__
extern ULONG KiXsaveSize;
#endif

static volatile LONG g_generic_lock;

static struct {
    PKIPI_BROADCAST_WORKER Worker;
    ULONG_PTR Argument;
    volatile LONG Arrived;
    volatile LONG Running;
} g_generic;

/* set once every processor has its area: HalHypercall marks the processor away from then on. */
UCHAR KiHostAwayReady;

#define GENERIC_PENDING 1
/* the caller counted the processor in while it was in the host, which may wait for what the others do. */
#define GENERIC_EXCUSED 2

/* saves and restores IF so a worker that runs sti cannot re-enable interrupts across exit. */
void KiJoinGenericCall(void)
{
  ULONG64 irq = KiDisableInterrupts();
  PKPCR pcr = KeGetPcr();
  UCHAR state = __atomic_exchange_n(&pcr->GenericPending, 0, __ATOMIC_ACQ_REL);
  if (!state) {
    KiRestoreInterrupts(irq);
    return;
  }
  if (state == GENERIC_PENDING)
    __atomic_sub_fetch(&g_generic.Arrived, 1, __ATOMIC_ACQ_REL);
  while (__atomic_load_n(&g_generic.Arrived, __ATOMIC_ACQUIRE))
    KiPause();
  KIRQL old = KiCurrentIrql();
  KIRQL old_sw = pcr->Irql;
#ifdef __x86_64__
  pcr->GenericActive = 1;
#endif
  KiSetIrql(pcr, IPI_LEVEL);
  KiInvokeCallback4((PVOID)g_generic.Worker, TRUE, g_generic.Argument, 0, 0, 0);
  /* disable IF and decrement Running before lowering CR8 so no interrupt can take KiKernelLock mid-exit. */
  KiDisableInterrupts();
  __atomic_sub_fetch(&g_generic.Running, 1, __ATOMIC_RELEASE);
#ifdef __x86_64__
  pcr->GenericActive = 0;
#endif
  pcr->Irql = old < old_sw ? old : old_sw;
#ifdef __x86_64__
  KiWriteCr8(old);
#endif
  KiRestoreInterrupts(irq);
}

/* the area each processor keeps the extended state of what a generic call interrupts in, made once. */
static BOOLEAN generic_areas(void)
{
    for (ULONG i = 0; i < KeNumberProcessors; i++) {
        PKPCR pcr = CONTAINING_RECORD(KiProcessorBlock[i], KPCR, Prcb);
        if (pcr->GenericXSave)
            continue;
        if (KiCurrentIrql() > DISPATCH_LEVEL)
            return FALSE;
        PUCHAR area = ExAllocatePool2(POOL_FLAG_NON_PAGED, KiXsaveSize + 64, KI_TAG('K', 'i', 'G', 'x'));
        if (!area)
            return FALSE;
        pcr->GenericXSave = (PVOID)(((ULONG_PTR)area + 63) & ~(ULONG_PTR)63);
    }
    return TRUE;
}

void KiInitGenericCallAreas(void)
{
    if (KeNumberProcessors >= 2 && generic_areas())
        KiHostAwayReady = 1;
}

ULONG_PTR NTAPI KeIpiGenericCall(PKIPI_BROADCAST_WORKER worker, ULONG_PTR argument)
{
    ULONG count = KeNumberProcessors;
    if (count > 1 && !generic_areas())
        count = 1;
    KIRQL old = KiCurrentIrql();
    BOOLEAN raised = old < SYNCH_LEVEL;
    if (raised)
        old = KfRaiseIrql(SYNCH_LEVEL);
    PKPCR pcr = KeGetPcr();
    while (__atomic_exchange_n(&g_generic_lock, 1, __ATOMIC_ACQUIRE)) {
        if (__atomic_load_n(&pcr->GenericPending, __ATOMIC_ACQUIRE))
            KiJoinGenericCall();
        KiPause();
    }
    g_generic.Worker = worker;
    g_generic.Argument = argument;
    __atomic_store_n(&g_generic.Running, (LONG)count - 1, __ATOMIC_RELAXED);
    __atomic_store_n(&g_generic.Arrived, (LONG)count, __ATOMIC_RELEASE);
    ULONG64 targets = 0;
    for (ULONG i = 0; i < count && i < 64; i++) {
        if (i == pcr->Prcb.Number)
            continue;
        PKPCR target = CONTAINING_RECORD(KiProcessorBlock[i], KPCR, Prcb);
        __atomic_store_n(&target->GenericPending, 1, __ATOMIC_RELEASE);
        targets |= 1ull << i;
    }
    if (targets) {
      HalSendGenericIpi(targets);
      if (KiKernelLockPhys &&
          __atomic_load_n(&KiKernelLock[KI_LOCK_SLEEPERS], __ATOMIC_ACQUIRE)) {
        HalHypercall(MIME_HC_LOCK_WAKE, KiKernelLockPhys, 0, 0, 0, 0, 0,
                     nullptr);
      }
    }
    /* a processor in the host is held already: it joins when it is back, and the others are not kept for it. */
    while (__atomic_load_n(&g_generic.Arrived, __ATOMIC_ACQUIRE) != 1) {
        for (ULONG64 left = targets; left; left &= left - 1) {
            ULONG i = (ULONG)__builtin_ctzll(left);
            PKPCR target = CONTAINING_RECORD(KiProcessorBlock[i], KPCR, Prcb);
            UCHAR pending = GENERIC_PENDING;
            if (__atomic_load_n(&target->GenericPending, __ATOMIC_ACQUIRE) != GENERIC_PENDING)
                targets &= ~(1ull << i);
            else if (__atomic_load_n(&target->HostAway, __ATOMIC_ACQUIRE) &&
                     __atomic_compare_exchange_n(&target->GenericPending, &pending, GENERIC_EXCUSED, FALSE,
                                                 __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                __atomic_sub_fetch(&g_generic.Arrived, 1, __ATOMIC_ACQ_REL);
                targets &= ~(1ull << i);
            }
        }
        KiPause();
    }
    KIRQL saved_irql = KiCurrentIrql();
    KIRQL saved_sw = pcr->Irql;
    BOOLEAN saved_if = KiInterruptsEnabled();
#ifdef __x86_64__
    pcr->GenericActive = 1;
#endif
    KiSetIrql(pcr, IPI_LEVEL);
    __atomic_store_n(&g_generic.Arrived, 0, __ATOMIC_RELEASE);
    ULONG_PTR answer =
      KiInvokeCallback4((PVOID)worker, TRUE, argument, 0, 0, 0);
    KiDisableInterrupts();
#ifdef __x86_64__
    pcr->GenericActive = 0;
#endif
    pcr->Irql = saved_irql < saved_sw ? saved_irql : saved_sw;
#ifdef __x86_64__
    KiWriteCr8(saved_irql);
#endif
    if (saved_if)
      KiEnableInterrupts();
    while (__atomic_load_n(&g_generic.Running, __ATOMIC_ACQUIRE))
        KiPause();
    __atomic_store_n(&g_generic_lock, 0, __ATOMIC_RELEASE);
    if (raised)
        KeLowerIrql(old);
    return answer;
}

typedef struct _GROUP_AFFINITY {
    KAFFINITY Mask;
    USHORT Group;
    USHORT Reserved[3];
} GROUP_AFFINITY, *PGROUP_AFFINITY;

#define INVALID_PROCESSOR_INDEX 0xFFFFFFFF

static KAFFINITY active_mask(void)
{
    return KeNumberProcessors >= 64 ? ~0ull : (1ull << KeNumberProcessors) - 1;
}

KAFFINITY NTAPI KeQueryActiveProcessors(void)
{
    return active_mask();
}

USHORT KeNumberNodes = 1;

USHORT NTAPI KeGetCurrentNodeNumber(void)
{
  USHORT nodes = __atomic_load_n(&KeNumberNodes, __ATOMIC_RELAXED);
  if (nodes <= 1u)
    return 0;
  return (USHORT)(KeGetCurrentProcessorNumber() % nodes);
}

USHORT NTAPI KeQueryHighestNodeNumber(void)
{
  USHORT nodes = __atomic_load_n(&KeNumberNodes, __ATOMIC_RELAXED);
  return nodes > 0 ? (USHORT)(nodes - 1u) : 0;
}

void NTAPI KeQueryNodeActiveAffinity(USHORT node, PGROUP_AFFINITY affinity, PUSHORT count)
{
    if (affinity) {
        memset(affinity, 0, sizeof(*affinity));
        affinity->Mask = node == 0 ? active_mask() : 0;
    }
    if (count)
        *count = node == 0 ? (USHORT)KeNumberProcessors : 0;
}

NTSTATUS NTAPI KeGetProcessorNumberFromIndex(ULONG index, PPROCESSOR_NUMBER number)
{
    if (index >= KeNumberProcessors)
        return STATUS_INVALID_PARAMETER;
    number->Group = 0;
    number->Number = (UCHAR)index;
    number->Reserved = 0;
    return STATUS_SUCCESS;
}

ULONG NTAPI KeGetProcessorIndexFromNumber(PPROCESSOR_NUMBER number)
{
    if (number->Group != 0 || number->Number >= KeNumberProcessors)
        return INVALID_PROCESSOR_INDEX;
    return number->Number;
}

/*
 * system affinity: the current thread runs where the driver asks until it reverts to the affinity it had, which the
 * Ex forms hand back so the calls nest. a previous answer of 0 means there was no system affinity to go back to.
 */
static KAFFINITY set_system_affinity(KAFFINITY mask)
{
    PKTHREAD thread = KiCurrentThread();
    KAFFINITY previous = thread->SystemAffinityActive ? thread->Affinity : 0;
    if (!thread->SystemAffinityActive) {
        thread->UserAffinity = thread->Affinity;
        thread->SystemAffinityActive = TRUE;
    }
    mask &= active_mask();
    if (mask)
        KiSetAffinityThread(thread, mask);
    return previous;
}

static void revert_affinity(KAFFINITY previous)
{
    PKTHREAD thread = KiCurrentThread();
    if (previous) {
        set_system_affinity(previous);
        return;
    }
    if (!thread->SystemAffinityActive)
        return;
    thread->SystemAffinityActive = FALSE;
    KiSetAffinityThread(thread, thread->UserAffinity);
}

void NTAPI KeSetSystemAffinityThread(KAFFINITY affinity)
{
    set_system_affinity(affinity);
}

KAFFINITY NTAPI KeSetSystemAffinityThreadEx(KAFFINITY affinity)
{
    return set_system_affinity(affinity);
}

void NTAPI KeRevertToUserAffinityThread(void)
{
    revert_affinity(0);
}

void NTAPI KeRevertToUserAffinityThreadEx(KAFFINITY affinity)
{
    revert_affinity(affinity);
}

void NTAPI KeSetSystemGroupAffinityThread(PGROUP_AFFINITY affinity, PGROUP_AFFINITY previous)
{
    KAFFINITY old = set_system_affinity(affinity->Group == 0 ? affinity->Mask : 0);
    if (previous) {
        memset(previous, 0, sizeof(*previous));
        previous->Mask = old;
    }
}

void NTAPI KeRevertToUserGroupAffinityThread(PGROUP_AFFINITY previous)
{
    revert_affinity(previous->Group == 0 ? previous->Mask : 0);
}

KPRIORITY NTAPI KeQueryPriorityThread(PKTHREAD thread)
{
    return thread->Priority;
}

KPRIORITY NTAPI KeSetPriorityThread(PKTHREAD thread, KPRIORITY priority)
{
    KPRIORITY old = thread->Priority;
    KiSetPriorityThread(thread, priority);
    return old;
}

/* the increment over the process, as KeSetBasePriorityThread takes and answers it. */
LONG NTAPI KeSetBasePriorityThread(PKTHREAD thread, LONG increment)
{
    LONG old = KiQueryBasePriorityThread(thread);
    KiSetBasePriorityThread(thread, increment);
    return old;
}

/* an absolute base priority, which ends a saturation; the old base comes back. */
KPRIORITY NTAPI KeSetActualBasePriorityThread(PKTHREAD thread, KPRIORITY priority)
{
    KPRIORITY old = thread->BasePriority;
    KiSetPriorityThread(thread, priority);
    return old;
}

UCHAR NTAPI KeSetIdealProcessorThread(PKTHREAD thread, UCHAR processor)
{
    UCHAR old = (UCHAR)thread->IdealProcessor;
    if (processor < KeNumberProcessors)
        thread->IdealProcessor = processor;
    return old;
}

/* the old affinity of a thread the mask is taken for, which must name a processor that is there. */
KAFFINITY NTAPI KeSetAffinityThread(PKTHREAD thread, KAFFINITY affinity)
{
    KAFFINITY old = thread->Affinity;
    if (affinity & active_mask())
        KiSetAffinityThread(thread, affinity & active_mask());
    return old;
}

ULONG NTAPI KeQueryMaximumProcessorCount(void)
{
    return KeNumberProcessors;
}

USHORT NTAPI KeQueryActiveGroupCount(void)
{
    return 1;
}

USHORT NTAPI KeQueryMaximumGroupCount(void)
{
    return 1;
}

KAFFINITY NTAPI KeQueryGroupAffinity(USHORT group)
{
    return group == 0 ? active_mask() : 0;
}

/*
 * KeGenericCallDpc: the routine as a dpc of each processor. windows queues them all at once and the barrier holds
 * them together; dpcs run under the kernel lock here and cannot run at once, so the thread goes to each processor in
 * turn, and the barrier lets the last processor through as the one windows lets through.
 */
typedef struct GENERIC_CALL {
  volatile LONG Pending;
  LONG Count;
  volatile LONG BarrierCount;
  volatile ULONG BarrierSense;
} GENERIC_CALL;

static FAST_MUTEX g_generic_dpc_lock;
static volatile LONG g_generic_dpc_init;

void NTAPI KeSetTargetProcessorDpc(PRKDPC dpc, CCHAR number);

static void generic_dpc_lock_init(void)
{
  if (__atomic_load_n(&g_generic_dpc_init, __ATOMIC_ACQUIRE) == 2)
    return;
  LONG expected = 0;
  if (__atomic_compare_exchange_n(&g_generic_dpc_init, &expected, 1, FALSE,
                                  __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
    ExInitializeFastMutex(&g_generic_dpc_lock);
    __atomic_store_n(&g_generic_dpc_init, 2, __ATOMIC_RELEASE);
  }
  else {
    while (__atomic_load_n(&g_generic_dpc_init, __ATOMIC_ACQUIRE) != 2)
      KiPause();
  }
}

void NTAPI KeGenericCallDpc(PKDEFERRED_ROUTINE routine, PVOID context)
{
  ULONG count = KeNumberProcessors;
  if (!count)
    count = 1;
  if (count > 64)
    count = 64;
  generic_dpc_lock_init();
  ExAcquireFastMutex(&g_generic_dpc_lock);
  KDPC stack_dpcs[16];
  KDPC *dpcs = count <= RTL_NUMBER_OF(stack_dpcs)
                 ? stack_dpcs
                 : ExAllocatePool2(POOL_FLAG_NON_PAGED, count * sizeof(KDPC),
                                   KI_TAG('K', 'e', 'D', 'p'));
  if (!dpcs) {
    ExReleaseFastMutex(&g_generic_dpc_lock);
    return;
  }
  GENERIC_CALL call = {
    .Pending = (LONG)count,
    .Count = (LONG)count,
    .BarrierCount = (LONG)count,
    .BarrierSense = 0,
  };
  KIRQL old = KfRaiseIrql(DISPATCH_LEVEL);
  PKPRCB self_prcb = KeGetCurrentPrcb();
  ULONG self = self_prcb->Number;
  for (ULONG i = 0; i < count; i++) {
    KeInitializeDpc(&dpcs[i], routine, context);
    KeSetTargetProcessorDpc(&dpcs[i], (CCHAR)i);
    if (i != self)
      KeInsertQueueDpc(&dpcs[i], (PVOID)&call.Pending, &call);
  }
  self_prcb->InDpc = TRUE;
#ifdef __x86_64__
  __atomic_store_n(&self_prcb->DpcRoutineActive, TRUE, __ATOMIC_RELEASE);
#endif
  self_prcb->DpcCount++;
  routine(&dpcs[self], context, (PVOID)&call.Pending, &call);
  self_prcb->InDpc = FALSE;
#ifdef __x86_64__
  __atomic_store_n(&self_prcb->DpcRoutineActive, FALSE, __ATOMIC_RELEASE);
#endif
  KeLowerIrql(old);
  if (count > 1) {
    ULONG64 irq_state = KiDisableInterrupts();
    BOOLEAN held = KiKernelLock[KI_LOCK_OWNER] == KeGetCurrentPrcb()->Number;
    if (held)
      KiReleaseKernelLock();
    while (__atomic_load_n(&call.Pending, __ATOMIC_ACQUIRE) > 0) {
#ifdef __x86_64__
      PKPCR pcr = KeGetPcr();
      if (__atomic_load_n(&pcr->FlushPending, __ATOMIC_ACQUIRE))
        KiSettleTlbFlush();
      if (__atomic_load_n(&pcr->GenericPending, __ATOMIC_ACQUIRE))
        KiJoinGenericCall();
#endif
      KiPause();
    }
    if (held)
      KiAcquireKernelLock();
    KiRestoreInterrupts(irq_state);
  }
  if (dpcs != stack_dpcs)
    ExFreePool(dpcs);
  ExReleaseFastMutex(&g_generic_dpc_lock);
}

LOGICAL NTAPI KeSignalCallDpcSynchronize(PVOID argument)
{
  GENERIC_CALL *call = argument;
  if (!call || call->Count <= 1)
    return TRUE;
  ULONG sense = __atomic_load_n(&call->BarrierSense, __ATOMIC_ACQUIRE);
  LONG rem = __atomic_sub_fetch(&call->BarrierCount, 1, __ATOMIC_ACQ_REL);
  if (rem == 0) {
    __atomic_store_n(&call->BarrierCount, call->Count, __ATOMIC_RELEASE);
    __atomic_store_n(&call->BarrierSense, sense ^ 1u, __ATOMIC_RELEASE);
    return TRUE;
  }
  ULONG64 irq_state = KiDisableInterrupts();
  BOOLEAN held = KiKernelLock[KI_LOCK_OWNER] == KeGetCurrentPrcb()->Number;
  if (held)
    KiReleaseKernelLock();
  while (__atomic_load_n(&call->BarrierSense, __ATOMIC_ACQUIRE) == sense) {
#ifdef __x86_64__
    PKPCR pcr = KeGetPcr();
    if (__atomic_load_n(&pcr->FlushPending, __ATOMIC_ACQUIRE))
      KiSettleTlbFlush();
    if (__atomic_load_n(&pcr->GenericPending, __ATOMIC_ACQUIRE))
      KiJoinGenericCall();
#endif
    KiPause();
  }
  if (held)
    KiAcquireKernelLock();
  KiRestoreInterrupts(irq_state);
  return FALSE;
}

void NTAPI KeSignalCallDpcDone(PVOID argument)
{
  volatile LONG *pending = argument;
  __atomic_sub_fetch(pending, 1, __ATOMIC_ACQ_REL);
}

/* the dpcs queued on every processor so far have run when this returns. */
void NTAPI KeFlushQueuedDpcs(void)
{
    PKTHREAD thread = KiCurrentThread();
    ULONG64 saved = thread->Affinity;
    for (ULONG i = 0; i < KeNumberProcessors && i < 64; i++) {
        if (!KiProcessorBlock[i]->DpcHead.Next)
            continue;
        KiSetAffinityThread(thread, 1ull << i);
        KIRQL old = KfRaiseIrql(DISPATCH_LEVEL);
        KeLowerIrql(old);
    }
    KiSetAffinityThread(thread, saved);
}

#define BUFFER_EMPTY 0
#define BUFFER_INSERTED 1

/*
 * the callbacks a bug check calls to add to its dump. mime writes no dump, so they are kept for the driver to take
 * back and never called.
 */
static KSPIN_LOCK g_reason_lock;
static LIST_ENTRY g_reason_callbacks = {&g_reason_callbacks, &g_reason_callbacks};
static PKSPIN_LOCK g_reason_lock_ptr = &g_reason_lock;
static PLIST_ENTRY g_reason_head = &g_reason_callbacks;
static PLIST_ENTRY g_add_remove_pages_head = &g_reason_callbacks;

void KeAdoptBugCheckReasonLists(PKSPIN_LOCK lock, PLIST_ENTRY reason_head,
                                PLIST_ENTRY pages_head)
{
    if (!lock || !reason_head || !pages_head || g_reason_head == reason_head)
        return;
    KIRQL irql = KfRaiseIrql(HIGH_LEVEL);
    KeAcquireSpinLockAtDpcLevel(&g_reason_lock);
    KeAcquireSpinLockAtDpcLevel(lock);
    while (!IsListEmpty(&g_reason_callbacks)) {
        PLIST_ENTRY e = RemoveHeadList(&g_reason_callbacks);
        PKBUGCHECK_REASON_CALLBACK_RECORD rec =
          CONTAINING_RECORD(e, KBUGCHECK_REASON_CALLBACK_RECORD, Entry);
        PLIST_ENTRY dst = (rec->Reason == KbCallbackAddPages ||
                           (ULONG)rec->Reason == 6u)
                            ? pages_head
                            : reason_head;
        InsertTailList(dst, e);
    }
    g_reason_lock_ptr = lock;
    g_reason_head = reason_head;
    g_add_remove_pages_head = pages_head;
    KeReleaseSpinLockFromDpcLevel(lock);
    KeReleaseSpinLockFromDpcLevel(&g_reason_lock);
    KeLowerIrql(irql);
}

BOOLEAN NTAPI KeRegisterBugCheckReasonCallback(PKBUGCHECK_REASON_CALLBACK_RECORD record, PVOID routine,
                                               KBUGCHECK_CALLBACK_REASON reason, PUCHAR component)
{
    KIRQL irql = KfRaiseIrql(HIGH_LEVEL);
    PKSPIN_LOCK lock = g_reason_lock_ptr;
    PLIST_ENTRY head = (reason == KbCallbackAddPages || (ULONG)reason == 6u)
                         ? g_add_remove_pages_head
                         : g_reason_head;
    KeAcquireSpinLockAtDpcLevel(lock);
    BOOLEAN added = record->State == BUFFER_EMPTY || record->State > BUFFER_INSERTED;
    for (PLIST_ENTRY e = head->Flink; added && e != head; e = e->Flink)
        added = e != &record->Entry;
    if (added) {
        record->CallbackRoutine = routine;
        record->Reason = reason;
        record->Component = component;
        record->Checksum = (ULONG_PTR)routine + (ULONG_PTR)reason + (ULONG_PTR)component;
        record->State = BUFFER_INSERTED;
        if ((ULONG)reason == 7u)
            InsertTailList(head, &record->Entry);
        else
            InsertHeadList(head, &record->Entry);
    }
    KeReleaseSpinLockFromDpcLevel(lock);
    KeLowerIrql(irql);
    return added;
}

BOOLEAN NTAPI KeDeregisterBugCheckReasonCallback(PKBUGCHECK_REASON_CALLBACK_RECORD record)
{
    KIRQL irql = KfRaiseIrql(HIGH_LEVEL);
    PKSPIN_LOCK lock = g_reason_lock_ptr;
    KeAcquireSpinLockAtDpcLevel(lock);
    BOOLEAN removed = record->State == BUFFER_INSERTED;
    if (removed) {
        RemoveEntryList(&record->Entry);
        record->State = BUFFER_EMPTY;
    }
    KeReleaseSpinLockFromDpcLevel(lock);
    KeLowerIrql(irql);
    return removed;
}

/*
 * the routines KiHandleNmi runs, newest first. it walks them without the lock,
 * so taking one off waits for every walk to end before it frees it.
 */
typedef struct _KNMI_HANDLER_CALLBACK {
    struct _KNMI_HANDLER_CALLBACK *Next;
    PVOID Callback;
    PVOID Context;
    PVOID Handle;
} KNMI_HANDLER_CALLBACK;

#define NMI_TAG KI_TAG('K', 'N', 'M', 'I')

typedef BOOLEAN(NTAPI *PNMI_CALLBACK_)(PVOID context, BOOLEAN handled);

static KSPIN_LOCK g_nmi_lock;
static KNMI_HANDLER_CALLBACK *g_nmi_callbacks;
static PVOID *g_genuine_nmi_head;
static volatile LONG g_nmi_active;

void KeAdoptNmiCallbackHead(PVOID *head)
{
    if (!head)
        return;
    KIRQL irql;
    KeAcquireSpinLock(&g_nmi_lock, &irql);
    g_genuine_nmi_head = head;
    *head = g_nmi_callbacks;
    KeReleaseSpinLock(&g_nmi_lock, irql);
}

PVOID NTAPI KeRegisterNmiCallback(PVOID routine, PVOID context)
{
    if (!routine)
        return nullptr;
    KNMI_HANDLER_CALLBACK *c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), NMI_TAG);
    if (!c)
        return nullptr;
    c->Callback = routine;
    c->Context = context;
    c->Handle = c;
    KIRQL irql;
    KeAcquireSpinLock(&g_nmi_lock, &irql);
    c->Next = g_nmi_callbacks;
    __atomic_store_n(&g_nmi_callbacks, c, __ATOMIC_RELEASE);
    if (g_genuine_nmi_head)
        *g_genuine_nmi_head = c;
    KeReleaseSpinLock(&g_nmi_lock, irql);
    return c->Handle;
}

NTSTATUS NTAPI KeDeregisterNmiCallback(PVOID handle)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_nmi_lock, &irql);
    KNMI_HANDLER_CALLBACK **at = &g_nmi_callbacks;
    while (*at && (*at)->Handle != handle)
        at = &(*at)->Next;
    KNMI_HANDLER_CALLBACK *c = *at;
    if (c)
        __atomic_store_n(at, c->Next, __ATOMIC_SEQ_CST);
    if (g_genuine_nmi_head)
        *g_genuine_nmi_head = g_nmi_callbacks;
    KeReleaseSpinLock(&g_nmi_lock, irql);
    if (!c)
        return STATUS_INVALID_HANDLE;
    while (__atomic_load_n(&g_nmi_active, __ATOMIC_ACQUIRE) != 0)
        KiPause();
    ExFreePoolWithTag(c, NMI_TAG);
    return STATUS_SUCCESS;
}

typedef struct _NMI_SAVED_SLOT {
  ULONG64 *Addr;
  ULONG64 Orig;
} NMI_SAVED_SLOT;

static ULONG64 nmi_stack_top(PKPCR pcr, ULONG64 sp)
{
  PKTHREAD thread = KiCurrentThread();
  if ((ULONG64)thread > MIME_USER_ADDRESS_LIMIT) {
    ULONG64 lim = (ULONG64)(ULONG_PTR)thread->StackLimit;
    ULONG64 hi = (ULONG64)(ULONG_PTR)thread->StackBase;
    if ((ULONG64)(ULONG_PTR)thread->InitialStack > hi)
      hi = (ULONG64)(ULONG_PTR)thread->InitialStack;
    if (lim && hi > lim && sp >= lim && sp < hi)
      return hi;
  }
#ifdef __x86_64__
  PKPRCB prcb = pcr ? pcr->CurrentPrcb : nullptr;
  if (prcb) {
    if (prcb->DpcStack) {
      ULONG64 hi = (ULONG64)(ULONG_PTR)prcb->DpcStack;
      if (hi > 0x6000u && sp >= hi - 0x6000u && sp < hi)
        return hi;
    }
    if (prcb->IsrStack) {
      ULONG64 hi = (ULONG64)(ULONG_PTR)prcb->IsrStack;
      if (hi > 0x6000u && sp >= hi - 0x6000u && sp < hi)
        return hi;
    }
  }
  if (pcr && (ULONG64)pcr->TssBase > MIME_USER_ADDRESS_LIMIT) {
    static const ULONG ist_off[4] = {0x24, 0x2C, 0x34, 0x3C};
    static const ULONG64 ist_size[4] = {8192, 1024, 8192, 4096};
    for (ULONG i = 0; i < 4; i++) {
      ULONG64 hi = *(const ULONG64 *)(pcr->TssBase + ist_off[i]);
      if (hi > ist_size[i] && sp >= hi - ist_size[i] && sp < hi)
        return hi;
    }
  }
#else
  (void)pcr;
#endif
  return 0;
}

void KiHandleNmi(PKTRAP_FRAME frame)
{
  PKPCR pcr = KeGetPcr();
  KIRQL saved_irql = KiCurrentIrql();
  KIRQL saved_sw = pcr->Irql;
  KiSetIrql(pcr, HIGH_LEVEL);
  ULONG64 saved_rip = 0;
  BOOLEAN restored = TRUE;
  NMI_SAVED_SLOT saved[96];
  ULONG saved_count = 0;

  if (frame && !KI_TRAP_FROM_USER(frame)) {
    saved_rip = frame->Rip;
    ULONG64 canon = MiCanonicalizeKernelFrame(saved_rip);
    if (canon && canon != saved_rip) {
      frame->Rip = canon;
      restored = FALSE;
    }
    ULONG64 sp = frame->Rsp & ~7ull;
    ULONG64 top = sp > MIME_USER_ADDRESS_LIMIT ? nmi_stack_top(pcr, sp) : 0;
    if (top > sp) {
      if (top - sp > 0x6000u)
        top = sp + 0x6000u;
      for (ULONG64 a = sp; a + 8u <= top && saved_count < RTL_NUMBER_OF(saved);) {
        if ((a == sp || (a & (PAGE_SIZE - 1u)) == 0) &&
            !MmIsAddressMappedNoFault((PVOID)(ULONG_PTR)a)) {
          a = (a & ~(ULONG64)(PAGE_SIZE - 1u)) + PAGE_SIZE;
          continue;
        }
        ULONG64 v = *(const ULONG64 *)(ULONG_PTR)a;
        if (v > MIME_USER_ADDRESS_LIMIT &&
            (ULONG64)((LONG64)(v << 16) >> 16) == v) {
          ULONG64 c = MiCanonicalizeKernelFrame(v);
          if (c && c != v) {
            saved[saved_count].Addr = (ULONG64 *)(ULONG_PTR)a;
            saved[saved_count].Orig = v;
            saved_count++;
            *(ULONG64 *)(ULONG_PTR)a = c;
          }
        }
        a += 8u;
      }
    }
  }
  __atomic_fetch_add(&g_nmi_active, 1, __ATOMIC_SEQ_CST);
  BOOLEAN handled = FALSE;
  for (KNMI_HANDLER_CALLBACK *c = __atomic_load_n(&g_nmi_callbacks,
                                                  __ATOMIC_ACQUIRE);
       c; c = __atomic_load_n(&c->Next, __ATOMIC_ACQUIRE)) {
    if (c->Callback && ((PNMI_CALLBACK_)c->Callback)(c->Context, handled))
      handled = TRUE;
  }
  __atomic_fetch_sub(&g_nmi_active, 1, __ATOMIC_RELEASE);
  for (ULONG i = saved_count; i > 0; i--)
    *saved[i - 1].Addr = saved[i - 1].Orig;
  if (!restored)
    frame->Rip = saved_rip;
  pcr->Irql = saved_sw;
#ifdef __x86_64__
  KiWriteCr8(saved_irql);
#endif
}

/*
 * pages between two physical addresses for an mdl that maps none, as many as there are up to the size asked. the
 * frames come from anywhere in ram, which a driver that asks for the whole range gets on windows too; a narrower
 * range is answered only when the pages fall in it.
 */
#define MM_ALLOCATE_FULLY_REQUIRED_ 0x40u

PMDL NTAPI MmAllocatePagesForMdlEx(PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS skip, SIZE_T bytes,
                                   MEMORY_CACHING_TYPE cache, ULONG flags)
{
    (void)skip;
    (void)cache;
    SIZE_T pages = BYTES_TO_PAGES(bytes);
    if (!pages || pages > 0x100000)
        return nullptr;
    ULONG64 lo = (ULONG64)low.QuadPart;
    ULONG64 hi = (ULONG64)high.QuadPart;
    if (lo > hi)
        return nullptr;
    PMDL mdl = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(MDL) + pages * sizeof(ULONG64), KI_TAG('M', 'm', 'P', 'm'));
    if (!mdl)
        return nullptr;
    MmCreateMdl(mdl, nullptr, pages * PAGE_SIZE);
    PULONG64 frames = (PULONG64)(mdl + 1);
    SIZE_T got = 0;
    while (got < pages) {
        ULONG64 pa = MmAllocatePage();
        if (!pa)
            break;
        if (pa < lo || pa > hi || (PAGE_SIZE - 1) > hi - pa) {
            MmFreePage(pa);
            break;
        }
        frames[got++] = pa >> PAGE_SHIFT;
    }
    if (!got || ((flags & MM_ALLOCATE_FULLY_REQUIRED_) && got < pages)) {
        for (SIZE_T i = 0; i < got; i++)
            MmFreePage(frames[i] << PAGE_SHIFT);
        ExFreePool(mdl);
        return nullptr;
    }
    mdl->ByteCount = (ULONG)(got * PAGE_SIZE);
    mdl->MdlFlags |= MDL_PAGES_LOCKED;
    return mdl;
}

PMDL NTAPI MmAllocatePagesForMdl(PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS skip, SIZE_T bytes)
{
    return MmAllocatePagesForMdlEx(low, high, skip, bytes, MmCached, 0);
}

/* the pages go back; the mdl stays for the driver to free. */
void NTAPI MmFreePagesFromMdl(PMDL mdl)
{
    if (mdl->MdlFlags & MDL_MAPPED_TO_SYSTEM_VA)
        MmUnmapLockedPages(mdl->MappedSystemVa, mdl);
    PULONG64 frames = (PULONG64)(mdl + 1);
    SIZE_T pages = BYTES_TO_PAGES(mdl->ByteCount);
    for (SIZE_T i = 0; i < pages; i++)
        MmFreePage(frames[i] << PAGE_SHIFT);
    mdl->ByteCount = 0;
    mdl->MdlFlags &= ~MDL_PAGES_LOCKED;
}

typedef void(NTAPI *PEXPAND_STACK_CALLOUT)(PVOID parameter);

static void invoke_expanded_callout(PEXPAND_STACK_CALLOUT callout,
                                    PVOID parameter)
{
  KiInvokeCallback4((PVOID)callout, FALSE, (ULONG_PTR)parameter, 0, 0, 0);
}

static void __attribute__((noinline))
call_on_expanded_stack(PEXPAND_STACK_CALLOUT callout, PVOID parameter,
                       ULONG_PTR stack_top)
{
#ifdef __x86_64__
  ULONG_PTR target_sp = (stack_top & ~15ull) - 0x40ull;
  PVOID invoke = (PVOID)invoke_expanded_callout;
  __asm__ volatile("movq %%rsp, %%rbx\n\t"
                   "movq %[sp], %%rsp\n\t"
                   "callq *%%rax\n\t"
                   "movq %%rbx, %%rsp\n\t"
                   : "+a"(invoke), "+c"(callout), "+d"(parameter)
                   : [sp] "r"(target_sp)
                   : "rbx", "r8", "r9", "r10", "r11", "memory", "cc");
#elif defined(__aarch64__)
  ULONG_PTR target_sp = stack_top & ~15ull;
  __asm__ volatile("mov x19, sp\n\t"
                   "mov sp, %0\n\t"
                   "mov x0, %2\n\t"
                   "mov x1, %3\n\t"
                   "blr %1\n\t"
                   "mov sp, x19\n\t"
                   :
                   : "r"(target_sp), "r"(invoke_expanded_callout),
                     "r"(callout), "r"(parameter)
                   : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8",
                     "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16",
                     "x17", "x19", "x30", "memory");
#else
  (void)stack_top;
  invoke_expanded_callout(callout, parameter);
#endif
}

NTSTATUS NTAPI KeExpandKernelStackAndCalloutEx(PEXPAND_STACK_CALLOUT callout,
                                               PVOID parameter, SIZE_T size,
                                               BOOLEAN wait, PVOID context)
{
  (void)context;
  if (!callout)
    return STATUS_INVALID_PARAMETER_1;
  if (size > 0x12000u)
    return STATUS_INVALID_PARAMETER_3;
  if (wait && KeGetCurrentIrql() >= DISPATCH_LEVEL)
    return STATUS_INVALID_PARAMETER_4;
  if (KeGetCurrentIrql() > DISPATCH_LEVEL)
    return (NTSTATUS)0xC0000148L;
  PKTHREAD thread = KiCurrentThread();
  ULONG_PTR sp = (ULONG_PTR)__builtin_frame_address(0);
  ULONG_PTR limit = (ULONG_PTR)thread->StackLimit;
  ULONG_PTR base = (ULONG_PTR)thread->StackBase;
  if (sp > limit && sp <= base && (sp - limit) >= size + 0x1000u) {
    invoke_expanded_callout(callout, parameter);
    return STATUS_SUCCESS;
  }
  SIZE_T alloc_size = ROUND_TO_PAGES(size + 0x4000u);
  if (alloc_size < 0x6000u)
    alloc_size = 0x6000u;
  PVOID mem = ExAllocatePool2(POOL_FLAG_NON_PAGED, alloc_size,
                              KI_TAG('K', 'e', 'S', 't'));
  if (!mem)
    return STATUS_INSUFFICIENT_RESOURCES;
  ULONG_PTR new_top = ((ULONG_PTR)mem + alloc_size) & ~15ull;
  PVOID old_initial = thread->InitialStack;
  PVOID old_base = thread->StackBase;
  PVOID old_limit = thread->StackLimit;
  ULONG64 irq_state = KiDisableInterrupts();
  thread->InitialStack = (PVOID)new_top;
  thread->StackBase = (PVOID)new_top;
  thread->StackLimit = mem;
#ifdef __x86_64__
  PKPCR pcr = KeGetPcr();
  ULONG64 old_rsp_base =
    pcr->CurrentPrcb->RspBase ? pcr->CurrentPrcb->RspBase : (ULONG64)old_initial;
  ULONG64 old_tss_rsp0 =
    *(ULONG64 *)(pcr->Tss + 4) ? *(ULONG64 *)(pcr->Tss + 4) : (ULONG64)old_initial;
  pcr->CurrentPrcb->RspBase = (ULONG64)new_top;
  *(ULONG64 *)(pcr->Tss + 4) = (ULONG64)new_top;
#endif
  KiRestoreInterrupts(irq_state);
  call_on_expanded_stack(callout, parameter, new_top);
  irq_state = KiDisableInterrupts();
  thread->InitialStack = old_initial;
  thread->StackBase = old_base;
  thread->StackLimit = old_limit;
#ifdef __x86_64__
  pcr = KeGetPcr();
  pcr->CurrentPrcb->RspBase = old_rsp_base;
  *(ULONG64 *)(pcr->Tss + 4) = old_tss_rsp0;
#endif
  KiRestoreInterrupts(irq_state);
  ExFreePool(mem);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KeExpandKernelStackAndCallout(PEXPAND_STACK_CALLOUT callout, PVOID parameter, SIZE_T size)
{
    return KeExpandKernelStackAndCalloutEx(callout, parameter, size, TRUE, nullptr);
}

NTSTATUS NTAPI EtwEnableTrace(ULONG enable, ULONG flags, ULONG level, const GUID *guid, ULONG64 session,
                              UCHAR property, PVOID a7, PVOID a8)
{
    (void)a7, (void)a8;
    if (!guid)
        return STATUS_INVALID_PARAMETER;
    return EtwpEnableProvider((USHORT)(session & 0xFFFF), guid, enable, (UCHAR)level, (ULONG64)flags, 0, property);
}
