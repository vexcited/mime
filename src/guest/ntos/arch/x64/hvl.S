/*
 * HvlDeleteProcessor(prcb): releases a processor's hypervisor overlay pages and cached hypercall pages. drivers find
 * MmFreeIndependentPages through this routine in PAGE, so it keeps the instructions of windows 26300 in their order
 * and their encodings, with the call at +0x90.
 */
#define SIGNATURE_OFFSET 0x90

    .section PAGE,"xr"
    .p2align 4
    .globl  HvlDeleteProcessor
    .seh_proc HvlDeleteProcessor
HvlDeleteProcessor:
    .byte   0x40, 0x53                  /* rex push rbx, as windows encodes it. */
    .seh_pushreg %rbx
    subq    $0x20, %rsp
    .seh_stackalloc 0x20
    .seh_endprologue
    andq    $0, 0x30(%rsp)
    movq    %rcx, %rbx
    cmpq    $0, 0x8c08(%rcx)
    je      3f
    movq    %gs:0x20, %rax
    cmpq    %rax, %rcx
    jne     1f
    leaq    0x30(%rsp), %rdx
    movl    $0x90013, %ecx
    call    HvlpGetRegister64
    movq    0x30(%rsp), %rdx
    movl    $0x90013, %ecx
    andq    $-2, %rdx
    call    HvlpSetRegister64
1:  movl    HvlpFlags(%rip), %eax
    movq    0x8c08(%rbx), %rcx
    testb   $2, %al
    jne     2f
    call    HvlpFreeOverlayPages
    jmp     4f
2:  movl    $1, %edx
    call    MmUnmapIoSpace
4:  andq    $0, 0x8c08(%rbx)
3:  movq    0x8eb8(%rbx), %rcx
    testq   %rcx, %rcx
    je      5f
    call    HvlpFreeOverlayPages
5:  movq    0x8c00(%rbx), %rcx
    testq   %rcx, %rcx
    je      6f
HvlDeleteProcessorFreePages:
    movl    $0x5000, %edx
    call    MmFreeIndependentPages
6:  addq    $0x20, %rsp
    popq    %rbx
    ret
    .seh_endproc

    .fill   (HvlDeleteProcessorFreePages - HvlDeleteProcessor) - SIGNATURE_OFFSET, 1, 0xcc
    .fill   SIGNATURE_OFFSET - (HvlDeleteProcessorFreePages - HvlDeleteProcessor), 1, 0xcc
