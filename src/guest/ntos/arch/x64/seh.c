#include "../../ntos.h"
#include <seh/x64seh.h>

#define SEH_EXPORT
#define STATUS_INTEGER_DIVIDE_BY_ZERO ((NTSTATUS)0xC0000094L)
#define STATUS_INTEGER_OVERFLOW ((NTSTATUS)0xC0000095L)
#define STATUS_ARRAY_BOUNDS_EXCEEDED ((NTSTATUS)0xC000008CL)
#define STATUS_FLOAT_MULTIPLE_TRAPS ((NTSTATUS)0xC00002B5L)
#define STATUS_SINGLE_STEP_ ((NTSTATUS)0x80000004L)
#define STATUS_BREAKPOINT_ ((NTSTATUS)0x80000003L)
#define STATUS_ILLEGAL_INSTRUCTION_ ((NTSTATUS)0xC000001DL)
#define STATUS_PRIVILEGED_INSTRUCTION_ ((NTSTATUS)0xC0000096L)
#define STATUS_ASSERTION_FAILURE_ ((NTSTATUS)0xC0000420L)

/* the unwind data of KiTrapCommon in entry.S hardcodes where its machine frame is. */
MIME_STATIC_ASSERT(KTRAP_ERROR + 0x20 == 0x1B0, "KiTrapCommon unwind data");
MIME_STATIC_ASSERT(KTRAP_RBX == 0x118 && KTRAP_RBP == 0x120 && KTRAP_RSI == 0x128 && KTRAP_RDI == 0x130 &&
                       KTRAP_R12 == 0x158 && KTRAP_R15 == 0x170,
                   "KiTrapCommon unwind data");

/* what drivers compare user pointers against, as windows exports them, from its read only data. */
const ULONG_PTR MmUserProbeAddress = 0x7FFFFFFF0000;
const PVOID MmHighestUserAddress = (PVOID)0x7FFFFFFEFFFF;
const PVOID MmSystemRangeStart = (PVOID)0xFFFF800000000000;

void KiRestoreKernelContext(PCONTEXT context);
void NTAPI RtlCaptureContext(PCONTEXT context);
void NTAPI RtlRaiseException(PEXCEPTION_RECORD record);
EXCEPTION_DISPOSITION NTAPI RtlpExecuteHandlerForException(
    PEXCEPTION_RECORD record, PVOID frame, PCONTEXT context,
    PDISPATCHER_CONTEXT dispatcher, PEXCEPTION_ROUTINE handler);
EXCEPTION_DISPOSITION NTAPI RtlpExecuteHandlerForUnwind(PEXCEPTION_RECORD record, PVOID frame, PCONTEXT context,
                                                        PDISPATCHER_CONTEXT dispatcher, PEXCEPTION_ROUTINE handler);

extern PKLDR_DATA_TABLE_ENTRY MiLookupVisibleModule(ULONG_PTR address);

static PVOID lookup_function_entry(ULONG64 pc, PULONG64 image_base,
                                   BOOLEAN allow_backing)
{
  PKLDR_DATA_TABLE_ENTRY m =
    allow_backing ? MiLookupModule(pc) : MiLookupVisibleModule(pc);
  if (!m || (!allow_backing && MiIsBackingModule(m))) {
    if (image_base)
      *image_base = 0;
    return nullptr;
  }
  ULONG64 base = (ULONG64)m->DllBase;
  if (image_base)
    *image_base = base;
  if (!m->ExceptionTable)
    return nullptr;
  return search_table(m->ExceptionTable,
                      m->ExceptionTableSize / sizeof(RUNTIME_FUNCTION),
                      (ULONG)(pc - base), base);
}

[[gnu::noinline]] PVOID NTAPI RtlLookupFunctionEntry(ULONG64 pc,
                                                     PULONG64 image_base,
                                                     PVOID history)
{
  (void)history;
  ULONG_PTR caller = (ULONG_PTR)__builtin_return_address(0);
  PKLDR_DATA_TABLE_ENTRY cm = MiLookupModule(caller);
  BOOLEAN internal = cm && (cm == MiBackingKernelModule() ||
                            MiIsBackingModule(cm));
  return lookup_function_entry(pc, image_base, internal);
}

static BOOLEAN stack_bounds_for(ULONG64 sp, PULONG64 low, PULONG64 high)
{
  if (sp < 0xFFFF800000000000ull)
    return FALSE;
  PKTHREAD thread = KiCurrentThread();
  if ((ULONG64)thread >= 0xFFFF800000000000ull) {
    ULONG64 limit = (ULONG64)thread->StackLimit;
    ULONG64 top = (ULONG64)thread->InitialStack;
    if (limit && top > limit && sp >= limit && sp < top) {
      *low = limit;
      *high = top;
      return TRUE;
    }
  }
  PKPCR pcr = KeGetPcr();
  if ((ULONG64)pcr >= 0xFFFF800000000000ull &&
      (ULONG64)pcr->TssBase >= 0xFFFF800000000000ull) {
    static const ULONG ist_off[4] = {0x24, 0x2C, 0x34, 0x3C};
    static const ULONG64 ist_size[4] = {8192, 1024, 8192, 4096};
    for (ULONG i = 0; i < 4; i++) {
      ULONG64 top = *(const ULONG64 *)(pcr->TssBase + ist_off[i]);
      if (top > ist_size[i] && sp >= top - ist_size[i] && sp < top) {
        *low = top - ist_size[i];
        *high = top;
        return TRUE;
      }
    }
  }
  return FALSE;
}

static BOOLEAN frame_in_stack_bounds(ULONG64 frame, ULONG64 low, ULONG64 high)
{
  return !(frame & 7) && low < high && frame >= low && frame <= high - 8;
}

void NTAPI RtlRestoreContext(PCONTEXT context, PEXCEPTION_RECORD record)
{
  (void)record;
  if (!context || context->Rsp < 0xFFFF800000000000ull ||
      context->Rip < 0xFFFF800000000000ull) {
    KiLogPrintf("RtlRestoreContext invalid rip %p rsp %p",
                context ? (PVOID)context->Rip : nullptr,
                context ? (PVOID)context->Rsp : nullptr);
    KeBugCheckEx(0x0000001E, (ULONG_PTR)STATUS_INVALID_UNWIND_TARGET,
                 context ? context->Rip : 0, context ? context->Rsp : 0, 0);
  }
  KiForeignRestore(context);
  KiRestoreKernelContext(context);
}

DECLSPEC_NORETURN void NTAPI RtlRaiseStatus(NTSTATUS status)
{
    EXCEPTION_RECORD record = {};
    record.ExceptionCode = status;
    record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
    RtlRaiseException(&record);
    KeBugCheckEx(0x0000001E, (ULONG_PTR)status, 0, 0, 0);
}

static BOOLEAN unwind_page_mapped(ULONG64 addr)
{
  if ((ULONG64)((LONG64)(addr << 16) >> 16) != addr)
    return FALSE;
  if (MmIsAddressMappedNoFault((PVOID)addr))
    return TRUE;
  if (addr >= 0xFFFF800000000000ull) {
    if (MiTranslateLargePte(MiKernelRoot(), (ULONG_PTR)addr, nullptr,
                            nullptr)) {
      return TRUE;
    }
    if (addr >= MIME_KVA_KERNEL && MiSystemImageFault((ULONG_PTR)addr)) {
      return MiTranslateLargePte(MiKernelRoot(), (ULONG_PTR)addr, nullptr,
                                 nullptr);
    }
  }
  return FALSE;
}

#include <seh/x64unwind.inc>

/* kernel mode has no vectored handlers: the frames decide. */
BOOLEAN NTAPI RtlDispatchException(PEXCEPTION_RECORD record, PCONTEXT context)
{
    return RtlDispatchFrameException(record, context);
}

/* RtlRaiseException's second half, with the caller's context. */
void KiRaiseKernelException(PEXCEPTION_RECORD record, PCONTEXT context)
{
    if (RtlDispatchFrameException(record, context))
        RtlRestoreContext(context, nullptr);
    CHAR mod[96];
    MiDescribeCodeAddress((ULONG_PTR)record->ExceptionAddress, mod, sizeof(mod));
    KiLogPrintf("unhandled kernel raise: code %08x addr %p (%s) rip %p rsp %p",
                (ULONG)record->ExceptionCode, record->ExceptionAddress, mod,
                (PVOID)context->Rip, (PVOID)context->Rsp);
    CONTEXT walk = *context;
    for (ULONG depth = 0; depth < 8; depth++) {
        ULONG64 base = 0;
        PRUNTIME_FUNCTION rf = lookup_function_entry(walk.Rip, &base, TRUE);
        MiDescribeCodeAddress(walk.Rip, mod, sizeof(mod));
        KiLogPrintf("  raise[%u]: %p (%s) rsp %p rf %p", depth,
                    (PVOID)walk.Rip, mod, (PVOID)walk.Rsp, rf);
        if (!rf) {
            if (!unwind_mem_ok(walk.Rsp, 8))
                break;
            walk.Rip = *(ULONG64 *)walk.Rsp;
            walk.Rsp += 8;
        }
        else {
            PVOID hdata = nullptr;
            ULONG64 est = 0;
            RtlVirtualUnwind(0, base, walk.Rip, rf, &walk, &hdata, &est, nullptr);
        }
        if (walk.Rip < 0xFFFF800000000000ull)
            break;
    }
    KeBugCheckEx(0x0000001E, (ULONG_PTR)record->ExceptionCode, (ULONG_PTR)record->ExceptionAddress,
                 record->ExceptionInformation[0], record->ExceptionInformation[1]); /* KMODE_EXCEPTION_NOT_HANDLED */
}

DECLSPEC_NORETURN void NTAPI ExRaiseStatus(NTSTATUS status)
{
    RtlRaiseStatus(status);
}

DECLSPEC_NORETURN void NTAPI ExRaiseAccessViolation(void)
{
    RtlRaiseStatus(STATUS_ACCESS_VIOLATION);
}

DECLSPEC_NORETURN void NTAPI ExRaiseDatatypeMisalignment(void)
{
    RtlRaiseStatus(STATUS_DATATYPE_MISALIGNMENT);
}

void NTAPI ProbeForRead(const volatile void *address, SIZE_T length, ULONG alignment)
{
    if (!length)
        return;
    if ((ULONG_PTR)address & (alignment - 1))
        ExRaiseDatatypeMisalignment();
    ULONG_PTR end = (ULONG_PTR)address + length;
    if (end < (ULONG_PTR)address || end > MmUserProbeAddress)
        ExRaiseAccessViolation();
}

/* every page of the range is written once, so a page that cannot be raises here. */
void NTAPI ProbeForWrite(volatile void *address, SIZE_T length, ULONG alignment)
{
    ProbeForRead(address, length, alignment);
    if (!length)
        return;
    volatile UCHAR *p = address;
    ULONG_PTR end = (ULONG_PTR)address + length - 1;
    for (;;) {
        *p = *p;
        ULONG_PTR next = ((ULONG_PTR)p & ~(ULONG_PTR)(PAGE_SIZE - 1)) + PAGE_SIZE;
        if (next > end)
            break;
        p = (volatile UCHAR *)next;
    }
}

static void frame_to_context(PKTRAP_FRAME frame, PCONTEXT c, const ULONG64 *dr)
{
  memset(c, 0, sizeof(*c));
  c->ContextFlags = CONTEXT_FULL;
  if (dr) {
    c->ContextFlags |= CONTEXT_DEBUG_REGISTERS;
    c->Dr0 = dr[0];
    c->Dr1 = dr[1];
    c->Dr2 = dr[2];
    c->Dr3 = dr[3];
    c->Dr6 = dr[4];
    c->Dr7 = dr[5];
  }
  c->Rax = frame->Rax;
  c->Rcx = frame->Rcx;
  c->Rdx = frame->Rdx;
  c->Rbx = frame->Rbx;
  c->Rsp = frame->Rsp;
  c->Rbp = frame->Rbp;
  c->Rsi = frame->Rsi;
  c->Rdi = frame->Rdi;
  c->R8 = frame->R8;
  c->R9 = frame->R9;
  c->R10 = frame->R10;
  c->R11 = frame->R11;
  c->R12 = frame->R12;
  c->R13 = frame->R13;
  c->R14 = frame->R14;
  c->R15 = frame->R15;
  c->Rip = frame->Rip;
  c->EFlags = (ULONG)frame->Rflags;
  c->SegCs = (USHORT)frame->Cs;
  c->SegSs = (USHORT)frame->Ss;
  c->SegDs = c->SegEs = KGDT64_R3_DATA | RPL_USER;
  c->SegFs = KGDT64_R3_CMTEB | RPL_USER;
  c->SegGs = KGDT64_R3_DATA | RPL_USER;
  c->MxCsr = frame->MxCsr;
  memcpy(&c->Xmm0, frame->Xmm, sizeof(frame->Xmm));
}

static void context_to_frame(const CONTEXT *c, PKTRAP_FRAME frame,
                             const ULONG64 *dr)
{
  frame->Rax = c->Rax;
  frame->Rcx = c->Rcx;
  frame->Rdx = c->Rdx;
  frame->Rbx = c->Rbx;
  frame->Rsp = c->Rsp;
  frame->Rbp = c->Rbp;
  frame->Rsi = c->Rsi;
  frame->Rdi = c->Rdi;
  frame->R8 = c->R8;
  frame->R9 = c->R9;
  frame->R10 = c->R10;
  frame->R11 = c->R11;
  frame->R12 = c->R12;
  frame->R13 = c->R13;
  frame->R14 = c->R14;
  frame->R15 = c->R15;
  frame->Rip = c->Rip;
  frame->Rflags = (c->EFlags & 0x10DD5ull) | (frame->Rflags & ~0x10DD5ull);
  memcpy(frame->Xmm, &c->Xmm0, sizeof(frame->Xmm));
  if (dr &&
      (c->ContextFlags & CONTEXT_DEBUG_REGISTERS) == CONTEXT_DEBUG_REGISTERS) {
    if (c->Dr0 != dr[0] && (ULONG64)(((LONG64)c->Dr0 << 16) >> 16) == c->Dr0)
      __asm__ volatile("mov %0, %%dr0" ::"r"(c->Dr0));
    if (c->Dr1 != dr[1] && (ULONG64)(((LONG64)c->Dr1 << 16) >> 16) == c->Dr1)
      __asm__ volatile("mov %0, %%dr1" ::"r"(c->Dr1));
    if (c->Dr2 != dr[2] && (ULONG64)(((LONG64)c->Dr2 << 16) >> 16) == c->Dr2)
      __asm__ volatile("mov %0, %%dr2" ::"r"(c->Dr2));
    if (c->Dr3 != dr[3] && (ULONG64)(((LONG64)c->Dr3 << 16) >> 16) == c->Dr3)
      __asm__ volatile("mov %0, %%dr3" ::"r"(c->Dr3));
    if (c->Dr7 != dr[5]) {
      ULONG64 dr7 = c->Dr7 & 0xFFFFFFFFull;
      __asm__ volatile("mov %0, %%dr7" ::"r"(dr7));
    }
  }
}

static BOOLEAN kernel_privileged_instruction(ULONG64 rip)
{
  const UCHAR *code = (const UCHAR *)rip;
  ULONG i = 0;
  for (; i < 15; i++) {
    if (!unwind_page_mapped(rip + i))
      return FALSE;
    UCHAR b = code[i];
    BOOLEAN prefix = b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 ||
                     b == 0xF3 || b == 0x2E || b == 0x36 || b == 0x3E ||
                     b == 0x26 || b == 0x64 || b == 0x65 || (b & 0xF0) == 0x40;
    if (!prefix)
      break;
  }
  if (i >= 15)
    return FALSE;
  UCHAR op = code[i];
  if (op == 0xF4 || op == 0xFA || op == 0xFB || (op >= 0xE4 && op <= 0xE7) ||
      (op >= 0xEC && op <= 0xEF) || (op >= 0x6C && op <= 0x6F))
    return TRUE;
  if (op != 0x0F || i + 1 >= 15 || !unwind_page_mapped(rip + i + 1))
    return FALSE;
  op = code[i + 1];
  if (op == 0x06 || op == 0x07 || op == 0x08 || op == 0x09 ||
      (op >= 0x20 && op <= 0x23) || op == 0x30 || op == 0x32 || op == 0x33 ||
      op == 0x35)
    return TRUE;
  if ((op != 0x00 && op != 0x01) || i + 2 >= 15 ||
      !unwind_page_mapped(rip + i + 2))
    return FALSE;
  UCHAR modrm = code[i + 2];
  UCHAR reg = (modrm >> 3) & 7;
  if (op == 0x00)
    return reg == 2 || reg == 3;
  if (modrm == 0xF8)
    return TRUE;
  return reg == 6 ||
         ((modrm & 0xC0) != 0xC0 && (reg == 2 || reg == 3 || reg == 7));
}

static NTSTATUS kernel_hypercall_gp_status(ULONG64 rip)
{
  const UCHAR *code = (const UCHAR *)rip;
  ULONG i = 0;
  for (; i < 8; i++) {
    if (!unwind_page_mapped(rip + i))
      return 0;
    UCHAR b = code[i];
    BOOLEAN prefix = b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 ||
                     b == 0xF3 || b == 0x2E || b == 0x36 || b == 0x3E ||
                     b == 0x26 || b == 0x64 || b == 0x65 || (b & 0xF0) == 0x40;
    if (!prefix)
      break;
  }
  if (i + 2 >= 8 || !unwind_page_mapped(rip + i + 1) ||
      !unwind_page_mapped(rip + i + 2)) {
    return 0;
  }
  if (code[i] != 0x0F || code[i + 1] != 0x01)
    return 0;
  if (code[i + 2] == 0xC1 || code[i + 2] == 0xD9) {
    ULONG leaves[1][4];
    if (!KiQueryHypervisorLeaves(leaves, 1) && !VslIsVsmEnabled() &&
        !(HalBootInfo && HalBootInfo->vbs_enabled))
      return STATUS_ILLEGAL_INSTRUCTION_;
    PKPRCB prcb = KeGetCurrentPrcb();
    UCHAR vendor = prcb ? prcb->CpuVendor : 0;
    if (vendor == 1 && code[i + 2] == 0xC1)
      return STATUS_ILLEGAL_INSTRUCTION_;
    if (vendor == 2 && code[i + 2] == 0xD9)
      return STATUS_ILLEGAL_INSTRUCTION_;
  }
  return 0;
}

static struct {
  ULONG64 Rip, Cr2, Error, Vector, Rax, Rdx, Rsp;
} g_last_seh_fault;

void KiLogLastSehFault(void)
{
  if (!g_last_seh_fault.Rip)
    return;
  char mod[96];
  MiDescribeCodeAddress(g_last_seh_fault.Rip, mod, sizeof(mod));
  KiLogPrintf("  last seh fault: rip %p (%s) cr2 %p vec %llx err %llx rax %p "
              "rdx %p rsp %p",
              (PVOID)g_last_seh_fault.Rip, mod, (PVOID)g_last_seh_fault.Cr2,
              g_last_seh_fault.Vector, g_last_seh_fault.Error,
              (PVOID)g_last_seh_fault.Rax, (PVOID)g_last_seh_fault.Rdx,
              (PVOID)g_last_seh_fault.Rsp);
}

/*
 * a fault in kernel mode that no fault recovery covers goes to the handlers of the frames it happened in, as on
 * windows. the code says whether a handler took it: an __except block never comes back here, it unwinds to itself.
 */
static BOOLEAN dispatch_kernel_trap(PKTRAP_FRAME frame, const ULONG64 *dr)
{
  ULONG64 low, high;
  ULONG64 sp = (ULONG64)__builtin_frame_address(0);
  if (!stack_bounds_for(sp, &low, &high))
    return FALSE;
  ULONG64 reserve = (high - low >= 0x4000) ? 0x2000 : 0x1000;
  if (sp - low < reserve)
    return FALSE;
  EXCEPTION_RECORD record = {};
  record.ExceptionAddress = (PVOID)frame->Rip;
    switch (frame->Vector) {
    case 0:
        record.ExceptionCode = STATUS_INTEGER_DIVIDE_BY_ZERO;
        break;
    case 1:
        record.ExceptionCode = STATUS_SINGLE_STEP_;
        break;
    case 3:
        /* the trap points past the int3, the exception at it. */
        record.ExceptionCode = STATUS_BREAKPOINT_;
        frame->Rip--;
        record.ExceptionAddress = (PVOID)frame->Rip;
        record.NumberParameters = 1;
        break;
    case 4:
        record.ExceptionCode = STATUS_INTEGER_OVERFLOW;
        break;
    case 5:
        record.ExceptionCode = STATUS_ARRAY_BOUNDS_EXCEEDED;
        break;
    case 6:
        record.ExceptionCode = STATUS_ILLEGAL_INSTRUCTION_;
        break;
    case 12:
        record.ExceptionCode = STATUS_ACCESS_VIOLATION;
        record.NumberParameters = 2;
        record.ExceptionInformation[0] = 0;
        record.ExceptionInformation[1] = (ULONG_PTR)-1;
        break;
    case 13:
        if (frame->ErrorCode == 0) {
            NTSTATUS hv_code = kernel_hypercall_gp_status(frame->Rip);
            if (hv_code) {
                record.ExceptionCode = hv_code;
                break;
            }
            if (kernel_privileged_instruction(frame->Rip)) {
                record.ExceptionCode = STATUS_PRIVILEGED_INSTRUCTION_;
                break;
            }
        }
        record.ExceptionCode = STATUS_ACCESS_VIOLATION;
        record.NumberParameters = 2;
        record.ExceptionInformation[1] = (ULONG_PTR)-1;
        break;
    case 14:
        record.ExceptionCode = STATUS_ACCESS_VIOLATION;
        record.NumberParameters = 2;
        record.ExceptionInformation[0] = (frame->ErrorCode & 0x10) ? 8 : (frame->ErrorCode & 0x2) ? 1 : 0;
        record.ExceptionInformation[1] = frame->Cr2;
        break;
    case 16:
    case 19:
        record.ExceptionCode = STATUS_FLOAT_MULTIPLE_TRAPS;
        break;
    case 17:
        record.ExceptionCode = STATUS_DATATYPE_MISALIGNMENT;
        break;
    case 0x2C:
        /* an assertion is reported and resumed at its int 2c. */
        frame->Rip -= 2;
        record.ExceptionAddress = (PVOID)frame->Rip;
        record.ExceptionCode = STATUS_ASSERTION_FAILURE_;
        break;
    case 0x2D:
        /* a debug service no debugger takes: a breakpoint past the byte that follows, resumed on that byte. */
        record.ExceptionAddress = (PVOID)(frame->Rip + 1);
        record.ExceptionCode = STATUS_BREAKPOINT_;
        record.NumberParameters = 1;
        record.ExceptionInformation[0] = frame->Rax;
        break;
    default:
        return FALSE;
    }
    g_last_seh_fault.Rip = frame->Rip;
    g_last_seh_fault.Cr2 = frame->Cr2;
    g_last_seh_fault.Error = frame->ErrorCode;
    g_last_seh_fault.Vector = frame->Vector;
    g_last_seh_fault.Rax = frame->Rax;
    g_last_seh_fault.Rdx = frame->Rdx;
    g_last_seh_fault.Rsp = frame->Rsp;
    CONTEXT context;
    frame_to_context(frame, &context, dr);
    if (KI_TRAP_INTERRUPTS_ENABLED(frame))
        KiEnableInterrupts();
    if (!RtlDispatchFrameException(&record, &context))
        return FALSE;
    context_to_frame(&context, frame, dr);
    return TRUE;
}

BOOLEAN KiDispatchKernelTrap(PKTRAP_FRAME frame)
{
  return dispatch_kernel_trap(frame, nullptr);
}

BOOLEAN KiDispatchKernelDebugTrap(PKTRAP_FRAME frame, const ULONG64 dr[6])
{
  return dispatch_kernel_trap(frame, dr);
}

void NTAPI RtlUnwind(PVOID target_frame, PVOID target_ip, PEXCEPTION_RECORD record, PVOID value)
{
    CONTEXT context;
    RtlUnwindEx(target_frame, target_ip, record, value, &context, nullptr);
}
