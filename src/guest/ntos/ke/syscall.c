#include "../ntos.h"

#define MIME_NT_SERVICES_DEFINE_NAMES
#include "mime_svc_nt.h"
#ifdef MIME_DEBUG
#define MIME_WIN32K_SERVICES_DEFINE_NAMES
#endif
#include "mime_svc_win32k.h"

typedef struct KI_SERVICE_TABLE {
    PKSERVICE_DESCRIPTOR Table;
    ULONG Count;
} KI_SERVICE_TABLE;

static KSERVICE_DESCRIPTOR g_nt_services[MIME_NT_SERVICES_COUNT];
static KI_SERVICE_TABLE g_tables[2] = {{g_nt_services, MIME_NT_SERVICES_COUNT}, {nullptr, 0}};
static WIN32_CALLOUTS g_win32;

#ifdef __x86_64__
typedef struct _KI_SERVICE_DESCRIPTOR_ENTRY {
    PLONG Base;
    PVOID Count;
    ULONG64 Limit;
    PUCHAR Number;
} KI_SERVICE_DESCRIPTOR_ENTRY;

LONG KiServiceTable[MIME_NT_SERVICES_COUNT];
UCHAR KiArgumentTable[MIME_NT_SERVICES_COUNT];
KI_SERVICE_DESCRIPTOR_ENTRY KeServiceDescriptorTable[2] = {
    {KiServiceTable, nullptr, MIME_NT_SERVICES_COUNT, KiArgumentTable},
    {nullptr, nullptr, 0, nullptr},
};
KI_SERVICE_DESCRIPTOR_ENTRY KeServiceDescriptorTableShadow[2] = {
    {KiServiceTable, nullptr, MIME_NT_SERVICES_COUNT, KiArgumentTable},
    {nullptr, nullptr, 0, nullptr},
};
KI_SERVICE_DESCRIPTOR_ENTRY KeServiceDescriptorTableFilter[2] = {
    {KiServiceTable, nullptr, MIME_NT_SERVICES_COUNT, KiArgumentTable},
    {nullptr, nullptr, 0, nullptr},
};

static NTSTATUS NTAPI zw_not_implemented(void);

static void ssdt_set_nt(ULONG number, PVOID routine, UCHAR stack_args)
{
    LONG64 delta = (LONG64)((ULONG_PTR)routine - (ULONG_PTR)KiServiceTable);
    KiServiceTable[number] = (LONG)((delta << 4) | (stack_args & 0xF));
    KiArgumentTable[number] = (UCHAR)(stack_args * 4);
}
#endif

#ifdef __x86_64__
static void set_kernel_range_attrs(PVOID start, SIZE_T length, ULONG64 attrs)
{
  ULONG_PTR first = (ULONG_PTR)start & ~(ULONG_PTR)(PAGE_SIZE - 1);
  ULONG_PTR last = ((ULONG_PTR)start + length + PAGE_SIZE - 1) &
                   ~(ULONG_PTR)(PAGE_SIZE - 1);
  ULONG64 *root = MiKernelRoot();
  for (ULONG_PTR va = first; va < last; va += PAGE_SIZE) {
    ULONG64 pte = MiReadPte(root, va);
    if (pte & MM_PTE_VALID)
      MiMapPage(root, va, pte & MM_PTE_ADDR_MASK, attrs);
  }
  MiFlushTlbAll();
}

static PVOID find_ext_bind(const MIME_WIN32K_EXT_BIND *binds, ULONG count,
                           const char *name)
{
  LONG lo = 0;
  LONG hi = (LONG)count - 1;
  while (lo <= hi) {
    LONG mid = (lo + hi) / 2;
    int cmp = strcmp(name, binds[mid].Name);
    if (cmp == 0)
      return binds[mid].Routine;
    if (cmp < 0)
      hi = mid - 1;
    else
      lo = mid + 1;
  }
  return nullptr;
}

static void bind_win32k_ext_imports(const WIN32_CALLOUTS *callouts)
{
  if (!callouts->ProcessCallout || !callouts->ExtBinds ||
      !callouts->ExtBindCount)
    return;
  PKLDR_DATA_TABLE_ENTRY m =
      MiLookupModule((ULONG_PTR)callouts->ProcessCallout);
  if (!m || !m->DllBase)
    return;
  PUCHAR base = m->DllBase;
  PIMAGE_NT_HEADERS64 nt =
      (PIMAGE_NT_HEADERS64)(base + ((PIMAGE_DOS_HEADER)base)->e_lfanew);
  IMAGE_DATA_DIRECTORY imp =
      nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!imp.VirtualAddress)
    return;
  PIMAGE_IMPORT_DESCRIPTOR d =
      (PIMAGE_IMPORT_DESCRIPTOR)(base + imp.VirtualAddress);
  for (; d->Name; d++) {
    const char *dll = (const char *)(base + d->Name);
    if (_strnicmp(dll, "ext-ms-win-core-win32k-", 23))
      continue;
    BOOLEAN is_dxgk = !_strnicmp(dll, "ext-ms-win-core-win32k-dxgk-", 28);
    PVOID fallback =
        is_dxgk ? callouts->ExtDxgkDefault : callouts->ExtOtherDefault;
    PIMAGE_THUNK_DATA64 names =
        (PIMAGE_THUNK_DATA64)(base + (d->OriginalFirstThunk
                                          ? d->OriginalFirstThunk
                                          : d->FirstThunk));
    PIMAGE_THUNK_DATA64 iat = (PIMAGE_THUNK_DATA64)(base + d->FirstThunk);
    ULONG n = 0;
    while (names[n].u1.AddressOfData)
      n++;
    if (!n)
      continue;
    set_kernel_range_attrs(iat, n * sizeof(IMAGE_THUNK_DATA64), MM_KERNEL_RW);
    for (ULONG k = 0; k < n; k++) {
      PVOID target = fallback;
      if (!IMAGE_SNAP_BY_ORDINAL64(names[k].u1.Ordinal)) {
        PIMAGE_IMPORT_BY_NAME bn =
            (PIMAGE_IMPORT_BY_NAME)(base + names[k].u1.AddressOfData);
        PVOID found =
            find_ext_bind(callouts->ExtBinds, callouts->ExtBindCount, bn->Name);
        if (found)
          target = found;
      }
      iat[k].u1.Function = (ULONG64)target;
    }
    set_kernel_range_attrs(iat, n * sizeof(IMAGE_THUNK_DATA64), MM_KERNEL_RO);
  }
}
#endif

void NTAPI PsEstablishWin32Callouts(WIN32_CALLOUTS *callouts)
{
  g_win32 = *callouts;
#ifdef __x86_64__
  bind_win32k_ext_imports(callouts);
#endif
  if (callouts->SystemImageCalls && callouts->SystemImageCallCount) {
    MiRegisterSystemImageCalls(callouts->SystemImageCalls,
                               callouts->SystemImageCallCount);
  }
  MiRegisterWin32kState(callouts);
}

NTSTATUS PsWin32ProcessCallout(PEPROCESS process, BOOLEAN initialize)
{
    return g_win32.ProcessCallout ? g_win32.ProcessCallout(process, initialize) : STATUS_SUCCESS;
}

void PsWin32GpuInterrupt(void)
{
    if (g_win32.GpuInterrupt)
        g_win32.GpuInterrupt();
}

void PsWin32ProcessStarting(PEPROCESS process, BOOLEAN feedback)
{
    if (g_win32.ProcessStarting)
        g_win32.ProcessStarting(process, feedback);
}

void PsWin32TimeChange(void)
{
    if (g_win32.TimeChange)
        g_win32.TimeChange();
}

ULONG PsWin32ShutdownProcess(PEPROCESS process, const MX_SHUTDOWN_CONTEXT *context)
{
    return g_win32.ShutdownProcess ? g_win32.ShutdownProcess(process, context) : MX_SHUTDOWN_PROCESS_PASS;
}

NTSTATUS PsWin32ThreadCallout(PETHREAD thread, BOOLEAN initialize)
{
    return g_win32.ThreadCallout ? g_win32.ThreadCallout(thread, initialize) : STATUS_SUCCESS;
}

static NTSTATUS convert_to_gui_thread(void)
{
    PETHREAD thread = PsCurrentThread();
    PEPROCESS process = PsCurrentProcess();
    if (!g_win32.ThreadCallout)
        return STATUS_INVALID_SYSTEM_SERVICE;
    if (!process->Win32Process) {
        NTSTATUS status = g_win32.ProcessCallout(process, TRUE);
        if (!NT_SUCCESS(status))
            return status;
    }
    return g_win32.ThreadCallout(thread, TRUE);
}

NTSTATUS KeRegisterSystemServices(ULONG table, PKSERVICE_DESCRIPTOR services, ULONG count)
{
    if (table == 0) {
        for (ULONG i = 0; i < count; i++) {
            g_nt_services[i] = services[i];
#ifdef __x86_64__
            ssdt_set_nt(i, services[i].Implemented ? services[i].Routine : (PVOID)zw_not_implemented,
                        services[i].StackArgs);
#endif
        }
    }
    return STATUS_SUCCESS;
}

#ifdef __x86_64__
// Turns the addresses of a service table into what the dispatcher reads:
// the offset of each routine from the table, shifted over its count of stack
// arguments. The loader calls it once on the tables of win32k, as Windows
// does, while the pages of the image are still writable.
void KeCompactServiceTable(PLONG table, const UCHAR *arguments, ULONG count,
                           ULONG_PTR image_base)
{
  for (ULONG i = 0; i < count; i++) {
    ULONG rva = (ULONG)table[i];
    LONG64 delta = (LONG64)((image_base + rva) - (ULONG_PTR)table);
    UCHAR stack_args = (UCHAR)((arguments[i] >> 2) & 0xFu);

    table[i] = (LONG)((delta << 4) | stack_args);
  }
}
#endif

BOOLEAN NTAPI KeAddSystemServiceTable(PVOID table, PVOID unused, ULONG count,
                                      PVOID arguments, ULONG index)
{
  (void)unused;
#ifdef __x86_64__
  // The table came compacted from the loader. This only records it.
  if (arguments && (index == 1 || index == 2)) {
    KI_SERVICE_DESCRIPTOR_ENTRY *slot =
        index == 1 ? &KeServiceDescriptorTableShadow[1]
                   : &KeServiceDescriptorTableFilter[1];
    if (slot->Base || !table || !count)
      return FALSE;
    *slot = (KI_SERVICE_DESCRIPTOR_ENTRY){(PLONG)table, nullptr, count,
                                          (PUCHAR)arguments};
    return TRUE;
  }
#endif
  if (index != 1 || g_tables[1].Table)
    return FALSE;
  g_tables[1].Table = (PKSERVICE_DESCRIPTOR)table;
  g_tables[1].Count = count;
#ifdef __x86_64__
  PKSERVICE_DESCRIPTOR desc = (PKSERVICE_DESCRIPTOR)table;
  SIZE_T table_bytes = count * sizeof(LONG);
  PLONG w32 = MmAllocateIndependentPages(table_bytes, (ULONG)-1);
  PUCHAR w32_args =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, count, KI_TAG('W', '3', '2', 'S'));
  if (w32 && w32_args) {
    for (ULONG i = 0; i < count; i++) {
      PVOID fn = desc[i].Implemented && desc[i].Routine
                     ? desc[i].Routine
                     : (PVOID)zw_not_implemented;
      LONG64 delta = (LONG64)((ULONG_PTR)fn - (ULONG_PTR)w32);
      w32[i] = (LONG)((delta << 4) | (desc[i].StackArgs & 0xF));
      w32_args[i] = (UCHAR)(desc[i].StackArgs * 4);
    }
    KeServiceDescriptorTableShadow[1] =
        (KI_SERVICE_DESCRIPTOR_ENTRY){w32, nullptr, count, w32_args};
    KeServiceDescriptorTableFilter[1] = KeServiceDescriptorTableShadow[1];
  }
#endif
  return TRUE;
}

ULONG KiGetNtServiceCount(void)
{
  return MIME_NT_SERVICES_COUNT;
}

PVOID KiGetNtServiceRoutine(ULONG number, PCSTR *name_out)
{
  if (number >= MIME_NT_SERVICES_COUNT || !g_nt_services[number].Implemented)
    return nullptr;
  if (name_out)
    *name_out = MIME_NT_SERVICES_NAMES[number];
  return g_nt_services[number].Routine;
}

PVOID KiGetWin32kServiceRoutine(ULONG index, BOOLEAN filter)
{
#ifdef __x86_64__
  const KI_SERVICE_DESCRIPTOR_ENTRY *tbl =
      filter ? &KeServiceDescriptorTableFilter[1]
             : &KeServiceDescriptorTableShadow[1];
  if (!tbl->Base || index >= tbl->Limit)
    return nullptr;
  LONG entry = tbl->Base[index];
  return (PVOID)((PUCHAR)tbl->Base + (entry >> 4));
#else
  (void)index;
  (void)filter;
  return nullptr;
#endif
}

void KiRegisterService(ULONG number, PVOID routine, UCHAR stack_args)
{
    if (number < MIME_NT_SERVICES_COUNT) {
        g_nt_services[number].Routine = routine;
        g_nt_services[number].StackArgs = stack_args;
        g_nt_services[number].Implemented = 1;
#ifdef __x86_64__
        ssdt_set_nt(number, routine, stack_args);
#endif
    }
}

#ifdef __x86_64__
typedef struct _KI_TP_SYSCALL_ENTRY {
  ULONG NameHash;
  ULONG ArgCount;
  PVOID Routine;
} KI_TP_SYSCALL_ENTRY;

typedef struct _NT_IMAGE_INFO_BLOCK {
  ULONG Header[6];
  KI_TP_SYSCALL_ENTRY Entries[MIME_NT_SERVICES_COUNT];
} NT_IMAGE_INFO_BLOCK;

#define KI_STRING_INNER(value) #value
#define KI_STRING(value) KI_STRING_INNER(value)
static_assert(sizeof(KI_TP_SYSCALL_ENTRY) == 16);
__asm__(
  ".section PAGE,\"xr\"\n"
  ".p2align 3\n"
  ".globl NtImageInfo\n"
  "NtImageInfo:\n"
  ".long 0x0, 0xA, 0x0, 0x0A000010, 0x170, 0x1130\n"
  ".zero " KI_STRING(MIME_NT_SERVICES_COUNT) " * 16\n"
  ".text\n"
);

#undef KI_STRING
#undef KI_STRING_INNER

extern const NT_IMAGE_INFO_BLOCK NtImageInfo;

typedef struct _KI_TP_SYSCALL_INIT {
  ULONG NameHash;
  USHORT ArgCount;
  USHORT Number;
} KI_TP_SYSCALL_INIT;

static const KI_TP_SYSCALL_INIT g_tp_syscalls[] = {
#define MIME_TP_SYSCALL(hash, args, num) {hash, args, num},
#include "tp_syscalls.inc"
#undef MIME_TP_SYSCALL
};
static_assert(RTL_NUMBER_OF(g_tp_syscalls) == MIME_NT_SERVICES_COUNT);
#endif

/* the services the generated list does not carry yet. */
void KiRegisterLateServices(void)
{
    extern void NtQuerySystemInformationEx(void);
    KiRegisterService(MIME_SVC_NtQuerySystemInformationEx, (void *)NtQuerySystemInformationEx,
                      6 > KI_SERVICE_REGISTER_ARGS ? 6 - KI_SERVICE_REGISTER_ARGS : 0);
#ifdef __x86_64__
    for (ULONG i = 0; i < MIME_NT_SERVICES_COUNT; i++) {
        if (!g_nt_services[i].Implemented)
            ssdt_set_nt(i, (PVOID)zw_not_implemented, 0);
    }
    for (ULONG i = 0; i < MIME_NT_SERVICES_COUNT; i++) {
        ULONG num = g_tp_syscalls[i].Number;
        ULONG64 key = (ULONG64)g_tp_syscalls[i].NameHash |
                      ((ULONG64)g_tp_syscalls[i].ArgCount << 32);
        PVOID fn = (num < MIME_NT_SERVICES_COUNT && g_nt_services[num].Implemented)
                       ? g_nt_services[num].Routine
                       : (PVOID)zw_not_implemented;
        *(PULONG64)HalPhysmap(HalPhysicalOf(&NtImageInfo.Entries[i].NameHash)) = key;
        *(PVOID *)HalPhysmap(HalPhysicalOf(&NtImageInfo.Entries[i].Routine)) = fn;
    }
    PLIST_ENTRY piddb_list = (PLIST_ENTRY)(HalBootInfo->kernel_virt + 0xFDA078ull);
    PVOID piddb_avl = (PVOID)(HalBootInfo->kernel_virt + 0xFDA480ull);
    MiPiDDBCacheInit(nullptr, piddb_list, piddb_avl, nullptr, nullptr, nullptr);
    PKLDR_DATA_TABLE_ENTRY km = MiKernelModule();
    if (km && km->BaseDllName.Buffer && km->BaseDllName.Length)
      MiPiDDBCacheInsert(&km->BaseDllName, km->TimeDateStamp, STATUS_SUCCESS);
#endif
}

#ifdef __x86_64__
static NTSTATUS NTAPI zw_not_implemented(void)
{
    return STATUS_NOT_IMPLEMENTED;
}

/* arch/x64/zw.S: the routine of a service for a Zw call, the previous mode it replaces and its stack arguments. */
PVOID KiZwBegin(ULONG number, ULONG64 *state)
{
    PKTHREAD thread = KiCurrentThread();
    PKSERVICE_DESCRIPTOR service = &g_nt_services[number];
    UCHAR stack_args = service->StackArgs > 16 ? 16 : service->StackArgs;
    *state = thread->PreviousMode | (ULONG64)stack_args << 8;
    thread->PreviousMode = KernelMode;
    return service->Implemented ? service->Routine : (PVOID)zw_not_implemented;
}

void KiZwEnd(ULONG previous_mode)
{
    KiCurrentThread()->PreviousMode = (KPROCESSOR_MODE)previous_mode;
}
#endif

static BOOLEAN is_win32k_status_service(ULONG index)
{
  return (index >= (MIME_SVC_NtDxgkAcquireExclusiveEngineAccess & 0xFFFu) &&
          index <= (MIME_SVC_NtDxgkVailPromoteCompositionSurface & 0xFFFu)) ||
         (index >= (MIME_SVC_NtGdiDdDDIAbandonSwapChain & 0xFFFu) &&
          index <= (MIME_SVC_NtGdiDdDDIWaitForVerticalBlankEvent2 & 0xFFFu));
}

#ifdef MIME_DEBUG
static const char *service_name(ULONG table, ULONG index)
{
  if (table == 0 && index < MIME_NT_SERVICES_COUNT &&
      MIME_NT_SERVICES_NAMES[index])
    return MIME_NT_SERVICES_NAMES[index];
  if (table == 1 && index < MIME_WIN32K_SERVICES_COUNT &&
      MIME_WIN32K_SERVICES_NAMES[index])
    return MIME_WIN32K_SERVICES_NAMES[index];
  return "?";
}
#endif

/* what a service leaves to do once it has its result. the kernel lock is held and interrupts are on. */
static void finish_service(PKTHREAD thread, PKTRAP_FRAME frame, ULONG table, ULONG index, ULONG64 result,
                           ULONG64 entry_pc)
{
    /* the level belongs to the processor, so a service that leaves it raised would break the next thread to wait here. */
    if (KiCurrentIrql() != PASSIVE_LEVEL)
        KeLowerIrql(PASSIVE_LEVEL);
    KI_SERVICE_RESULT(frame) = result;
#ifdef __x86_64__
    thread->ContextSetInService = FALSE;
    KiServiceExitVolatiles(frame);
#else
    if (thread->ContextSetInService) {
        thread->ContextSetInService = FALSE;
        KiServiceExitVolatiles(frame);
    }
#endif
    PETHREAD ethread = PsCurrentThread();
    BOOLEAN raised = FALSE;
    if (ethread->PendingException) {
        raised = TRUE;
        EXCEPTION_RECORD record = {};
        record.ExceptionCode = ethread->PendingException;
        record.ExceptionAddress = (PVOID)KI_TRAP_PC(frame);
        ethread->PendingException = 0;
        if (PspIsWow64Process(PsCurrentProcess())) {
            /* the program is emulated, so the emulator raises it for the calling code, as the code in the teb tells it. */
            ULONG code = (ULONG)record.ExceptionCode;
            KiCopyToUser(&ethread->Tcb.Teb->ExceptionCode, &code, sizeof(code));
        } else if (!KiDispatchUserException(&record, frame)) {
            PspTerminateProcess(PsCurrentProcess(), record.ExceptionCode);
        }
    }
#ifdef __x86_64__
    /* an exception raised for the service left the frame of its dispatcher, which is no return of the service. */
    thread->ServiceExit = !raised;
#else
    /* a service that returns where it was called from goes through the instrumentation callback. */
    if (KI_TRAP_PC(frame) == entry_pc)
        thread->InstrumentReturn = TRUE;
#endif
    KiExitToUserMode(frame);
}

#ifdef __x86_64__
void KiLeaveFastService(PKTHREAD thread)
{
    PKPCR pcr = KeGetPcr();
    if (KiKernelLock[KI_LOCK_OWNER] != pcr->Prcb.Number) {
        /* a processor that changes an address space waits for those in user mode, and the wait for the lock answers none. */
        pcr->UserMode = 0;
        KiAcquireKernelLock();
    }
    thread->FastService = FALSE;
    KiEnableInterrupts();
}

enum {
    FAST_WAIT,
    FAST_RELEASE,
    FAST_SET,
    FAST_RESET,
    FAST_DELAY,
    FAST_WAIT_MANY,
    FAST_REMOVE,
    FAST_POST,
    FAST_PARK,
    FAST_UNPARK,
    FAST_TEST_ALERT,
    FAST_QUERY,
    FAST_RESOLUTION,
    FAST_QPC,
    FAST_SYS_TIME,
};

/* a wait on more objects than this is left to the usual way: the wait blocks are on the stack. */
#define FAST_WAIT_OBJECTS 8
#define FAST_OUTPUTS 7

typedef struct FAST_OUTPUT {
    PVOID Address;
    ULONG64 Value;
    ULONG Size;
} FAST_OUTPUT;

static BOOLEAN fast_timeout(ULONG64 address, PLARGE_INTEGER storage, PLARGE_INTEGER *timeout)
{
    *timeout = nullptr;
    if (!address)
        return TRUE;
    if (!KiIsUserRange((PVOID)address, sizeof(*storage)) || !KiFastReadUser64((PVOID)address, (ULONG64 *)&storage->QuadPart))
        return FALSE;
    *timeout = storage;
    return TRUE;
}

/*
 * like ProbeForWrite, for a range of at most two pages. a locked instruction on a value that spans two cache lines
 * stalls the whole machine, so a pointer that is not aligned is left to the usual way.
 */
static BOOLEAN fast_probe(ULONG64 address, ULONG length)
{
    return !(address & 3) && KiIsUserRange((PVOID)address, length) && KiFastProbeUser32((PVOID)address) &&
           KiFastProbeUser32((PVOID)(address + length - sizeof(ULONG)));
}

static BOOLEAN fast_stack_argument(PKTRAP_FRAME frame, ULONG index, ULONG64 *value)
{
    PVOID address = (PVOID)(KI_SERVICE_STACK_ARGS(frame) + index * sizeof(ULONG64));
    return KiIsUserRange(address, sizeof(*value)) && KiFastReadUser64(address, value);
}

/*
 * a call that is found not to be a plain one once it holds objects. the last reference to one ends it, which is
 * the kernel lock's work, and the call then goes the usual way from here.
 */
static ULONG fast_decline(PKTHREAD thread, PKTRAP_FRAME frame, PVOID objects[], ULONG held)
{
    while (held && ObDereferenceObjectFast(objects[held - 1]))
        held--;
    if (!held)
        return 0;
    KeGetPcr()->UserMode = 0;
    KiAcquireKernelLock();
    thread->TrapFrame = frame;
    thread->PreviousMode = UserMode;
    KiEnableInterrupts();
    while (held)
        ObDereferenceObject(objects[--held]);
    KiDisableInterrupts();
    KiSystemService(frame);
    return 2;
}

/*
 * the services that work on what the dispatcher lock guards are tried without the kernel lock: the waits, on one
 * object or a few, on a completion port and for an alert by thread id, the delays, and what ends such waits, a
 * semaphore release, an event set, a packet posted to a port and the alert. so is the query of a region of the
 * caller's memory, a reader of its address space's gate. interrupts stay off from the entry to
 * the return, as they are for a holder of the dispatcher lock. UserMode stays set as well, so the caller's memory
 * is read as user mode would read it: a processor that unmaps it waits for this one.
 *
 * anything else such a call can need takes the lock, before the work, when the handle or the arguments are not
 * the plain ones, or after it: an apc, the end of the thread, a context set meanwhile, the last reference to an
 * object. a thread that waited comes back on any processor, which may hold the lock from the thread before.
 */
static BOOLEAN vad_is_mime_internal(PMMVAD vad)
{
  if (!vad || vad->Type != MiVadImage)
    return FALSE;
  if (vad->Flags & MM_VAD_SHADOW_BACKING)
    return TRUE;
  if (vad->Section && vad->Section->SourceRom) {
    const MimeRomEntry *rom = (const MimeRomEntry *)vad->Section->SourceRom;
    if (rom->size != 0 && (!rom->genuine || rom->rom_exports))
      return TRUE;
  }
  return FALSE;
}

BOOLEAN KiIsMimeInternalUserCaller(ULONG64 pc)
{
  PEPROCESS proc = PsCurrentProcess();
  if (!proc || !pc || pc > MIME_USER_ADDRESS_LIMIT)
    return FALSE;
  ULONG_PTR probe = pc >= 2 ? (ULONG_PTR)(pc - 2) : (ULONG_PTR)pc;
#ifdef __x86_64__
  if (MiUserShadowIsBackingVa(proc, probe))
    return TRUE;
#endif
  PMMADDRESS_SPACE as = &proc->AddressSpace;
  if (!as->Root)
    return FALSE;
  BOOLEAN ok = FALSE;
  BOOLEAN locked = as->Lock.Owner == KiCurrentThread();
  if (!locked) {
    if (KeGetCurrentIrql() >= DISPATCH_LEVEL)
      return FALSE;
    MiLockAddressSpace(as);
  }
  ok = vad_is_mime_internal(MiFindVad(as, probe));
  if (!locked)
    MiUnlockAddressSpace(as);
  return ok;
}

#ifdef __x86_64__
static BOOLEAN is_mime_internal_caller_fast(PEPROCESS proc, ULONG64 pc)
{
  if (!proc || !pc || pc > MIME_USER_ADDRESS_LIMIT)
    return FALSE;
  ULONG_PTR probe = pc >= 2 ? (ULONG_PTR)(pc - 2) : (ULONG_PTR)pc;
  /* The full lookup can wait for a writer. Leave it to KiSystemService. */
  PMMADDRESS_SPACE as = &proc->AddressSpace;
  if (!as->Root)
    return FALSE;
  MI_FAULT_GATE_SLOT *slot = &MiFaultGateSlots[KeGetCurrentPrcb()->Number];
  __atomic_store_n(&slot->As, as, __ATOMIC_SEQ_CST);
  BOOLEAN ok = FALSE;
  if (!(__atomic_load_n(&as->FaultGate, __ATOMIC_ACQUIRE) & MI_GATE_WRITER))
    ok = vad_is_mime_internal(MiFindVad(as, probe));
  __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
  return ok;
}
#endif

static BOOLEAN gdi_batch_pending(PKTHREAD thread)
{
    PTEB teb = thread->Teb;
    return teb && *(volatile ULONG *)&teb->GdiBatchCount != 0;
}

ULONG KiFastSystemService(PKTRAP_FRAME frame)
{
    ULONG number = KI_SERVICE_NUMBER(frame);
    KiCurrentThread()->SystemCallNumber = (USHORT)number;
    KiCurrentThread()->FirstArgument = KI_SERVICE_REGISTER_ARG(frame, 0);
#ifdef __x86_64__
    /* the single step of a service that returns is raised the usual way, see KiServiceSingleStep. */
    if (frame->Rflags & 0x100)
        return 0;
#endif
    if (EtwSyscallPmcActive())
        return 0;
    /* the callback a service returns through is the one of a process that had one as the service was entered. */
    KiCurrentThread()->ServiceInstrumented = ((PEPROCESS)KiCurrentThread()->Process)->InstrumentationCallback != nullptr;
    if (number >= MIME_WIN32K_SERVICES_BASE) {
        PKTHREAD current = KiCurrentThread();
        PKPCR pcr = KeGetPcr();
        ULONG index = number & 0xFFFu;
        if (KeServiceDescriptorTableShadow[1].Base &&
            index >= KeServiceDescriptorTableShadow[1].Limit &&
            !is_mime_internal_caller_fast((PEPROCESS)current->Process,
                                           KI_TRAP_PC(frame))) {
          return 0;
        }
        PVOID cb = current->ServiceInstrumented
                     ? ((PEPROCESS)current->Process)->InstrumentationCallback
                     : nullptr;
        ULONG64 inst_r10 = KI_TRAP_PC(frame);
        if (cb && frame->Cs == (KGDT64_R3_CODE | RPL_USER) &&
            !MiUserShadowInstrumentR10Fast((PEPROCESS)current->Process,
                                           inst_r10, &inst_r10)) {
          return 0;
        }
        ULONG64 answer;
        if (!g_win32.FastService ||
            KiCurrentIrql() != PASSIVE_LEVEL || current->KernelApcPending || current->Terminating || current->UserApcPending ||
            pcr->Prcb.DpcPending || current->ContextSetInService || ((PETHREAD)current)->PendingException ||
            gdi_batch_pending(current) || !g_win32.FastService(number, KI_SERVICE_REGISTER_ARG(frame, 0), &answer))
            return 0;
        KI_SERVICE_RESULT(frame) = answer;
#ifdef __x86_64__
        KiServiceExitVolatiles(frame);
#endif
        if (cb && frame->Cs == (KGDT64_R3_CODE | RPL_USER)) {
          frame->R10 = inst_r10;
          frame->Rip = (ULONG64)cb;
          frame->Rcx = frame->Rip;
        }
        return 1;
    }
    ULONG kind;
    switch (number) {
    case MIME_SVC_NtWaitForSingleObject:
        kind = FAST_WAIT;
        break;
    case MIME_SVC_NtReleaseSemaphore:
        kind = FAST_RELEASE;
        break;
    case MIME_SVC_NtSetEvent:
        kind = FAST_SET;
        break;
    case MIME_SVC_NtResetEvent:
    case MIME_SVC_NtClearEvent:
        kind = FAST_RESET;
        break;
    case MIME_SVC_NtDelayExecution:
    case MIME_SVC_NtYieldExecution:
        kind = FAST_DELAY;
        break;
    case MIME_SVC_NtWaitForMultipleObjects:
    case MIME_SVC_NtWaitForMultipleObjects32:
        kind = FAST_WAIT_MANY;
        break;
    case MIME_SVC_NtRemoveIoCompletion:
        kind = FAST_REMOVE;
        break;
    case MIME_SVC_NtSetIoCompletion:
        kind = FAST_POST;
        break;
    case MIME_SVC_NtWaitForAlertByThreadId:
        kind = FAST_PARK;
        break;
    case MIME_SVC_NtAlertThreadByThreadId:
    case MIME_SVC_NtAlertThreadByThreadIdEx:
        kind = FAST_UNPARK;
        break;
    case MIME_SVC_NtTestAlert:
        kind = FAST_TEST_ALERT;
        break;
    case MIME_SVC_NtQueryVirtualMemory:
        kind = FAST_QUERY;
        break;
    case MIME_SVC_NtSetTimerResolution:
        kind = FAST_RESOLUTION;
        break;
    case MIME_SVC_NtQueryPerformanceCounter:
        kind = FAST_QPC;
        break;
    case MIME_SVC_NtQuerySystemTime:
        kind = FAST_SYS_TIME;
        break;
    default:
        return 0;
    }
    if (KiCurrentIrql() != PASSIVE_LEVEL)
        return 0;

    /* what is not plain is left to the usual way, with its status and its exception: nothing is done before. */
    PKTHREAD thread = KiCurrentThread();
    ULONG64 a0 = KI_SERVICE_REGISTER_ARG(frame, 0), a1 = KI_SERVICE_REGISTER_ARG(frame, 1);
    ULONG64 a2 = KI_SERVICE_REGISTER_ARG(frame, 2), a3 = KI_SERVICE_REGISTER_ARG(frame, 3), a4 = 0, a5 = 0;
    PVOID objects[FAST_WAIT_OBJECTS], waits[FAST_WAIT_OBJECTS];
    KWAIT_BLOCK blocks[FAST_WAIT_OBJECTS];
    ULONG held = 0, count = 0;
    LARGE_INTEGER time = {};
    PLARGE_INTEGER timeout = nullptr;
    BOOLEAN alertable = FALSE;
    WAIT_TYPE wait_type = WaitAny;
    KWAIT_REASON reason = UserRequest;
    PVOID previous = nullptr;
    ULONG64 region[sizeof(MEMORY_BASIC_INFORMATION) / sizeof(ULONG64)];
    static_assert(sizeof(region) == sizeof(MEMORY_BASIC_INFORMATION) && FAST_OUTPUTS > sizeof(region) / sizeof(ULONG64));
    switch (kind) {
    case FAST_WAIT:
        alertable = (BOOLEAN)a1;
        if (!fast_timeout(a2, &time, &timeout))
            return 0;
        objects[0] = ObReferenceHandleFast((HANDLE)a0, SYNCHRONIZE, nullptr, nullptr);
        if (!objects[0])
            return 0;
        held = count = 1;
        waits[0] = ObGetWaitObject(objects[0]);
        if (!waits[0])
            return fast_decline(thread, frame, objects, held);
        break;
    case FAST_RELEASE:
    case FAST_SET:
    case FAST_RESET: {
        previous = kind == FAST_RELEASE ? (PVOID)a2 : number == MIME_SVC_NtClearEvent ? nullptr : (PVOID)a1;
        /* a pointer that cannot be written fails the call before it does anything. */
        if (previous && !fast_probe((ULONG64)previous, sizeof(LONG)))
            return 0;
        POBJECT_TYPE type = kind == FAST_RELEASE ? ExSemaphoreType : ExEventType;
        /* EVENT_MODIFY_STATE and SEMAPHORE_MODIFY_STATE are one bit. */
        objects[0] = ObReferenceHandleFast((HANDLE)a0, EVENT_MODIFY_STATE, type, type);
        if (!objects[0])
            return 0;
        held = 1;
        break;
    }
    case FAST_DELAY:
        if (number == MIME_SVC_NtDelayExecution) {
            alertable = (BOOLEAN)a0;
            if (!KiIsUserRange((PVOID)a1, sizeof(time)) || !KiFastReadUser64((PVOID)a1, (ULONG64 *)&time.QuadPart))
                return 0;
        }
        break;
    case FAST_WAIT_MANY: {
        /* the wait of a 32-bit program has handles of 32 bits, each read from the aligned quadword that holds it. */
        BOOLEAN narrow = number == MIME_SVC_NtWaitForMultipleObjects32;
        ULONG size = narrow ? sizeof(LONG) : sizeof(HANDLE);
        count = (ULONG)a0;
        if (!count || count > FAST_WAIT_OBJECTS || (narrow && (a1 & 3)) || !KiIsUserRange((PVOID)a1, count * size))
            return 0;
        wait_type = (ULONG)a2 == WaitAll ? WaitAll : WaitAny;
        alertable = (BOOLEAN)a3;
        if (!fast_stack_argument(frame, 0, &a4) || !fast_timeout(a4, &time, &timeout))
            return 0;
        for (; held < count; held++) {
            ULONG64 handle, at = a1 + held * size;
            if (!KiFastReadUser64((PVOID)(narrow ? at & ~7ull : at), &handle))
                return fast_decline(thread, frame, objects, held);
            if (narrow)
                handle = (ULONG64)(LONG64)(LONG)(handle >> ((at & 4) * 8));
            objects[held] = ObReferenceHandleFast((HANDLE)handle, SYNCHRONIZE, nullptr, nullptr);
            if (!objects[held])
                return fast_decline(thread, frame, objects, held);
            waits[held] = ObGetWaitObject(objects[held]);
            if (!waits[held])
                return fast_decline(thread, frame, objects, held + 1);
        }
        break;
    }
    case FAST_REMOVE:
        /* pointers that cannot be written fail the call before it takes a packet. */
        if (!fast_probe(a1, sizeof(PVOID)) || !fast_probe(a2, sizeof(PVOID)) || !fast_probe(a3, sizeof(IO_STATUS_BLOCK)) ||
            !fast_stack_argument(frame, 0, &a4) || !fast_timeout(a4, &time, &timeout))
            return 0;
        objects[0] = ObReferenceHandleFast((HANDLE)a0, 0x2 /* IO_COMPLETION_MODIFY_STATE */, IoCompletionObjectType, IoCompletionObjectType);
        if (!objects[0])
            return 0;
        held = count = 1;
        reason = WrQueue;
        waits[0] = objects[0];
        break;
    case FAST_POST:
        if (!fast_stack_argument(frame, 0, &a4))
            return 0;
        objects[0] = ObReferenceHandleFast((HANDLE)a0, 0x2 /* IO_COMPLETION_MODIFY_STATE */, IoCompletionObjectType, IoCompletionObjectType);
        if (!objects[0])
            return 0;
        held = 1;
        break;
    case FAST_PARK:
        if (!fast_timeout(a1, &time, &timeout))
            return 0;
        reason = WrAlertByThreadId;
        waits[0] = &thread->AlertByIdEvent;
        count = 1;
        break;
    case FAST_UNPARK:
        objects[0] = PspLookupThread((HANDLE)a0);
        if (!objects[0])
            return 0;
        held = 1;
        break;
    case FAST_QUERY:
        /* the regions of a process's memory. the answer is found here, which changes nothing. */
        if ((ULONG)a2 != MemoryBasicInformation || !fast_stack_argument(frame, 0, &a4) || a4 < sizeof(region) ||
            !fast_stack_argument(frame, 1, &a5))
            return 0;
        if ((HANDLE)a0 != NtCurrentProcess()) {
            objects[0] = ObReferenceHandleFast((HANDLE)a0, PROCESS_QUERY_INFORMATION, PsProcessTypeObject, PsProcessTypeObject);
            if (!objects[0])
                return 0;
            held = 1;
        }
        if (!MmFastQueryVirtual(held ? objects[0] : nullptr, (PVOID)a1, (PMEMORY_BASIC_INFORMATION)region))
            return held ? fast_decline(thread, frame, objects, held) : 0;
        break;
    case FAST_RESOLUTION:
        /* the current resolution is stored, so a pointer that cannot take it is the usual way's. */
        if (!fast_probe(a2, sizeof(ULONG)))
            return 0;
        break;
    case FAST_QPC:
        if (!a0 || !KiIsUserRange((PVOID)a0, sizeof(LARGE_INTEGER)) ||
            (a1 && !KiIsUserRange((PVOID)a1, sizeof(LARGE_INTEGER))))
            return 0;
        break;
    case FAST_SYS_TIME:
        if (!a0 || !KiIsUserRange((PVOID)a0, sizeof(LARGE_INTEGER)))
            return 0;
        break;
    default: {
        /* the suspension of an emulated thread, a suspension, an apc and an alert are the usual way's. */
        if (thread->UserSuspendGate)
            return 0;
        ULONG64 s = KiAcquireDispatcherLock();
        BOOLEAN plain = !thread->SuspendCount && IsListEmpty(&thread->ApcListHead[UserMode]) && !thread->Alerted[UserMode];
        KiReleaseDispatcherLock(s);
        if (!plain)
            return 0;
        break;
    }
    }

    ULONG64 entry_pc = KI_TRAP_PC(frame);
    thread->TrapFrame = frame;
    thread->PreviousMode = UserMode;
    thread->FastService = TRUE;
    FAST_OUTPUT outputs[FAST_OUTPUTS];
    ULONG output_count = 0, written = 0;
    NTSTATUS status = STATUS_SUCCESS;
    LONG old = 0;
    switch (kind) {
    case FAST_WAIT:
    case FAST_WAIT_MANY:
    case FAST_REMOVE:
    case FAST_PARK: {
      BOOLEAN rel_remove = kind == FAST_REMOVE && timeout &&
        timeout->QuadPart < 0;
      ULONG64 start_time = rel_remove ? KiQueryInterruptTime() : 0;
      LONGLONG orig_timeout = rel_remove ? timeout->QuadPart : 0;
      status = KiWaitObjects(count, waits, wait_type, reason, UserMode,
                             alertable, timeout,
                             count > THREAD_WAIT_OBJECTS ? blocks : nullptr);
      if (kind == FAST_PARK && status == STATUS_WAIT_0) {
        status = STATUS_ALERTED;
      }
      else if (kind == FAST_REMOVE && status == STATUS_SUCCESS) {
        ULONG64 values[4];
        ULONG64 deadline = 0;
        if (rel_remove) {
          ULONG64 rel = 0 - (ULONG64)orig_timeout;
          deadline = rel > ~0ull - start_time ? ~0ull : start_time + rel;
        }
        while (status == STATUS_SUCCESS &&
               !IopRemoveCompletionPacket(objects[0], values)) {
          if (rel_remove) {
            ULONG64 now = KiQueryInterruptTime();
            if (now >= deadline) {
              status = STATUS_TIMEOUT;
              break;
            }
            ULONG64 rem = deadline - now;
            if (rem > 0x7FFFFFFFFFFFFFFFull)
              rem = 0x7FFFFFFFFFFFFFFFull;
            time.QuadPart = -(LONGLONG)rem;
            timeout = &time;
          }
          status = KiWaitObjects(count, waits, wait_type, reason, UserMode,
                                 alertable, timeout,
                                 count > THREAD_WAIT_OBJECTS ? blocks : nullptr);
        }
        if (status == STATUS_SUCCESS) {
          outputs[0] = (FAST_OUTPUT){(PVOID)a1, values[0], sizeof(ULONG64)};
          outputs[1] = (FAST_OUTPUT){(PVOID)a2, values[1], sizeof(ULONG64)};
          outputs[2] = (FAST_OUTPUT){(PVOID)a3, values[2], sizeof(ULONG64)};
          outputs[3] = (FAST_OUTPUT){(PVOID)(a3 + sizeof(ULONG64)),
                                     values[3], sizeof(ULONG64)};
          output_count = 4;
        }
      }
      break;
    }
    case FAST_RELEASE:
        old = KeReleaseSemaphore(objects[0], 1, (LONG)a1, FALSE);
        if (old < 0) {
            status = STATUS_SEMAPHORE_LIMIT_EXCEEDED;
            previous = nullptr;
        }
        break;
    case FAST_SET:
        old = KeSetEvent(objects[0], 1, TRUE);
        break;
    case FAST_RESET:
        old = KeResetEvent(objects[0]);
        break;
    case FAST_DELAY:
        status = KeDelayExecutionThread(UserMode, alertable, &time);
        if (number == MIME_SVC_NtDelayExecution && status == STATUS_NO_YIELD_PERFORMED)
            status = STATUS_SUCCESS;
        break;
    case FAST_POST:
        status = IopQueueCompletion(objects[0], (PVOID)a1, (PVOID)a2, (NTSTATUS)a3, (ULONG_PTR)a4);
        break;
    case FAST_UNPARK:
        if (((PKTHREAD)objects[0])->Process == thread->Process)
            KeSetEvent(&((PKTHREAD)objects[0])->AlertByIdEvent, 0, TRUE);
        else
            status = STATUS_ACCESS_DENIED;
        break;
    case FAST_RESOLUTION: {
        ULONG current;
        status = ExpSetTimerResolution((ULONG)a0, (BOOLEAN)a1, &current);
        if (NT_SUCCESS(status))
            outputs[output_count++] = (FAST_OUTPUT){(PVOID)a2, current, sizeof(ULONG)};
        break;
    }
    case FAST_QUERY:
        for (; output_count < sizeof(region) / sizeof(ULONG64); output_count++)
            outputs[output_count] = (FAST_OUTPUT){(PVOID)(a3 + output_count * sizeof(ULONG64)), region[output_count], sizeof(ULONG64)};
        if (a5)
            outputs[output_count++] = (FAST_OUTPUT){(PVOID)a5, sizeof(region), sizeof(ULONG64)};
        break;
    case FAST_QPC: {
        LARGE_INTEGER freq;
        LARGE_INTEGER cnt = KeQueryPerformanceCounter(&freq);
        outputs[output_count++] = (FAST_OUTPUT){(PVOID)a0, (ULONG64)cnt.QuadPart, sizeof(ULONG64)};
        if (a1)
            outputs[output_count++] = (FAST_OUTPUT){(PVOID)a1, (ULONG64)freq.QuadPart, sizeof(ULONG64)};
        break;
    }
    case FAST_SYS_TIME: {
        LARGE_INTEGER sys;
        KeQuerySystemTime(&sys);
        outputs[output_count++] = (FAST_OUTPUT){(PVOID)a0, (ULONG64)sys.QuadPart, sizeof(ULONG64)};
        break;
    }
    default:
        break;
    }
    if (previous) {
        outputs[0] = (FAST_OUTPUT){previous, (ULONG)old, sizeof(LONG)};
        output_count = 1;
    }
    /* windows leaves the status in eax, the upper half of rax clear. */
    ULONG64 result = (ULONG)status;
    /* a thread switched away from below shows its result to whoever reads its context. */
    KI_SERVICE_RESULT(frame) = result;
#ifdef __x86_64__
    KiServiceExitVolatiles(frame);
#endif

    /* still set unless a kernel apc in the wait made it a service like any other, see KiWaitObjects. */
    if (thread->FastService) {
        PKPCR pcr;
        BOOLEAN owned;
        for (;;) {
            pcr = KeGetPcr();
            owned = KiKernelLock[KI_LOCK_OWNER] == pcr->Prcb.Number;
            if (owned || !pcr->Prcb.DispatchPending || KiCurrentIrql() != PASSIVE_LEVEL)
                break;
            /* a thread it woke may take this processor, and this one resumes on any. */
            KiCheckPreemption();
        }
        if (!owned && KiCurrentIrql() == PASSIVE_LEVEL) {
            if (output_count) {
                /*
                 * the processor a thread resumes on was not in user mode for those that change the address space.
                 * the order is that of the return to user mode: either this one flushes or the other one waits.
                 */
                if (!__atomic_load_n(&pcr->UserMode, __ATOMIC_RELAXED))
                    __atomic_store_n(&pcr->UserMode, 1, __ATOMIC_SEQ_CST);
                if (pcr->FlushPending)
                    KiSettleTlbFlush();
                /* a write that would fault is made again with the kernel lock. */
                for (; written < output_count; written++) {
                    FAST_OUTPUT *o = &outputs[written];
                    if (!KiIsUserRange(o->Address, o->Size) ||
                        !(o->Size == sizeof(ULONG64) ? KiFastWriteUser64(o->Address, o->Value)
                                                      : KiFastWriteUser32(o->Address, (ULONG)o->Value)))
                        break;
                }
            }
            /*
             * whoever asks for more after this finds the thread running and interrupts it, which is taken in user
             * mode. the instrumentation callback is a change of the frame alone.
             */
            if (written == output_count && !thread->KernelApcPending && !thread->Terminating && !thread->UserApcPending &&
                !pcr->Prcb.DpcPending && !thread->ContextSetInService && !((PETHREAD)thread)->PendingException) {
                while (held && ObDereferenceObjectFast(objects[held - 1]))
                    held--;
                if (!held) {
                    if (!thread->ServiceInstrumented ||
                        KiInstrumentServiceReturnFast(
                          frame,
                          ((PEPROCESS)thread->Process)->InstrumentationCallback)) {
                        thread->FastService = FALSE;
                        return 1;
                    }
                }
            }
        }
        KiLeaveFastService(thread);
    }
    while (held)
        ObDereferenceObject(objects[--held]);
    for (; written < output_count; written++) {
        FAST_OUTPUT *o = &outputs[written];
        NTSTATUS copy_st = KiCopyToUser(o->Address, &o->Value, o->Size);
        if (NT_SUCCESS(copy_st))
            continue;
        if (kind == FAST_QUERY) {
            /* the length is stored whatever became of the region. */
            if (written < sizeof(region) / sizeof(ULONG64)) {
                result = (ULONG)STATUS_ACCESS_VIOLATION;
                written = sizeof(region) / sizeof(ULONG64) - 1;
            }
            continue;
        }
        if (kind == FAST_QPC || kind == FAST_SYS_TIME) {
            result = (ULONG)copy_st;
            break;
        }
        /* a packet whose values cannot be stored is lost, and the previous state of an object is not asked for again. */
        if (kind == FAST_REMOVE)
            result = (ULONG)STATUS_ACCESS_VIOLATION;
        break;
    }
    finish_service(thread, frame, 0, number, result, entry_pc);
    return 2;
}
#endif

#ifdef __x86_64__
static const KI_SERVICE_DESCRIPTOR_ENTRY *g_gen_shadow_ssdt;
static PLONG g_gen_w32k_base;
static ULONG g_gen_w32k_limit;

static BOOLEAN ensure_sys_va(ULONG_PTR va)
{
  return MmIsAddressValid((PVOID)va) || MiSystemImageFault(va);
}

static const KI_SERVICE_DESCRIPTOR_ENTRY *find_genuine_shadow_ssdt(void)
{
  const KI_SERVICE_DESCRIPTOR_ENTRY *cached =
    __atomic_load_n(&g_gen_shadow_ssdt, __ATOMIC_ACQUIRE);
  if (cached)
    return cached;
  PKLDR_DATA_TABLE_ENTRY km = MiKernelModule();
  if (!km || km == MiBackingKernelModule() || !km->DllBase || !km->SizeOfImage)
    return nullptr;
  ULONG_PTR kbase = (ULONG_PTR)km->DllBase;
  ULONG_PTR kend = kbase + km->SizeOfImage;
  const KI_SERVICE_DESCRIPTOR_ENTRY *shadow = nullptr;

  ULONG_PTR lstar = (ULONG_PTR)KiReadMsr(0xC0000082u);
  if (lstar >= kbase && lstar + 16u < kend) {
    ULONG_PTR scan_end = lstar + 0x1000u;
    if (scan_end > kend)
      scan_end = kend;
    for (ULONG_PTR p = lstar; p + 14u <= scan_end; p++) {
      if ((p & 0xFFFu) == 0 || p == lstar) {
        if (!ensure_sys_va(p) || !ensure_sys_va(p + 31u))
          break;
      }
      const UCHAR *b = (const UCHAR *)p;
      if (b[0] == 0x4Cu && b[1] == 0x8Du && b[2] == 0x15u) {
        LONG d1 = 0;
        memcpy(&d1, b + 3, sizeof(d1));
        ULONG_PTR t1 = (ULONG_PTR)((LONG64)(p + 7u) + (LONG64)d1);
        if (t1 < kbase || t1 + sizeof(*shadow) > kend)
          continue;
        for (ULONG gap = 7u; gap <= 24u && p + gap + 7u <= scan_end; gap++) {
          if (b[gap] == 0x4Cu && b[gap + 1u] == 0x8Du && b[gap + 2u] == 0x1Du) {
            LONG d2 = 0;
            memcpy(&d2, b + gap + 3u, sizeof(d2));
            ULONG_PTR t2 = (ULONG_PTR)((LONG64)(p + gap + 7u) + (LONG64)d2);
            if (t2 >= kbase && t2 + 2u * sizeof(*shadow) <= kend) {
              shadow = (const KI_SERVICE_DESCRIPTOR_ENTRY *)t2;
              break;
            }
          }
        }
        if (shadow)
          break;
      }
    }
  }
  if (!shadow)
    shadow = (const KI_SERVICE_DESCRIPTOR_ENTRY *)MiGenuineShadowSsdt();
  if (!shadow && km->TimeDateStamp == 0xFDA9ED74u &&
      0x0FC72C0u + 2u * sizeof(*shadow) <= km->SizeOfImage) {
    shadow = (const KI_SERVICE_DESCRIPTOR_ENTRY *)(kbase + 0x0FC72C0u);
  }
  if (shadow && ensure_sys_va((ULONG_PTR)shadow) &&
      ensure_sys_va((ULONG_PTR)(shadow + 1))) {
    __atomic_store_n(&g_gen_shadow_ssdt, shadow, __ATOMIC_RELEASE);
    return shadow;
  }
  return nullptr;
}

static PVOID resolve_genuine_syscall(ULONG table, ULONG index)
{
  if (table == 0) {
    PKLDR_DATA_TABLE_ENTRY km = MiKernelModule();
    if (!km || km == MiBackingKernelModule() || !km->DllBase ||
        !km->SizeOfImage)
      return nullptr;
    ULONG_PTR kbase = (ULONG_PTR)km->DllBase;
    ULONG_PTR kend = kbase + km->SizeOfImage;
    const KI_SERVICE_DESCRIPTOR_ENTRY *shadow = find_genuine_shadow_ssdt();
    if (shadow && shadow[0].Base && index < shadow[0].Limit) {
      ULONG_PTR slot_va = (ULONG_PTR)&shadow[0].Base[index];
      if (ensure_sys_va(slot_va)) {
        LONG entry = shadow[0].Base[index];
        ULONG_PTR target = (ULONG_PTR)((PUCHAR)shadow[0].Base + (entry >> 4));
        if (target >= kbase && target < kend)
          return (PVOID)target;
      }
    }
    if (index < MIME_NT_SERVICES_COUNT && MIME_NT_SERVICES_NAMES[index])
      return MiKernelGenuineExport(MIME_NT_SERVICES_NAMES[index]);
    return nullptr;
  }
  if (table == 1) {
    PLONG base = __atomic_load_n(&g_gen_w32k_base, __ATOMIC_ACQUIRE);
    ULONG limit = __atomic_load_n(&g_gen_w32k_limit, __ATOMIC_ACQUIRE);
    if (!base || !limit) {
      const KI_SERVICE_DESCRIPTOR_ENTRY *shadow = find_genuine_shadow_ssdt();
      if (shadow && shadow[1].Base && shadow[1].Limit) {
        base = shadow[1].Base;
        limit = (ULONG)shadow[1].Limit;
      }
      else {
        PVOID tbl = MiFindModuleExport("win32k.sys", "W32pServiceTable");
        PVOID lim = MiFindModuleExport("win32k.sys", "W32pServiceLimit");
        if (tbl && lim && ensure_sys_va((ULONG_PTR)lim)) {
          base = (PLONG)tbl;
          limit = *(const ULONG *)lim;
        }
      }
      if (base && limit) {
        __atomic_store_n(&g_gen_w32k_limit, limit, __ATOMIC_RELEASE);
        __atomic_store_n(&g_gen_w32k_base, base, __ATOMIC_RELEASE);
      }
    }
    if (base && index < limit) {
      ULONG_PTR slot_va = (ULONG_PTR)&base[index];
      if (ensure_sys_va(slot_va)) {
        LONG entry = base[index];
        return (PVOID)((PUCHAR)base + (entry >> 4));
      }
    }
  }
  return nullptr;
}
#else
static PVOID resolve_genuine_syscall(ULONG table, ULONG index)
{
  (void)table;
  (void)index;
  return nullptr;
}
#endif

void KiSystemService(PKTRAP_FRAME frame)
{
    PKTHREAD thread = KiCurrentThread();
    thread->TrapFrame = frame;
    thread->PreviousMode = UserMode;
    ULONG64 entry_pc = KI_TRAP_PC(frame);
    thread->ServiceInstrumented = ((PEPROCESS)thread->Process)->InstrumentationCallback != nullptr;
    ULONG number = KI_SERVICE_NUMBER(frame);
    thread->SystemCallNumber = (USHORT)number;
    thread->FirstArgument = KI_SERVICE_REGISTER_ARG(frame, 0);
    KiEnableInterrupts();

    ULONG table = number >> 12;
    ULONG index = number & 0xFFF;
    ULONG64 result;
    KI_SERVICE_TABLE *t = table < 2 ? &g_tables[table] : nullptr;
    /* a process with win32k system calls disabled never becomes a gui process and its first call fails, a guess based on the policy's audit only mode. */
    BOOLEAN locked = table == 1 && !thread->Win32Thread &&
                     (PsCurrentProcess()->MitigationPolicy[MIME_POLICY_SYSTEM_CALL_DISABLE] & MIME_SYSTEM_CALL_DISABLE_WIN32K);
    if (table == 1 && !locked && !thread->Win32Thread && g_win32.ThreadCallout) {
        NTSTATUS status = convert_to_gui_thread();
        if (!NT_SUCCESS(status))
            KiLogPrintf("cannot convert thread to a gui thread: %08x", status);
    }
    if (table == 1 && !locked && thread->Win32Thread && g_win32.FlushUserBatch)
        g_win32.FlushUserBatch();
    if (locked || table >= 2) {
      result = (ULONG)STATUS_INVALID_SYSTEM_SERVICE;
    }
    else if (table == 0 && (index >= MIME_NT_SERVICES_COUNT ||
                            !MIME_NT_SERVICES_NAMES[index])) {
      result = (ULONG)STATUS_INVALID_SYSTEM_SERVICE;
    }
    else {
      PVOID routine = nullptr;
      ULONG stack = 0;
      BOOLEAN invalid_service = FALSE;
#ifdef __x86_64__
      if (table == 1 && KeServiceDescriptorTableShadow[1].Base) {
        if (index < KeServiceDescriptorTableShadow[1].Limit) {
          PLONG base = KeServiceDescriptorTableShadow[1].Base;
          LONG entry = base[index];
          routine = (PVOID)((PUCHAR)base + (entry >> 4));
          stack = (ULONG)(entry & 0xFu);
        }
        else if (g_win32.PrivateServices &&
                 index >= g_win32.PrivateServiceBase &&
                 index - g_win32.PrivateServiceBase <
                   g_win32.PrivateServiceCount &&
                 KiIsMimeInternalUserCaller(entry_pc)) {
          ULONG off = index - g_win32.PrivateServiceBase;
          routine = g_win32.PrivateServices[off].Routine;
          stack = g_win32.PrivateServices[off].StackArgs;
          if (!routine)
            invalid_service = TRUE;
        }
        else {
          invalid_service = TRUE;
        }
      }
      else
#endif
      if (t && t->Table && index < t->Count) {
        routine = t->Table[index].Routine;
        stack = t->Table[index].StackArgs;
      }
      else if (table == 1) {
        invalid_service = TRUE;
      }

      if (invalid_service) {
        result = (ULONG)STATUS_INVALID_SYSTEM_SERVICE;
      }
      else if (!routine) {
        BOOLEAN status_result = table != 1 || is_win32k_status_service(index);
        result = status_result ? (ULONG)STATUS_NOT_IMPLEMENTED : 0;
      }
      else {
        ULONG64 args[20];
        for (int i = 0; i < KI_SERVICE_REGISTER_ARGS; i++)
          args[i] = KI_SERVICE_REGISTER_ARG(frame, i);
        if (stack > RTL_NUMBER_OF(args) - KI_SERVICE_REGISTER_ARGS)
          stack = RTL_NUMBER_OF(args) - KI_SERVICE_REGISTER_ARGS;
        BOOLEAN copied =
            !stack ||
            NT_SUCCESS(KiCopyFromUser(&args[KI_SERVICE_REGISTER_ARGS],
                                      (PVOID)KI_SERVICE_STACK_ARGS(frame),
                                      stack * sizeof(ULONG64)));
        if (!copied) {
          result = (ULONG)STATUS_ACCESS_VIOLATION;
        }
        else {
          if (EtwSyscallPmcActive()) {
            PVOID gen = resolve_genuine_syscall(table, index);
            routine = EtwTraceSystemCallEnter(gen, routine);
          }
          result = KiCallService(routine, args, stack);
        }
      }
    }
    finish_service(thread, frame, table, index, result, entry_pc);
}

BOOLEAN KiIsUserRange(const void *address, SIZE_T length)
{
    ULONG_PTR a = (ULONG_PTR)address;
    return a + length >= a && a + length <= MIME_USER_ADDRESS_LIMIT + 1;
}

NTSTATUS KiFaultResult(void)
{
    PKTHREAD thread = KiCurrentThread();
    if (!thread->FaultStatus)
        return STATUS_ACCESS_VIOLATION;
    NTSTATUS status = thread->FaultStatus;
    thread->FaultStatus = 0;
    /* the guard page and the end of the stack are what the probe raises, any other failure is an in page error. */
    return status == STATUS_GUARD_PAGE_VIOLATION || status == STATUS_STACK_OVERFLOW ? status : STATUS_IN_PAGE_ERROR;
}

/* copies from caller memory; kernel mode callers, the Zw* services, pass kernel buffers. */
NTSTATUS KiCopyFromUser(void *dst, const void *user_src, SIZE_T length)
{
    if (!length)
        return STATUS_SUCCESS;
    if (KiCurrentThread()->PreviousMode == KernelMode && !KiIsUserRange(user_src, length)) {
        memcpy(dst, user_src, length);
        return STATUS_SUCCESS;
    }
    if (!KiIsUserRange(user_src, length))
        return STATUS_ACCESS_VIOLATION;
    KJUMP_BUFFER jb;
    if (KI_TRY_USER(jb)) {
        memcpy(dst, user_src, length);
        KI_END_TRY_USER(jb);
        return STATUS_SUCCESS;
    }
    return KiFaultResult();
}

NTSTATUS KiCopyToUser(void *user_dst, const void *src, SIZE_T length)
{
    if (!length)
        return STATUS_SUCCESS;
    if (KiCurrentThread()->PreviousMode == KernelMode && !KiIsUserRange(user_dst, length)) {
        memcpy(user_dst, src, length);
        return STATUS_SUCCESS;
    }
    if (!KiIsUserRange(user_dst, length))
        return STATUS_ACCESS_VIOLATION;
    KJUMP_BUFFER jb;
    if (KI_TRY_USER(jb)) {
        memcpy(user_dst, src, length);
        KI_END_TRY_USER(jb);
        return STATUS_SUCCESS;
    }
    return KiFaultResult();
}

/* driver facing copies that always treat the pointer as user memory, with fault recovery. */
NTSTATUS NTAPI MimeCopyFromUser(void *dst, const void *user_src, SIZE_T length)
{
    KPROCESSOR_MODE old = KiCurrentThread()->PreviousMode;
    KiCurrentThread()->PreviousMode = UserMode;
    NTSTATUS status = KiCopyFromUser(dst, user_src, length);
    KiCurrentThread()->PreviousMode = old;
    return status;
}

NTSTATUS NTAPI MimeCopyToUser(void *user_dst, const void *src, SIZE_T length)
{
    KPROCESSOR_MODE old = KiCurrentThread()->PreviousMode;
    KiCurrentThread()->PreviousMode = UserMode;
    NTSTATUS status = KiCopyToUser(user_dst, src, length);
    KiCurrentThread()->PreviousMode = old;
    return status;
}

/* captures a caller supplied UNICODE_STRING into pool, honoring the previous mode. */
NTSTATUS KiCaptureUnicodeString(PUNICODE_STRING copy, PCUNICODE_STRING src)
{
    UNICODE_STRING s;
    copy->Buffer = nullptr;
    copy->Length = copy->MaximumLength = 0;
    if (!src)
        return STATUS_SUCCESS;
    if (KeGetPreviousMode() == UserMode) {
        if (!NT_SUCCESS(KiCopyFromUser(&s, src, sizeof(s))))
            return STATUS_ACCESS_VIOLATION;
    } else {
        s = *src;
    }
    return KiCaptureUnicodeStringValue(copy, s);
}

NTSTATUS KiCaptureUnicodeStringValue(PUNICODE_STRING copy, UNICODE_STRING s)
{
    copy->Buffer = nullptr;
    copy->Length = copy->MaximumLength = 0;
    if (s.Length & 1 || s.Length > 0xFFFC)
        return STATUS_OBJECT_NAME_INVALID;
    copy->Buffer = ExAllocatePool2(POOL_FLAG_PAGED, s.Length + sizeof(WCHAR), KI_TAG('C', 'a', 'p', 'S'));
    if (!copy->Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = STATUS_SUCCESS;
    if (KeGetPreviousMode() == UserMode)
        status = KiCopyFromUser(copy->Buffer, s.Buffer, s.Length);
    else
        memcpy(copy->Buffer, s.Buffer, s.Length);
    if (!NT_SUCCESS(status)) {
        ExFreePool(copy->Buffer);
        copy->Buffer = nullptr;
        return status;
    }
    copy->Buffer[s.Length / sizeof(WCHAR)] = 0;
    copy->Length = s.Length;
    copy->MaximumLength = (USHORT)(s.Length + sizeof(WCHAR));
    return STATUS_SUCCESS;
}

/*
 * the probe windows makes on a caller's return length before it looks at anything else: read and written back, with
 * no alignment asked of it.
 */
NTSTATUS KiProbeReturnLength(PULONG returned)
{
    if (!returned || KeGetPreviousMode() != UserMode)
        return STATUS_SUCCESS;
    ULONG value;
    if (!KiIsUserRange(returned, sizeof(ULONG)) || !NT_SUCCESS(KiCopyFromUser(&value, returned, sizeof(value))) ||
        !NT_SUCCESS(KiCopyToUser(returned, &value, sizeof(value))))
        return STATUS_ACCESS_VIOLATION;
    return STATUS_SUCCESS;
}

/* the probe of a query's buffer, which comes before the return length's: alignment first, then the range. */
NTSTATUS KiProbeQueryBuffer(PVOID info, ULONG length, ULONG alignment, BOOLEAN range)
{
    if (!length || KeGetPreviousMode() != UserMode)
        return STATUS_SUCCESS;
    if ((ULONG_PTR)info & (alignment - 1))
        return STATUS_DATATYPE_MISALIGNMENT;
    return !range || KiIsUserRange(info, length) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

void KiFreeCapturedString(PUNICODE_STRING s)
{
    if (s->Buffer)
        ExFreePool(s->Buffer);
    s->Buffer = nullptr;
}

