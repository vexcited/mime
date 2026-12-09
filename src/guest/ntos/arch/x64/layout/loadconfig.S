/*
 * the load configuration of the kernel, IMAGE_LOAD_CONFIG_DIRECTORY64 of 0x148 bytes, with the fields the kernel of
 * windows 11 26300 fills: the cookie, the guard pointers, which stand in the import section, and the tables the
 * linker makes of the routines an indirect call may reach. the linker finds it by its name.
 */
    .section .rdata,"dr"
    .globl  _load_config_used
    .p2align 4
_load_config_used:
    .long   0x148
    .zero   0x54
    .quad   __security_cookie
    .zero   0x10
    .quad   __guard_check_icall_fptr
    .quad   __guard_dispatch_icall_fptr
    .quad   __guard_fids_table
    .quad   __guard_fids_count
    .long   __guard_flags
    .zero   0x1C
    .quad   __guard_longjmp_table
    .quad   __guard_longjmp_count
    .zero   0x48
    .quad   __guard_eh_cont_table
    .quad   __guard_eh_cont_count
    .quad   __guard_xfg_check_icall_fptr
    .quad   __guard_xfg_dispatch_icall_fptr
    .quad   __guard_xfg_table_dispatch_icall_fptr
    .quad   KiCastGuardFailureMode
    .zero   8
    .quad   KiUmaFunctionPointers
