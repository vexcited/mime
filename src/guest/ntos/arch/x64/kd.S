    .text

/*
 * KdCopyDataBlock(buffer): the debugger data block for the caller, decoded when the kernel keeps it encoded. drivers
 * that need the block find this routine by its code, so it keeps the instructions of windows 26300 in their order.
 */
    .p2align 4
    .globl  KdCopyDataBlock
    .seh_proc KdCopyDataBlock
KdCopyDataBlock:
    .seh_endprologue
    cmpb    $0, KdpDataBlockEncoded(%rip)
    leaq    KdDebuggerDataBlock(%rip), %rdx
    movq.s  %rcx, %r8
    je      2f
    movl    $0x74, %r9d
    subq    %rdx, %r8
1:  movq    KiWaitNever(%rip), %rcx
    movq    (%rdx), %rax
    xorq    %rcx, %rax
    rolq    %cl, %rax
    leaq    KdpDataBlockEncoded(%rip), %rcx
    xorq    %rcx, %rax
    bswapq  %rax
    xorq    KiWaitAlways(%rip), %rax
    movq    %rax, (%r8,%rdx)
    leaq    8(%rdx), %rdx
    addl    $-1, %r9d
    jne     1b
    ret
    int3
2:  movl    $7, %eax
    leal    0x79(%rax), %ecx
3:  movups  (%rdx), %xmm0
    movups  %xmm0, (%r8)
    movups  0x10(%rdx), %xmm1
    movups  %xmm1, 0x10(%r8)
    movups  0x20(%rdx), %xmm0
    movups  %xmm0, 0x20(%r8)
    movups  0x30(%rdx), %xmm1
    movups  %xmm1, 0x30(%r8)
    movups  0x40(%rdx), %xmm0
    movups  %xmm0, 0x40(%r8)
    movups  0x50(%rdx), %xmm1
    movups  %xmm1, 0x50(%r8)
    movups  0x60(%rdx), %xmm0
    movups  %xmm0, 0x60(%r8)
    addq    %rcx, %r8
    movups  0x70(%rdx), %xmm1
    addq    %rcx, %rdx
    movups  %xmm1, -0x10(%r8)
    subq    $1, %rax
    jne     3b
    movups  (%rdx), %xmm0
    movups  %xmm0, (%r8)
    movups  0x10(%rdx), %xmm1
    movups  %xmm1, 0x10(%r8)
    ret
    .seh_endproc
