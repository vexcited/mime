#include "../ntos.h"

#define DPFLTR_DEFAULT_ID 101
#define BREAKPOINT_LOAD_SYMBOLS 3
#define BREAKPOINT_COMMAND_STRING 5

NTSTATUS NTAPI NtQueryDebugFilterState(ULONG component, ULONG level);
NTSTATUS NTAPI NtSetDebugFilterState(ULONG component, ULONG level, BOOLEAN state);

/* a breakpoint for the caller's handlers, as no debugger takes it. */
void NTAPI DbgBreakPoint(void)
{
    __debugbreak();
}

void NTAPI DbgBreakPointWithStatus(ULONG status)
{
    __debugbreak();
}

NTSTATUS NTAPI DbgQueryDebugFilterState(ULONG component, ULONG level)
{
    return NtQueryDebugFilterState(component, level);
}

NTSTATUS NTAPI DbgSetDebugFilterState(ULONG component, ULONG level, BOOLEAN state)
{
    return NtSetDebugFilterState(component, level, state);
}

ULONG DbgPrintReturnControlC(PCSTR format, ...)
{
    va_list ap;
    va_start(ap, format);
    ULONG status = vDbgPrintEx(DPFLTR_DEFAULT_ID, 0, format, ap);
    va_end(ap);
    return status;
}

/*
 * the debug services that tell a debugger of symbols and commands. without one the trap returns past the int 2d and
 * nothing else happens, see KiTrapCommon; arm64 has no debugger to tell.
 */
static void debug_service(ULONG service, PVOID first, PVOID second)
{
#ifdef __x86_64__
    __asm__ volatile("int $0x2d\n\t"
                     "int3"
                     :
                     : "a"(service), "c"(first), "d"(second)
                     : "memory");
#endif
}

void NTAPI DbgCommandString(PCSTR name, PCSTR command)
{
    STRING strings[2] = {
        {(USHORT)strlen(name), (USHORT)strlen(name), (PCHAR)name},
        {(USHORT)strlen(command), (USHORT)strlen(command), (PCHAR)command},
    };
    debug_service(BREAKPOINT_COMMAND_STRING, &strings[0], &strings[1]);
}

/* KD_SYMBOLS_INFO of the image, its checksum and size read from its headers. */
void NTAPI DbgLoadImageSymbols(PSTRING file_name, PVOID image_base, ULONG_PTR process_id)
{
    struct {
        PVOID BaseOfDll;
        ULONG_PTR ProcessId;
        ULONG CheckSum;
        ULONG SizeOfImage;
    } info = {image_base, process_id, 0, 0};
    PIMAGE_NT_HEADERS64 nt = RtlImageNtHeader(image_base);
    if (nt) {
        info.CheckSum = nt->OptionalHeader.CheckSum;
        info.SizeOfImage = nt->OptionalHeader.SizeOfImage;
    }
    debug_service(BREAKPOINT_LOAD_SYMBOLS, file_name, &info);
}
