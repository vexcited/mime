/*
 * x64 interrupts and exceptions. every vector enters KiTrapDispatch with
 * the kernel lock held, see entry.S.
 */
#include "../../ntos.h"

#define STATUS_ARRAY_BOUNDS_EXCEEDED_CODE ((NTSTATUS)0xC000008CL)
#define STATUS_FLOAT_DENORMAL_OPERAND ((NTSTATUS)0xC000008DL)
#define STATUS_FLOAT_DIVIDE_BY_ZERO ((NTSTATUS)0xC000008EL)
#define STATUS_FLOAT_INEXACT_RESULT ((NTSTATUS)0xC000008FL)
#define STATUS_FLOAT_INVALID_OPERATION ((NTSTATUS)0xC0000090L)
#define STATUS_FLOAT_OVERFLOW ((NTSTATUS)0xC0000091L)
#define STATUS_FLOAT_STACK_CHECK ((NTSTATUS)0xC0000092L)
#define STATUS_FLOAT_UNDERFLOW ((NTSTATUS)0xC0000093L)
#define STATUS_INTEGER_OVERFLOW_CODE ((NTSTATUS)0xC0000095L)
#define STATUS_PRIVILEGED_INSTRUCTION_CODE ((NTSTATUS)0xC0000096L)
#define STATUS_SINGLE_STEP_CODE ((NTSTATUS)0x80000004L)
#define STATUS_WX86_SINGLE_STEP_CODE ((NTSTATUS)0x4000001EL)
#define STATUS_WX86_BREAKPOINT_CODE ((NTSTATUS)0x4000001FL)
#define STATUS_ASSERTION_FAILURE_CODE ((NTSTATUS)0xC0000420L)
#define STATUS_FLOAT_MULTIPLE_FAULTS ((NTSTATUS)0xC00002B4L)
#define STATUS_FLOAT_MULTIPLE_TRAPS ((NTSTATUS)0xC00002B5L)

/* the sse exception code for the unmasked flags mxcsr reports. */
static NTSTATUS simd_status(ULONG mxcsr)
{
    ULONG raised = mxcsr & ~(mxcsr >> 7) & 0x3F;
    if (raised & 0x01)
        return STATUS_FLOAT_INVALID_OPERATION;
    if (raised & 0x04)
        return STATUS_FLOAT_DIVIDE_BY_ZERO;
    if (raised & 0x02)
        return STATUS_FLOAT_DENORMAL_OPERAND;
    if (raised & 0x08)
        return STATUS_FLOAT_OVERFLOW;
    if (raised & 0x10)
        return STATUS_FLOAT_UNDERFLOW;
    if (raised & 0x20)
        return STATUS_FLOAT_INEXACT_RESULT;
    return STATUS_FLOAT_MULTIPLE_TRAPS;
}

static NTSTATUS x87_status(void)
{
    USHORT status, control;
    __asm__ volatile("fnstsw %0; fnstcw %1" : "=m"(status), "=m"(control));
    ULONG raised = status & ~control & 0x3F;
    if (raised & 0x01)
        return (status & 0x40) ? STATUS_FLOAT_STACK_CHECK : STATUS_FLOAT_INVALID_OPERATION;
    if (raised & 0x04)
        return STATUS_FLOAT_DIVIDE_BY_ZERO;
    if (raised & 0x02)
        return STATUS_FLOAT_DENORMAL_OPERAND;
    if (raised & 0x08)
        return STATUS_FLOAT_OVERFLOW;
    if (raised & 0x10)
        return STATUS_FLOAT_UNDERFLOW;
    if (raised & 0x20)
        return STATUS_FLOAT_INEXACT_RESULT;
    return STATUS_FLOAT_MULTIPLE_FAULTS;
}

/*
 * the instructions windows 11 answers with STATUS_PRIVILEGED_INSTRUCTION instead of an access violation: hlt, cli, sti,
 * in, out and their string forms, lldt, ltr, lgdt, lidt, lmsw, invlpg, swapgs, clts, sysret, invd, wbinvd, the moves of
 * control and debug registers, wrmsr, rdmsr, rdpmc and sysexit. vmcall and xsetbv are plain access violations.
 */
static BOOLEAN privileged_instruction(ULONG64 rip)
{
    UCHAR code[15] = {};
    ULONG length = sizeof(code);
    /* the instruction may end at the last byte of a page. */
    while (length && !NT_SUCCESS(KiCopyFromUser(code, (PVOID)rip, length)))
        length--;
    ULONG i = 0;
    for (; i < length; i++) {
        UCHAR b = code[i];
        BOOLEAN prefix = b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 || b == 0x2E || b == 0x36 ||
                         b == 0x3E || b == 0x26 || b == 0x64 || b == 0x65 || (b & 0xF0) == 0x40;
        if (!prefix)
            break;
    }
    if (i >= length)
        return FALSE;
    UCHAR op = code[i];
    if (op == 0xF4 || op == 0xFA || op == 0xFB || (op >= 0xE4 && op <= 0xE7) || (op >= 0xEC && op <= 0xEF) ||
        (op >= 0x6C && op <= 0x6F))
        return TRUE;
    if (op != 0x0F || i + 1 >= length)
        return FALSE;
    op = code[i + 1];
    if (op == 0x06 || op == 0x07 || op == 0x08 || op == 0x09 || (op >= 0x20 && op <= 0x23) || op == 0x30 || op == 0x32 ||
        op == 0x33 || op == 0x35)
        return TRUE;
    if ((op != 0x00 && op != 0x01) || i + 2 >= length)
        return FALSE;
    UCHAR modrm = code[i + 2];
    UCHAR reg = (modrm >> 3) & 7;
    if (op == 0x00)
      return reg == 0 || reg == 1 || reg == 2 || reg == 3;
    if (modrm == 0xF8)
      return TRUE;
    return reg == 4 || reg == 6 ||
           ((modrm & 0xC0) != 0xC0 &&
            (reg == 0 || reg == 1 || reg == 2 || reg == 3 || reg == 7));
}

static NTSTATUS hypercall_gp_status(ULONG64 rip)
{
  UCHAR code[8] = {};
  ULONG length = sizeof(code);
  while (length && !NT_SUCCESS(KiCopyFromUser(code, (PVOID)rip, length)))
    length--;
  ULONG i = 0;
  for (; i < length; i++) {
    UCHAR b = code[i];
    BOOLEAN prefix = b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 ||
                     b == 0xF3 || b == 0x2E || b == 0x36 || b == 0x3E ||
                     b == 0x26 || b == 0x64 || b == 0x65 || (b & 0xF0) == 0x40;
    if (!prefix)
      break;
  }
  if (i + 2 >= length || code[i] != 0x0F || code[i + 1] != 0x01)
    return 0;
  if (code[i + 2] == 0xD9 || code[i + 2] == 0xC1)
    return STATUS_ILLEGAL_INSTRUCTION;
  return 0;
}

/* the exception record windows builds for a user mode fault. */
static void build_record(PKTRAP_FRAME frame, PEXCEPTION_RECORD record)
{
    memset(record, 0, sizeof(*record));
    record->ExceptionAddress = (PVOID)frame->Rip;
    switch (frame->Vector) {
    case 0:
        record->ExceptionCode = STATUS_INTEGER_DIVIDE_BY_ZERO;
        break;
    case 1: {
        record->ExceptionCode = STATUS_SINGLE_STEP_CODE;
        /* handlers get the context with the trap flag off, as on windows: one that continues is not trapped again. */
        frame->Rflags &= ~0x100ull;
        break;
    }
    case 3:
        /*
         * int3 leaves rip after itself; windows reports and resumes at the breakpoint. the trap flag stays in the
         * context, so a handler that continues is stepped one instruction later. measured on windows 11.
         */
        frame->Rip--;
        record->ExceptionAddress = (PVOID)frame->Rip;
        record->ExceptionCode = STATUS_BREAKPOINT;
        record->NumberParameters = 1;
        break;
    case 4:
        /* into, or int 4: windows reports the byte before where it resumes. */
        record->ExceptionAddress = (PVOID)(frame->Rip - 1);
        record->ExceptionCode = STATUS_INTEGER_OVERFLOW_CODE;
        break;
    case 5:
        record->ExceptionCode = STATUS_ARRAY_BOUNDS_EXCEEDED_CODE;
        break;
    case 6:
        record->ExceptionCode = STATUS_ILLEGAL_INSTRUCTION;
        break;
    case 12:
      record->ExceptionCode = STATUS_ACCESS_VIOLATION;
      record->NumberParameters = 2;
      record->ExceptionInformation[0] = 0;
      record->ExceptionInformation[1] = ~0ull;
      break;
    case 13:
      if (frame->ErrorCode == 0) {
        NTSTATUS hv_code = hypercall_gp_status(frame->Rip);
        if (hv_code) {
          record->ExceptionCode = hv_code;
          break;
        }
        if (privileged_instruction(frame->Rip)) {
          record->ExceptionCode = STATUS_PRIVILEGED_INSTRUCTION_CODE;
          break;
        }
      }
      record->ExceptionCode = STATUS_ACCESS_VIOLATION;
      record->NumberParameters = 2;
      record->ExceptionInformation[0] = 0;
      record->ExceptionInformation[1] = ~0ull;
      break;
    case 14:
        record->ExceptionCode = STATUS_ACCESS_VIOLATION;
        record->NumberParameters = 2;
        record->ExceptionInformation[0] = (frame->ErrorCode & 0x10) ? 8 : (frame->ErrorCode & 0x2) ? 1 : 0;
        record->ExceptionInformation[1] = frame->Cr2;
        break;
    case 16:
        record->ExceptionCode = x87_status();
        break;
    case 17:
        record->ExceptionCode = STATUS_DATATYPE_MISALIGNMENT;
        break;
    case 19:
        record->ExceptionCode = simd_status(frame->MxCsr);
        break;
    case 0x29:
        /* __fastfail: rcx holds the failure code. */
        record->ExceptionCode = STATUS_STACK_BUFFER_OVERRUN;
        record->ExceptionFlags = EXCEPTION_NONCONTINUABLE;
        record->NumberParameters = 1;
        record->ExceptionInformation[0] = frame->Rcx;
        break;
    case 0x2C:
        /* an assertion is reported and resumed at its int 2c. */
        frame->Rip -= 2;
        record->ExceptionAddress = (PVOID)frame->Rip;
        record->ExceptionCode = STATUS_ASSERTION_FAILURE_CODE;
        break;
    case 0x2D:
        /* debug service: the breakpoint is reported past the byte that follows, and resumes on that byte. */
        record->ExceptionAddress = (PVOID)(frame->Rip + 1);
        record->ExceptionCode = STATUS_BREAKPOINT;
        record->NumberParameters = 1;
        /* the service asked for, in rax. */
        record->ExceptionInformation[0] = frame->Rax;
        break;
    default:
        record->ExceptionCode = STATUS_ILLEGAL_INSTRUCTION;
        break;
    }
    /*
     * a trap taken in the 32 bit code segment carries the wx86 codes. a program that
     * steps through a far jump into that segment waits for these and ignores the 64 bit ones.
     */
    if ((frame->Cs & 0xFFF8) == 0x20) {
        if (record->ExceptionCode == STATUS_SINGLE_STEP_CODE)
            record->ExceptionCode = STATUS_WX86_SINGLE_STEP_CODE;
        else if (record->ExceptionCode == STATUS_BREAKPOINT)
            record->ExceptionCode = STATUS_WX86_BREAKPOINT_CODE;
    }
}

/*
 * the alignment fault fixup of windows. a thread that asked for it, or whose process did, has the aligned packed
 * move that raised #gp rewritten in place to the unaligned one, and runs it again: movaps and movapd become movups
 * and movupd, movdqa becomes movdqu. one prefix of each kind at most, a segment, 66,
 * 67 and rex, in any order. F3 lands on the first byte of a movdqa whatever that byte was. the operand is not
 * looked at, so a move that faulted for another reason is rewritten too and faults again. the page keeps its
 * protection.
 */
static BOOLEAN fix_alignment_fault(PKTRAP_FRAME frame)
{
    if (!KiCurrentThread()->AutoAlignment && !(PsCurrentProcess()->DefaultHardErrorMode & 4 /* SEM_NOALIGNMENTFAULTEXCEPT */))
        return FALSE;
    UCHAR code[6];
    ULONG length = 0;
    while (length < sizeof(code) && NT_SUCCESS(KiCopyFromUser(&code[length], (PVOID)(frame->Rip + length), 1)))
        length++;
    ULONG seen = 0, i = 0;
    for (; i < length; i++) {
        UCHAR byte = code[i];
        ULONG kind;
        if (byte == 0x26 || byte == 0x2E || byte == 0x36 || byte == 0x3E || byte == 0x64 || byte == 0x65)
            kind = 1;
        else if (byte == 0x66)
            kind = 2;
        else if (byte == 0x67)
            kind = 4;
        else if ((byte & 0xF0) == 0x40)
            kind = 8;
        else
            break;
        if (seen & kind)
            return FALSE;
        seen |= kind;
    }
    if (i + 1 >= length || code[i] != 0x0F)
        return FALSE;
    UCHAR op = code[i + 1];
    NTSTATUS status;
    if (op == 0x28 || op == 0x29)
        status = MmPatchUserCode((PVOID)(frame->Rip + i + 1), (UCHAR)(op - 0x18));
    else if ((op == 0x6F || op == 0x7F) && (seen & 2))
        status = MmPatchUserCode((PVOID)frame->Rip, 0xF3);
    else
        return FALSE;
    if (!NT_SUCCESS(status))
        return FALSE;
    KiFlushInstructionCache();
    return TRUE;
}

static void user_exception(PKTRAP_FRAME frame)
{
    PKTHREAD thread = KiCurrentThread();
    thread->TrapFrame = frame;
    thread->PreviousMode = UserMode;
    ULONG64 gs_base = KiReadMsr(MSR_KERNEL_GS_BASE);
    KiEnableInterrupts();
    if (frame->Vector == 14 && !(frame->ErrorCode & 0x8)) {
        BOOLEAN write = (frame->ErrorCode & 0x2) != 0;
        BOOLEAN exec = (frame->ErrorCode & 0x10) != 0;
        if (exec && !write && frame->Rip == frame->Cr2 &&
            MiUserShadowFault(frame)) {
            KiExitToUserMode(frame);
            return;
        }
        if (MmAccessFault(frame->Cr2, write, exec, UserMode)) {
            KiExitToUserMode(frame);
            return;
        }
        /*
         * like KiPageFault of ntoskrnl: a failed access of 64-bit code while its gs base is not the teb, as
         * after a load of the gs selector, gets the teb back as gs base and runs again. wow64cpu loads the 32-bit
         * data selector into gs and then reads the 64-bit teb through gs. the gs base is read at the fault, as
         * windows keeps it in the trap frame: a switch since then has given the thread its teb back.
         */
        PVOID teb = thread->Teb;
        if (frame->Cs == 0x33 && teb && gs_base != (ULONG64)teb) {
            KiWriteMsr(MSR_KERNEL_GS_BASE, (ULONG64)teb);
            KiExitToUserMode(frame);
            return;
        }
    }

    if (frame->Vector == 13 && fix_alignment_fault(frame)) {
        KiExitToUserMode(frame);
        return;
    }

    /*
     * the debug services a kernel without a debugger takes for itself: the print, the
     * two notices of symbols and the command string raise nothing, rax stays, and the thread goes on past the byte
     * that follows the int 2d. the others are breakpoints. the text of a print is debug output of the program.
     */
    if (frame->Vector == 0x2D && (frame->Rax == 1 || (frame->Rax >= 3 && frame->Rax <= 5))) {
        char text[512];
        ULONG length = frame->Rdx < sizeof(text) ? (ULONG)frame->Rdx : (ULONG)sizeof(text);
        if (frame->Rax == 1 && length && NT_SUCCESS(KiCopyFromUser(text, (PVOID)frame->Rcx, length)))
            MimeSendDebugOutput(PsCurrentProcess(), text, length);
        frame->Rip++;
        KiExitToUserMode(frame);
        return;
    }
    EXCEPTION_RECORD record;
    KiCaptureDebugStatus(thread);
    if (frame->Vector == 1)
        KiRestoreHeldBreakpoint(thread, frame);
    build_record(frame, &record);
    /* a fast fail ends the process at once, no handler of the program sees it. */
    if (frame->Vector == 0x29) {
        PEPROCESS process = PsCurrentProcess();
        KiLogPrintf("fast fail %llu in process %u (%s)", (ULONGLONG)frame->Rcx,
                    (ULONG)(ULONG_PTR)process->UniqueProcessId, process->ImageFileName);
        KiDumpTrapFrame("user context", frame);
        KiTraceUserFrames(frame);
        /*
         * a debugger has it as a second chance that cannot be continued, its one parameter
         * the code, then windows error reporting hears of it through the error port.
         */
        EXCEPTION_RECORD fail = {.ExceptionCode = STATUS_STACK_BUFFER_OVERRUN, .ExceptionFlags = EXCEPTION_NONCONTINUABLE,
                                 .ExceptionAddress = (PVOID)frame->Rip, .NumberParameters = 1};
        fail.ExceptionInformation[0] = frame->Rcx;
        DbgkForwardException(&fail, TRUE);
        DbgkReportError(&fail);
        PspTerminateProcess(process, STATUS_STACK_BUFFER_OVERRUN);
        KiExitToUserMode(frame);
        return;
    }
    KiApplyFaultStatus(&record);
    if (!KiDispatchUserException(&record, frame)) {
        PEPROCESS process = PsCurrentProcess();
        KiLogPrintf("unhandled exception %08x in process %u (%s)", record.ExceptionCode,
                    (ULONG)(ULONG_PTR)process->UniqueProcessId, process->ImageFileName);
        KiDumpTrapFrame("user context", frame);
        PspTerminateProcess(process, record.ExceptionCode);
    }
    KiExitToUserMode(frame);
}

static void kernel_exception(PKTRAP_FRAME frame)
{
    PKTHREAD thread = KiCurrentThread();
  if (frame->Vector == 1) {
    ULONG64 dr[6];
    __asm__ volatile("mov %%dr6, %0" : "=r"(dr[4]));
    __asm__ volatile("mov %%dr0, %0" : "=r"(dr[0]));
    __asm__ volatile("mov %%dr1, %0" : "=r"(dr[1]));
    __asm__ volatile("mov %%dr2, %0" : "=r"(dr[2]));
    __asm__ volatile("mov %%dr3, %0" : "=r"(dr[3]));
    __asm__ volatile("mov %%dr7, %0" : "=r"(dr[5]));
    __asm__ volatile("mov %0, %%dr6" ::"r"(0xFFFF0FF0ull));
    ULONG64 dr6 = dr[4];
    BOOLEAN single_step =
      (frame->Rflags & 0x100ull) != 0 || (dr6 & 0x4000ull) != 0;
    frame->Rflags &= ~0x100ull;
    if (!single_step && (dr6 & 0xFull) != 0 && thread && thread->UserDr7) {
      BOOLEAN user_bp = TRUE;
      for (ULONG i = 0; i < 4; i++) {
        if ((dr6 & (1ull << i)) != 0 && dr[i] > MIME_USER_ADDRESS_LIMIT) {
          user_bp = FALSE;
          break;
        }
      }
      if (user_bp) {
        frame->Rflags |= 0x10000ull;
        return;
      }
    }
    if (KiDispatchKernelDebugTrap(frame, dr))
      return;
    if (!single_step) {
      if ((dr6 & 0xFull) != 0)
        frame->Rflags |= 0x10000ull;
      return;
    }
    KiDumpTrapFrame("kernel debug trap", frame);
    KeBugCheckEx(0x0000001E, 0x80000004, frame->Rip, dr6, 0);
  }
  if (frame->Vector == 14 && frame->Cr2 > MIME_USER_ADDRESS_LIMIT &&
      (frame->ErrorCode & 0x10) && frame->Rip == frame->Cr2) {
    ULONG_PTR target = MiSystemImageCallTarget(frame->Rip);
    if (!target) {
      ULONG_PTR caller = 0;
      if (MmIsAddressMappedNoFault((PVOID)frame->Rsp))
        caller = *(const ULONG_PTR *)frame->Rsp;
      target = MiResolveUnbackedSystemImageCall(frame->Rip, caller);
    }
    if (target) {
      frame->Rip = target;
      return;
    }
  }
    /* a page that is not there of an image the list of modules names is read from its file, at any irql. */
    if (frame->Vector == 14 && frame->Cr2 > MIME_USER_ADDRESS_LIMIT && !(frame->ErrorCode & 1) &&
        MiSystemImageFault(frame->Cr2))
        return;
    /* a pte the self map of a process has no page table for yet, as its first pte. */
    if (frame->Vector == 14 && frame->Cr2 > MIME_USER_ADDRESS_LIMIT && !(frame->ErrorCode & 1) &&
        MiSelfMapFault(frame->Cr2))
        return;
    /*
     * int 20 is KiSwInterrupt on windows, which delivers the software interrupts the processor owes and returns. the
     * kernel lock delivers them here as it is let go, so the trap returns at once.
     */
    if (frame->Vector == 0x20)
        return;
    /* the services a kernel without a debugger takes for itself, as for user code: the prompt stays a breakpoint. */
    if (frame->Vector == 0x2D && (frame->Rax == 1 || (frame->Rax >= 3 && frame->Rax <= 5))) {
        frame->Rip++;
        return;
    }
    if (frame->Vector == 0x29) {
        KiDumpTrapFrame("kernel fast fail", frame);
        KeBugCheckEx(0x00000139, frame->Rcx, (ULONG_PTR)frame, 0, 0); /* KERNEL_SECURITY_CHECK_FAILURE */
    }
    if (frame->Vector == 14) {
        ULONG_PTR address = frame->Cr2;
        BOOLEAN write = (frame->ErrorCode & 0x2) != 0;
        if (address <= MIME_USER_ADDRESS_LIMIT && KI_TRAP_INTERRUPTS_ENABLED(frame)) {
            /* demand faults on user memory touched by the kernel, only from interruptible code. */
            KiEnableInterrupts();
            if (MmAccessFault(address, write, FALSE, KernelMode))
                return;
        }
        if (address <= MIME_USER_ADDRESS_LIMIT && thread && thread->FaultRecovery) {
            KJUMP_BUFFER *recovery = thread->FaultRecovery;
            thread->FaultRecovery = recovery->Outer;
            if (KiCurrentIrql() > APC_LEVEL)
                KiSetIrql(KeGetPcr(), PASSIVE_LEVEL);
            KiEnableInterrupts();
            KiLongJump(recovery, 1);
        }
    }
    if ((frame->Vector == 12 || frame->Vector == 13) && thread &&
        thread->FaultRecovery) {
        /* a non canonical user pointer. */
        KJUMP_BUFFER *recovery = thread->FaultRecovery;
        thread->FaultRecovery = recovery->Outer;
        KiSetIrql(KeGetPcr(), PASSIVE_LEVEL);
        KiEnableInterrupts();
        KiLongJump(recovery, 1);
    }
    if (frame->Vector == 8) {
        ULONG64 gs = KiReadMsr(MSR_GS_BASE);
        ULONG64 kgs = KiReadMsr(MSR_KERNEL_GS_BASE);
        ULONG64 dr6 = 0, dr7 = 0;
        __asm__ volatile("mov %%dr6, %0; mov %%dr7, %1" : "=r"(dr6), "=r"(dr7));
        KiLogPrintf("double fault at rip %p rsp %p cr2 %p cs %x err %x gs %p kgs %p dr6 %llx dr7 %llx",
                    (PVOID)frame->Rip, (PVOID)frame->Rsp, (PVOID)frame->Cr2,
                    frame->Cs, frame->ErrorCode, (PVOID)gs, (PVOID)kgs,
                    dr6, dr7);
        KiDumpTrapFrame("double fault", frame);
        KeBugCheckEx(0x0000007F, 8, 0, frame->Rip, frame->Rsp);
    }
    if (KiDispatchKernelTrap(frame))
        return;
    KiDumpTrapFrame("kernel exception", frame);
    if (frame->Vector == 14)
        KeBugCheckEx(0x00000050, frame->Cr2, frame->ErrorCode, frame->Rip, 0); /* PAGE_FAULT_IN_NONPAGED_AREA */
    KeBugCheckEx(0x0000001E, frame->Vector, frame->ErrorCode, frame->Rip, 0); /* KMODE_EXCEPTION_NOT_HANDLED */
}

static void interrupt(PKTRAP_FRAME frame)
{
    if (KI_TRAP_FROM_USER(frame)) {
        KiCurrentThread()->TrapFrame = frame;
        KiCurrentThread()->PreviousMode = UserMode;
    }
    PKPCR pcr = KeGetPcr();
    PKPRCB prcb = pcr->CurrentPrcb;
    KIRQL old = KiCurrentIrql();
    KIRQL old_sw = pcr->Irql;
    KiSetIrql(pcr, CLOCK_LEVEL);
    __atomic_add_fetch(&prcb->InterruptCount, 1u, __ATOMIC_RELAXED);
    ULONG64 start = HalReadCounter();
    if (prcb->HaltedSince)
        KiIdleHaltEnded(prcb, start, frame->Vector == KI_VECTOR_IPI);

    switch (frame->Vector) {
    case KI_VECTOR_CLOCK:
        KiClockInterrupt(frame);
        break;
    case KI_VECTOR_HOST: {
        ULONG pending = __atomic_exchange_n(&HalSharedPage->irq_pending, 0, __ATOMIC_ACQ_REL);
        if (pending)
            MimeSessionInterrupt(pending);
        break;
    }
    }
    /* the interrupt is already ended, before the kernel lock was taken: see KiTrapCommon. */
    KiChargeServiceTime(prcb, start, FALSE);

    pcr->Irql = old < old_sw ? old : old_sw;
    KiWriteCr8(old);
    /* an idle processor in its wait may be without the kernel lock: its idle loop does this once the wait is over. */
    if (old < DISPATCH_LEVEL && !prcb->IdleWaiting && !pcr->GenericActive) {
        if (prcb->DpcPending) {
            KiSetIrql(pcr, DISPATCH_LEVEL);
            KiDeliverDpcs();
            KiSetIrql(pcr, old);
        }
        KiCheckPreemption();
        if (KI_TRAP_FROM_USER(frame))
            KiExitToUserMode(frame);
        else if (KI_TRAP_INTERRUPTS_ENABLED(frame))
            KiForeignCheckKept(frame->Rip);
    }
}

/*
 * the clock or the request of another processor taken in user mode, before the kernel lock. both are the dispatcher
 * lock's work, as on an idle processor, and so is the switch to another thread. interrupts stay off and UserMode
 * stays set, as in KiFastSystemService, and the lock is taken for what is left: a dpc, an apc, the end of the thread.
 * 0 leaves all of it to the usual way, 1 goes back to user mode without the lock and 2 with it.
 */
ULONG KiFastUserInterrupt(PKTRAP_FRAME frame)
{
    PKTHREAD thread = KiCurrentThread();
    PKPCR pcr = KeGetPcr();
    PKPRCB prcb = pcr->CurrentPrcb;
    ULONG vector = (ULONG)frame->Vector;
    thread->TrapFrame = frame;
    thread->PreviousMode = UserMode;
    KiNoteUserTrap(thread, frame);
    KiSetIrql(pcr, CLOCK_LEVEL);
    __atomic_add_fetch(&prcb->InterruptCount, 1u, __ATOMIC_RELAXED);
    ULONG64 start = HalReadCounter();
    if (vector == KI_VECTOR_CLOCK)
        KiClockInterrupt(frame);
    KiChargeServiceTime(prcb, start, FALSE);
    KiSetIrql(pcr, PASSIVE_LEVEL);

    BOOLEAN owned;
    for (;;) {
        /* the thread resumes on any processor, which may hold the lock from the thread before. */
        pcr = KeGetPcr();
        owned = KiKernelLock[KI_LOCK_OWNER] == pcr->Prcb.Number;
        if (owned || !pcr->Prcb.DispatchPending || KiCurrentIrql() != PASSIVE_LEVEL)
            break;
        KiCheckPreemption();
    }
    /* whoever asks for more after this finds the thread running and interrupts it again. */
    if (!owned && !pcr->Prcb.DpcPending && !thread->KernelApcPending && !thread->Terminating && !thread->UserApcPending &&
        KiCurrentIrql() == PASSIVE_LEVEL)
        return 1;
    if (!owned) {
        /* a processor that changes an address space waits for those in user mode, and the wait for the lock answers none. */
        pcr->UserMode = 0;
        KiAcquireKernelLock();
    }
    if (pcr->Prcb.DpcPending) {
        KIRQL old = KiCurrentIrql();
        KiSetIrql(pcr, DISPATCH_LEVEL);
        KiDeliverDpcs();
        KiSetIrql(pcr, old);
    }
    KiCheckPreemption();
    KiExitToUserMode(frame);
    return 2;
}

/* first try at a user not present page fault, before the kernel lock, see entry.S. */
BOOLEAN KiFastPageFault(PKTRAP_FRAME frame)
{
    KiNoteUserTrap(KiCurrentThread(), frame);
    return MmFastFault(frame->Cr2, (frame->ErrorCode & 0x2) != 0, (frame->ErrorCode & 0x10) != 0);
}

void KiTrapDispatch(PKTRAP_FRAME frame)
{
    if (frame->Flags & KTRAP_FLAG_LOCK_TAKEN)
        KiForeignTrapTaken(frame);
    /* this frame holds every register of user mode, which the frame of a system service does not. */
    if (KI_TRAP_FROM_USER(frame))
        KiNoteUserTrap(KiCurrentThread(), frame);
    if (frame->Vector >= KI_VECTOR_FIRST)
        interrupt(frame);
    else if (KI_TRAP_FROM_USER(frame))
        user_exception(frame);
    else
        kernel_exception(frame);
}
