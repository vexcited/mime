#include "x64/win32k_dispatch.inc"

/* Each row gives the index, name, stack bytes, error byte and dispatch kind.
 * A slot also specifies its offsets, session lookup, root register, stack
 * frame, failure result and argument widths.
 */
.macro service_rva id, rest:vararg
  .rva w32k_stub_\id
.endm

.macro filter_rva id, rest:vararg
  .rva w32k_fstub_\id
.endm

.macro error_byte id, name, args, error, rest:vararg
  .byte \error
.endm

.macro argument_byte id, name, args, rest:vararg
  .byte \args
.endm

.macro service_table rva, suffix=
  .p2align 4
  .globl W32pServiceTable\suffix
W32pServiceTable\suffix:
  w32_services \rva
  .set .Lcount, (. - W32pServiceTable\suffix) / 4
  w32_services error_byte
  .p2align 2
  .long 0
  .globl W32pServiceLimit\suffix
W32pServiceLimit\suffix:
  .long .Lcount
  .globl W32pArgumentTable\suffix
W32pArgumentTable\suffix:
  w32_services argument_byte
.endm

.section TABLERO, "dr"
service_table service_rva
service_table filter_rva, Filter
.p2align 4
w32k_dispatch_values:
  .long 0x0E400000 | .Lcount
w32k_dispatch_values_filter:
  .long 0x0E400000 | .Lcount

.macro service_cell id, name, args, error, kind, rest:vararg
  .ifc \kind,slot
w32k_cell_\id:
    .quad w32k_stub_\id
  .endif
  /* The two filter callbacks follow the first service cell. */
  .if 0x\id == 0
w32k_cell_NtUserWin32kSysCallFilterStub:
    .quad NtUserWin32kSysCallFilterStub
w32k_cell_IsWin32KSyscallFiltered:
    .quad IsWin32KSyscallFiltered
  .endif
.endm

.section .rdata, "dr"
.p2align 3
w32_services service_cell
w32k_cell_PsIsWin32KFilterEnabled:
  .quad W32FilterEnabled

.macro service_name id, name, rest:vararg
w32k_name_\id:
  .asciz "\name"
.endm

.data
w32_services service_name

.text
.p2align 4, 0xCC
_guard_dispatch_icall:
  movq %rax, %r10
  shrq $4, %r10
  movq %rax, %r11
  shrq $16, %r11
  xorl %r11d, %r10d
  andl $4095, %r10d
  shll $4, %r10d
  leaq g_w32_direct_map(%rip), %r11
  pushq %rcx
  movl $4096, %ecx
1:
  cmpq (%r11,%r10), %rax
  je 2f
  cmpq $0, (%r11,%r10)
  je 3f
  addl $16, %r10d
  andl $65535, %r10d
  decl %ecx
  jnz 1b
  jmp 3f
2:
  movq 8(%r11,%r10), %rax
3:
  popq %rcx
  jmpq *%rax

#define RCX rcx, ecx, cx, cl
#define RDX rdx, edx, dx, dl
#define R8  r8, r8d, r8w, r8b
#define R9  r9, r9d, r9w, r9b
#define RBX rbx, ebx, bx, bl
#define RDI rdi, edi, di, dil
#define RSI rsi, esi, si, sil
#define RBP rbp, ebp, bp, bpl

.macro move_arg width, q, d, w, b, destq, destd, unused:vararg
  .if \width == 64
    movq %\q, %\destq
  .elseif \width == 32
    movl %\d, %\destd
  .elseif \width == 16
    movzwl %\w, %\destd
  .elseif \width == 8
    movzbl %\b, %\destd
  .else
    .error "Invalid argument width"
  .endif
.endm

.macro save_arg width, q, d, w, b, saved:vararg
  move_arg \width, \q, \d, \w, \b, \saved
.endm

.macro load_arg width, q, d, w, b, saved:vararg
  move_arg \width, \saved, \q, \d
.endm

/* Preserve integer arguments across the session lookup. */
.macro registers op, a, b, c, d
  .if \d
    \op \d, R9, RBX
    \op \c, R8, RDI
    \op \b, RDX, RSI
    \op \a, RCX, RBP
  .elseif \c
    \op \c, R8, RBX
    \op \b, RDX, RDI
    \op \a, RCX, RSI
  .elseif \b
    \op \b, RDX, RBX
    \op \a, RCX, RDI
  .elseif \a
    \op \a, RCX, RBX
  .endif
.endm

.macro stack_args frame, widths:vararg
  .ifnb \widths
    .set .Ldst, 0x20
    .irp width, \widths
      .set .Lsrc, \frame + 0x10 + .Ldst
      .if \width == 64
        movq .Lsrc(%rsp), %rcx
        movq %rcx, .Ldst(%rsp)
      .elseif \width == 32
        movl .Lsrc(%rsp), %ecx
        movl %ecx, .Ldst(%rsp)
      .elseif \width == 16
        movzwl .Lsrc(%rsp), %ecx
        movw %cx, .Ldst(%rsp)
      .elseif \width == 8
        movzbl .Lsrc(%rsp), %ecx
        movb %cl, .Ldst(%rsp)
      .else
        .error "Invalid stack argument width"
      .endif
      .set .Ldst, .Ldst + 8
    .endr
  .endif
.endm

.macro fail_status32
  movl $0xC000001C, %eax
.endm
.macro fail_status64
  movq $-0x3FFFFFE4, %rax
.endm
.macro fail_minus32
  orl $-1, %eax
.endm
.macro fail_minus64
  orq $-1, %rax
.endm
.macro fail_ones32
  movl $0xFFFFFFFF, %eax
.endm
.macro fail_zero
  xorl %eax, %eax
.endm

.macro w32_slot label, group, slot, lookup, root, frame, fail, \
                a=0, b=0, c=0, d=0, stack:vararg
  .p2align 4, 0xCC
\label:
  .ifc \b,xmm
    pushq %rbx
    subq $\frame, %rsp
    movsd %xmm1, 0x28(%rsp)
    movsd %xmm2, 0x30(%rsp)
    save_arg \a, RCX, RBX
  .else
    .if \b
      movq %rbx, 8(%rsp)
      .if \d
        movq %rbp, 16(%rsp)
        movq %rsi, 24(%rsp)
      .elseif \c
        movq %rsi, 16(%rsp)
      .endif
      pushq %rdi
    .elseif \a
      pushq %rbx
    .endif
    subq $\frame, %rsp
    registers save_arg, \a, \b, \c, \d
  .endif

  .ifc \lookup,session
    call GetCurrentProcessSessionId
    movl %eax, %ecx
    call W32GetSessionStateForSession
  .else
    call W32GetSessionState
  .endif
  movq 0x88(%rax), %\root
  movq \group(%\root), %rax
  movq \slot(%rax), %rax
  testq %rax, %rax
  .ifc \fail,keep
    je .Lend_\label
  .else
    je .Lfail_\label
  .endif

  stack_args \frame, \stack
  .ifc \b,xmm
    load_arg \a, RCX, RBX
    movsd 0x28(%rsp), %xmm1
    movsd 0x30(%rsp), %xmm2
  .else
    registers load_arg, \a, \b, \c, \d
  .endif
  call _guard_dispatch_icall

.Lend_\label:
  .ifc \b,xmm
    addq $\frame, %rsp
    popq %rbx
  .else
    .if \b
      movq \frame+16(%rsp), %rbx
      .if \d
        movq \frame+24(%rsp), %rbp
        movq \frame+32(%rsp), %rsi
      .elseif \c
        movq \frame+24(%rsp), %rsi
      .endif
    .endif
    addq $\frame, %rsp
    .if \b
      popq %rdi
    .elseif \a
      popq %rbx
    .endif
  .endif
  retq

  .ifnc \fail,keep
.Lfail_\label:
    fail_\fail
    jmp .Lend_\label
  .endif
.endm

.macro w32_kernel name, entry, frame, widen
  .p2align 4, 0xCC
  .globl \name
\name:
  subq $\frame, %rsp
  movq KernelExports+8*\entry(%rip), %rax
  call _guard_dispatch_icall
  .if \widen
    movzbl %al, %eax
  .endif
  addq $\frame, %rsp
  retq
.endm

w32_helpers

.macro table_address name
  .p2align 4, 0xCC
  .globl SysEntryGet\name
SysEntryGet\name:
  leaq \name(%rip), %rax
  retq
.endm

.macro table_value name, value
  .p2align 4, 0xCC
  .globl SysEntryGet\name
SysEntryGet\name:
  movl \value(%rip), %eax
  retq
.endm

table_address W32pServiceTable
table_address W32pServiceTableFilter
table_address W32pArgumentTable
table_address W32pArgumentTableFilter
table_value W32pServiceLimit, W32pServiceLimit
table_value W32pServiceLimitFilter, W32pServiceLimitFilter
table_value DispatchTableValues, w32k_dispatch_values
table_value DispatchTableValuesFilter, w32k_dispatch_values_filter

.macro service_index id, name, rest:vararg
  .p2align 4, 0xCC
  .globl __win32kstub_\name
__win32kstub_\name:
  movl $0x\id, %eax
  retq
.endm

.macro service_stub id, name, args, error, kind, params:vararg
  .ifc \kind,iat
    .p2align 4, 0xCC
w32k_stub_\id:
    .byte 0x48
    jmpq *__imp_\name(%rip)
  .else
    w32_slot w32k_stub_\id, \params
  .endif
.endm

.macro call_cell name
  .byte 0x48
  callq *w32k_cell_\name(%rip)
  .byte 0x0F, 0x1F, 0x44, 0x00, 0x00
.endm

.macro filter_stub id, name, args, error, kind, rest:vararg
  .p2align 4, 0xCC
w32k_fstub_\id:
  subq $0x48, %rsp
  movq %rcx, 0x20(%rsp)
  movq %rdx, 0x28(%rsp)
  movq %r8, 0x30(%rsp)
  movq %r9, 0x38(%rsp)
  movq $0x\id, %rcx
  call_cell IsWin32KSyscallFiltered
  testb %al, %al
  je .Lfpass_\id
  leaq w32k_name_\id(%rip), %rcx
  movq $0x\id, %rdx
  call_cell NtUserWin32kSysCallFilterStub
  call_cell PsIsWin32KFilterEnabled
  testb %al, %al
  je .Lfpass_\id
  leaq W32pServiceTableFilter(%rip), %rcx
  movl W32pServiceLimitFilter(%rip), %edx
  movq $0x\id, %rax
  leaq (%rcx,%rdx,4), %rcx
  movsbl (%rcx,%rax), %eax
  .byte 0x0B, 0xC0
  jle .Lfdone_\id
  movl $0xC000001C, %eax
.Lfdone_\id:
  addq $0x48, %rsp
  retq
.Lfpass_\id:
  .ifc \kind,iat
    movq __imp_\name(%rip), %rax
  .else
    movq w32k_cell_\id(%rip), %rax
  .endif
  movq 0x20(%rsp), %rcx
  movq 0x28(%rsp), %rdx
  movq 0x30(%rsp), %r8
  movq 0x38(%rsp), %r9
  addq $0x48, %rsp
  .byte 0x48
  jmpq *%rax
.endm

w32_services service_index
w32_services service_stub
w32_services filter_stub
