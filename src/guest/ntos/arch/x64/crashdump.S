/*
 * HvlpInitializeHvCrashdump(areas): maps the hypervisor's crash dump area and makes the scratch page, then
 * ke/hvcrash.c does the rest. drivers find this routine by its code in .text, so up to the scratch page it keeps the
 * instructions of windows 26300 in their order and their encodings, and the block they look for stays 0x6c bytes in.
 */
#define SIGNATURE_OFFSET 0x6c

    .text
    .p2align 4
    .globl  HvlpInitializeHvCrashdump
    .seh_proc HvlpInitializeHvCrashdump
HvlpInitializeHvCrashdump:
    movq    %rbx, 8(%rsp)
    movq    %rdi, 0x10(%rsp)
    movq    %r14, 0x18(%rsp)
    pushq   %r15
    .seh_pushreg %r15
    subq    $0x20, %rsp
    .seh_stackalloc 0x20
    /* the three saved in the caller's home space, at the end of the prologue as windows records them. */
    .seh_savereg %rbx, 0x30
    .seh_savereg %rdi, 0x38
    .seh_savereg %r14, 0x40
    .seh_endprologue
    movl    4(%rcx), %edx
    movl    $0xc0000001, %edi           /* STATUS_UNSUCCESSFUL, until everything is set up. */
    movl    (%rcx), %eax
    movl    $0x1000, %r14d
    movq    0x10(%rcx), %r9
    movl    %eax, HvlpOfflineAreaPages(%rip)
    movq    8(%rcx), %rax
    movq    %rax, HvlpOfflineAreaBase(%rip)
    movl    %edx, HvlpCrashdumpAreaPages(%rip)
    movq    %r9, HvlpCrashdumpAreaBase(%rip)
    testl   %edx, %edx
    je      HvlpCrashdumpScratchPage
    shll    $0xc, %edx
    movl    $2, %r8d
    movq.s  %r9, %rcx
    call    MmMapIoSpaceEx
    movq    %rax, HvlpCrashdumpArea(%rip)
    testq   %rax, %rax
    {disp32} je HvlpCrashdumpFailed
HvlpCrashdumpScratchPage:
    orl     $-1, %edx
    movq.s  %r14, %rcx
    call    MmAllocateIndependentPages
    movq    %rax, HvlpFallbackScratchPage(%rip)
    testq   %rax, %rax
    je      1f
    movq.s  %r14, %r8
    .byte   0x33, 0xd2                  /* xor edx, edx as windows encodes it. */
    movq.s  %rax, %rcx
    call    memset
1:  call    HvlpRegisterCrashdump
    testl   %eax, %eax
    js      HvlpCrashdumpFailed
    xorl    %edi, %edi
    jmp     2f
HvlpCrashdumpFailed:
    movq    HvlpFallbackScratchPage(%rip), %rcx
    testq   %rcx, %rcx
    je      2f
    movq.s  %r14, %rdx
    call    MmFreeIndependentPages
    andq    $0, HvlpFallbackScratchPage(%rip)
2:  movq    0x30(%rsp), %rbx
    movl.s  %edi, %eax
    movq    0x38(%rsp), %rdi
    movq    0x40(%rsp), %r14
    addq    $0x20, %rsp
    popq    %r15
    ret
    .seh_endproc

/*
 * the build stops when the block is not SIGNATURE_OFFSET bytes into the routine: a count of fill bytes below zero is
 * an error, and one of the two is when the distance is off either way.
 */
    .fill   (HvlpCrashdumpScratchPage - HvlpInitializeHvCrashdump) - SIGNATURE_OFFSET, 1, 0xcc
    .fill   SIGNATURE_OFFSET - (HvlpCrashdumpScratchPage - HvlpInitializeHvCrashdump), 1, 0xcc
