/*
 * EtwpProcessEnumCallback, PsEnumProcessThreads and ExSwapinWorkerThreads in PAGE: drivers find PsEnumProcessThreads
 * and PsGetNextProcessThread by their call sites here, so these keep the instruction encodings of windows 26300.
 */
    .section PAGE,"xr"
    .p2align 4
    .globl  PsEnumProcessThreads
    .seh_proc PsEnumProcessThreads
PsEnumProcessThreads:
    movq.s  %rsp, %rax
    movq    %rbx, 8(%rax)
    movq    %rbp, 0x10(%rax)
    movq    %rsi, 0x18(%rax)
    movq    %rdi, 0x20(%rax)
    pushq   %r14
    .seh_pushreg %r14
    subq    $0x20, %rsp
    .seh_stackalloc 0x20
    .seh_savereg %rbx, 0x30
    .seh_savereg %rbp, 0x38
    .seh_savereg %rsi, 0x40
    .seh_savereg %rdi, 0x48
    .seh_endprologue
    .byte   0x33, 0xff
    movq.s  %rdx, %rbp
    .byte   0x33, 0xd2
    movq.s  %r8, %r14
    movq.s  %rcx, %rsi
1:  call    PsGetNextProcessThread
    movq.s  %rax, %rbx
    testq   %rax, %rax
    je      3f
    leaq    EtwpThreadEnumCallback(%rip), %rax
    movq.s  %r14, %r8
    movq.s  %rbx, %rdx
    movq.s  %rsi, %rcx
    cmpq    %rax, %rbp
    jne     4f
    call    EtwpThreadEnumCallback
2:  movl.s  %eax, %edi
    testl   %eax, %eax
    js      5f
    movq.s  %rbx, %rdx
    movq.s  %rsi, %rcx
    jmp     1b
5:  movl    $0x6e457350, %edx
    movq.s  %rbx, %rcx
    call    KiForeignDereference
3:  movq    0x30(%rsp), %rbx
    movl.s  %edi, %eax
    movq    0x48(%rsp), %rdi
    movq    0x38(%rsp), %rbp
    movq    0x40(%rsp), %rsi
    addq    $0x20, %rsp
    popq    %r14
    ret
    int3
4:  movq.s  %rbp, %rax
    callq   *%rax
    jmp     2b
    .seh_endproc

    .p2align 4
    .globl  EtwpThreadEnumCallback
    .seh_proc EtwpThreadEnumCallback
EtwpThreadEnumCallback:
    .seh_endprologue
    xorl    %eax, %eax
    ret
    .seh_endproc

    .p2align 4
    .globl  EtwpProcessEnumCallback
    .seh_proc EtwpProcessEnumCallback
EtwpProcessEnumCallback:
    pushq   %rdi
    .seh_pushreg %rdi
    pushq   %rsi
    .seh_pushreg %rsi
    subq    $0x28, %rsp
    .seh_stackalloc 0x28
    .seh_endprologue
    movq.s  %rcx, %rdi
    movq.s  %rdx, %rsi
    testq   %rdi, %rdi
    {disp32} je 1f
    movq.s  %rsi, %r8
    leaq    EtwpThreadEnumCallback(%rip), %rdx
    movq.s  %rdi, %rcx
    call    PsEnumProcessThreads
1:  addq    $0x28, %rsp
    popq    %rsi
    popq    %rdi
    ret
    .seh_endproc

    .p2align 4
    .globl  ExSwapinWorkerThreads
    .seh_proc ExSwapinWorkerThreads
ExSwapinWorkerThreads:
    pushq   %rdi
    .seh_pushreg %rdi
    subq    $0x20, %rsp
    .seh_stackalloc 0x20
    .seh_endprologue
    xorl    %edx, %edx
    movq    PsInitialSystemProcess(%rip), %rcx
1:  call    PsGetNextProcessThread
    movq.s  %rax, %rdi
    testq   %rax, %rax
    {disp32} je 2f
    movl    0x5a4(%rax), %ecx
    testb   $1, %cl
    jne     3f
3:  movq.s  %rdi, %rdx
    movq    PsInitialSystemProcess(%rip), %rcx
    jmp     1b
2:  addq    $0x20, %rsp
    popq    %rdi
    ret
    .seh_endproc

    .p2align 4
    .globl  PsGetContextThread
    .seh_proc PsGetContextThread
PsGetContextThread:
    subq    $0x38, %rsp
    .seh_stackalloc 0x38
    .seh_endprologue
    movb.s  %r8b, %r9b
    movl    $1, 0x20(%rsp)
    call    PspGetContextThreadInternal
    addq    $0x38, %rsp
    ret
    .seh_endproc

    .p2align 4
    .globl  PsSetContextThread
    .seh_proc PsSetContextThread
PsSetContextThread:
    subq    $0x38, %rsp
    .seh_stackalloc 0x38
    .seh_endprologue
    movb.s  %r8b, %r9b
    movl    $1, 0x20(%rsp)
    call    PspSetContextThreadInternal
    addq    $0x38, %rsp
    ret
    .seh_endproc

    .p2align 4
    .globl  ObReferenceProcessHandleTable
    .seh_proc ObReferenceProcessHandleTable
ObReferenceProcessHandleTable:
    movq    %rbx, 0x10(%rsp)
    pushq   %rdi
    .seh_pushreg %rdi
    subq    $0x20, %rsp
    .seh_stackalloc 0x20
    .seh_savereg %rbx, 0x38
    .seh_endprologue
    movq.s  %rcx, %rdi
    leaq    0x1e8(%rcx), %rbx
    prefetchw (%rbx)
    movq    (%rbx), %rax
    andq    $-2, %rax
    leaq    2(%rax), %rdx
    lock cmpxchgq %rdx, (%rbx)
    jne     1f
2:  movq    0x300(%rdi), %rdi
    testq   %rdi, %rdi
    je      3f
    movq.s  %rdi, %rax
4:  movq    0x38(%rsp), %rbx
    addq    $0x20, %rsp
    popq    %rdi
    ret
1:  movq.s  %rbx, %rcx
    call    ExAcquireRundownProtection
    testb   %al, %al
    jne     2b
    xorl    %eax, %eax
    jmp     4b
3:  movq.s  %rbx, %rcx
    call    ExReleaseRundownProtection
    xorl    %eax, %eax
    jmp     4b
    .seh_endproc

    .p2align 4
    .globl  ObFindHandleForObject
    .seh_proc ObFindHandleForObject
ObFindHandleForObject:
    movq.s  %rsp, %rax
    movq    %rbx, 8(%rax)
    movq    %rbp, 0x10(%rax)
    movq    %rsi, 0x18(%rax)
    movq    %rdi, 0x20(%rax)
    pushq   %r14
    .seh_pushreg %r14
    subq    $0x40, %rsp
    .seh_stackalloc 0x40
    .seh_savereg %rbx, 0x50
    .seh_savereg %rbp, 0x58
    .seh_savereg %rsi, 0x60
    .seh_savereg %rdi, 0x68
    .seh_endprologue
    movq.s  %r9, %rbp
    movq.s  %r8, %r14
    movq.s  %rdx, %rbx
    movq.s  %rcx, %rsi
    .byte   0x33, 0xff
    call    ObReferenceProcessHandleTable
    movq.s  %rax, %rcx
    testq   %rax, %rax
    je      2f
    testq   %rbx, %rbx
    je      3f
    leaq    -0x30(%rbx), %rax
1:  movq    %rax, 0x20(%rsp)
    movq    0x70(%rsp), %r9
    leaq    0x20(%rsp), %r8
    leaq    ObpEnumFindHandleProcedure(%rip), %rdx
    movq    %r14, 0x28(%rsp)
    movq    %rbp, 0x30(%rsp)
    call    ExEnumHandleTable
    leaq    0x1e8(%rsi), %rcx
    movb.s  %al, %bl
    call    ExReleaseRundownProtection
    testb   %bl, %bl
    setne   %dil
2:  movq    0x50(%rsp), %rbx
    movb.s  %dil, %al
    movq    0x68(%rsp), %rdi
    movq    0x58(%rsp), %rbp
    movq    0x60(%rsp), %rsi
    addq    $0x40, %rsp
    popq    %r14
    ret
3:  xorl    %eax, %eax
    jmp     1b
    .seh_endproc
