/*
 * kernel entry points, interrupt and system call entry, and the exit to user mode.
 *
 * gs holds the KPCR in kernel mode and the TEB in user mode, swapped on
 * every crossing. an entry from user mode clears KPCR.UserMode before it
 * takes the kernel lock, and the exit sets it before releasing the lock,
 * so the lock holder sees exactly which processors run user code.
 */
#include "ktrap.h"

/*
 * KiSystemStartup(MimeBootInfo *boot): rcx = boot information, on the boot stack, interrupts off. windows has the
 * entry of its kernel in PAGELK.
 */
    .section PAGELK,"xr"
    .globl  KiSystemStartup
    .p2align 4
KiSystemStartup:
    leaq    KiBootPcr(%rip), %rax
    movq    %rax, KPCR_SELF(%rax)
    movq    %rcx, %rbx
    movq    %rax, %rdx
    shrq    $32, %rdx
    movl    $0xC0000101, %ecx       /* MSR_GS_BASE */
    wrmsr
    movq    %rbx, %rcx
    xorl    %ebp, %ebp
    andq    $-16, %rsp
    subq    $0x20, %rsp
    call    KiInitializeKernel
1:  hlt
    jmp     1b

    .text

/* KiSecondaryStartup(PKPCR pcr): rcx = pcr, started by the host with the stack set and interrupts off. */
    .globl  KiSecondaryStartup
    .p2align 4
KiSecondaryStartup:
    movq    %rcx, %rbx
    movq    %rcx, %rax
    movq    %rcx, %rdx
    shrq    $32, %rdx
    movl    $0xC0000101, %ecx       /* MSR_GS_BASE */
    wrmsr
    movq    %rbx, %rcx
    xorl    %ebp, %ebp
    andq    $-16, %rsp
    subq    $0x20, %rsp
    call    KiInitializeProcessor
1:  hlt
    jmp     1b

/*
 * the kernel lock. its word is odd while held and every release adds one, so a waiter sleeping on the value it saw
 * wakes on any release since. a free lock goes to whichever processor takes it first, never to one still asleep in
 * the host, whose wakeup would hold up every processor behind it. a waiter spins on loads for a few microseconds,
 * then sleeps in the host, and a releaser that sees sleepers wakes one. the processors interrupted while the lock was
 * held are interrupted once it is let go, see KiSendIpi.
 * clobbers rax, rcx, rdx and r8 to r11, as any call.
 */
#define LOCK_SLEEPERS (KI_LOCK_SLEEPERS * 4)
#define LOCK_OWNER (KI_LOCK_OWNER * 4)
#define LOCK_SPINS 2048
#define HC_WORD_WAIT 0x0D
#define HC_WORD_WAKE 0x0E

    .globl  KiAcquireKernelLock
    .p2align 6
KiAcquireKernelLock:
    leaq    KiKernelLock(%rip), %r8
    movl    (%r8), %eax
    testb   $1, %al
    jnz     2f
    leal    1(%rax), %ecx
    lock cmpxchgl %ecx, (%r8)
    je      4f
2:  movl    $256, %r10d
3:  pause
    cmpb    $0, %gs:KPCR_GENERIC_PENDING
    jne     7f
    movl    (%r8), %eax
    testb   $1, %al
    jz      6f
    decl    %r10d
    jnz     3b
    cmpb    $0, KiUseMwaitx(%rip)
    je      10f
    movq    %r8, %rax
    xorl    %ecx, %ecx
    xorl    %edx, %edx
    monitorx
    cmpb    $0, %gs:KPCR_GENERIC_PENDING
    jne     7f
    movl    (%r8), %eax
    testb   $1, %al
    jz      6f
    pushq   %rbx
    xorl    %eax, %eax
    movl    $32768, %ebx
    movl    $3, %ecx
    mwaitx
    popq    %rbx
    movl    $256, %r10d
    jmp     3b
10: movl    $LOCK_SPINS, %r10d
12: pause
    cmpb    $0, %gs:KPCR_GENERIC_PENDING
    jne     7f
    movl    (%r8), %eax
    testb   $1, %al
    jz      6f
    decl    %r10d
    jnz     12b
11: lock incl LOCK_SLEEPERS(%r8)
    movl    (%r8), %eax
    testb   $1, %al
    jz      5f
    cmpb    $0, %gs:KPCR_GENERIC_PENDING
    jne     5f
    pushq   %rdi
    pushq   %rsi
    cmpb    $0, KiHostAwayReady(%rip)
    je      13f
    movb    $1, %cl
    xchgb   %cl, %gs:KPCR_HOST_AWAY
    cmpb    $0, %gs:KPCR_GENERIC_PENDING
    jne     15f
13: movl    %eax, %esi
    movl    $HC_WORD_WAIT, %eax
    movq    KiKernelLockPhys(%rip), %rdi
    outb    %al, $MIME_HC_PORT
15: cmpb    $0, KiHostAwayReady(%rip)
    je      14f
    xorl    %eax, %eax
    xchgb   %al, %gs:KPCR_HOST_AWAY
14: popq    %rsi
    popq    %rdi
    leaq    KiKernelLock(%rip), %r8
5:  lock decl LOCK_SLEEPERS(%r8)
    cmpb    $0, %gs:KPCR_GENERIC_PENDING
    jne     7f
    jmp     2b
    /* the holder waits for this processor in a KeIpiGenericCall. */
7:  call    KiGenericJoin
    jmp     2b
6:  leal    1(%rax), %ecx
    lock cmpxchgl %ecx, (%r8)
    jne     2b
4:  movl    %gs:KPCR_NUMBER, %eax
    movl    %eax, LOCK_OWNER(%r8)
    /* kernel translations another processor changed while this one was away. */
    testb   $KPCR_FLUSH_GLOBAL, %gs:KPCR_FLUSH_PENDING
    jz      8f
    movl    $0, %gs:KPCR_FLUSH_PAGES
    movb    $0, %gs:KPCR_FLUSH_PENDING
    movq    %cr4, %rax
    movq    %rax, %rcx
    andq    $~0x80, %rcx
    movq    %rcx, %cr4
    movq    %rax, %cr4
    ret
    /*
     * user translations too: the kernel writes to user memory from here on, and a stale entry
     * for a page another thread freed and the allocator reused would take the write.
     */
8:  testb   $KPCR_FLUSH_USER, %gs:KPCR_FLUSH_PENDING
    jz      9f
    movl    %gs:KPCR_FLUSH_PAGES, %ecx
    movq    %gs:KPCR_FLUSH_VA, %rax
    movl    $0, %gs:KPCR_FLUSH_PAGES
    movb    $0, %gs:KPCR_FLUSH_PENDING
    testl   %ecx, %ecx
    jz      16f
    cmpl    $4, %ecx
    ja      16f
17: invlpg  (%rax)
    addq    $4096, %rax
    decl    %ecx
    jnz     17b
    ret
16: movq    %cr3, %rax
    movq    %rax, %cr3
9:  ret

    .globl  KiReleaseKernelLock
    .p2align 6
KiReleaseKernelLock:
    leaq    KiKernelLock(%rip), %r8
    movl    $-1, LOCK_OWNER(%r8)
    lock incl (%r8)
    cmpl    $0, LOCK_SLEEPERS(%r8)
    je      2f
    pushq   %rdi
    movl    $HC_WORD_WAKE, %eax
    movq    KiKernelLockPhys(%rip), %rdi
    outb    %al, $MIME_HC_PORT
    popq    %rdi
2:  cmpq    $0, %gs:KPCR_DEFERRED_IPIS
    je      4f
    xorl    %ecx, %ecx
    xchgq   %rcx, %gs:KPCR_DEFERRED_IPIS
    subq    $40, %rsp
    call    HalSendIpiMask
    addq    $40, %rsp
4:  ret

/*
 * the user tlb flush interrupt. it touches nothing the kernel lock guards,
 * so it runs without it: flush, clear the request, return. waiting for the
 * lock would queue every processor of a process behind the requester.
 */
    .globl  KiFlushIpi
    .p2align 4
KiFlushIpi:
    pushq   %rax
    pushq   %rcx
    pushq   %rdx
    testb   $RPL_USER, 32(%rsp)         /* the interrupted code segment, above three registers and rip */
    jz      1f
    swapgs
1:  incl    %gs:0x87c0
    testb   $KPCR_FLUSH_GLOBAL, %gs:KPCR_FLUSH_PENDING
    jz      5f
    movl    $0, %gs:KPCR_FLUSH_PAGES
    movq    %cr4, %rax
    movq    %rax, %rcx
    andq    $~0x80, %rcx
    movq    %rcx, %cr4
    movq    %rax, %cr4
    lock andb $0xFC, %gs:KPCR_FLUSH_PENDING
    jmp     6f
5:  movl    %gs:KPCR_FLUSH_PAGES, %ecx
    movq    %gs:KPCR_FLUSH_VA, %rax
    movl    $0, %gs:KPCR_FLUSH_PAGES
    testl   %ecx, %ecx
    jz      7f
    cmpl    $4, %ecx
    ja      7f
8:  invlpg  (%rax)
    addq    $4096, %rax
    decl    %ecx
    jnz     8b
    jmp     9f
7:  movq    %cr3, %rax
    movq    %rax, %cr3                  /* the translations of the address space, not the global ones */
9:  lock andb $0xFE, %gs:KPCR_FLUSH_PENDING
6:  cmpb    $0, HalApicMemory(%rip)
    jne     3f
    xorl    %eax, %eax
    xorl    %edx, %edx
    movl    $0x80B, %ecx                /* the end of the interrupt, MSR_X2APIC_EOI */
    wrmsr
    jmp     4f
3:  movq    KiApicEoiVa(%rip), %rax
    movl    $0, (%rax)
4:  testb   $RPL_USER, 32(%rsp)
    jz      2f
    swapgs
2:  popq    %rdx
    popq    %rcx
    popq    %rax
    iretq

/*
 * a processor joins a KeIpiGenericCall here, from its interrupt or from a spin with interrupts off, see
 * KiJoinGenericCall. the routine is a driver's, which may use any register, so everything the caller of a spin may
 * hold is kept: the volatile registers and the extended state, in the processor's own area.
 */
#define KPCR_GENERIC_XSAVE 0xA0

    .globl  KiGenericJoin
    .p2align 4
KiGenericJoin:
    pushq   %rax
    pushq   %rcx
    pushq   %rdx
    pushq   %r8
    pushq   %r9
    pushq   %r10
    pushq   %r11
    movq    %gs:KPCR_GENERIC_XSAVE, %r8
    testq   %r8, %r8
    jz      1f
    movl    KiXsaveMask(%rip), %eax
    movl    KiXsaveMask+4(%rip), %edx
    xsave64 (%r8)
    /* the callers come with any alignment. */
1:  pushq   %rbx
    movq    %rsp, %rbx
    andq    $-16, %rsp
    subq    $32, %rsp
    call    KiJoinGenericCall
    movq    %rbx, %rsp
    popq    %rbx
    movq    %gs:KPCR_GENERIC_XSAVE, %r8
    testq   %r8, %r8
    jz      2f
    movl    KiXsaveMask(%rip), %eax
    movl    KiXsaveMask+4(%rip), %edx
    xrstor64 (%r8)
2:  popq    %r11
    popq    %r10
    popq    %r9
    popq    %r8
    popq    %rdx
    popq    %rcx
    popq    %rax
    ret

/* the interrupt of a KeIpiGenericCall, taken without the kernel lock the caller holds. */
    .globl  KiGenericIpi
    .p2align 4
KiGenericIpi:
    testb   $RPL_USER, 8(%rsp)          /* the interrupted code segment, above rip */
    jz      1f
    swapgs
1:  incl    %gs:0x87c0
    subq    $8, %rsp
    call    KiGenericJoin
    pushq   %rax
    pushq   %rcx
    pushq   %rdx
    cmpb    $0, HalApicMemory(%rip)
    jne     3f
    xorl    %eax, %eax
    xorl    %edx, %edx
    movl    $0x80B, %ecx                /* the end of the interrupt, MSR_X2APIC_EOI */
    wrmsr
    jmp     4f
3:  movq    KiApicEoiVa(%rip), %rax
    movl    $0, (%rax)
4:  popq    %rdx
    popq    %rcx
    popq    %rax
    addq    $8, %rsp
    testb   $RPL_USER, 8(%rsp)
    jz      2f
    swapgs
2:  iretq

.macro SAVE_GPRS
    movq    %rax, KTRAP_RAX(%rsp)
    movq    %rcx, KTRAP_RCX(%rsp)
    movq    %rdx, KTRAP_RDX(%rsp)
    movq    %rbx, KTRAP_RBX(%rsp)
    movq    %rbp, KTRAP_RBP(%rsp)
    movq    %rsi, KTRAP_RSI(%rsp)
    movq    %rdi, KTRAP_RDI(%rsp)
    movq    %r8, KTRAP_R8(%rsp)
    movq    %r9, KTRAP_R9(%rsp)
    movq    %r10, KTRAP_R10(%rsp)
    movq    %r11, KTRAP_R11(%rsp)
    movq    %r12, KTRAP_R12(%rsp)
    movq    %r13, KTRAP_R13(%rsp)
    movq    %r14, KTRAP_R14(%rsp)
    movq    %r15, KTRAP_R15(%rsp)
.endm

.macro RESTORE_GPRS
    movq    KTRAP_RAX(%rsp), %rax
    movq    KTRAP_RCX(%rsp), %rcx
    movq    KTRAP_RDX(%rsp), %rdx
    movq    KTRAP_RBX(%rsp), %rbx
    movq    KTRAP_RBP(%rsp), %rbp
    movq    KTRAP_RSI(%rsp), %rsi
    movq    KTRAP_RDI(%rsp), %rdi
    movq    KTRAP_R8(%rsp), %r8
    movq    KTRAP_R9(%rsp), %r9
    movq    KTRAP_R10(%rsp), %r10
    movq    KTRAP_R11(%rsp), %r11
    movq    KTRAP_R12(%rsp), %r12
    movq    KTRAP_R13(%rsp), %r13
    movq    KTRAP_R14(%rsp), %r14
    movq    KTRAP_R15(%rsp), %r15
.endm

.macro SAVE_XMM
    movaps  %xmm0, KTRAP_XMM0 + 0x00(%rsp)
    movaps  %xmm1, KTRAP_XMM0 + 0x10(%rsp)
    movaps  %xmm2, KTRAP_XMM0 + 0x20(%rsp)
    movaps  %xmm3, KTRAP_XMM0 + 0x30(%rsp)
    movaps  %xmm4, KTRAP_XMM0 + 0x40(%rsp)
    movaps  %xmm5, KTRAP_XMM0 + 0x50(%rsp)
    movaps  %xmm6, KTRAP_XMM0 + 0x60(%rsp)
    movaps  %xmm7, KTRAP_XMM0 + 0x70(%rsp)
    movaps  %xmm8, KTRAP_XMM0 + 0x80(%rsp)
    movaps  %xmm9, KTRAP_XMM0 + 0x90(%rsp)
    movaps  %xmm10, KTRAP_XMM0 + 0xA0(%rsp)
    movaps  %xmm11, KTRAP_XMM0 + 0xB0(%rsp)
    movaps  %xmm12, KTRAP_XMM0 + 0xC0(%rsp)
    movaps  %xmm13, KTRAP_XMM0 + 0xD0(%rsp)
    movaps  %xmm14, KTRAP_XMM0 + 0xE0(%rsp)
    movaps  %xmm15, KTRAP_XMM0 + 0xF0(%rsp)
    stmxcsr KTRAP_MXCSR(%rsp)
    movl    KiKernelMxcsr(%rip), %eax
    cmpl    %eax, KTRAP_MXCSR(%rsp)
    je      .Lsave_mxcsr_\@
    ldmxcsr KiKernelMxcsr(%rip)
.Lsave_mxcsr_\@:
    movl    $KTRAP_FLAG_FP_SAVED, KTRAP_FLAGS(%rsp)
.endm

.macro RESTORE_XMM
    testl   $KTRAP_FLAG_FP_SAVED, KTRAP_FLAGS(%rsp)
    jz      .Lrest_mxcsr_\@
    movaps  KTRAP_XMM0 + 0x00(%rsp), %xmm0
    movaps  KTRAP_XMM0 + 0x10(%rsp), %xmm1
    movaps  KTRAP_XMM0 + 0x20(%rsp), %xmm2
    movaps  KTRAP_XMM0 + 0x30(%rsp), %xmm3
    movaps  KTRAP_XMM0 + 0x40(%rsp), %xmm4
    movaps  KTRAP_XMM0 + 0x50(%rsp), %xmm5
    movaps  KTRAP_XMM0 + 0x60(%rsp), %xmm6
    movaps  KTRAP_XMM0 + 0x70(%rsp), %xmm7
    movaps  KTRAP_XMM0 + 0x80(%rsp), %xmm8
    movaps  KTRAP_XMM0 + 0x90(%rsp), %xmm9
    movaps  KTRAP_XMM0 + 0xA0(%rsp), %xmm10
    movaps  KTRAP_XMM0 + 0xB0(%rsp), %xmm11
    movaps  KTRAP_XMM0 + 0xC0(%rsp), %xmm12
    movaps  KTRAP_XMM0 + 0xD0(%rsp), %xmm13
    movaps  KTRAP_XMM0 + 0xE0(%rsp), %xmm14
    movaps  KTRAP_XMM0 + 0xF0(%rsp), %xmm15
.Lrest_mxcsr_\@:
    subq    $8, %rsp
    stmxcsr (%rsp)
    movl    (%rsp), %eax
    addq    $8, %rsp
    cmpl    KTRAP_MXCSR(%rsp), %eax
    je      .Lrest_mxcsr_done_\@
    ldmxcsr KTRAP_MXCSR(%rsp)
.Lrest_mxcsr_done_\@:
.endm

/*
 * the return to user mode of a frame the syscall instruction made, rip in rcx and the flags in r11, is a sysretq:
 * anything else, a frame whose rip or flags were changed, a trap flag, another segment or an address that is not
 * canonical, which sysretq would fault on in kernel mode, takes the iretq. ss is loaded first as amd parts keep a
 * null ss unusable through sysretq, which the 32-bit code of wow64 would fault on.
 */
.macro RETURN_TO_USER
    movq    KTRAP_RIP(%rsp), %rax
    cmpq    %rax, KTRAP_RCX(%rsp)
    jne     8f
    shrq    $47, %rax
    jnz     8f
    movq    KTRAP_RFLAGS(%rsp), %rax
    cmpq    %rax, KTRAP_R11(%rsp)
    jne     8f
    testl   $0x10100, %eax
    jnz     8f
    cmpq    $(KGDT64_R3_CODE | RPL_USER), KTRAP_CS(%rsp)
    jne     8f
    cmpq    $(KGDT64_R3_DATA | RPL_USER), KTRAP_SS(%rsp)
    jne     8f
    movl    $KGDT64_R0_DATA, %eax
    movl    %eax, %ss
    RESTORE_GPRS
    movq    KTRAP_RSP(%rsp), %rsp
    swapgs
    sysretq
8:  RESTORE_GPRS
    addq    $KTRAP_RIP, %rsp
    swapgs
    iretq
.endm

/*
 * syscall from user mode: rcx = return rip, r11 = rflags, interrupts off.
 * the frame is built where the hardware would push one, at KPCR.KernelRsp.
 */
    .globl  KiSystemCall64
    .p2align 6
    .seh_proc KiSystemCall64
KiSystemCall64:
    .seh_pushframe @code
    .seh_stackalloc 0x1B0                /* KTRAP_ERROR + 0x20 */
    .seh_savereg %rbx, 0x138
    .seh_savereg %rbp, 0x140
    .seh_savereg %rsi, 0x148
    .seh_savereg %rdi, 0x150
    .seh_savereg %r12, 0x178
    .seh_savereg %r13, 0x180
    .seh_savereg %r14, 0x188
    .seh_savereg %r15, 0x190
    .seh_endprologue
    /* .seh_proc intentionally disabled for the test: KiSystemCall64: */
    swapgs
    movq    %rsp, %gs:KPCR_USER_RSP
    movq    %gs:KPCR_KERNEL_RSP, %rsp
    subq    $KTRAP_FRAME_SIZE, %rsp
    SAVE_GPRS
    movq    %gs:KPCR_USER_RSP, %rax
    movq    %rax, KTRAP_RSP(%rsp)
    movq    $(KGDT64_R3_DATA | RPL_USER), KTRAP_SS(%rsp)
    movq    %r11, KTRAP_RFLAGS(%rsp)
    movq    $(KGDT64_R3_CODE | RPL_USER), KTRAP_CS(%rsp)
    movq    %rcx, KTRAP_RIP(%rsp)
    movq    $0, KTRAP_ERROR(%rsp)
    movq    $KTRAP_VECTOR_SYSCALL, KTRAP_VECTOR(%rsp)
    SAVE_XMM
    movq    %rsp, %rbx
    subq    $0x20, %rsp
    /* a few services are first tried without the kernel lock and with UserMode still set, see KiFastSystemService. */
    movq    %rbx, %rcx
    call    KiFastSystemService
    cmpl    $1, %eax
    je      KiFastServiceExit
    cmpl    $2, %eax
    je      1f
    movb    $0, %gs:KPCR_USER_MODE
    call    KiAcquireKernelLock
    movq    %rbx, %rcx
    call    KiSystemService
1:  movq    %rbx, %rsp
    jmp     KiExceptionExit
    .seh_endproc

/*
 * back to user mode from a service that never had the kernel lock, interrupts off. UserMode is stored before
 * FlushPending is read: a processor that changes the address space sets the one and then reads the other, so
 * either this one flushes here or it is interrupted in user mode.
 */
    .p2align 6
KiFastServiceExit:
    cli
    movq    %rbx, %rsp
    leaq    KTRAP_FRAME_SIZE(%rsp), %rax
    movq    %rax, %gs:KPCR_KERNEL_RSP
    movq    %gs:KPCR_TSS, %rcx
    movq    %rax, KTSS_RSP0(%rcx)
    cmpb    $1, %gs:KPCR_USER_MODE
    je      0f
    movb    $1, %al
    xchgb   %al, %gs:KPCR_USER_MODE
0:  cmpb    $0, %gs:KPCR_FLUSH_PENDING
    je      1f
    subq    $0x20, %rsp
    call    KiSettleTlbFlush
    movq    %rbx, %rsp
1:  RESTORE_XMM
    RETURN_TO_USER

/*
 * BOOLEAN KiFastReadUser64(const void *address, ULONG64 *value), BOOLEAN KiFastWriteUser32(void *address, ULONG
 * value), BOOLEAN KiFastWriteUser64(void *address, ULONG64 value) and BOOLEAN KiFastProbeUser32(void *address),
 * which writes what is there: the caller's memory without the kernel lock. a page fault between the two labels is
 * not handled: KiTrapCommon makes the call return FALSE.
 */
    .globl  KiFastReadUser64
    .globl  KiFastWriteUser32
    .globl  KiFastWriteUser64
    .globl  KiFastProbeUser32
    .p2align 4
KiFastUserAccess:
KiFastReadUser64:
    movq    (%rcx), %rax
    movq    %rax, (%rdx)
    movb    $1, %al
    ret
KiFastWriteUser32:
    movl    %edx, (%rcx)
    movb    $1, %al
    ret
KiFastWriteUser64:
    movq    %rdx, (%rcx)
    movb    $1, %al
    ret
KiFastProbeUser32:
    lock orl $0, (%rcx)
    movb    $1, %al
    ret
KiFastUserFailed:
    xorl    %eax, %eax
    ret

/*
 * KiSystemServiceRepeat: windows' service table lookup sequence in .text, referencing KeServiceDescriptorTable,
 * KeServiceDescriptorTableShadow and KeServiceDescriptorTableFilter.
 */
    .globl  KiSystemServiceRepeat
    .p2align 4
KiSystemServiceRepeat:
    movl.s  %eax, %edi
    shrl    $7, %edi
    andl    $0x20, %edi
    andl    $0xfff, %eax
    leaq    KeServiceDescriptorTable(%rip), %r10
    leaq    KeServiceDescriptorTableShadow(%rip), %r11
    testl   $0x80, 0x78(%rbx)
    je      1f
    testl   $0x200000, 0x78(%rbx)
    je      2f
    leaq    KeServiceDescriptorTableFilter(%rip), %r11
2:  movq.s  %r11, %r10
1:  cmpl    0x10(%r10,%rdi), %eax
    jae     3f
    movq    (%r10,%rdi), %r10
    movslq  (%r10,%rax,4), %r11
    movq.s  %r11, %rax
    sarq    $4, %r11
    .byte   0x4d, 0x03, 0xd3
    movq.s  %r10, %rax
    ret
3:  xorl    %eax, %eax
    ret

/*
 * 32-bit compatibility-mode syscall on AMD enters CSTAR in ring 0 on the user
 * stack with user GS. Match Windows 11 KiSystemCall32: switch to kernel
 * stack, build a ring-3 #UD trap frame pointing back at the 2-byte syscall
 * instruction, and dispatch STATUS_ILLEGAL_INSTRUCTION through KiTrapCommon.
 */
    .globl  KiSystemCall32
    .p2align 4
KiSystemCall32:
    swapgs
    movq    %rsp, %gs:KPCR_USER_RSP
    movq    %gs:KPCR_KERNEL_RSP, %rsp
    pushq   $(KGDT64_R3_DATA | RPL_USER)
    pushq   %gs:KPCR_USER_RSP
    pushq   %r11
    pushq   $(KGDT64_R3_CMCODE | RPL_USER)
    pushq   %rcx
    subq    $2, (%rsp)
    andl    $0, 4(%rsp)
    swapgs
    pushq   $0
    pushq   $6
    jmp     KiTrapCommon

/*
 * the interrupt stubs, 16 bytes each from KiIsrBase: an error code where
 * the processor pushes none, then the vector.
 */
.macro ISR vec
    .p2align 4
.if \vec == 8 || \vec == 10 || \vec == 11 || \vec == 12 || \vec == 13 || \vec == 14 || \vec == 17 || \vec == 21 || \vec == 29 || \vec == 30
    .byte   0x66, 0x90              /* two byte nop, in place of pushing an error code */
.else
    pushq   $0
.endif
    pushq   $\vec
    jmp     KiTrapCommon
.endm

    .p2align 4
    .globl  KiIsrBase
KiIsrBase:
    .set    vec, 0
    .rept   256
    ISR     vec
    .set    vec, vec + 1
    .endr

/*
 * the debug trap, on a stack of its own. a load of ss holds back the trap of a data breakpoint on the selector for
 * one instruction, and when that instruction enters the kernel, int3, a fault or syscall, the trap arrives on the
 * first instruction of the entry: in kernel mode, before swapgs, and for syscall on the stack of the program.
 * such a trap is returned from at once and dr6 keeps what it was for, which the exception the entry is for reports,
 * as windows does. any other trap in kernel mode is a breakpoint of the program on memory the kernel touched:
 * dr6 is reset and the program never sees it. a trap from user mode moves to the stack of the thread and goes the
 * usual way.
 */
    .globl  KiDebugTrap
    .p2align 4
KiDebugTrap:
    testb   $RPL_USER, 8(%rsp)
    jnz     2f
    pushq   %rax
    pushq   %rcx
    movq    16(%rsp), %rax
    movq    KiGenuineKvasStart(%rip), %rcx
    testq   %rcx, %rcx
    jz      0f
    subq    %rcx, %rax
    cmpq    KiGenuineKvasSize(%rip), %rax
    jb      1f
    movq    16(%rsp), %rax
0:
    leaq    KiIsrBase(%rip), %rcx
    subq    %rcx, %rax
    cmpq    $(256 * 16), %rax
    jb      1f
    movq    16(%rsp), %rax
    leaq    KiSystemCall64(%rip), %rcx
    cmpq    %rcx, %rax
    je      1f
    leaq    KiSystemCall32(%rip), %rcx
    cmpq    %rcx, %rax
    je      1f
    leaq    KiNmiInterrupt(%rip), %rcx
    cmpq    %rcx, %rax
    je      1f
    leaq    KiFlushIpi(%rip), %rcx
    cmpq    %rcx, %rax
    je      1f
    leaq    KiGenericIpi(%rip), %rcx
    cmpq    %rcx, %rax
    je      1f
    leaq    KiPageFaultFast(%rip), %rcx
    cmpq    %rcx, %rax
    je      1f
    movq    40(%rsp), %rax
    testq   %rax, %rax
    jns     1f
    movq    %rsp, %rcx
    movq    40(%rcx), %rsp
    andq    $-16, %rsp
    pushq   48(%rcx)                /* ss */
    pushq   40(%rcx)                /* rsp */
    pushq   32(%rcx)                /* rflags */
    pushq   24(%rcx)                /* cs */
    pushq   16(%rcx)                /* rip */
    movq    8(%rcx), %rax
    movq    0(%rcx), %rcx
    pushq   $0
    pushq   $1
    jmp     KiTrapCommon
1:  popq    %rcx
    popq    %rax
    iretq
2:  swapgs
    pushq   %rax
    pushq   %rcx
    movq    %rsp, %rcx
    movq    %gs:KPCR_TSS, %rax
    movq    KTSS_RSP0(%rax), %rsp
    pushq   48(%rcx)                /* ss */
    pushq   40(%rcx)                /* rsp */
    pushq   32(%rcx)                /* rflags */
    pushq   24(%rcx)                /* cs */
    pushq   16(%rcx)                /* rip */
    movq    8(%rcx), %rax
    movq    0(%rcx), %rcx
    swapgs
    pushq   $0
    pushq   $1
    jmp     KiTrapCommon

/*
 * NMI on IST3, taken without the kernel lock or APIC EOI. checks MSR_GS_BASE rather than CS so an NMI arriving on
 * the swapgs boundary of syscall or a trap entry still sees the KPCR and restores the exact previous GS on exit.
 */
    .globl  KiNmiInterrupt
    .p2align 4
KiNmiInterrupt:
    pushq   $0
    pushq   $2
    jmp     KiNmiCommon

    .p2align 4
    .seh_proc KiNmiCommon
KiNmiCommon:
    .seh_pushframe @code
    .seh_stackalloc 0x1B0
    .seh_savereg %rbx, 0x138
    .seh_savereg %rbp, 0x140
    .seh_savereg %rsi, 0x148
    .seh_savereg %rdi, 0x150
    .seh_savereg %r12, 0x178
    .seh_savereg %r13, 0x180
    .seh_savereg %r14, 0x188
    .seh_savereg %r15, 0x190
    .seh_endprologue
    subq    $KTRAP_VECTOR, %rsp
    SAVE_GPRS
    cld
    /* the interrupted context may be in a page fault whose cr2 the callbacks would clobber. */
    movq    %cr2, %rax
    movq    %rax, KTRAP_CR2(%rsp)
    SAVE_XMM
    movl    $0xC0000101, %ecx        /* MSR_GS_BASE */
    rdmsr
    xorl    %r12d, %r12d
    testl   %edx, %edx
    js      1f
    swapgs
    movl    $1, %r12d
1:  movq    %rsp, %rcx
    subq    $0x20, %rsp
    call    KiHandleNmi
    addq    $0x20, %rsp
    RESTORE_XMM
    testl   %r12d, %r12d
    jz      2f
    swapgs
2:  movq    KTRAP_CR2(%rsp), %rax
    movq    %rax, %cr2
    RESTORE_GPRS
    addq    $KTRAP_RIP, %rsp
    iretq
    .seh_endproc

    .globl  KiPageFaultFast
    .p2align 4
KiPageFaultFast:
    testb   $RPL_USER, 16(%rsp)
    jnz     .Lpf_slow
    pushq   %rax
    movq    8(%rsp), %rax
    andq    $-2, %rax
    cmpq    $0x10, %rax
    jne     .Lpf_slow_rax
    movq    %cr2, %rax
    cmpq    16(%rsp), %rax
    jne     .Lpf_slow_rax
    testq   %rax, %rax
    jns     .Lpf_slow_rax
    pushq   %rcx
    pushq   %rdx
    pushq   %r8
    pushq   %r9
    movq    MiCallHash(%rip), %r8
    testq   %r8, %r8
    jz      .Lpf_slow_all
    movq    MiCallEntries(%rip), %rdx
    testq   %rdx, %rdx
    jz      .Lpf_slow_all
    movabsq $0x9E3779B97F4A7C15, %rcx
    imulq   %rax, %rcx
    shrq    $50, %rcx
.Lpf_probe:
    movl    (%r8,%rcx,4), %r9d
    testl   %r9d, %r9d
    jz      .Lpf_slow_all
    decq    %r9
    shlq    $4, %r9
    cmpq    %rax, (%rdx,%r9)
    je      .Lpf_hit
    incq    %rcx
    andl    $0x3FFF, %ecx
    jmp     .Lpf_probe
.Lpf_hit:
    movq    8(%rdx,%r9), %rcx
    testq   %rcx, %rcx
    jz      .Lpf_slow_all
    movq    %rcx, 48(%rsp)
    popq    %r9
    popq    %r8
    popq    %rdx
    popq    %rcx
    popq    %rax
    addq    $8, %rsp
    iretq
.Lpf_slow_all:
    popq    %r9
    popq    %r8
    popq    %rdx
    popq    %rcx
.Lpf_slow_rax:
    popq    %rax
.Lpf_slow:
    pushq   $14
    jmp     KiTrapCommon

/*
 * common entry: the processor pushed ss, rsp, rflags, cs, rip, the stub an
 * error code and the vector. the rest of the trap frame goes below.
 */
    .p2align 4
    /*
     * the unwind data tells what the stack holds where the handlers are called, below the trap frame by the
     * shadow space: a fault of a driver unwinds through here to the frame it happened in, as through windows'
     * trap handlers.
     */
    .globl  KiTrapCommon
    .seh_proc KiTrapCommon
KiTrapCommon:
    .seh_pushframe @code
    .seh_stackalloc 0x1B0                /* KTRAP_ERROR + 0x20 */
    /* the interrupted code's nonvolatile registers are the trap frame's, whatever ran since. */
    .seh_savereg %rbx, 0x138
    .seh_savereg %rbp, 0x140
    .seh_savereg %rsi, 0x148
    .seh_savereg %rdi, 0x150
    .seh_savereg %r12, 0x178
    .seh_savereg %r13, 0x180
    .seh_savereg %r14, 0x188
    .seh_savereg %r15, 0x190
    .seh_endprologue
    subq    $KTRAP_VECTOR, %rsp
    SAVE_GPRS
    testb   $RPL_USER, KTRAP_CS(%rsp)
    jnz     9f
    cmpq    $8, KTRAP_VECTOR(%rsp)
    jne     1f
    movl    $0xC0000101, %ecx
    rdmsr
    testl   %edx, %edx
    js      1f
9:  swapgs
1:  cld
    SAVE_XMM
    movq    %cr2, %rax
    movq    %rax, KTRAP_CR2(%rsp)
    movq    %rsp, %rbx
    subq    $0x20, %rsp
    /*
     * an interrupt is ended before the kernel lock is waited for: the write exits to the host, and with the lock
     * held every processor waiting for it would pay that. interrupts stay masked until the handler is done.
     */
    movq    KTRAP_VECTOR(%rbx), %rax
    cmpq    $KI_VECTOR_FIRST, %rax
    jb      4f
    cmpq    $KI_VECTOR_SPURIOUS, %rax
    je      4f
    cmpb    $0, HalApicMemory(%rip)
    jne     3f
    xorl    %eax, %eax
    xorl    %edx, %edx
    movl    $0x80B, %ecx                /* MSR_X2APIC_EOI */
    wrmsr
    jmp     4f
3:  movq    KiApicEoiVa(%rip), %rax
    movl    $0, (%rax)
4:  testb   $RPL_USER, KTRAP_CS(%rbx)
    jz      2f
    /*
     * a not present page fault is first tried without the kernel lock and with UserMode still set,
     * so a processor changing the address space interrupts this one, taken when the fault returns.
     */
    cmpq    $14, KTRAP_VECTOR(%rbx)
    jne     5f
    movq    KTRAP_ERROR(%rbx), %rax
    andl    $0x1A, %eax
    cmpl    $0x10, %eax
    jne     11f
    movq    %rbx, %rcx
    call    KiFastUserShadowFault
    testb   %al, %al
    jnz     12f
11: testb   $1, KTRAP_ERROR(%rbx)
    jnz     5f
    movq    %rbx, %rcx
    call    KiFastPageFault
    testb   %al, %al
    jz      5f
12: movq    %rbx, %rsp
    RESTORE_XMM
    RESTORE_GPRS
    addq    $KTRAP_RIP, %rsp
    swapgs
    iretq
    /* the clock and a request from another processor are tried the same way, see KiFastUserInterrupt. */
5:  movq    KTRAP_VECTOR(%rbx), %rax
    cmpq    $KI_VECTOR_CLOCK, %rax
    je      7f
    cmpq    $KI_VECTOR_IPI, %rax
    jne     8f
7:  movq    %rbx, %rcx
    call    KiFastUserInterrupt
    cmpl    $1, %eax
    je      KiFastServiceExit
    cmpl    $2, %eax
    jne     8f
    movq    %rbx, %rsp
    jmp     KiExceptionExit
8:  movb    $0, %gs:KPCR_USER_MODE
    call    KiAcquireKernelLock
    jmp     3f
    /*
     * an idle processor waits without the lock. the clock and a request from another processor work under the
     * dispatcher lock alone, and leave dpcs and the switch to the idle loop. any other takes the lock first.
     */
2:  cmpq    $14, KTRAP_VECTOR(%rbx)
    jne     6f
    movq    KTRAP_RIP(%rbx), %rax
    leaq    KiFastUserAccess(%rip), %rcx
    cmpq    %rcx, %rax
    jb      6f
    leaq    KiFastUserFailed(%rip), %rcx
    cmpq    %rcx, %rax
    jae     6f
    /* user memory touched without the kernel lock: the access fails instead, see KiFastReadUser64. */
    movq    %rcx, KTRAP_RIP(%rbx)
    movq    %rbx, %rsp
    jmp     KiExceptionExit
    /* a routine of KeIpiGenericCall runs at IPI_LEVEL while its caller holds the kernel lock, so traps in it must not wait for the lock. */
6:  cmpb    $2, %gs:KPCR_IRQL           /* DISPATCH_LEVEL */
    ja      3f
    cmpb    $0, %gs:KPCR_IDLE_SLEEPING
    je      10f
    movq    KTRAP_VECTOR(%rbx), %rax
    cmpq    $KI_VECTOR_CLOCK, %rax
    je      3f
    cmpq    $KI_VECTOR_IPI, %rax
    je      3f
    movb    $0, %gs:KPCR_IDLE_SLEEPING
    call    KiAcquireKernelLock
    jmp     3f
    /* a driver's code may run without the lock, see arch/x64/foreign.c: the trap takes it to its end. */
10: movl    %gs:KPCR_NUMBER, %eax
    cmpl    %eax, KiKernelLock+LOCK_OWNER(%rip)
    je      3f
    orl     $KTRAP_FLAG_LOCK_TAKEN, KTRAP_FLAGS(%rbx)
    movb    $0, %gs:KPCR_USER_MODE
    call    KiAcquireKernelLock
3:  movq    %rbx, %rcx
    call    KiTrapDispatch
    movq    %rbx, %rsp
    jmp     KiExceptionExit
    .seh_endproc

/* returns through the trap frame at rsp. */
    .globl  KiExceptionExit
    .p2align 4
KiExceptionExit:
    cli
    testb   $RPL_USER, KTRAP_CS(%rsp)
    jz      2f
    /* back to user mode, lock held: settle the tlb flushes other processors asked for. */
    cmpb    $0, %gs:KPCR_FLUSH_PENDING
    je      1f
    movq    %rsp, %rbx
    subq    $0x20, %rsp
    call    KiSettleTlbFlush
    movq    %rbx, %rsp
1:  leaq    KTRAP_FRAME_SIZE(%rsp), %rax
    movq    %rax, %gs:KPCR_KERNEL_RSP
    movq    %gs:KPCR_TSS, %rcx
    movq    %rax, KTSS_RSP0(%rcx)
    /* the next processor waiting may enter the kernel. */
    movb    $1, %gs:KPCR_USER_MODE
    movq    %rsp, %rbx
    subq    $0x20, %rsp
    call    KiReleaseKernelLock
    movq    %rbx, %rsp
    RESTORE_XMM
    RETURN_TO_USER

2:  testl   $KTRAP_FLAG_LOCK_TAKEN, KTRAP_FLAGS(%rsp)
    jz      3f
    andl    $~KTRAP_FLAG_LOCK_TAKEN, KTRAP_FLAGS(%rsp)
    movq    %rsp, %rbx
    subq    $0x20, %rsp
    call    KiForeignTrapExit
    movq    %rbx, %rsp
3:  RESTORE_XMM
    RESTORE_GPRS
    addq    $KTRAP_RIP, %rsp
    iretq

    .section .rdata, "dr"
    .p2align 2
    .globl  KiKernelMxcsr
KiKernelMxcsr:
    .long   MXCSR_DEFAULT
