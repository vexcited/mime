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

#define DEBUG_PRINT_CALLBACK_MAX 16

typedef void(NTAPI *PDEBUG_PRINT_CALLBACK)(PSTRING output, ULONG component_id,
                                           ULONG level);

static PDEBUG_PRINT_CALLBACK g_dbg_callbacks[DEBUG_PRINT_CALLBACK_MAX];
static KSPIN_LOCK g_dbg_callback_lock;
static volatile LONG g_dbg_callback_active[MAXIMUM_PROCESSORS];

NTSTATUS NTAPI DbgSetDebugPrintCallback(PVOID callback, BOOLEAN enable)
{
  if (!callback)
    return STATUS_INVALID_PARAMETER;
  PDEBUG_PRINT_CALLBACK fn = (PDEBUG_PRINT_CALLBACK)callback;
  KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_dbg_callback_lock);
  NTSTATUS status = STATUS_SUCCESS;
  if (enable) {
    ULONG empty = DEBUG_PRINT_CALLBACK_MAX;
    BOOLEAN exists = FALSE;
    for (ULONG i = 0; i < DEBUG_PRINT_CALLBACK_MAX; i++) {
      if (g_dbg_callbacks[i] == fn) {
        exists = TRUE;
        break;
      }
      if (!g_dbg_callbacks[i] && empty == DEBUG_PRINT_CALLBACK_MAX)
        empty = i;
    }
    if (!exists) {
      if (empty < DEBUG_PRINT_CALLBACK_MAX)
        g_dbg_callbacks[empty] = fn;
      else
        status = STATUS_INSUFFICIENT_RESOURCES;
    }
  }
  else {
    BOOLEAN removed = FALSE;
    for (ULONG i = 0; i < DEBUG_PRINT_CALLBACK_MAX; i++) {
      if (g_dbg_callbacks[i] == fn) {
        g_dbg_callbacks[i] = nullptr;
        removed = TRUE;
        break;
      }
    }
    if (!removed)
      status = STATUS_UNSUCCESSFUL;
  }
  KeReleaseSpinLock(&g_dbg_callback_lock, irql);
  return status;
}

void KiNotifyDebugPrintCallbacks(PCSTR text, SIZE_T length, ULONG component,
                                 ULONG level)
{
  if (!text || !length)
    return;
  ULONG cpu = KeGetCurrentPrcb()->Number;
  if (cpu >= MAXIMUM_PROCESSORS)
    return;
  if (__atomic_exchange_n(&g_dbg_callback_active[cpu], 1, __ATOMIC_ACQUIRE))
    return;
  PDEBUG_PRINT_CALLBACK list[DEBUG_PRINT_CALLBACK_MAX];
  ULONG count = 0;
  KIRQL irql = KeAcquireSpinLockRaiseToDpc(&g_dbg_callback_lock);
  for (ULONG i = 0; i < DEBUG_PRINT_CALLBACK_MAX; i++) {
    if (g_dbg_callbacks[i])
      list[count++] = g_dbg_callbacks[i];
  }
  KeReleaseSpinLock(&g_dbg_callback_lock, irql);
  if (count) {
    USHORT n = length > 0xFFFFu ? 0xFFFFu : (USHORT)length;
    STRING s = {n, n, (PCHAR)text};
    for (ULONG i = 0; i < count; i++)
      list[i](&s, component, level);
  }
  __atomic_store_n(&g_dbg_callback_active[cpu], 0, __ATOMIC_RELEASE);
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
