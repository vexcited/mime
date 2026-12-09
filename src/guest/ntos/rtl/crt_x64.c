#include "crt.h"

#ifdef __x86_64__

DECLSPEC_NORETURN void NTAPI RtlRaiseStatus(NTSTATUS status);
void NTAPI RtlUnwind(PVOID target_frame, PVOID target_ip, PEXCEPTION_RECORD record, PVOID value);

/* a call through a pure virtual slot raises not implemented, which no driver handles. */
int __cdecl _purecall(void)
{
    RtlRaiseStatus(STATUS_NOT_IMPLEMENTED);
}

void __cdecl _local_unwind(void *frame, void *target)
{
    RtlUnwind(frame, target, nullptr, nullptr);
}

/*
 * the jump buffer of the x64 c runtime: the frame the second argument names, the nonvolatile registers, the stack
 * and return address of the caller, mxcsr and xmm6 to xmm15. _setjmpex saves the same.
 */
#define CRT_SETJMP_BODY                                                                                                \
    "movq %rdx, (%rcx)\n"                                                                                              \
    "movq %rbx, 0x8(%rcx)\n"                                                                                           \
    "movq %rbp, 0x18(%rcx)\n"                                                                                          \
    "movq %rsi, 0x20(%rcx)\n"                                                                                          \
    "movq %rdi, 0x28(%rcx)\n"                                                                                          \
    "movq %r12, 0x30(%rcx)\n"                                                                                          \
    "movq %r13, 0x38(%rcx)\n"                                                                                          \
    "movq %r14, 0x40(%rcx)\n"                                                                                          \
    "movq %r15, 0x48(%rcx)\n"                                                                                          \
    "leaq 0x8(%rsp), %r8\n"                                                                                            \
    "movq %r8, 0x10(%rcx)\n"                                                                                           \
    "movq (%rsp), %r8\n"                                                                                               \
    "movq %r8, 0x50(%rcx)\n"                                                                                           \
    "stmxcsr 0x58(%rcx)\n"                                                                                             \
    "movdqa %xmm6, 0x60(%rcx)\n"                                                                                       \
    "movdqa %xmm7, 0x70(%rcx)\n"                                                                                       \
    "movdqa %xmm8, 0x80(%rcx)\n"                                                                                       \
    "movdqa %xmm9, 0x90(%rcx)\n"                                                                                       \
    "movdqa %xmm10, 0xa0(%rcx)\n"                                                                                      \
    "movdqa %xmm11, 0xb0(%rcx)\n"                                                                                      \
    "movdqa %xmm12, 0xc0(%rcx)\n"                                                                                      \
    "movdqa %xmm13, 0xd0(%rcx)\n"                                                                                      \
    "movdqa %xmm14, 0xe0(%rcx)\n"                                                                                      \
    "movdqa %xmm15, 0xf0(%rcx)\n"                                                                                      \
    "xorl %eax, %eax\n"                                                                                                \
    "ret\n"

[[gnu::naked, gnu::returns_twice]] int __cdecl _setjmp(void *buffer, void *frame)
{
    __asm__(CRT_SETJMP_BODY);
}

[[gnu::naked, gnu::returns_twice]] int __cdecl _setjmpex(void *buffer, void *frame)
{
    __asm__(CRT_SETJMP_BODY);
}

#endif
