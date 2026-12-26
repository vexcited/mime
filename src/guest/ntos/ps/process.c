/* processes: object type, system process, client ids and termination. */
#include "../ntos.h"
#include "../se/se.h"
#include "classref.h"
#include <mime/ntrtlsec.h>

KI_ALMOSTRO POBJECT_TYPE PsProcessTypeObject;
KI_ALMOSTRO POBJECT_TYPE PsThreadTypeObject;
KI_ALMOSTRO PEPROCESS PsInitialSystemProcess;
PEPROCESS PsIdleProcess;
LIST_ENTRY PsActiveProcessHead;
static PLIST_ENTRY g_active_process_head = &PsActiveProcessHead;

PLIST_ENTRY PsActiveProcessList(void)
{
  return g_active_process_head;
}

void PsAdoptActiveProcessHead(PLIST_ENTRY head)
{
  if (!head)
    return;
  ULONG64 s = KiAcquireDispatcherLock();
  if (g_active_process_head != head) {
    PLIST_ENTRY old = g_active_process_head;
    if (IsListEmpty(old)) {
      InitializeListHead(head);
    }
    else {
      head->Flink = old->Flink;
      head->Blink = old->Blink;
      head->Flink->Blink = head;
      head->Blink->Flink = head;
      InitializeListHead(old);
    }
    g_active_process_head = head;
  }
  KiReleaseDispatcherLock(s);
}

typedef struct _PSP_WIN_CID_ENTRY {
  ULONG64 LowValue;
  ULONG64 HighValue;
} PSP_WIN_CID_ENTRY;

typedef struct _PSP_WIN_HANDLE_TABLE {
  ULONG NextHandleNeedingPool;
  LONG ExtraInfoPages;
  ULONG64 TableCode;
  PEPROCESS QuotaProcess;
  LIST_ENTRY HandleTableList;
  ULONG UniqueProcessId;
  ULONG Flags;
  ULONG64 HandleContentionEvent;
  ULONG64 HandleTableLock;
} PSP_WIN_HANDLE_TABLE;

#define CID_BATCH 256u
#define CID_LAST 0xFFFFu

static PVOID *g_cid_table;
static ULONG g_cid_capacity;
/* A freed id goes to the back of the line, as in PspCidTable. */
static USHORT *g_cid_next;
static ULONG g_cid_first, g_cid_last, g_cid_grown;
static PSP_WIN_HANDLE_TABLE *g_win_cid_table;
static ULONG64 *g_win_cid_l1;
static PSP_WIN_CID_ENTRY *g_win_cid_l0;
/* a real lock: a thread is looked up by its id without the kernel lock, see KiFastSystemService. */
static volatile LONG g_cid_lock;
static USHORT g_next_asid = 1;
static ULONG64 g_system_root;

/* Reserve the ID without assigning it to a kernel object. */
static UCHAR g_reserved_id;

static inline void win_cid_set(ULONG i, PVOID object)
{
  if (!g_win_cid_l0 || i >= g_cid_capacity)
    return;
  PSP_WIN_CID_ENTRY *e = &g_win_cid_l0[i];
  if (object && object != &g_reserved_id) {
    e->LowValue = (((ULONG64)(ULONG_PTR)object & ~0xFull) << 16) |
                  (0x1FFull << 1) | 1ull;
    e->HighValue = 0;
  }
  else {
    e->LowValue = 0;
    e->HighValue = 0;
  }
}

PVOID PsWinCidTable(void)
{
  return g_win_cid_table;
}

typedef struct _PSP_ENUM_ENTRY {
  ULONG64 LowValue;
  ULONG64 HighValue;
} PSP_ENUM_ENTRY;

typedef BOOLEAN(NTAPI *PSP_ENUM_ROUTINE)(PVOID table, PSP_ENUM_ENTRY *entry,
                                         HANDLE handle, PVOID context);

BOOLEAN PsEnumWinCidTable(PVOID routine_ptr, PVOID context, PHANDLE found)
{
  if (!g_win_cid_table || !routine_ptr)
    return FALSE;
  PSP_ENUM_ROUTINE routine = (PSP_ENUM_ROUTINE)routine_ptr;
  for (ULONG i = 1; i < g_cid_capacity; i++) {
    PVOID object = nullptr;
    ULONG64 state = KiAcquireRawLock(&g_cid_lock);
    PVOID candidate = g_cid_table ? g_cid_table[i] : nullptr;
    if (candidate && candidate != &g_reserved_id) {
      OBJECT_HEADER *h = OBJECT_TO_HEADER(candidate);
      LONG_PTR count = __atomic_load_n(&h->PointerCount, __ATOMIC_RELAXED);
      while (count > 0 &&
             !__atomic_compare_exchange_n(&h->PointerCount, &count, count + 1,
                                          FALSE, __ATOMIC_ACQ_REL,
                                          __ATOMIC_RELAXED))
        ;
      if (count > 0)
        object = candidate;
    }
    KiReleaseRawLock(&g_cid_lock, state);
    if (object) {
      POBJECT_TYPE t = OBJECT_TO_HEADER(object)->Type;
      BOOLEAN alive = TRUE;
      if (t == PsThreadTypeObject) {
        PETHREAD th = (PETHREAD)object;
        if (th->Tcb.State == Terminated || th->Tcb.Terminating ||
            !th->Tcb.StackAllocation)
          alive = FALSE;
      }
      else if (t == PsProcessTypeObject) {
        PEPROCESS pr = (PEPROCESS)object;
        if (pr->Exited || pr->Terminating)
          alive = FALSE;
      }
      if (!alive) {
        ObDereferenceObject(object);
        continue;
      }
    }
    else {
      continue;
    }
    PSP_ENUM_ENTRY entry;
    entry.LowValue = (((ULONG64)(ULONG_PTR)object & ~0xFull) << 16) |
                     (0x1FFull << 1) | 1ull;
    entry.HighValue = 0;
    HANDLE cid = (HANDLE)(ULONG_PTR)(i * 4u);
    BOOLEAN unlocked = KiForeignUnlock((PVOID)routine);
    BOOLEAN stop =
        KiInvokeCallback4((PVOID)routine, FALSE, (ULONG_PTR)g_win_cid_table,
                          (ULONG_PTR)&entry, (ULONG_PTR)cid,
                          (ULONG_PTR)context) != 0;
    KiForeignRelock(unlocked);
    ObDereferenceObject(object);
    if (stop) {
      if (found)
        *found = cid;
      return TRUE;
    }
  }
  return FALSE;
}

static void cid_push(ULONG i)
{
  if (g_cid_next[i])
    return;

  g_cid_next[i] = CID_LAST;
  if (g_cid_first)
    g_cid_next[g_cid_last] = (USHORT)i;
  else
    g_cid_first = i;
  g_cid_last = i;
}

static ULONG cid_pop(void)
{
  if (!g_cid_first && g_cid_grown < g_cid_capacity) {
    ULONG end = g_cid_grown + CID_BATCH;
    for (ULONG i = g_cid_grown ? g_cid_grown : 2; i < end; i++)
      cid_push(i);
    g_cid_grown = end;
  }

  ULONG i = g_cid_first;
  if (i) {
    g_cid_first = g_cid_next[i] == CID_LAST ? 0 : g_cid_next[i];
    g_cid_next[i] = 0;
  }
  return i;
}

NTSTATUS PspAllocateId(PVOID object, PHANDLE id)
{
    ULONG64 state = KiAcquireRawLock(&g_cid_lock);
    ULONG i;
    while ((i = cid_pop())) {
        /* A reserved id may still be in line. */
        if (!g_cid_table[i]) {
            g_cid_table[i] = object;
            win_cid_set(i, object);
            KiReleaseRawLock(&g_cid_lock, state);
            *id = (HANDLE)(ULONG_PTR)(i * 4);
            return STATUS_SUCCESS;
        }
    }
    KiReleaseRawLock(&g_cid_lock, state);
    return STATUS_INSUFFICIENT_RESOURCES;
}

void PspReserveId(HANDLE id)
{
    ULONG i = (ULONG)((ULONG_PTR)id / 4);
    ULONG64 state = KiAcquireRawLock(&g_cid_lock);
    if (i > 1 && i < g_cid_capacity && !g_cid_table[i])
        g_cid_table[i] = &g_reserved_id;
    KiReleaseRawLock(&g_cid_lock, state);
}

void PspClearWinCid(HANDLE id)
{
  ULONG i = (ULONG)((ULONG_PTR)id / 4);
  ULONG64 state = KiAcquireRawLock(&g_cid_lock);
  win_cid_set(i, nullptr);
  KiReleaseRawLock(&g_cid_lock, state);
}

void PspFreeId(HANDLE id)
{
    ULONG i = (ULONG)((ULONG_PTR)id / 4);
    ULONG64 state = KiAcquireRawLock(&g_cid_lock);
    if (i < g_cid_capacity) {
        g_cid_table[i] = nullptr;
        win_cid_set(i, nullptr);
        if (i > 1)
            cid_push(i);
    }
    KiReleaseRawLock(&g_cid_lock, state);
}

/* like the handle tables of windows, the two low bits of an id are ignored. */
static PVOID lookup_cid(HANDLE id, POBJECT_TYPE type)
{
    ULONG_PTR i = (ULONG_PTR)id / 4;
    PVOID object = nullptr;
    ULONG64 state = KiAcquireRawLock(&g_cid_lock);
    if (i < g_cid_capacity && g_cid_table[i] && g_cid_table[i] != &g_reserved_id &&
        OBJECT_TO_HEADER(g_cid_table[i])->Type == type) {
        /* an object on its way out is still listed until its end frees the id, and is no longer to be referenced. */
        OBJECT_HEADER *h = OBJECT_TO_HEADER(g_cid_table[i]);
        LONG_PTR count = __atomic_load_n(&h->PointerCount, __ATOMIC_RELAXED);
        while (count > 0 &&
               !__atomic_compare_exchange_n(&h->PointerCount, &count, count + 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            ;
        if (count > 0)
            object = g_cid_table[i];
    }
    KiReleaseRawLock(&g_cid_lock, state);
    return object;
}

PEPROCESS PspLookupProcess(HANDLE pid)
{
    return lookup_cid(pid, PsProcessTypeObject);
}

PETHREAD PspLookupThread(HANDLE tid)
{
    return lookup_cid(tid, PsThreadTypeObject);
}

NTSTATUS NTAPI PsLookupProcessByProcessId(HANDLE id, PEPROCESS *process)
{
    *process = PspLookupProcess(id);
    return *process ? STATUS_SUCCESS : STATUS_INVALID_CID;
}

NTSTATUS NTAPI PsLookupThreadByThreadId(HANDLE id, PETHREAD *thread)
{
    *thread = PspLookupThread(id);
    return *thread ? STATUS_SUCCESS : STATUS_INVALID_CID;
}

/* user mode callers need the asked rights in the handle. the caller's pseudo handles have them all. */
NTSTATUS PsReferenceProcessHandle(HANDLE handle, ACCESS_MASK access, PEPROCESS *process)
{
    ACCESS_MASK granted = 0;
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    NTSTATUS status = ObReferenceHandle(handle, PsProcessTypeObject, mode, (PVOID *)process, &granted);
    if (NT_SUCCESS(status) && mode == UserMode && (granted & access) != access) {
        ObDereferenceObject(*process);
        *process = nullptr;
        status = STATUS_ACCESS_DENIED;
    }
    return status;
}

NTSTATUS PsReferenceThreadHandle(HANDLE handle, ACCESS_MASK access, PETHREAD *thread)
{
    ACCESS_MASK granted = 0;
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    NTSTATUS status = ObReferenceHandle(handle, PsThreadTypeObject, mode, (PVOID *)thread, &granted);
    if (NT_SUCCESS(status) && mode == UserMode && (granted & access) != access) {
        ObDereferenceObject(*thread);
        *thread = nullptr;
        status = STATUS_ACCESS_DENIED;
    }
    return status;
}

PEPROCESS NTAPI PsGetCurrentProcess(void)
{
    return PsCurrentProcess();
}

PETHREAD NTAPI PsGetCurrentThread(void)
{
    return PsCurrentThread();
}

HANDLE NTAPI PsGetCurrentProcessId(void)
{
    return PsCurrentProcess()->UniqueProcessId;
}

HANDLE NTAPI PsGetCurrentThreadId(void)
{
    return PsCurrentThread()->Cid.UniqueThread;
}

HANDLE NTAPI PsGetProcessId(PEPROCESS process)
{
    return process->UniqueProcessId;
}

PVOID NTAPI PsGetProcessWin32Process(PEPROCESS process)
{
    return process->Win32Process;
}

NTSTATUS NTAPI PsSetProcessWin32Process(PEPROCESS process, PVOID win32, PVOID old_win32)
{
    process->Win32Process = win32;
    return STATUS_SUCCESS;
}

PVOID NTAPI PsGetProcessPeb(PEPROCESS process)
{
    return process->Peb;
}

NTSTATUS NTAPI PsGetProcessExitStatus(PEPROCESS process)
{
    return process->ExitStatusReady ? process->ExitStatus : STATUS_PENDING;
}

void NTAPI MmSetProcessCallbackTable(PEPROCESS process, PVOID table)
{
    process->KernelCallbackTable = table;
}

/* the base priority of the threads of each priority class. */
static const SCHAR g_class_base[] = {8, 4, 8, 13, 24, 6, 10};

/* a process that never got a thread ends with its last handle. */
static void process_close(PEPROCESS closer, PVOID object, ULONG handles)
{
  (void)closer;
  PEPROCESS process = object;
  if (handles == 1 && !process->ThreadCount)
    PspNotifyProcess(process, FALSE);
}

static void process_delete(PVOID object)
{
    PEPROCESS process = object;
    /* A process that never started a thread skips PspProcessExit. */
    if (process->HandleTable.Entries)
        ObKillProcessHandles(process);
    if (process->UniqueProcessId) {
        PspFreeId(process->UniqueProcessId);
        process->UniqueProcessId = nullptr;
    }
    MimeSessionUserProgramGone(process);
    DbgkProcessDelete(process);
    MmFreeAddressSpaceRoot(&process->AddressSpace);
    if (process->SeAuditProcessCreationInfo) {
        ExFreePool(process->SeAuditProcessCreationInfo);
        process->SeAuditProcessCreationInfo = nullptr;
    }
    if (process->MmLockedRanges)
        ExFreePool(process->MmLockedRanges);
    PSECTION image = __atomic_exchange_n(&process->ImageSection, nullptr, __ATOMIC_ACQ_REL);
    if (image)
        ObDereferenceObject(image);
    SepFreeProcessToken(process);
    ULONG64 s = KiAcquireDispatcherLock();
    if (process->ActiveProcessLinks.Flink)
        RemoveEntryList(&process->ActiveProcessLinks);
    KiReleaseDispatcherLock(s);
}

NTSTATUS PspCreateProcessObject(PEPROCESS parent, PEPROCESS *out)
{
    PEPROCESS process;
    NTSTATUS status = ObCreateObject(PsProcessTypeObject, nullptr, KernelMode, sizeof(EPROCESS), (PVOID *)&process);
    if (!NT_SUCCESS(status))
        return status;
    memset(process, 0, sizeof(*process));
    process->Pcb.Header.Type = ProcessObject;
    process->Pcb.Header.Size = 0x1c8 / 4;
    InitializeListHead(&process->Pcb.Header.WaitListHead);
    InitializeListHead(&process->Pcb.ThreadListHead);
    InitializeListHead(&process->ThreadListHead);
    process->Pcb.BasePriority = 8;
    process->PriorityClass = PROCESS_PRIORITY_CLASS_NORMAL;
    process->ShutdownLevel = MX_SHUTDOWN_LEVEL_DEFAULT;
    KeInitializeEvent(&process->ExitEvent, NotificationEvent, FALSE);

    status = ObInitializeHandleTable(&process->HandleTable);
    process->HandleTable.QuotaProcess = process;
    process->ObjectTable = &process->HandleTable;
    if (NT_SUCCESS(status)) {
        process->AddressSpace.Asid = g_next_asid++;
        if (g_next_asid == 0)
            g_next_asid = 1;
        status = MmCreateAddressSpace(&process->AddressSpace);
        if (NT_SUCCESS(status))
            process->AddressSpace.CreationLock = &process->AddressCreationLock;
    }
    if (NT_SUCCESS(status))
        status = PspAllocateId(process, &process->UniqueProcessId);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(process);
        return status;
    }
    process->HandleTable.UniqueProcessId =
      (ULONG)(ULONG_PTR)process->UniqueProcessId;
    /* a child inherits its parent's affinity, and its priority class when that is idle or below normal. */
    if (parent) {
        process->Pcb.Affinity = parent->Pcb.Affinity;
        if (parent->PriorityClass == PROCESS_PRIORITY_CLASS_IDLE ||
            parent->PriorityClass == PROCESS_PRIORITY_CLASS_BELOW_NORMAL) {
            process->PriorityClass = parent->PriorityClass;
            process->Pcb.BasePriority = g_class_base[process->PriorityClass];
        }
    }
    process->Pcb.Asid = process->AddressSpace.Asid;
    process->Pcb.PageDirectory = process->AddressSpace.Root;
    process->Pcb.DirectoryTableBase = MiDirectoryTableBase(&process->AddressSpace);
    process->InheritedFromUniqueProcessId = parent ? parent->UniqueProcessId : 0;
    static volatile LONG64 made;
    process->SequenceNumber = (ULONG64)__atomic_add_fetch(&made, 1, __ATOMIC_RELAXED);
    process->CreateTime = KiQueryTickSystemTime();
    ULONG64 s = KiAcquireDispatcherLock();
    InsertTailList(PsActiveProcessList(), &process->ActiveProcessLinks);
    KiReleaseDispatcherLock(s);
    *out = process;
    return STATUS_SUCCESS;
}

/* runs on the last exiting thread of the process. */
void PspProcessExit(PEPROCESS process)
{
    if (!NT_SUCCESS(process->ExitStatus))
      KiLogPrintf("process %u %s exited with status %08x",
                  (ULONG)(ULONG_PTR)process->UniqueProcessId,
                  process->ImageFileName, process->ExitStatus);
    process->ExitStatusReady = TRUE;
    PspJobProcessExit(process);
    ExReleaseTimerResolution(process);
    PsWin32ProcessCallout(process, FALSE);
    PspNotifyProcess(process, FALSE);
    if (process->UniqueProcessId)
        PspClearWinCid(process->UniqueProcessId);
    extern void FASTCALL ExWaitForRundownProtectionRelease(PVOID ref);
    ExWaitForRundownProtectionRelease(&process->RundownProtect);
    ObKillProcessHandles(process);
    /* leave the address space before tearing it down. */
    KiCurrentThread()->ApcStateProcess = &PsInitialSystemProcess->Pcb;
    KiSwitchAddressSpace(&PsInitialSystemProcess->Pcb);
    MmDeleteAddressSpace(&process->AddressSpace);
    /* the program's file is no longer mapped once it has exited, even while handles keep the process. */
    PSECTION image = __atomic_exchange_n(&process->ImageSection, nullptr, __ATOMIC_ACQ_REL);
    if (image)
        ObDereferenceObject(image);
    process->Exited = TRUE;
    process->ExitTime = KiQueryTickSystemTime();
    ConsoleProcessExit(process);
    MimeSessionProcessExited(process);
    ULONG64 s = KiAcquireDispatcherLock();
    process->Pcb.Header.SignalState = 1;
    KiSignalWaiters(&process->Pcb.Header, 0);
    KiReleaseDispatcherLock(s);
    KeSetEvent(&process->ExitEvent, 0, FALSE);
}

NTSTATUS PspTerminateProcess(PEPROCESS process, NTSTATUS status)
{
    ULONG64 s = KiAcquireDispatcherLock();
    if (!process->Terminating) {
        process->Terminating = TRUE;
        process->ExitStatus = status;
    }
    for (PLIST_ENTRY e = process->ThreadListHead.Flink; e != &process->ThreadListHead; e = e->Flink) {
        PETHREAD t = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
        if (t->HasTerminated)
            continue;
        if (!t->Tcb.Terminating) {
            t->Tcb.Terminating = TRUE;
            t->ExitStatus = status;
        }
        if (t->Tcb.State == Waiting)
            KiUnwaitThread(&t->Tcb, STATUS_KERNEL_APC);
        else if (t->Tcb.State == Initialized)
            KiReadyThread(&t->Tcb);
        else
            KiInterruptThread(&t->Tcb);
    }
    BOOLEAN threads = process->ThreadCount != 0;
    KiReleaseDispatcherLock(s);
    /* no last thread will tell of the exit. */
    if (!threads)
      PspNotifyProcess(process, FALSE);
    return STATUS_SUCCESS;
}

/* ends every thread of the process but the caller's, which ExitProcess does before the libraries are told. */
static void PspTerminateOtherThreads(PEPROCESS process, NTSTATUS status)
{
    PETHREAD self = PsGetCurrentThread();
    ULONG64 s = KiAcquireDispatcherLock();
    if (!process->Terminating) {
        process->Terminating = TRUE;
        process->ExitStatus = status;
    }
    for (PLIST_ENTRY e = process->ThreadListHead.Flink; e != &process->ThreadListHead; e = e->Flink) {
        PETHREAD t = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
        if (t->HasTerminated)
            continue;
        if (t == self)
            continue;
        if (!t->Tcb.Terminating) {
            t->Tcb.Terminating = TRUE;
            t->ExitStatus = status;
        }
        if (t->Tcb.State == Waiting)
            KiUnwaitThread(&t->Tcb, STATUS_KERNEL_APC);
        else if (t->Tcb.State == Initialized)
            KiReadyThread(&t->Tcb);
        else
            KiInterruptThread(&t->Tcb);
    }
    KiReleaseDispatcherLock(s);
}

NTSTATUS NTAPI NtTerminateProcess(HANDLE handle, NTSTATUS exit_status)
{
    PEPROCESS process;
    /* no handle means the threads of the calling process other than the caller. */
    if (!handle) {
        PEPROCESS current = PsCurrentProcess();
        if (current->SystemProcess)
            return STATUS_ACCESS_DENIED;
        PspTerminateOtherThreads(current, exit_status);
        return STATUS_SUCCESS;
    }
    NTSTATUS status = PsReferenceProcessHandle(handle, PROCESS_TERMINATE, &process);
    if (!NT_SUCCESS(status))
        return status;
    if (process->SystemProcess) {
        ObDereferenceObject(process);
        return STATUS_ACCESS_DENIED;
    }
    BOOLEAN self = process == PsCurrentProcess();
    PspTerminateProcess(process, exit_status);
    ObDereferenceObject(process);
    if (self)
        PspExitThread(exit_status);
    return STATUS_SUCCESS;
}

typedef struct PSP_NAME {
  PWCHAR Text;
  ULONG Chars, Capacity;
} PSP_NAME;

static void append_name(PSP_NAME *name, const WCHAR *text, ULONG chars)
{
  ULONG room = name->Capacity - name->Chars;
  if (chars > room)
    chars = room;
  if (chars)
    memcpy(name->Text + name->Chars, text, chars * sizeof(WCHAR));
  name->Chars += chars;
}

static BOOLEAN name_starts(const WCHAR *path, ULONG chars, PCWSTR prefix)
{
  SIZE_T n = wcslen(prefix);
  return chars >= n && !_wcsnicmp(path, prefix, n);
}

/*
 * the image as SeLocateProcessImageName gives it, \Device\HarddiskVolumeN then
 * the path. returns its bytes, with no nul.
 */
ULONG PsGetDeviceImagePath(PEPROCESS process, PWCHAR out, ULONG capacity)
{
  PSP_NAME name = {.Text = out, .Capacity = capacity / sizeof(WCHAR)};
  PCUNICODE_STRING kept = process->SeAuditProcessCreationInfo;
  if (kept && kept->Length) {
    append_name(&name, kept->Buffer, kept->Length / sizeof(WCHAR));
    return name.Chars * sizeof(WCHAR);
  }

  const WCHAR *path = process->ImagePath.Buffer;
  ULONG n = path ? process->ImagePath.Length / sizeof(WCHAR) : 0;
  if (!n)
    return 0;
  if (name_starts(path, n, L"\\??\\"))
    path += 4, n -= 4;

  BOOLEAN root = name_starts(path, n, L"\\SystemRoot\\");
  if (root || (n >= 2 && path[1] == L':')) {
    WCHAR letter = root ? L'C' : path[0] & ~0x20;
    ULONG host = MIME_FS_VOLUME_HOST;
    if (letter == L'C')
      host = MIME_FS_VOLUME_SYSTEM;
    else if (letter >= MIME_FS_DRIVE_FIRST && letter <= MIME_FS_DRIVE_LAST)
      host = MIME_FS_VOLUME_DRIVE + letter - L'A';

    WCHAR volume[40];
    ULONG chars = MimeFsVolumeDeviceName(host, volume, RTL_NUMBER_OF(volume));
    append_name(&name, volume, chars);
    if (root)
      append_name(&name, L"\\Windows", 8);
    ULONG skip = root ? 11 : 2;
    path += skip, n -= skip;
  }
  else if (process->ImageSection && path[0] == L'\\' &&
           !name_starts(path, n, L"\\\\") &&
           !name_starts(path, n, L"\\Device\\")) {
    /* the name of a file object leaves out its volume. */
    PCUNICODE_STRING device = &process->ImageSection->DeviceName;
    append_name(&name, device->Buffer, device->Length / sizeof(WCHAR));
  }
  append_name(&name, path, n);
  return name.Chars * sizeof(WCHAR);
}

/* one pool block the caller frees, the string first and its text after. */
NTSTATUS NTAPI SeLocateProcessImageName(PEPROCESS process,
                                        PUNICODE_STRING *name)
{
  WCHAR path[MIME_IMAGE_NAME_CHARS + 64];
  ULONG bytes = PsGetDeviceImagePath(process, path, sizeof(path));
  if (!bytes)
    return STATUS_NOT_FOUND;

  PUNICODE_STRING s =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*s) + bytes + sizeof(WCHAR),
                    KI_TAG('P', 's', 'I', 'n'));
  if (!s)
    return STATUS_NO_MEMORY;
  s->Buffer = (PWCHAR)(s + 1);
  memcpy(s->Buffer, path, bytes);
  s->Buffer[bytes / sizeof(WCHAR)] = 0;
  s->Length = (USHORT)bytes;
  s->MaximumLength = (USHORT)(bytes + sizeof(WCHAR));
  *name = s;
  return STATUS_SUCCESS;
}

/* the file object of a process's image, referenced. */
NTSTATUS NTAPI PsReferenceProcessFilePointer(PEPROCESS process, PFILE_OBJECT *file)
{
    PSECTION image = process->ImageSection;
    if (!image || !image->File)
        return STATUS_UNSUCCESSFUL;
    ObReferenceObject(image->File);
    *file = image->File;
    return STATUS_SUCCESS;
}

/*
 * the right each class needs, as NtQueryInformationProcess asks ObReferenceObjectByHandle for it: most need only the
 * limited query right, a few the full one, some also memory or handle rights.
 */
static ACCESS_MASK query_rights(PROCESSINFOCLASS klass)
{
  switch ((ULONG)klass) {
    case 7:
    case 14:
    case 19:
    case 23:
    case 30:
    case 31:
    case 32:
    case 34:
    case 44:
    case 49:
    case 51:
    case 54:
    case 55:
    case 59:
    case 72:
    case 73:
      return PROCESS_QUERY_INFORMATION;
    case 10:
      return PROCESS_QUERY_INFORMATION | PROCESS_VM_READ;
    case 28:
    case 58:
      return PROCESS_QUERY_INFORMATION | PROCESS_DUP_HANDLE;
    case 84:
      return PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_VM_OPERATION;
    default:
      return PROCESS_QUERY_LIMITED_INFORMATION;
  }
}

/* full query or set rights imply the limited ones. */
static ACCESS_MASK imply_process_access(ACCESS_MASK granted)
{
    if ((granted & PROCESS_QUERY_INFORMATION) || (granted & (PROCESS_VM_OPERATION | PROCESS_VM_WRITE)) ==
                                                     (PROCESS_VM_OPERATION | PROCESS_VM_WRITE))
        granted |= PROCESS_QUERY_LIMITED_INFORMATION;
    if (granted & PROCESS_SET_INFORMATION)
        granted |= PROCESS_SET_LIMITED_INFORMATION;
    return granted;
}

/* the same for a thread, and suspend implies resume. */
static ACCESS_MASK imply_thread_access(ACCESS_MASK granted)
{
    if (granted & THREAD_QUERY_INFORMATION)
        granted |= THREAD_QUERY_LIMITED_INFORMATION;
    if (granted & THREAD_SET_INFORMATION)
        granted |= THREAD_SET_LIMITED_INFORMATION;
    if (granted & THREAD_SUSPEND_RESUME)
        granted |= THREAD_RESUME;
    return granted;
}

/* ProcessHandleTable: an array of 32-bit handle values. */
static NTSTATUS query_handle_table(PEPROCESS process, PVOID info, ULONG length, ULONG *size)
{
    PHANDLE_TABLE table = &process->HandleTable;
    ULONG64 state = ObLockHandleTable(table);
    ULONG capacity = table->Capacity;
    ObUnlockHandleTable(table, state);
    PULONG values = ExAllocatePool2(POOL_FLAG_PAGED, (SIZE_T)(capacity ? capacity : 1) * sizeof(ULONG), KI_TAG('P', 's', 'H', 'T'));
    if (!values)
        return STATUS_INSUFFICIENT_RESOURCES;
    ULONG count = 0;
    state = ObLockHandleTable(table);
    for (ULONG i = 0; i < table->Capacity && i < capacity; i++)
        if (table->Entries[i].Object)
            values[count++] = (i + 1) * 4;
    ObUnlockHandleTable(table, state);
    /* the handles that fit are given, and a room for none is refused. */
    *size = count * sizeof(ULONG) < (length & ~3u) ? count * sizeof(ULONG) : (length & ~3u);
    NTSTATUS status = length < sizeof(ULONG) ? STATUS_INFO_LENGTH_MISMATCH : KiCopyToUser(info, values, *size);
    ExFreePool(values);
    return status;
}

/* the sum of the times of its threads. */
static void process_times(PEPROCESS process, ULONG64 *times)
{
    ULONG64 s = KiAcquireDispatcherLock();
    ULONG64 kernel = process->GoneKernelTime, user = process->GoneUserTime;
    for (PLIST_ENTRY e = process->ThreadListHead.Flink; e != &process->ThreadListHead; e = e->Flink) {
        PETHREAD t = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
        /* windows charges whole clock ticks to each thread. */
        kernel += t->Tcb.KernelTime - t->Tcb.KernelTime % KI_CLOCK_TICK_HNS;
        user += t->Tcb.UserTime - t->Tcb.UserTime % KI_CLOCK_TICK_HNS;
    }
    KiReleaseDispatcherLock(s);
    times[0] = process->CreateTime;
    times[1] = process->Exited ? process->ExitTime : 0;
    times[2] = kernel;
    times[3] = user;
}

#define ProcessDeviceMap 23
#ifndef FILE_DEVICE_CD_ROM
#define FILE_DEVICE_CD_ROM 0x00000002
#endif
#ifndef FILE_REMOVABLE_MEDIA
#define FILE_REMOVABLE_MEDIA 0x00000001
#endif

/*
 * like ObQueryDeviceMapInformation: a bit for each drive letter the dos device directory has, and its type, a
 * DOSDEVICE_DRIVE value, from the device the link leads to.
 */
static void query_device_map(PULONG drives, PUCHAR types)
{
    *drives = 0;
    memset(types, 0, 32);
    for (ULONG i = 0; i < 26; i++) {
        WCHAR path[] = L"\\GLOBAL??\\X:";
        path[10] = (WCHAR)(L'A' + i);
        UNICODE_STRING name;
        RtlInitUnicodeString(&name, path);
        PVOID link;
        if (!NT_SUCCESS(ObLookupObjectName(&name, nullptr, OBJ_OPENLINK | OBJ_CASE_INSENSITIVE, ObSymbolicLinkType,
                                           KernelMode, nullptr, &link)))
            continue;
        ObDereferenceObject(link);
        PDEVICE_OBJECT device;
        if (!NT_SUCCESS(ObLookupObjectName(&name, nullptr, OBJ_CASE_INSENSITIVE, IoDeviceObjectType, KernelMode, nullptr,
                                           (PVOID *)&device)))
            continue;
        *drives |= 1u << i;
        types[i] = 3; /* DOSDEVICE_DRIVE_FIXED */
        if (device->DeviceType == FILE_DEVICE_CD_ROM)
            types[i] = 5;
        else if (device->Characteristics & FILE_REMOTE_DEVICE)
            types[i] = 4;
        else if (device->Characteristics & FILE_REMOVABLE_MEDIA)
            types[i] = 2;
        ObDereferenceObject(device);
    }
}

/* reads the process parameters' bytes at an offset in the process, the 64-bit block even for wow64. */
static NTSTATUS read_parameters(PEPROCESS process, ULONG offset, PVOID out, ULONG size)
{
    if (!process->Peb)
        return STATUS_PROCESS_IS_TERMINATING;
    KAPC_STATE saved;
    KeStackAttachProcess(&process->Pcb, &saved);
    ULONG_PTR parameters = 0;
    NTSTATUS status = KiCopyFromUser(&parameters, (PUCHAR)process->Peb + 0x20, sizeof(parameters));
    if (NT_SUCCESS(status))
        status = parameters ? KiCopyFromUser(out, (PUCHAR)parameters + offset, size) : STATUS_UNSUCCESSFUL;
    KeUnstackDetachProcess(&saved);
    return status;
}

/* a string of the process parameters, at most capacity bytes, read from the process. */
static NTSTATUS read_parameter_string(PEPROCESS process, ULONG offset, PWCHAR out, ULONG capacity, PULONG bytes)
{
    UNICODE_STRING s;
    NTSTATUS status = read_parameters(process, offset, &s, sizeof(s));
    if (!NT_SUCCESS(status))
        return status;
    *bytes = s.Length;
    if (s.Length > capacity)
        return STATUS_BUFFER_OVERFLOW;
    KAPC_STATE saved;
    KeStackAttachProcess(&process->Pcb, &saved);
    status = s.Length ? KiCopyFromUser(out, s.Buffer, s.Length) : STATUS_SUCCESS;
    KeUnstackDetachProcess(&saved);
    return status;
}

/*
 * the command line of the process as a UNICODE_STRING and its whole buffer after it, the size that takes told first.
 * a command line that is empty or malformed is not found.
 */
NTSTATUS NTAPI PsQueryProcessCommandLine(PEPROCESS process, PUNICODE_STRING out, ULONG length, KPROCESSOR_MODE mode,
                                         PULONG needed)
{
    UNICODE_STRING s;
    NTSTATUS status = read_parameters(process, 0x70, &s, sizeof(s));
    if (!NT_SUCCESS(status))
        return status == STATUS_UNSUCCESSFUL ? STATUS_NOT_FOUND : status;
    if (!s.Length || s.Length > s.MaximumLength || (s.Length & 1) || (s.MaximumLength & 1) || !s.Buffer)
        return STATUS_NOT_FOUND;
    ULONG size = s.MaximumLength + 16;
    if (needed)
        *needed = size;
    if (length < size)
        return STATUS_INFO_LENGTH_MISMATCH;
    PWCHAR text = ExAllocatePool2(POOL_FLAG_NON_PAGED, s.MaximumLength, KI_TAG('P', 's', 'P', 'a'));
    if (!text)
        return STATUS_INSUFFICIENT_RESOURCES;
    KAPC_STATE saved;
    KeStackAttachProcess(&process->Pcb, &saved);
    status = KiCopyFromUser(text, s.Buffer, s.MaximumLength);
    KeUnstackDetachProcess(&saved);
    if (NT_SUCCESS(status)) {
        UNICODE_STRING head = {s.Length, s.MaximumLength, (PWSTR)((PUCHAR)out + 16)};
        if (mode == UserMode) {
            status = KiCopyToUser(out, &head, sizeof(head));
            if (NT_SUCCESS(status))
                status = KiCopyToUser(head.Buffer, text, s.MaximumLength);
        } else {
            *out = head;
            memcpy(head.Buffer, text, s.MaximumLength);
        }
    }
    ExFreePool(text);
    return status;
}

/*
 * ProcessCommandLineInformation, ProcessWindowInformation, ProcessUptimeInformation and
 * ProcessSecurityDomainInformation, as windows answers them; FALSE for any other class.
 */
static BOOLEAN query_more(PEPROCESS process, ULONG klass, PVOID info, ULONG length, PULONG returned, NTSTATUS *result)
{
    enum { TEXT_BYTES = 0x8000 };
    if (klass != 50 && klass != 60 && klass != 88 && klass != 92 && klass != 94)
        return FALSE;
    PWCHAR text = nullptr;
    if (klass == 50) {
        text = ExAllocatePool2(POOL_FLAG_NON_PAGED, TEXT_BYTES + sizeof(WCHAR), KI_TAG('P', 's', 'P', 'a'));
        if (!text) {
            *result = STATUS_INSUFFICIENT_RESOURCES;
            return TRUE;
        }
    }
    ULONG size = 0;
    NTSTATUS status;
    switch (klass) {
    case 60:
      status = PsQueryProcessCommandLine(process, info, length,
                                         KeGetPreviousMode(), &size);
      break;
    case 50: { /* the window flags, the title's length and the title, which only user mode may ask for. */
        if (KeGetPreviousMode() != UserMode) {
            status = STATUS_UNSUCCESSFUL;
            break;
        }
        ULONG flags = 0;
        status = read_parameters(process, 0xA4, &flags, sizeof(flags));
        ULONG bytes = 0;
        if (NT_SUCCESS(status))
            status = read_parameter_string(process, 0xB0, text, TEXT_BYTES, &bytes);
        size = 6 + bytes;
        if (NT_SUCCESS(status) && length < size)
            status = STATUS_INFO_LENGTH_MISMATCH;
        if (NT_SUCCESS(status)) {
            UCHAR head[6];
            *(PULONG)head = flags;
            *(PUSHORT)(head + 4) = (USHORT)bytes;
            status = KiCopyToUser(info, head, sizeof(head));
            if (NT_SUCCESS(status) && bytes)
                status = KiCopyToUser((PUCHAR)info + 6, text, bytes);
        }
        break;
    }
    case 88: { /* PROCESS_UPTIME_INFORMATION, cut to the buffer. */
        ULONG64 u[7] = {};
        LARGE_INTEGER system_time;
        KeQuerySystemTime(&system_time);
        ULONG64 now = KeQueryInterruptTime(), system = (ULONG64)system_time.QuadPart;
        u[0] = now;
        u[1] = now;
        u[2] = process->Exited ? now - (system - process->ExitTime) : 0;
        u[3] = (process->Exited ? process->ExitTime : system) - process->CreateTime;
        u[4] = u[3];
        u[5] = 0;
        u[6] = process->Exited ? 0x200 : 0; /* Terminated */
        size = length < sizeof(u) ? length : sizeof(u);
        status = KiCopyToUser(info, u, size);
        break;
    }
    case 92: {
      if (length != sizeof(ULONG64)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      ULONG64 seq = process->SequenceNumber;
      size = sizeof(seq);
      status = KiCopyToUser(info, &seq, size);
      break;
    }
    case 94: {
      if (length != sizeof(ULONG64)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      if (!process->Token) {
        status = STATUS_NO_TOKEN;
        break;
      }
      ULONG64 domain =
          process->SecurityDomain
              ? process->SecurityDomain
              : (0x100000000ull |
                 (ULONG64)(ULONG_PTR)process->UniqueProcessId);
      size = sizeof(domain);
      status = KiCopyToUser(info, &domain, size);
      break;
    }
    }
    if (text)
        ExFreePool(text);
    if (returned && (NT_SUCCESS(status) || status == STATUS_INFO_LENGTH_MISMATCH))
        KiCopyToUser(returned, &size, sizeof(size));
    *result = status;
    return TRUE;
}

static UCHAR get_execute_options(PEPROCESS process)
{
  if (!PspIsWow64Process(process) ||
      process->Machine != IMAGE_FILE_MACHINE_I386)
    return 0xD;
  if (process->ExecuteOptionsSet)
    return process->ExecuteOptions;
  USHORT dc = process->ImageSection
                  ? process->ImageSection->Image.DllCharacteristics
                  : 0;
  return (dc & IMAGE_DLLCHARACTERISTICS_NX_COMPAT) ? 0x39 : 0x32;
}

static NTSTATUS set_execute_options(PEPROCESS process, ULONG opts)
{
  if ((opts & ~0x7Fu) || !PspIsWow64Process(process) ||
      process->Machine != IMAGE_FILE_MACHINE_I386)
    return STATUS_INVALID_PARAMETER;
  UCHAR cur = get_execute_options(process);
  if (cur & 0x08)
    return STATUS_ACCESS_DENIED;
  UCHAR next = cur & 0xFE;
  if (opts & 0x01)
    next = (next & 0xFC) | 0x01;
  if (opts & 0x04)
    next |= 0x04;
  if (opts & 0x02)
    next |= 0x02;
  if (opts & 0x10)
    next |= 0x10;
  if (opts & 0x20)
    next |= 0x20;
  if (opts & 0x40)
    next |= 0x40;
  if (opts & 0x08)
    next |= 0x08;
  if (next & 0x02)
    next |= 0x30;
  process->ExecuteOptions = next;
  process->ExecuteOptionsSet = TRUE;
  return STATUS_SUCCESS;
}

static NTSTATUS query_process(HANDLE handle, PROCESSINFOCLASS klass, PVOID info,
                              ULONG length, PULONG returned);

/*
 * the buffer and the returned length are probed first, then the length is held against what windows takes for the
 * class, see classref.h, and only then is the process looked at. the two classes this system keeps for itself
 * are left to it.
 */
NTSTATUS NTAPI NtQueryInformationProcess(HANDLE handle, PROCESSINFOCLASS klass, PVOID info, ULONG length,
                                         PULONG returned)
{
    ULONG alignment = sizeof(ULONG);
    switch ((ULONG)klass) {
    case 18:
    case 61:
    case 70:
    case 74:
    case 87:
        alignment = 1;
        break;
    case 47:
        alignment = 2;
        break;
    case 65:
    case 92:
    case 94:
    case 115:
        alignment = 8;
        break;
    default:
        break;
    }
    NTSTATUS status = KiProbeQueryBuffer(info, length, alignment, TRUE);
    if (NT_SUCCESS(status))
        status = KiProbeReturnLength(returned);
    if (!NT_SUCCESS(status))
        return status;
    PS_CLASS_ANSWER reference;
    BOOLEAN known =
        (ULONG)klass != MX_PROCESS_PRIORITY_CLASS_EX &&
        !((ULONG)klass == MX_PROCESS_SHUTDOWN_PARAMETERS &&
          length == 2 * sizeof(ULONG)) &&
        (ULONG)klass != 51 &&
        (ULONG)klass != ProcessHandleTable &&
        (ULONG)klass != ProcessDeviceMap &&
        PspClassAnswer(PspProcessClassRuns, RTL_NUMBER_OF(PspProcessClassRuns),
                       (ULONG)klass, length, &reference);
    if (!known)
        return query_process(handle, klass, info, length, returned);
    if (reference.Decided) {
        if (returned && reference.Returned != PS_CLASS_NO_LENGTH)
            KiCopyToUser(returned, &reference.Returned, sizeof(ULONG));
        return reference.Status;
    }
    /* a class of one length returns that length or leaves the caller's alone, as windows does. */
    ULONG before = 0;
    BOOLEAN fixed = returned && !reference.Variable;
    if (fixed)
        KiCopyFromUser(&before, returned, sizeof(before));
    status = query_process(handle, klass, info, length, returned);
    if (status == STATUS_INVALID_INFO_CLASS)
        return PspClassDefault(&reference, info, length, returned);
    if (fixed && NT_SUCCESS(status))
        KiCopyToUser(returned, reference.Returned != PS_CLASS_NO_LENGTH ? &reference.Returned : &before, sizeof(ULONG));
    return status;
}

static NTSTATUS query_process(HANDLE handle, PROCESSINFOCLASS klass, PVOID info, ULONG length, PULONG returned)
{
    NTSTATUS status;
    /* like windows, these two check the length before the handle. */
    if ((ULONG)klass == ProcessDeviceMap) {
        /* PROCESS_DEVICEMAP_INFORMATION, or the _EX form whose flags may only ask for the luid device map. */
        if (length != 36 && length != 48)
            return STATUS_INFO_LENGTH_MISMATCH;
        if (length == 48) {
            ULONG flags;
            status = KiCopyFromUser(&flags, (PUCHAR)info + 40, sizeof(flags));
            if (!NT_SUCCESS(status))
                return status;
            if (flags & ~1u)
                return STATUS_INVALID_PARAMETER;
        }
    }
    else if ((ULONG)klass == ProcessImageInformation &&
             length != sizeof(SECTION_IMAGE_INFORMATION)) {
      return STATUS_INFO_LENGTH_MISMATCH;
    }
    else if ((ULONG)klass == 51 && length < 16) {
      ULONG min_size = 16;
      if (returned)
        KiCopyToUser(returned, &min_size, sizeof(min_size));
      return STATUS_INFO_LENGTH_MISMATCH;
    }
    else if ((ULONG)klass == 89) {
        if (length != sizeof(HANDLE))
          return STATUS_INFO_LENGTH_MISMATCH;
        if (handle != NtCurrentProcess())
          return STATUS_ACCESS_DENIED;
        PEPROCESS self = PsCurrentProcess();
        if (!self->ImageSection)
          return STATUS_INVALID_PARAMETER;
        HANDLE sec_handle = nullptr;
        status = ObOpenObjectByPointer(
            self->ImageSection, 0, nullptr, SECTION_QUERY | SECTION_MAP_READ,
            MmSectionType, KeGetPreviousMode(), &sec_handle);
        if (!NT_SUCCESS(status))
          return status;
        status = KiCopyToUser(info, &sec_handle, sizeof(sec_handle));
        if (!NT_SUCCESS(status)) {
          ObCloseHandle(sec_handle, KeGetPreviousMode());
          return status;
        }
        ULONG sz = sizeof(sec_handle);
        if (returned)
          KiCopyToUser(returned, &sz, sizeof(sz));
        return STATUS_SUCCESS;
    }
    PEPROCESS process;
    status = PsReferenceProcessHandle(handle, query_rights(klass), &process);
    if (!NT_SUCCESS(status))
        return status;
    if (query_more(process, (ULONG)klass, info, length, returned, &status)) {
        ObDereferenceObject(process);
        return status;
    }
    union {
        PROCESS_BASIC_INFORMATION basic;
        ULONG_PTR ptr;
        ULONG u32[2];
        ULONG64 times[4];
        UCHAR bytes[1040];
    } out;
    ULONG size = 0;
    memset(&out, 0, sizeof(out));
    switch ((ULONG)klass) {
    case ProcessBasicInformation: {
      if (length == 64) {
        struct {
          SIZE_T Size;
          PROCESS_BASIC_INFORMATION BasicInfo;
          ULONG Flags;
          ULONG Pad;
        } ext = {};
        ext.Size = sizeof(ext);
        ext.BasicInfo.ExitStatus =
            process->ExitStatusReady ? process->ExitStatus : STATUS_PENDING;
        ext.BasicInfo.PebBaseAddress = process->Peb;
        ext.BasicInfo.AffinityMask = KiProcessAffinity(&process->Pcb);
        ext.BasicInfo.BasePriority = process->Pcb.BasePriority;
        ext.BasicInfo.UniqueProcessId = (ULONG_PTR)process->UniqueProcessId;
        ext.BasicInfo.InheritedFromUniqueProcessId =
            (ULONG_PTR)process->InheritedFromUniqueProcessId;
        if (process->Protection & 0x7)
          ext.Flags |= 0x001;
        if (PspIsWow64Process(process))
          ext.Flags |= 0x002;
        if (process->Terminating || process->Exited)
          ext.Flags |= 0x004;
        if (process->SecureState & 1)
          ext.Flags |= 0x080;
        memcpy(out.bytes, &ext, sizeof(ext));
        size = sizeof(ext);
      }
      else {
        out.basic.ExitStatus =
            process->ExitStatusReady ? process->ExitStatus : STATUS_PENDING;
        out.basic.PebBaseAddress = process->Peb;
        out.basic.AffinityMask = KiProcessAffinity(&process->Pcb);
        out.basic.BasePriority = process->Pcb.BasePriority;
        out.basic.UniqueProcessId = (ULONG_PTR)process->UniqueProcessId;
        out.basic.InheritedFromUniqueProcessId =
            (ULONG_PTR)process->InheritedFromUniqueProcessId;
        size = sizeof(out.basic);
      }
      break;
    }
    case ProcessIoCounters:
        for (int i = 0; i < 6; i++) {
            ULONG64 v = (ULONG64)__atomic_load_n(&process->IoCounts[i], __ATOMIC_RELAXED);
            memcpy(out.bytes + i * sizeof(v), &v, sizeof(v));
        }
        size = 48;
        break;
    case ProcessDeviceMap: {
        ULONG drives = 0, flags = 0;
        UCHAR types[32] = {};
        if (length == 48)
            KiCopyFromUser(&flags, (PUCHAR)info + 40, sizeof(flags));
        /* flag 1 asks for the drives of the logon session alone, and mime has none: windows then answers no drive. */
        if (!(flags & 1))
            query_device_map(&drives, types);
        status = KiCopyToUser(info, &drives, sizeof(drives));
        if (NT_SUCCESS(status))
            status = KiCopyToUser((PUCHAR)info + 4, types, sizeof(types));
        if (NT_SUCCESS(status) && returned)
            KiCopyToUser(returned, &length, sizeof(length));
        ObDereferenceObject(process);
        return status;
    }
    case ProcessImageInformation:
        if (!process->ImageSection) {
            /* a live process without a user image, like System or the memory compression process, answers the way
               windows 11 does: invalid parameter, not terminating. */
            status = process->Terminating || process->ExitStatusReady ? STATUS_PROCESS_IS_TERMINATING
                                                                      : STATUS_INVALID_PARAMETER;
            break;
        }
        MmGetSectionImageInformation(process->ImageSection, (SECTION_IMAGE_INFORMATION *)out.bytes);
        size = sizeof(SECTION_IMAGE_INFORMATION);
        break;
    case MX_PROCESS_SHUTDOWN_PARAMETERS:
        if (length == sizeof(ULONG)) { /* the class windows has at this number: a zero dword. */
            size = sizeof(ULONG);
            break;
        }
        out.u32[0] = process->ShutdownLevel;
        out.u32[1] = process->ShutdownFlags & MX_SHUTDOWN_NORETRY;
        size = sizeof(MX_SHUTDOWN_PARAMETERS);
        break;
    case ProcessPriorityClass:
        out.bytes[0] = process->Foreground;
        out.bytes[1] = process->PriorityClass;
        size = sizeof(PROCESS_PRIORITY_CLASS);
        break;
    case ProcessPriorityBoost:
        out.u32[0] = process->DisableBoost;
        size = sizeof(ULONG);
        break;
    case ProcessTimes:
        process_times(process, out.times);
        size = sizeof(out.times);
        break;
    case ProcessQuotaLimits: {
        /*
         * default working set limits, which bind nothing here. measured on windows 11: no limit on the page file, the
         * time and the working set reads as all ones, and the pool limits are those of the session's quota block.
         * GlobalMemoryStatusEx caps the commit limit by the page file limit, so a zero there reads as no page file.
         */
        ULONG64 *quota = (ULONG64 *)out.bytes;
        quota[0] = 0x3b05faa;
        quota[1] = 0x13ac0c4;
        quota[2] = 200 * PAGE_SIZE;
        quota[3] = 1345 * PAGE_SIZE;
        quota[4] = ~0ull;
        quota[5] = ~0ull;
        if (length == 0x58)
            quota[6] = ~0ull;
        *(PULONG)(out.bytes + 0x50) = 0xA;
        size = length == 0x58 ? 0x58 : 0x30;
        break;
    }
    case ProcessVmCounters:
        if (length != 88 && length != 96 && length != 112) {
          status = STATUS_INFO_LENGTH_MISMATCH;
          break;
        }
        size = MmQueryVmCounters(process, out.bytes, length);
        break;
    case ProcessDebugPort:
        /* windows tells only whether there is one. */
        out.ptr = process->DebugPort ? ~(ULONG_PTR)0 : 0;
        size = sizeof(ULONG_PTR);
        break;
    case ProcessHandleCount:
        /* the count alone, or with the peak after it: dbghelp asks for the four bytes, and a dump with handles failed. */
        out.u32[0] = out.u32[1] = (ULONG)process->HandleTable.Count;
        size = length == 4 ? 4 : 8;
        break;
    case ProcessWow64Information:
        /* the 32-bit peb of a wow64 process, else 0. */
        out.ptr = (ULONG_PTR)process->Wow64Peb;
        size = sizeof(ULONG_PTR);
        break;
    case 29:
      out.u32[0] = process->BreakOnTermination ? 1 : 0;
      size = sizeof(ULONG);
      break;
    case ProcessDebugObjectHandle: {
      size = sizeof(HANDLE);
      if (length != size) {
        ObDereferenceObject(process);
        return STATUS_INFO_LENGTH_MISMATCH;
      }
      HANDLE debug_handle = nullptr;
      PVOID port = process->DebugPort;
      if (port) {
        status = ObOpenObjectByPointer(port, 0, nullptr, 0x1F000F,
                                       DbgkDebugObjectType, KeGetPreviousMode(),
                                       &debug_handle);
      }
      else {
        status = STATUS_PORT_NOT_SET;
      }
      if (status == STATUS_PORT_NOT_SET || status == STATUS_SUCCESS) {
        NTSTATUS cp = KiCopyToUser(info, &debug_handle, size);
        if (!NT_SUCCESS(cp)) {
          if (debug_handle)
            ObCloseHandle(debug_handle, KeGetPreviousMode());
          status = STATUS_ACCESS_VIOLATION;
        }
        else if (returned) {
          KiCopyToUser(returned, &size, sizeof(size));
        }
      }
      ObDereferenceObject(process);
      return status;
    }
    case ProcessDebugFlags:
        /* PROCESS_DEBUG_INHERIT, clear for a process started with DEBUG_ONLY_THIS_PROCESS. */
        out.u32[0] = !process->NoDebugInherit;
        size = sizeof(ULONG);
        break;
    case ProcessDefaultHardErrorMode:
        out.u32[0] = process->DefaultHardErrorMode;
        size = sizeof(ULONG);
        break;
    case ProcessExecuteFlags:
      out.u32[0] = get_execute_options(process);
      size = sizeof(ULONG);
      break;
    case ProcessProtectionInformation:
        out.bytes[0] = process->Protection;
        size = 1;
        break;
    case ProcessSessionInformation:
        out.u32[0] = process->SessionId;
        size = sizeof(ULONG);
        break;
    case ProcessAffinityMask: /* the mask alone, or with the group it is in: ten bytes of the sixteen are written. */
        out.times[0] = KiProcessAffinity(&process->Pcb);
        size = length == 0x10 ? 0x10 : sizeof(ULONG64);
        if (length == 0x10) {
            ObDereferenceObject(process);
            if (returned)
                KiCopyToUser(returned, &size, sizeof(size));
            return KiCopyToUser(info, &out, 10);
        }
        break;
    case 28: /* ProcessLUIDDeviceMapsEnabled: each logon has its own drive letters. */
        out.u32[0] = 1;
        size = sizeof(ULONG);
        break;
    case 33: /* ProcessIoPriority: normal. */
        out.u32[0] = 2;
        size = sizeof(ULONG);
        break;
    case 38: { /* ProcessCycleTime */
        if (length != 16) {
          status = STATUS_INFO_LENGTH_MISMATCH;
          break;
        }
        ULONG64 lock = KiAcquireDispatcherLock();
        ULONG64 now = HalReadCounter();
        ULONG64 cyc = process->GoneCycleTime;
        for (PLIST_ENTRY e = process->ThreadListHead.Flink;
             e != &process->ThreadListHead; e = e->Flink) {
          PETHREAD t = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
          cyc += t->Tcb.CycleTime;
          if (t->Tcb.State == Running &&
              t->Tcb.Processor < KeNumberProcessors) {
            PKPRCB prcb = KiProcessorBlock[t->Tcb.Processor];
            if (prcb && prcb->CurrentThread == &t->Tcb && prcb->StartCycles &&
                now > prcb->StartCycles)
              cyc += now - prcb->StartCycles;
          }
        }
        KiReleaseDispatcherLock(lock);
        ULONG64 pair[2] = {cyc, now};
        memcpy(out.bytes, pair, sizeof(pair));
        size = 16;
        break;
    }
    case 39: /* ProcessPagePriority: normal. */
        out.u32[0] = 5;
        size = sizeof(ULONG);
        break;
    case 71:
      out.u32[0] = process->HandleTable.RaiseOnInvalidClose;
      ObDereferenceObject(process);
      if (length != sizeof(ULONG))
        return STATUS_INFO_LENGTH_MISMATCH;
      return KiCopyToUser(info, &out, sizeof(ULONG));
    case 75:
      out.u32[0] = 0;
      size = sizeof(ULONG);
      break;
    case 54:
      out.u32[0] = process->HandleCheckingMode;
      size = sizeof(ULONG);
      break;
    case 59:
      out.u32[0] = process->CheckStackExtentsMode;
      size = sizeof(ULONG);
      break;
    case 55:
      size = sizeof(ULONG64);
      break;
    case 87:
      ObDereferenceObject(process);
      if (!length)
        return STATUS_INFO_LENGTH_MISMATCH;
      out.bytes[0] = 2;
      return KiCopyToUser(info, &out, 1);
    case 96:
      ObDereferenceObject(process);
      if (length < sizeof(ULONG))
        return STATUS_INFO_LENGTH_MISMATCH;
      out.u32[0] = 0x3E;
      return KiCopyToUser(info, &out, sizeof(ULONG));
    case 106: /* 0x10 on windows 11 for a process started at normal priority. */
    case 110: /* the io and page priorities in effect: normal. */
    case 111:
        out.u32[0] = (ULONG)klass == 106 ? 0x10 : (ULONG)klass == 110 ? 2 : 5;
        size = sizeof(ULONG);
        break;
    case ProcessCookie:
        out.u32[0] = SharedUserData->Cookie ^ (ULONG)(ULONG_PTR)process->UniqueProcessId * 0x9E3779B1u;
        size = sizeof(ULONG);
        break;
    case ProcessMitigationPolicy:
      status = PspQueryMitigationPolicy(process, info, length);
      ObDereferenceObject(process);
      return status;
    case 51:
      status = ObQueryProcessHandleInformation(process, info, length, returned);
      ObDereferenceObject(process);
      return status;
    case ProcessHandleTable:
      status = query_handle_table(process, info, length, &size);
      if (returned && NT_SUCCESS(status))
        KiCopyToUser(returned, &size, sizeof(size));
      ObDereferenceObject(process);
      return status;
    case ProcessImageFileName: {
      PSECTION sec = process->ImageSection;
      PWSTR buf = nullptr;
      ULONG n = 0;

      if (sec && sec->FileName.Buffer) {
        USHORT dev = sec->DeviceName.Length;
        n = (ULONG)dev + sec->FileName.Length;
        buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, n + sizeof(WCHAR),
                              KI_TAG('P', 's', 'I', 'n'));
        if (!buf) {
          ObDereferenceObject(process);
          return STATUS_INSUFFICIENT_RESOURCES;
        }
        if (dev)
          memcpy(buf, sec->DeviceName.Buffer, dev);
        if (sec->FileName.Length)
          memcpy((PUCHAR)buf + dev, sec->FileName.Buffer, sec->FileName.Length);
        buf[n / sizeof(WCHAR)] = 0;
      }
      else if (process->ImagePath.Buffer && process->ImagePath.Length) {
        ULONG cap = process->ImagePath.Length + 128;
        buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, cap + sizeof(WCHAR),
                              KI_TAG('P', 's', 'I', 'n'));
        if (!buf) {
          ObDereferenceObject(process);
          return STATUS_INSUFFICIENT_RESOURCES;
        }
        n = PsGetDeviceImagePath(process, buf, cap);
        buf[n / sizeof(WCHAR)] = 0;
      }

      ULONG need = (ULONG)sizeof(UNICODE_STRING) + n + sizeof(WCHAR);
      if (length < need) {
        status = STATUS_INFO_LENGTH_MISMATCH;
      }
      else {
        UNICODE_STRING us;
        us.Length = (USHORT)n;
        us.MaximumLength = (USHORT)(n + sizeof(WCHAR));
        us.Buffer = (PWSTR)((PUCHAR)info + sizeof(UNICODE_STRING));
        status = KiCopyToUser(info, &us, sizeof(us));
        if (NT_SUCCESS(status)) {
          WCHAR nul = 0;
          status = buf ? KiCopyToUser(us.Buffer, buf, n + sizeof(WCHAR))
                       : KiCopyToUser(us.Buffer, &nul, sizeof(nul));
        }
      }
      if (buf)
        ExFreePool(buf);
      if (returned &&
          (NT_SUCCESS(status) || status == STATUS_INFO_LENGTH_MISMATCH))
        KiCopyToUser(returned, &need, sizeof(need));
      ObDereferenceObject(process);
      return status;
    }
    case ProcessImageFileNameWin32: {
      PFILE_OBJECT file = nullptr;
      status = PsReferenceProcessFilePointer(process, &file);
      if (!NT_SUCCESS(status)) {
        ObDereferenceObject(process);
        return STATUS_UNSUCCESSFUL;
      }

      POBJECT_NAME_INFORMATION dos = nullptr;
      status = IoQueryFileDosDeviceName(file, &dos);
      ObDereferenceObject(file);

      PWSTR src = nullptr;
      ULONG n = 0;
      if (NT_SUCCESS(status) && dos) {
        src = dos->Name.Buffer;
        n = dos->Name.Length;
      }
      else if (process->ImagePath.Buffer && process->ImagePath.Length) {
        src = process->ImagePath.Buffer;
        n = process->ImagePath.Length;
        status = STATUS_SUCCESS;
      }
      else {
        if (dos)
          ExFreePool(dos);
        ObDereferenceObject(process);
        return NT_SUCCESS(status) ? STATUS_UNSUCCESSFUL : status;
      }

      ULONG need = (ULONG)sizeof(UNICODE_STRING) + n + sizeof(WCHAR);
      if (length < need) {
        status = STATUS_INFO_LENGTH_MISMATCH;
      }
      else {
        UNICODE_STRING us;
        us.Length = (USHORT)n;
        us.MaximumLength = (USHORT)(n + sizeof(WCHAR));
        us.Buffer = (PWSTR)((PUCHAR)info + sizeof(UNICODE_STRING));
        status = KiCopyToUser(info, &us, sizeof(us));
        if (NT_SUCCESS(status) && n)
          status = KiCopyToUser(us.Buffer, src, n);
        if (NT_SUCCESS(status)) {
          WCHAR nul = 0;
          status = KiCopyToUser((PUCHAR)us.Buffer + n, &nul, sizeof(nul));
        }
      }
      if (dos)
        ExFreePool(dos);
      if (returned &&
          (NT_SUCCESS(status) || status == STATUS_INFO_LENGTH_MISMATCH))
        KiCopyToUser(returned, &need, sizeof(need));
      ObDereferenceObject(process);
      return status;
    }
    case ProcessWorkingSetWatch:
    case ProcessWorkingSetWatchEx: {
      ULONG min_size = (klass == ProcessWorkingSetWatchEx) ? 40u : 16u;
      if (!process->WorkingSetWatchEnabled)
        status = STATUS_UNSUCCESSFUL;
      else if (length < min_size)
        status = STATUS_INFO_LENGTH_MISMATCH;
      else
        status = STATUS_NO_MORE_ENTRIES;
      ObDereferenceObject(process);
      return status;
    }
    default:
      status = STATUS_INVALID_INFO_CLASS;
      break;
    }
    if (NT_SUCCESS(status)) {
      if (length != size)
        status = STATUS_INFO_LENGTH_MISMATCH;
      else
        status = KiCopyToUser(info, &out, size);
      if (returned && NT_SUCCESS(status))
        KiCopyToUser(returned, &size, sizeof(size));
    }
    ObDereferenceObject(process);
    return status;
}

/* a realtime class needs the increase priority privilege. */
NTSTATUS PspSetPriorityClass(PEPROCESS process, UCHAR klass)
{
    if (klass >= RTL_NUMBER_OF(g_class_base))
        return STATUS_INVALID_PARAMETER;
    if (klass == PROCESS_PRIORITY_CLASS_REALTIME && process->PriorityClass != klass &&
        !SepSinglePrivilegeCheck(SE_INC_BASE_PRIORITY_PRIVILEGE, KeGetPreviousMode()))
        return STATUS_PRIVILEGE_NOT_HELD;
    process->PriorityClass = klass;
    KiSetBasePriorityProcess(&process->Pcb, g_class_base[klass]);
    return STATUS_SUCCESS;
}

static void set_process_affinity(PEPROCESS process, ULONG64 mask)
{
    KiSetAffinityProcess(&process->Pcb, mask);
    if (process->Peb && process == PsCurrentProcess())
        process->Peb->ActiveProcessAffinityMask = mask;
}

/*
 * ProcessInstrumentationCallback, like windows: the callback alone or PROCESS_INSTRUMENTATION_CALLBACK_INFORMATION
 * with version and reserved zero. another process than the caller's needs the debug privilege. a null callback turns
 * it off.
 */
static NTSTATUS set_instrumentation_callback(HANDLE handle, PVOID info, ULONG length)
{
    if (length != 8 && length != 16)
        return STATUS_INFO_LENGTH_MISMATCH;
    ULONG64 in[2] = {};
    NTSTATUS status = KiCopyFromUser(length == 8 ? &in[1] : in, info, length);
    if (!NT_SUCCESS(status))
        return status;
    if (in[0] >> 32)
        return STATUS_INVALID_PARAMETER;
    if ((ULONG)in[0])
        return (NTSTATUS)0xC0000058L; /* STATUS_UNKNOWN_REVISION */
    if ((LONG64)(in[1] << 16) >> 16 != (LONG64)in[1])
        return STATUS_INVALID_PARAMETER;
    PEPROCESS process;
    status = PsReferenceProcessHandle(handle, PROCESS_SET_INFORMATION, &process);
    if (!NT_SUCCESS(status))
        return status;
    if (process != PsCurrentProcess() && !SeThreadHasPrivilege(SE_DEBUG_PRIVILEGE))
        status = STATUS_PRIVILEGE_NOT_HELD;
    else
        process->InstrumentationCallback = (PVOID)in[1];
    ObDereferenceObject(process);
    return status;
}

/*
 * ProcessTlsInformation. the loader gives one entry for each of its threads when a dll
 * with thread local storage arrives after they started. operation 0 puts the block of each entry in a slot of the
 * vector the teb of a thread points to, operation 1 replaces the vector itself and brings over its first slots, as many
 * as the header tells. the threads are taken in the order they were made, as many as there are entries; one that has no
 * vector yet, because it never ran, is passed over and uses no entry. an entry that was used tells 2 in its flags and
 * what was there before, and the id of the thread when the vector was replaced.
 */
static NTSTATUS set_tls_information(HANDLE handle, PVOID info, ULONG length)
{
    struct {
        ULONG Flags, Operation, Count, Index;
    } head;
    typedef struct {
        ULONG Flags, Pad;
        ULONG64 Data, ThreadId;
    } TLS_ENTRY;
    if (length < sizeof(head))
        return STATUS_INFO_LENGTH_MISMATCH;
    NTSTATUS status = KiCopyFromUser(&head, info, sizeof(head));
    if (!NT_SUCCESS(status))
        return status;
    if (head.Operation > 1 || (head.Flags & ~1u) || !head.Count ||
        length != sizeof(head) + (ULONG64)head.Count * sizeof(TLS_ENTRY))
        return STATUS_INFO_LENGTH_MISMATCH;
    PEPROCESS process;
    status = PsReferenceProcessHandle(handle, PROCESS_SET_INFORMATION, &process);
    if (!NT_SUCCESS(status))
        return status;
    /* flag 1, as ntoskrnl has it: the vectors of the 32-bit tebs of a wow64 process, of 32-bit pointers. */
    BOOLEAN wow64 = (head.Flags & 1) != 0;
    if (wow64 && !PspIsWow64Process(process)) {
        ObDereferenceObject(process);
        return STATUS_INVALID_PARAMETER;
    }
    ULONG pointer = wow64 ? sizeof(ULONG) : sizeof(PVOID);
    TLS_ENTRY *entries = ExAllocatePool2(POOL_FLAG_NON_PAGED, head.Count * sizeof(TLS_ENTRY), KI_TAG('P', 's', 'T', 'l'));
    typedef struct {
        PTEB Teb;
        HANDLE Id;
    } TLS_THREAD;
    ULONG capacity = (ULONG)process->ThreadCount + 16, count = 0;
    TLS_THREAD *threads = ExAllocatePool2(POOL_FLAG_NON_PAGED, capacity * sizeof(TLS_THREAD), KI_TAG('P', 's', 'T', 'l'));
    if (!entries || !threads)
        status = STATUS_INSUFFICIENT_RESOURCES;
    /* the tebs are written through the address space of the caller. */
    else if (process != PsCurrentProcess())
        status = STATUS_NOT_SUPPORTED;
    else
        status = KiCopyFromUser(entries, (PUCHAR)info + sizeof(head), head.Count * sizeof(TLS_ENTRY));
    for (ULONG i = 0; NT_SUCCESS(status) && i < head.Count; i++)
        if (entries[i].Flags)
            status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status)) {
        ULONG64 state = KiAcquireDispatcherLock();
        for (PLIST_ENTRY e = process->ThreadListHead.Flink; e != &process->ThreadListHead && count < capacity; e = e->Flink) {
            PETHREAD thread = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
            if (thread->Tcb.Teb && !thread->Tcb.Terminating)
                threads[count++] = (TLS_THREAD){thread->Tcb.Teb, thread->Cid.UniqueThread};
        }
        KiReleaseDispatcherLock(state);
        ULONG used = 0;
        for (ULONG i = 0; i < count && used < head.Count; i++) {
            PVOID field = wow64 ? (PVOID)((PUCHAR)threads[i].Teb + MIME_TEB_SIZE + 0x2C)
                                : (PVOID)&threads[i].Teb->ThreadLocalStoragePointer;
            ULONG64 vector = 0;
            if (!NT_SUCCESS(KiCopyFromUser(&vector, field, pointer)) || !vector)
                continue;
            TLS_ENTRY *entry = &entries[used];
            ULONG64 next = entry->Data;
            if (head.Operation == 0) {
                ULONG64 old = 0;
                PVOID slot = (PUCHAR)vector + (SIZE_T)head.Index * pointer;
                if (!NT_SUCCESS(KiCopyFromUser(&old, slot, pointer)) || !NT_SUCCESS(KiCopyToUser(slot, &next, pointer)))
                    continue;
                entry->Data = old;
            } else {
                /* a vector that is the teb's own field is none, as on windows 11: no old vector comes back. */
                BOOLEAN none = vector == (ULONG64)(ULONG_PTR)field;
                BOOLEAN moved = TRUE;
                for (ULONG k = 0; !none && moved && k < head.Index; k++) {
                    ULONG64 slot = 0;
                    moved = NT_SUCCESS(KiCopyFromUser(&slot, (PUCHAR)vector + (SIZE_T)k * pointer, pointer)) &&
                            NT_SUCCESS(KiCopyToUser((PUCHAR)next + (SIZE_T)k * pointer, &slot, pointer));
                }
                if (!moved || !NT_SUCCESS(KiCopyToUser(field, &next, pointer)))
                    continue;
                entry->Data = none ? 0 : vector;
                entry->ThreadId = (ULONG64)threads[i].Id;
            }
            entry->Flags = 2;
            used++;
        }
        status = KiCopyToUser((PUCHAR)info + sizeof(head), entries, head.Count * sizeof(TLS_ENTRY));
    }
    if (entries)
        ExFreePool(entries);
    if (threads)
        ExFreePool(threads);
    ObDereferenceObject(process);
    return status;
}

static NTSTATUS set_code_integrity_process(HANDLE handle, PVOID info,
                                           ULONG length)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();

  if (mode == UserMode) {
    PTOKEN tok = SepReferenceEffectiveToken(PsCurrentThread());
    BOOLEAN allowed = tok && (SepElevated(tok) || SepIsSystemToken(tok));
    if (tok)
      ObDereferenceObject(tok);
    if (!allowed)
      return STATUS_ACCESS_DENIED;
  }

  if (!length || !info || length > 0x10000u)
    return STATUS_INVALID_PARAMETER;

  if (mode == UserMode) {
    if (!KiIsUserRange(info, length))
      return STATUS_ACCESS_VIOLATION;
    UCHAR b;
    if (!NT_SUCCESS(KiCopyFromUser(&b, info, 1)) ||
        !NT_SUCCESS(KiCopyFromUser(&b, (PUCHAR)info + length - 1, 1)))
      return STATUS_ACCESS_VIOLATION;
  }

  PEPROCESS process;
  NTSTATUS status = PsReferenceProcessHandle(handle, 0, &process);
  if (!NT_SUCCESS(status))
    return status;
  ObDereferenceObject(process);
  return STATUS_NOT_SUPPORTED;
}

static NTSTATUS allocate_user_stack(HANDLE handle, PVOID info, ULONG length)
{
  struct {
    ULONG PreferredNode;
    ULONG Reserved[3];
    SIZE_T ReserveSize;
    ULONG_PTR ZeroBits;
    PVOID StackBase;
  } stack = {};
  const ULONG head = FIELD_OFFSET(typeof(stack), ReserveSize);
  NTSTATUS status = KiProbeQueryBuffer(info, length, sizeof(ULONG64), TRUE);
  if (!NT_SUCCESS(status)) {
    return status;
  }
  if (handle != NtCurrentProcess()) {
    return STATUS_INVALID_PARAMETER;
  }
  if (length != sizeof(stack) && length != sizeof(stack) - head) {
    return STATUS_INFO_LENGTH_MISMATCH;
  }
  ULONG skip = sizeof(stack) - length;
  if (!NT_SUCCESS(KiCopyFromUser((PUCHAR)&stack + skip, info, length))) {
    return STATUS_ACCESS_VIOLATION;
  }
  if (stack.PreferredNode > 1 || stack.Reserved[0] || stack.Reserved[1] ||
      stack.Reserved[2] || !stack.ReserveSize) {
    return STATUS_INVALID_PARAMETER;
  }
  PEPROCESS process = PsCurrentProcess();
  PVOID base = nullptr;
  SIZE_T size = stack.ReserveSize;
  if (stack.ZeroBits || process->Machine == IMAGE_FILE_MACHINE_I386) {
    status = MiAllocateVirtualEx(process, &base, &size, MEM_RESERVE,
                                 PAGE_READWRITE, stack.ZeroBits, nullptr);
  }
  else {
    status = MiAllocateThreadMemory(process, &base, &size, MEM_RESERVE,
                                    PAGE_READWRITE);
  }
  if (!NT_SUCCESS(status)) {
    return status;
  }
  PVOID *out = (PVOID *)((PUCHAR)info + length - sizeof(PVOID));
  return KiCopyToUser(out, &base, sizeof(base));
}

NTSTATUS NTAPI NtSetInformationProcess(HANDLE handle, PROCESSINFOCLASS klass,
                                       PVOID info, ULONG length)
{
  if ((ULONG)klass == 29) {
    ULONG flag;
    if (length != sizeof(flag))
      return STATUS_INFO_LENGTH_MISMATCH;
    NTSTATUS status = KiCopyFromUser(&flag, info, sizeof(flag));
    if (!NT_SUCCESS(status))
      return status;
    if (!SepSinglePrivilegeCheck(SE_DEBUG_PRIVILEGE, KeGetPreviousMode()))
      return STATUS_PRIVILEGE_NOT_HELD;
    PEPROCESS process;
    status = PsReferenceProcessHandle(handle, PROCESS_SET_INFORMATION,
                                      &process);
    if (!NT_SUCCESS(status))
      return status;
    process->BreakOnTermination = flag != 0;
    ObDereferenceObject(process);
    return STATUS_SUCCESS;
  }
  if ((ULONG)klass == ProcessExecuteFlags) {
    if (length != sizeof(ULONG))
      return STATUS_INFO_LENGTH_MISMATCH;
    if (handle != NtCurrentProcess())
      return STATUS_INVALID_PARAMETER;
    ULONG opts;
    NTSTATUS status = KiCopyFromUser(&opts, info, sizeof(opts));
    if (!NT_SUCCESS(status))
      return status;
    return set_execute_options(PsCurrentProcess(), opts);
  }
  if ((ULONG)klass == 35)
    return set_tls_information(handle, info, length);
  if ((ULONG)klass == 53) {
    if (handle != NtCurrentProcess())
      return STATUS_INVALID_PARAMETER;
    struct {
      PVOID Table;
      BOOLEAN Remove;
    } table = {};
    if (length != sizeof(table))
      return STATUS_INFO_LENGTH_MISMATCH;
    if (!NT_SUCCESS(KiCopyFromUser(&table, info, sizeof(table))))
      return STATUS_ACCESS_VIOLATION;
    if (!table.Table && !table.Remove)
      return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
  }
  if ((ULONG)klass == 90)
    return set_code_integrity_process(handle, info, length);
  if ((ULONG)klass == 95) {
    if (length != sizeof(HANDLE))
      return STATUS_INFO_LENGTH_MISMATCH;
    HANDLE other_handle = nullptr;
    NTSTATUS status = KiCopyFromUser(&other_handle, info, sizeof(other_handle));
    if (!NT_SUCCESS(status))
      return status;
    PEPROCESS process;
    status = PsReferenceProcessHandle(handle, PROCESS_SET_LIMITED_INFORMATION,
                                      &process);
    if (!NT_SUCCESS(status))
      return status;
    PEPROCESS other;
    status = PsReferenceProcessHandle(
        other_handle, PROCESS_QUERY_LIMITED_INFORMATION, &other);
    if (!NT_SUCCESS(status)) {
      ObDereferenceObject(process);
      return status;
    }
    if (!process->Token || !other->Token) {
      status = STATUS_NO_TOKEN;
    }
    else {
      ULONG64 domain =
          other->SecurityDomain
              ? other->SecurityDomain
              : (0x100000000ull | (ULONG64)(ULONG_PTR)other->UniqueProcessId);
      process->SecurityDomain = domain;
      status = STATUS_SUCCESS;
    }
    ObDereferenceObject(other);
    ObDereferenceObject(process);
    return status;
  }
    if (klass == ProcessAccessToken)
        return SepSetProcessAccessToken(handle, info, length);
    if ((ULONG)klass == 40) /* ProcessInstrumentationCallback */
        return set_instrumentation_callback(handle, info, length);
    if ((ULONG)klass == 41) /* ProcessThreadStackAllocation */
        return allocate_user_stack(handle, info, length);
    if (klass == ProcessMitigationPolicy)
        return PspSetMitigationPolicy(handle, info, length);
    if ((ULONG)klass == 48) { /* ProcessTokenVirtualizationEnabled, as ntoskrnl sets it on the primary token. */
        ULONG enable;
        if (length != sizeof(enable))
            return STATUS_INFO_LENGTH_MISMATCH;
        if (!NT_SUCCESS(KiCopyFromUser(&enable, info, sizeof(enable))))
            return STATUS_ACCESS_VIOLATION;
        PEPROCESS process;
        NTSTATUS status = PsReferenceProcessHandle(handle, PROCESS_SET_INFORMATION, &process);
        if (!NT_SUCCESS(status))
            return status;
        PTOKEN token = SepReferencePrimaryToken(process);
        if (token) {
            SeSetVirtualizationToken(token, enable != 0);
            ObDereferenceObject(token);
        }
        ObDereferenceObject(process);
        return STATUS_SUCCESS;
    }
    if ((ULONG)klass == 71) {
        /*
         * ProcessRaiseUMExceptionOnInvalidHandleClose. kernelbase clears it from CloseHandle until the call
         * succeeds, unless the process is debugged. as ntoskrnl does: four bytes, the set information
         * right, 0 clears the flag of the handle table, 1 sets it, and any other value is taken and ignored.
         */
        ULONG raise;
        NTSTATUS probed = KiProbeQueryBuffer((PVOID)info, length, sizeof(ULONG), TRUE);
        if (!NT_SUCCESS(probed))
            return probed;
        if (length != sizeof(raise))
            return STATUS_INFO_LENGTH_MISMATCH;
        if (!NT_SUCCESS(KiCopyFromUser(&raise, info, sizeof(raise))))
            return STATUS_ACCESS_VIOLATION;
        PEPROCESS process;
        NTSTATUS status = PsReferenceProcessHandle(handle, PROCESS_SET_INFORMATION, &process);
        if (!NT_SUCCESS(status))
            return status;
        if (raise == 1) {
          process->HandleTable.RaiseOnInvalidClose = TRUE;
        }
        else if (raise == 0 &&
                 !(process->MitigationPolicy[MIME_POLICY_STRICT_HANDLE_CHECK] &
                   MIME_STRICT_HANDLE_PERMANENT)) {
          process->HandleTable.RaiseOnInvalidClose = FALSE;
        }
        ObDereferenceObject(process);
        return STATUS_SUCCESS;
    }
    ULONG expected = 0;
    switch ((ULONG)klass) {
    case ProcessBasePriority:
    case ProcessPriorityBoost:
    case ProcessDefaultHardErrorMode:
    case ProcessDebugFlags:
    case 54:
    case 59:
    case MX_PROCESS_PRIORITY_CLASS_EX:
        expected = sizeof(ULONG);
        break;
    case ProcessPriorityClass:
        expected = sizeof(PROCESS_PRIORITY_CLASS);
        break;
    case ProcessAffinityMask:
        expected = sizeof(ULONG64);
        break;
    case ProcessEnableAlignmentFaultFixup:
        expected = sizeof(BOOLEAN);
        break;
    case MX_PROCESS_SHUTDOWN_PARAMETERS:
        expected = sizeof(MX_SHUTDOWN_PARAMETERS);
        break;
    case ProcessWorkingSetWatch:
        expected = 0;
        break;
    default:
        return STATUS_INVALID_INFO_CLASS;
    }
    ULONG64 value = 0;
    if (expected) {
        if (length != expected)
            return STATUS_INFO_LENGTH_MISMATCH;
        if (!NT_SUCCESS(KiCopyFromUser(&value, info, expected)))
            return STATUS_ACCESS_VIOLATION;
    }
    PEPROCESS process;
    NTSTATUS status = PsReferenceProcessHandle(handle, PROCESS_SET_INFORMATION, &process);
    if (!NT_SUCCESS(status))
        return status;
    switch ((ULONG)klass) {
    case ProcessBasePriority: {
        /* the top bit asks for a bigger working set, which means nothing here. */
        LONG base = (LONG)(ULONG)value & 0x7FFFFFFF;
        if (base < 1 || base > 31)
            status = STATUS_INVALID_PARAMETER;
        else if (base > process->Pcb.BasePriority && !SepSinglePrivilegeCheck(SE_INC_BASE_PRIORITY_PRIVILEGE, KeGetPreviousMode()))
            status = STATUS_PRIVILEGE_NOT_HELD;
        else
            KiSetBasePriorityProcess(&process->Pcb, base);
        break;
    }
    case ProcessPriorityClass:
        status = PspSetPriorityClass(process, (UCHAR)(value >> 8));
        break;
    case MX_PROCESS_PRIORITY_CLASS_EX: {
        ULONG flags = (ULONG)value & 0xFFFF;
        if (!flags || (flags & ~(ULONG)(PROCESS_PRIORITY_CLASS_EX_FOREGROUND | PROCESS_PRIORITY_CLASS_EX_CLASS)))
            status = STATUS_INVALID_PARAMETER;
        else if (flags & PROCESS_PRIORITY_CLASS_EX_CLASS)
            status = PspSetPriorityClass(process, (UCHAR)(value >> 16));
        if (NT_SUCCESS(status) && (flags & PROCESS_PRIORITY_CLASS_EX_FOREGROUND))
            process->Foreground = (UCHAR)(value >> 24) != 0;
        break;
    }
    case ProcessAffinityMask: {
        ULONG64 mask = value;
        if (!mask || (mask & ~KiAllProcessors()))
            status = STATUS_INVALID_PARAMETER;
        else
            set_process_affinity(process, mask);
        break;
    }
    case ProcessPriorityBoost:
        process->DisableBoost = (ULONG)value != 0;
        break;
    case ProcessDebugFlags:
        if ((ULONG)value & ~1u)
            status = STATUS_INVALID_PARAMETER;
        else
            process->NoDebugInherit = !((ULONG)value & 1);
        break;
    case 54:
        if ((ULONG)value & ~1u) {
          status = STATUS_INVALID_PARAMETER;
        }
        else if (!value &&
                 (process->MitigationPolicy[MIME_POLICY_STRICT_HANDLE_CHECK] &
                  MIME_STRICT_HANDLE_PERMANENT)) {
          status = STATUS_ACCESS_DENIED;
        }
        else {
          process->HandleCheckingMode = (ULONG)value;
          process->HandleTable.RaiseOnInvalidClose = (ULONG)value != 0;
        }
        break;
    case 59:
        if ((ULONG)value & ~1u)
          status = STATUS_INVALID_PARAMETER;
        else
          process->CheckStackExtentsMode = (ULONG)value;
        break;
    case ProcessDefaultHardErrorMode:
        /* the bits a job forces on its processes cannot be cleared. */
        process->DefaultHardErrorMode = (ULONG)value | PspJobForcedErrorMode(process);
        break;
    case ProcessEnableAlignmentFaultFixup:
        /* the fixup of the process is the SEM_NOALIGNMENTFAULTEXCEPT bit of its error mode. */
        if ((UCHAR)value)
            process->DefaultHardErrorMode |= 4;
        else
            process->DefaultHardErrorMode &= ~4u;
        break;
    case ProcessWorkingSetWatch:
        if (process->WorkingSetWatchEnabled)
            status = STATUS_PORT_ALREADY_SET;
        else
            process->WorkingSetWatchEnabled = TRUE;
        break;
    case MX_PROCESS_SHUTDOWN_PARAMETERS:
        /* any level is taken. SHUTDOWN_NORETRY is the only flag. */
        if ((ULONG)(value >> 32) & ~(ULONG)MX_SHUTDOWN_NORETRY) {
            status = MX_STATUS_BAD_SHUTDOWN_FLAGS;
        } else {
            process->ShutdownLevel = (ULONG)value;
            process->ShutdownFlags = (ULONG)(value >> 32);
        }
        break;
    default:
        break;
    }
    ObDereferenceObject(process);
    return status;
}

static ACCESS_MASK map_process_access(ACCESS_MASK access)
{
    if (access & (MAXIMUM_ALLOWED | GENERIC_ALL))
        return PROCESS_ALL_ACCESS;
    ACCESS_MASK mapped = access & PROCESS_ALL_ACCESS;
    if (access & GENERIC_READ)
        mapped |= READ_CONTROL | PROCESS_VM_READ | PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION;
    if (access & GENERIC_WRITE)
        mapped |= READ_CONTROL | PROCESS_CREATE_PROCESS | PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION |
                  PROCESS_VM_WRITE | PROCESS_DUP_HANDLE | PROCESS_TERMINATE | PROCESS_SET_QUOTA |
                  PROCESS_SET_INFORMATION | PROCESS_SUSPEND_RESUME;
    if (access & GENERIC_EXECUTE)
        mapped |= READ_CONTROL | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE;
    return mapped;
}

static ACCESS_MASK map_thread_access(ACCESS_MASK access)
{
    if (access & (MAXIMUM_ALLOWED | GENERIC_ALL))
        return THREAD_ALL_ACCESS;
    ACCESS_MASK mapped = access & THREAD_ALL_ACCESS;
    if (access & GENERIC_READ)
        mapped |= READ_CONTROL | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION;
    if (access & GENERIC_WRITE)
        mapped |= READ_CONTROL | THREAD_SUSPEND_RESUME | THREAD_SET_CONTEXT | THREAD_SET_INFORMATION |
                  THREAD_SET_LIMITED_INFORMATION | THREAD_SET_THREAD_TOKEN | THREAD_TERMINATE;
    if (access & GENERIC_EXECUTE)
        mapped |= READ_CONTROL | SYNCHRONIZE | THREAD_QUERY_LIMITED_INFORMATION | THREAD_TERMINATE;
    return mapped;
}

typedef struct _PS_PROTECTED_DENY_ENTRY {
  ULONG ProcessDeny;
  ULONG ThreadDeny;
} PS_PROTECTED_DENY_ENTRY;

static const PS_PROTECTED_DENY_ENTRY g_protected_deny[9] = {
    {0x00000000u, 0x00000000u},
    {0x000FC7FEu, 0x000FE3FDu},
    {0x000FC7FEu, 0x000FE3FDu},
    {0x000FC7FFu, 0x000FE3FFu},
    {0x000FC7FFu, 0x000FE3FFu},
    {0x000FC6FEu, 0x000FE3FDu},
    {0x000FC7FFu, 0x000FE3FFu},
    {0x000FEFFFu, 0x000FF7FFu},
    {0x000FC6FEu, 0x000FE3FDu},
};

BOOLEAN NTAPI PsTestProtectedProcessIncompatibility(KPROCESSOR_MODE mode,
                                                    PEPROCESS source,
                                                    PEPROCESS target)
{
  if (source == target || mode == KernelMode)
    return FALSE;
  return !RtlTestProtectedAccess(source->Protection, target->Protection);
}

static BOOLEAN is_parent_process(PEPROCESS caller, PEPROCESS target)
{
  return target->InheritedFromUniqueProcessId == caller->UniqueProcessId &&
         target->CreateTime > caller->CreateTime;
}

static ACCESS_MASK apply_implicit_access(ACCESS_MASK granted, BOOLEAN is_thread)
{
  if (is_thread) {
    if (granted & THREAD_QUERY_INFORMATION)
      granted |= THREAD_QUERY_LIMITED_INFORMATION;
    if (granted & THREAD_SET_INFORMATION)
      granted |= THREAD_SET_LIMITED_INFORMATION;
    if (granted & THREAD_SUSPEND_RESUME)
      granted |= THREAD_RESUME;
  }
  else {
    if ((granted & (PROCESS_VM_OPERATION | PROCESS_VM_WRITE)) ==
            (PROCESS_VM_OPERATION | PROCESS_VM_WRITE) ||
        (granted & PROCESS_QUERY_INFORMATION)) {
      granted |= PROCESS_QUERY_LIMITED_INFORMATION;
    }
    if (granted & PROCESS_SET_INFORMATION)
      granted |= PROCESS_SET_LIMITED_INFORMATION;
  }
  return granted;
}

static NTSTATUS check_ps_open_access(PVOID object, PEPROCESS target,
                                     ACCESS_MASK access, KPROCESSOR_MODE mode,
                                     BOOLEAN is_thread,
                                     ACCESS_MASK *out_granted)
{
  ACCESS_MASK all = is_thread ? THREAD_ALL_ACCESS : PROCESS_ALL_ACCESS;
  if (mode == KernelMode) {
    ACCESS_MASK mapped =
        is_thread ? map_thread_access(access) : map_process_access(access);
    *out_granted = apply_implicit_access(mapped, is_thread);
    return STATUS_SUCCESS;
  }

  PEPROCESS caller = PsCurrentProcess();
  BOOLEAN restricted =
      PsTestProtectedProcessIncompatibility(mode, caller, target);
  ULONG deny = 0;
  if (restricted) {
    UCHAR signer = target->Protection >> 4;
    deny = signer < RTL_NUMBER_OF(g_protected_deny)
               ? (is_thread ? g_protected_deny[signer].ThreadDeny
                            : g_protected_deny[signer].ProcessDeny)
               : (is_thread ? 0x000FF7FFu : 0x000FEFFFu);
    if (is_parent_process(caller, target))
      deny &= ~1u;
  }

  ACCESS_MASK granted = 0;
  if (SeThreadHasPrivilege(SE_DEBUG_PRIVILEGE)) {
    if (access & MAXIMUM_ALLOWED) {
      ACCESS_MASK base = restricted ? (~deny & all) : all;
      ACCESS_MASK explicit_bits = access & ~(ACCESS_MASK)MAXIMUM_ALLOWED;
      ACCESS_MASK mapped = is_thread ? map_thread_access(explicit_bits)
                                     : map_process_access(explicit_bits);
      if (restricted && (mapped & deny))
        return STATUS_ACCESS_DENIED;
      granted = base | mapped;
    }
    else {
      granted =
          is_thread ? map_thread_access(access) : map_process_access(access);
      if (restricted && (granted & deny))
        return STATUS_ACCESS_DENIED;
    }
  }
  else {
    NTSTATUS status = ObCheckOpenAccess(object, access, UserMode, &granted);
    if (!NT_SUCCESS(status))
      return status;
    granted =
        is_thread ? map_thread_access(granted) : map_process_access(granted);
    if (restricted) {
      if (access & MAXIMUM_ALLOWED) {
        ACCESS_MASK explicit_bits = access & ~(ACCESS_MASK)MAXIMUM_ALLOWED;
        ACCESS_MASK mapped = is_thread ? map_thread_access(explicit_bits)
                                       : map_process_access(explicit_bits);
        if (mapped & deny)
          return STATUS_ACCESS_DENIED;
        granted &= ~deny;
        if (!granted)
          return STATUS_ACCESS_DENIED;
      }
      else if (granted & deny) {
        return STATUS_ACCESS_DENIED;
      }
    }
  }

  *out_granted = apply_implicit_access(granted, is_thread);
  return STATUS_SUCCESS;
}

static NTSTATUS open_attributes(POBJECT_ATTRIBUTES attributes, PCLIENT_ID cid,
                                CLIENT_ID *id, ULONG *handle_attributes,
                                KPROCESSOR_MODE mode)
{
  OBJECT_ATTRIBUTES oa;
  *handle_attributes = 0;
  if (!attributes || !NT_SUCCESS(KiCopyFromUser(&oa, attributes, sizeof(oa))))
    return STATUS_ACCESS_VIOLATION;
  if (oa.ObjectName)
    return STATUS_INVALID_PARAMETER_MIX;
  ULONG keep = mode == KernelMode ? (OBJ_INHERIT | OBJ_KERNEL_HANDLE)
                                  : OBJ_INHERIT;
  *handle_attributes = oa.Attributes & keep;
  if (!cid || !NT_SUCCESS(KiCopyFromUser(id, cid, sizeof(*id))))
    return STATUS_INVALID_PARAMETER_MIX;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtOpenProcess(PHANDLE handle, ACCESS_MASK access,
                             POBJECT_ATTRIBUTES attributes, PCLIENT_ID cid)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  CLIENT_ID id;
  ULONG handle_attributes;
  NTSTATUS status = open_attributes(attributes, cid, &id, &handle_attributes,
                                    mode);
  if (!NT_SUCCESS(status))
    return status;
  PEPROCESS process = PspLookupProcess(id.UniqueProcess);
  if (!process)
    return STATUS_INVALID_CID;
  if (id.UniqueThread && (HANDLE)(ULONG_PTR)id.UniqueThread != nullptr) {
    PETHREAD thread = PspLookupThread(id.UniqueThread);
    if (!thread || (PEPROCESS)thread->Tcb.Process != process) {
      if (thread)
        ObDereferenceObject(thread);
      ObDereferenceObject(process);
      return STATUS_INVALID_CID;
    }
    ObDereferenceObject(thread);
  }
  ACCESS_MASK granted = 0;
  status = check_ps_open_access(process, process, access, mode, FALSE,
                                &granted);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(process);
    return status;
  }
  HANDLE h;
  status = ObInsertObject(process, granted, handle_attributes, &h);
  if (NT_SUCCESS(status))
    status = ObStoreHandle(handle, h);
  return status;
}

NTSTATUS NTAPI NtOpenThread(PHANDLE handle, ACCESS_MASK access,
                            POBJECT_ATTRIBUTES attributes, PCLIENT_ID cid)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  CLIENT_ID id;
  ULONG handle_attributes;
  NTSTATUS status = open_attributes(attributes, cid, &id, &handle_attributes,
                                    mode);
  if (!NT_SUCCESS(status))
    return status;
  if (!id.UniqueThread)
    return STATUS_INVALID_CID;
  PETHREAD thread = PspLookupThread(id.UniqueThread);
  if (!thread)
    return STATUS_INVALID_CID;
  PEPROCESS owner = (PEPROCESS)thread->Tcb.Process;
  if (id.UniqueProcess &&
      (HANDLE)(ULONG_PTR)id.UniqueProcess != owner->UniqueProcessId) {
    ObDereferenceObject(thread);
    return STATUS_INVALID_CID;
  }
  ACCESS_MASK granted = 0;
  status = check_ps_open_access(thread, owner, access, mode, TRUE, &granted);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(thread);
    return status;
  }
  HANDLE h;
  status = ObInsertObject(thread, granted, handle_attributes, &h);
  if (NT_SUCCESS(status))
    status = ObStoreHandle(handle, h);
  return status;
}

/*
 * NtGetNextProcess and NtGetNextThread, as ntoskrnl does them. the handle of the caller is cleared first. a
 * process or thread the caller may not open is passed over, any other failure of the open ends the walk, and the end
 * of the list is STATUS_NO_MORE_ENTRIES. attributes a caller may not give are dropped, and those a process or a thread
 * refuses fail the open. processes and threads come in the order they were made, those that ended too, as long as
 * something holds them.
 */
#define NEXT_USER_ATTRIBUTES 0x1DF2
#define NEXT_KERNEL_ATTRIBUTES 0x11FF2
#define NEXT_INVALID_ATTRIBUTES 0xB0 /* OBJ_PERMANENT, OBJ_EXCLUSIVE and OBJ_OPENIF. */
#define GENERIC_BITS (GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE | GENERIC_ALL)

static NTSTATUS clear_out_handle(PHANDLE out, KPROCESSOR_MODE mode)
{
    HANDLE none = nullptr;
    if (mode == UserMode)
        return KiCopyToUser(out, &none, sizeof(none));
    *out = nullptr;
    return STATUS_SUCCESS;
}

static NTSTATUS open_next(PVOID object, ACCESS_MASK access, ULONG attributes,
                          BOOLEAN thread, PHANDLE out)
{
  if (attributes & NEXT_INVALID_ATTRIBUTES)
    return STATUS_INVALID_PARAMETER;
  if (thread && (access & GENERIC_BITS) && !(access & MAXIMUM_ALLOWED)) {
    access = ((access & ~GENERIC_BITS) |
              map_process_access(access & GENERIC_BITS)) &
             THREAD_ALL_ACCESS;
  }
  PEPROCESS owner =
      thread ? (PEPROCESS)((PETHREAD)object)->Tcb.Process : (PEPROCESS)object;
  ACCESS_MASK granted = 0;
  NTSTATUS status = check_ps_open_access(
      object, owner, access, KeGetPreviousMode(), thread, &granted);
  if (!NT_SUCCESS(status))
    return status;
  ObReferenceObject(object);
  HANDLE h;
  status = ObInsertObject(object, granted, attributes, &h);
  if (NT_SUCCESS(status))
    status = ObStoreHandle(out, h);
  return status;
}

/* the process after the one given, or before it, with a reference. the first or the last for none. */
static PEPROCESS next_process(PEPROCESS previous, BOOLEAN reverse)
{
    PEPROCESS found = nullptr;
    ULONG64 s = KiAcquireDispatcherLock();
    PLIST_ENTRY head = PsActiveProcessList();
    PLIST_ENTRY e = previous ? (reverse ? previous->ActiveProcessLinks.Blink : previous->ActiveProcessLinks.Flink)
                             : (reverse ? head->Blink : head->Flink);
    for (; e != head && !found; e = reverse ? e->Blink : e->Flink) {
        PEPROCESS p = CONTAINING_RECORD(e, EPROCESS, ActiveProcessLinks);
        if (ObReferenceObjectSafe(p))
            found = p;
    }
    KiReleaseDispatcherLock(s);
    return found;
}

NTSTATUS NTAPI NtGetNextProcess(HANDLE process_handle, ACCESS_MASK access, ULONG attributes, ULONG flags, PHANDLE out)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    attributes &= mode == UserMode ? NEXT_USER_ATTRIBUTES : NEXT_KERNEL_ATTRIBUTES;
    NTSTATUS status = clear_out_handle(out, mode);
    if (!NT_SUCCESS(status))
        return status;
    if (flags & ~1u)
        return STATUS_INVALID_PARAMETER;
    PEPROCESS previous = nullptr;
    if (process_handle) {
        status = ObReferenceHandle(process_handle, PsProcessTypeObject, mode, (PVOID *)&previous, nullptr);
        if (!NT_SUCCESS(status))
            return status;
    }
    for (;;) {
        PEPROCESS next = next_process(previous, (flags & 1) != 0);
        if (previous)
            ObDereferenceObject(previous);
        previous = next;
        if (!next)
            return STATUS_NO_MORE_ENTRIES;
        status = open_next(next, access, attributes, FALSE, out);
        if (status != STATUS_ACCESS_DENIED) {
            ObDereferenceObject(next);
            return status;
        }
    }
}

/* the thread of the process made after the one given, with a reference, or the first for none. */
static PETHREAD next_thread(PEPROCESS process, PETHREAD previous)
{
    ULONG64 after = previous ? previous->ListSequence : 0;
    PETHREAD found = nullptr;
    ULONG64 s = KiAcquireDispatcherLock();
    for (PLIST_ENTRY e = process->ThreadListHead.Flink; e != &process->ThreadListHead && !found; e = e->Flink) {
        PETHREAD t = CONTAINING_RECORD(e, ETHREAD, ThreadListEntry);
        if (t->ListSequence > after && ObReferenceObjectSafe(t))
            found = t;
    }
    KiReleaseDispatcherLock(s);
    return found;
}

#ifdef __x86_64__
__attribute__((section("PAGE")))
#endif
PETHREAD PsGetNextProcessThread(PEPROCESS process, PETHREAD previous)
{
#ifdef __x86_64__
    ULONG64 took = KiForeignEnter(nullptr, nullptr);
#endif
    PETHREAD next = next_thread(process, previous);
    if (previous)
        ObDereferenceObject(previous);
#ifdef __x86_64__
    KiForeignLeave(took);
#endif
    return next;
}

#ifndef __x86_64__
NTSTATUS PsEnumProcessThreads(PEPROCESS process, NTSTATUS (*callback)(PEPROCESS, PETHREAD, PVOID), PVOID context)
{
    NTSTATUS status = STATUS_SUCCESS;
    PETHREAD thread = nullptr;
    for (;;) {
        thread = PsGetNextProcessThread(process, thread);
        if (!thread)
            break;
        status = callback(process, thread, context);
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(thread);
            break;
        }
    }
    return status;
}
#endif

NTSTATUS NTAPI NtGetNextThread(HANDLE process_handle, HANDLE thread_handle, ACCESS_MASK access, ULONG attributes,
                               ULONG flags, PHANDLE out)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    attributes &= mode == UserMode ? NEXT_USER_ATTRIBUTES : NEXT_KERNEL_ATTRIBUTES;
    NTSTATUS status = clear_out_handle(out, mode);
    if (!NT_SUCCESS(status))
        return status;
    if (flags)
        return STATUS_INVALID_PARAMETER;
    PEPROCESS process;
    status = ObReferenceHandleAccess(process_handle, PROCESS_QUERY_INFORMATION, PsProcessTypeObject, mode,
                                     (PVOID *)&process, "NtGetNextThread");
    if (!NT_SUCCESS(status))
        return status;
    PETHREAD previous = nullptr;
    if (thread_handle) {
        status = ObReferenceHandle(thread_handle, PsThreadTypeObject, mode, (PVOID *)&previous, nullptr);
        if (NT_SUCCESS(status) && (PEPROCESS)previous->Tcb.Process != process) {
            ObDereferenceObject(previous);
            status = STATUS_INVALID_PARAMETER;
        }
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(process);
            return status;
        }
    }
    for (;;) {
        PETHREAD next = next_thread(process, previous);
        if (previous)
            ObDereferenceObject(previous);
        previous = next;
        if (!next) {
            status = STATUS_NO_MORE_ENTRIES;
            break;
        }
        status = open_next(next, access, attributes, TRUE, out);
        if (status != STATUS_ACCESS_DENIED) {
            ObDereferenceObject(next);
            break;
        }
    }
    ObDereferenceObject(process);
    return status;
}

/*
 * the windows subsystem process of the interactive session. windows 11 runs a csrss.exe there, which owns the window
 * of the desktop: the process list shows it, and a program finds its ids through the window but opens neither the
 * process nor its threads, whose descriptors let the system alone in, c0000022 at any access. here win32k is the
 * whole subsystem, so the entry is made by the kernel and its one thread waits for ever, as the desktop thread does
 * most of the time.
 */
PEPROCESS PsSubsystemProcess;
PEPROCESS PsCsrssSession0Process;
PEPROCESS PsSmssProcess;
PEPROCESS PsWininitProcess;
PEPROCESS PsWinlogonProcess;
PEPROCESS PsDwmProcess;
PEPROCESS PsFontDrvHost0Process;
PEPROCESS PsFontDrvHost1Process;
PEPROCESS PsSecureSystemProcess;
PEPROCESS PsRegistryProcess;
PEPROCESS PsMemCompressionProcess;
ULONG64 VslSecureKernelPages;
ULONG64 PsRegistryWorkingSetPages;
static PETHREAD g_subsystem_thread;
static PETHREAD g_registry_threads[4];
static PETHREAD g_compression_threads[2];
static KEVENT g_registry_idle_event;

static void NTAPI registry_thread(PVOID context)
{
  for (;;) {
    KeWaitForSingleObject(&g_registry_idle_event, Executive, KernelMode, FALSE,
                          nullptr);
  }
}

/* each process made here owns its primary token. the shared one stays when no copy can be made. */
static void assign_boot_token(PEPROCESS proc, ULONG session)
{
  SepAssignSystemToken(proc, session);
  if (!proc->Token) {
    proc->Token = PsInitialSystemProcess->Token;
    if (proc->Token)
      ObReferenceObject(proc->Token);
  }
}

static PEPROCESS start_boot_user(PCWSTR image_path, PCWSTR cmdline,
                                 PEPROCESS parent, struct _TOKEN *token,
                                 UCHAR protection, SCHAR base_prio,
                                 UCHAR prio_class, BOOLEAN suspended,
                                 PETHREAD *out_thread)
{
  PEPROCESS proc = nullptr;
  if (!token)
    return nullptr;
  NTSTATUS status = PsStartBootProcess(image_path, cmdline, parent, token,
                                       protection, base_prio, prio_class,
                                       suspended, &proc, out_thread);
  ObDereferenceObject(token);
  return NT_SUCCESS(status) ? proc : nullptr;
}

void PspCreateSubsystemProcess(void)
{
    /* owner and group the system, and one ace that gives it everything. */
    static const UCHAR system_only[] = {
        0x01, 0x00, 0x04, 0x80, 0x14, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00,
        0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x12, 0x00, 0x00, 0x00,
        0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x12, 0x00, 0x00, 0x00,
        0x02, 0x00, 0x1c, 0x00, 0x01, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x14, 0x00, 0xff, 0xff, 0x1f, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x12, 0x00, 0x00, 0x00,
    };
    if (VslIsVsmEnabled() && !PsSecureSystemProcess) {
      PEPROCESS secure = nullptr;
      if (NT_SUCCESS(PspCreateProcessObject(nullptr, &secure))) {
        secure->InheritedFromUniqueProcessId = (HANDLE)4;
        secure->SystemProcess = TRUE;
        secure->Protection = 0x72;
        secure->SessionId = 0;
        secure->Pcb.BasePriority = 8;
        secure->PriorityClass = PROCESS_PRIORITY_CLASS_NORMAL;
        secure->DefaultHardErrorMode = 1;
        assign_boot_token(secure, 0);
        memcpy(secure->ImageFileName, "Secure System", 14);
        SD_BLOB *secure_sd = nullptr;
        if (NT_SUCCESS(SeSdFromBytes(system_only, sizeof(system_only),
                                     &secure_sd))) {
          ObAttachSecurity(secure, secure_sd);
        }
        VslRegisterSecureSystemProcess(secure);
        SIZE_T sk_pages = MmGetTotalPages() >> 8;
        if (sk_pages < 4096)
          sk_pages = 4096;
        if (sk_pages > 32768)
          sk_pages = 32768;
        VslSecureKernelPages = (ULONG64)sk_pages;
        PsSecureSystemProcess = secure;
      }
    }
    KeInitializeEvent(&g_registry_idle_event, NotificationEvent, FALSE);
    if (!PsRegistryProcess) {
      PEPROCESS reg = nullptr;
      if (NT_SUCCESS(PspCreateProcessObject(nullptr, &reg))) {
        reg->InheritedFromUniqueProcessId = (HANDLE)4;
        reg->SystemProcess = TRUE;
        reg->Protection = 0x72;
        reg->SessionId = 0;
        reg->Pcb.BasePriority = 8;
        reg->PriorityClass = PROCESS_PRIORITY_CLASS_NORMAL;
        reg->DefaultHardErrorMode = 1;
        assign_boot_token(reg, 0);
        memcpy(reg->ImageFileName, "Registry", 9);
        SD_BLOB *reg_sd = nullptr;
        if (NT_SUCCESS(SeSdFromBytes(system_only, sizeof(system_only),
                                     &reg_sd))) {
          ObAttachSecurity(reg, reg_sd);
        }
        for (ULONG i = 0; i < RTL_NUMBER_OF(g_registry_threads); i++) {
          PETHREAD rt = nullptr;
          if (NT_SUCCESS(PspCreateThread(reg, TRUE, registry_thread, nullptr,
                                         &rt))) {
            SD_BLOB *tsd = nullptr;
            if (NT_SUCCESS(SeSdFromBytes(system_only, sizeof(system_only),
                                         &tsd))) {
              ObAttachSecurity(rt, tsd);
            }
            KiStartThread(&rt->Tcb);
            g_registry_threads[i] = rt;
          }
        }
        SIZE_T reg_pages = MmGetTotalPages() >> 7;
        if (reg_pages < 4096)
          reg_pages = 4096;
        if (reg_pages > 24576)
          reg_pages = 24576;
        PsRegistryWorkingSetPages = (ULONG64)reg_pages;
        PsRegistryProcess = reg;
      }
    }
    if (!PsMemCompressionProcess) {
      PEPROCESS mc = nullptr;
      if (NT_SUCCESS(PspCreateProcessObject(nullptr, &mc))) {
        mc->InheritedFromUniqueProcessId = (HANDLE)4;
        mc->SystemProcess = TRUE;
        mc->Protection = 0x72;
        mc->SessionId = 0;
        mc->Pcb.BasePriority = 8;
        mc->PriorityClass = PROCESS_PRIORITY_CLASS_NORMAL;
        mc->DefaultHardErrorMode = 1;
        assign_boot_token(mc, 0);
        memcpy(mc->ImageFileName, "MemCompression", 15);
        SD_BLOB *mc_sd = nullptr;
        if (NT_SUCCESS(SeSdFromBytes(system_only, sizeof(system_only),
                                     &mc_sd))) {
          ObAttachSecurity(mc, mc_sd);
        }
        /* the store manager's workers on windows. a process without a thread reads as one that has exited. */
        for (ULONG i = 0; i < RTL_NUMBER_OF(g_compression_threads); i++) {
          PETHREAD ct = nullptr;
          if (NT_SUCCESS(PspCreateThread(mc, TRUE, registry_thread, nullptr,
                                         &ct))) {
            SD_BLOB *tsd = nullptr;
            if (NT_SUCCESS(SeSdFromBytes(system_only, sizeof(system_only),
                                         &tsd))) {
              ObAttachSecurity(ct, tsd);
            }
            KiStartThread(&ct->Tcb);
            g_compression_threads[i] = ct;
          }
        }
        PsMemCompressionProcess = mc;
      }
    }
    EtwStartAutoLoggers();
    static const WCHAR smss_img[] = L"C:\\Windows\\System32\\smss.exe";
    static const WCHAR csrss_img[] = L"C:\\Windows\\System32\\csrss.exe";
    static const WCHAR wininit_img[] = L"C:\\Windows\\System32\\wininit.exe";
    static const WCHAR winlogon_img[] = L"C:\\Windows\\System32\\winlogon.exe";
    static const WCHAR fontdrv_img[] =
        L"C:\\Windows\\System32\\fontdrvhost.exe";
    static const WCHAR dwm_img[] = L"C:\\Windows\\System32\\dwm.exe";
    static const WCHAR csrss_cmd[] =
        L"%SystemRoot%\\system32\\csrss.exe ObjectDirectory=\\Windows "
        L"SharedSection=1024,20480,768 Windows=On SubSystemType=Windows "
        L"ServerDll=basesrv,1 ServerDll=winsrv:UserServerDllInitialization,3 "
        L"ServerDll=sxssrv,4 ProfileControl=Off MaxRequestThreads=16";

    PsSmssProcess = start_boot_user(
        smss_img, L"\\SystemRoot\\System32\\smss.exe", PsInitialSystemProcess,
        SepCreateSystemToken(0), 0x61, 11, PROCESS_PRIORITY_CLASS_NORMAL,
        FALSE, nullptr);

    PETHREAD smss_s0_thread = nullptr;
    PEPROCESS smss_s0 = start_boot_user(
        smss_img, L"\\SystemRoot\\System32\\smss.exe 00000000",
        PsSmssProcess ? PsSmssProcess : PsInitialSystemProcess,
        SepCreateSystemToken(0), 0x61, 11, PROCESS_PRIORITY_CLASS_NORMAL,
        TRUE, &smss_s0_thread);
    HANDLE smss_s0_pid = smss_s0 ? smss_s0->UniqueProcessId : nullptr;
    PEPROCESS s0_parent = smss_s0 ? smss_s0 : PsSmssProcess;
    PsCsrssSession0Process = start_boot_user(
        csrss_img, csrss_cmd, s0_parent, SepCreateSystemToken(0), 0x61, 13,
        PROCESS_PRIORITY_CLASS_HIGH, FALSE, nullptr);
    PsWininitProcess = start_boot_user(
        wininit_img, L"wininit.exe", s0_parent, SepCreateSystemToken(0), 0x61,
        13, PROCESS_PRIORITY_CLASS_HIGH, FALSE, nullptr);

    PETHREAD smss_s1_thread = nullptr;
    PEPROCESS smss_s1 = start_boot_user(
        smss_img, L"\\SystemRoot\\System32\\smss.exe 00000001",
        PsSmssProcess ? PsSmssProcess : PsInitialSystemProcess,
        SepCreateSystemToken(0), 0x61, 11, PROCESS_PRIORITY_CLASS_NORMAL,
        TRUE, &smss_s1_thread);
    HANDLE smss_s1_pid = smss_s1 ? smss_s1->UniqueProcessId : nullptr;
    PEPROCESS s1_parent = smss_s1 ? smss_s1 : PsSmssProcess;
    PsSubsystemProcess = start_boot_user(
        csrss_img, csrss_cmd, s1_parent, SepCreateSystemToken(1), 0x61, 13,
        PROCESS_PRIORITY_CLASS_HIGH, FALSE, &g_subsystem_thread);
    PsWinlogonProcess = start_boot_user(
        winlogon_img, L"winlogon.exe", s1_parent, SepCreateSystemToken(1),
        0x00, 13, PROCESS_PRIORITY_CLASS_HIGH, FALSE, nullptr);

    PsFontDrvHost0Process = start_boot_user(
        fontdrv_img, L"\"fontdrvhost.exe\"",
        PsWininitProcess ? PsWininitProcess : PsInitialSystemProcess,
        SepCreateFontDriverToken(0), 0x00, 8, PROCESS_PRIORITY_CLASS_NORMAL,
        FALSE, nullptr);
    PsFontDrvHost1Process = start_boot_user(
        fontdrv_img, L"\"fontdrvhost.exe\"",
        PsWinlogonProcess ? PsWinlogonProcess : PsInitialSystemProcess,
        SepCreateFontDriverToken(1), 0x00, 8, PROCESS_PRIORITY_CLASS_NORMAL,
        FALSE, nullptr);
    PsDwmProcess = start_boot_user(
        dwm_img, L"\"dwm.exe\"",
        PsWinlogonProcess ? PsWinlogonProcess : PsInitialSystemProcess,
        SepCreateDwmToken(1), 0x00, 13, PROCESS_PRIORITY_CLASS_HIGH, FALSE,
        nullptr);

    LARGE_INTEGER smss_wait = {.QuadPart = -5000000ll};
    if (smss_s0_thread) {
      PspResumeThread(smss_s0_thread);
      ObDereferenceObject(smss_s0_thread);
    }
    if (smss_s1_thread) {
      PspResumeThread(smss_s1_thread);
      ObDereferenceObject(smss_s1_thread);
    }
    if (smss_s0) {
      KeWaitForSingleObject(&smss_s0->ExitEvent, Executive, KernelMode, FALSE,
                            &smss_wait);
      ObDereferenceObject(smss_s0);
      if (smss_s0_pid)
        PspReserveId(smss_s0_pid);
    }
    if (smss_s1) {
      KeWaitForSingleObject(&smss_s1->ExitEvent, Executive, KernelMode, FALSE,
                            &smss_wait);
      ObDereferenceObject(smss_s1);
      if (smss_s1_pid)
        PspReserveId(smss_s1_pid);
    }

    PEPROCESS boot_procs[] = {
      PsSmssProcess,         PsCsrssSession0Process, PsWininitProcess,
      PsSubsystemProcess,    PsWinlogonProcess,      PsFontDrvHost0Process,
      PsFontDrvHost1Process, PsDwmProcess,
    };
    for (ULONG wait_ms = 0; wait_ms < 500; wait_ms++) {
      BOOLEAN pending = FALSE;
      for (ULONG i = 0; i < RTL_NUMBER_OF(boot_procs); i++) {
        if (boot_procs[i] && MiUserShadowExePending(boot_procs[i])) {
          pending = TRUE;
          break;
        }
      }
      if (!pending)
        break;
      LARGE_INTEGER tick = {.QuadPart = -10000ll};
      KeDelayExecutionThread(KernelMode, FALSE, &tick);
    }

    SD_BLOB *sd = nullptr;
    if (NT_SUCCESS(SeSdFromBytes(system_only, sizeof(system_only), &sd)))
      ObAttachSecurity(PsInitialSystemProcess, sd);
}

/* the process and the thread that own the window of the desktop. */
void NTAPI PsQuerySubsystemIds(PHANDLE process, PHANDLE thread)
{
    *process = PsSubsystemProcess ? PsSubsystemProcess->UniqueProcessId : nullptr;
    *thread = g_subsystem_thread ? g_subsystem_thread->Cid.UniqueThread : nullptr;
}

static PVOID process_wait_object(PVOID object)
{
    return &((PEPROCESS)object)->Pcb.Header;
}

static PVOID thread_wait_object(PVOID object)
{
    return &((PETHREAD)object)->Tcb.Header;
}

void PspThreadDelete(PVOID object);

void PsInitialize(void)
{
    extern FAST_MUTEX PspSharedSlotLock;
    ExInitializeFastMutex(&PspSharedSlotLock);
    PspInitializePebBlocks();
    PspSxsInitialize();
    InitializeListHead(&PsActiveProcessHead);
    g_cid_capacity = 65536 / 4;
    g_cid_table = ExAllocatePool2(POOL_FLAG_NON_PAGED, g_cid_capacity * sizeof(PVOID), KI_TAG('P', 's', 'C', 'i'));
    g_cid_next = ExAllocatePool2(POOL_FLAG_NON_PAGED, g_cid_capacity * sizeof(USHORT), KI_TAG('P', 's', 'C', 'n'));
    g_win_cid_table = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*g_win_cid_table), KI_TAG('P', 's', 'C', 't'));
    g_win_cid_l1 = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, KI_TAG('P', 's', 'C', '1'));
    g_win_cid_l0 = ExAllocatePool2(POOL_FLAG_NON_PAGED, g_cid_capacity * sizeof(PSP_WIN_CID_ENTRY), KI_TAG('P', 's', 'C', '0'));
    if (g_win_cid_table && g_win_cid_l1 && g_win_cid_l0) {
      g_win_cid_table->NextHandleNeedingPool = g_cid_capacity * 4u;
      g_win_cid_table->TableCode = (ULONG64)(ULONG_PTR)g_win_cid_l1 | 1ull;
      InitializeListHead(&g_win_cid_table->HandleTableList);
      ULONG buckets = g_cid_capacity / 256u;
      for (ULONG b = 0; b < buckets; b++)
        g_win_cid_l1[b] = (ULONG64)(ULONG_PTR)(g_win_cid_l0 + b * 256u);
    }

    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = PROCESS_ALL_ACCESS;
    init.DeleteProcedure = process_delete;
    init.CloseProcedure = process_close;
    init.ImplyAccess = imply_process_access;
    init.WaitObject = process_wait_object;
    ObSetGenericMapping(&init, 0x20410, 0x20BEA, 0x121001, 0x1FFFFF);
    PsProcessTypeObject = ObCreateObjectType(L"Process", &init);
    init.CloseProcedure = nullptr;
    init.ImplyAccess = imply_thread_access;
    init.ValidAccessMask = THREAD_ALL_ACCESS;
    init.DeleteProcedure = PspThreadDelete;
    init.WaitObject = thread_wait_object;
    ObSetGenericMapping(&init, 0x20048, 0x20437, 0x121800, 0x1FFFFF);
    PsThreadTypeObject = ObCreateObjectType(L"Thread", &init);
    PspInitializeJobs();

    /* the system process owns kernel handles and system threads. */
    PEPROCESS system;
    ObCreateObject(PsProcessTypeObject, nullptr, KernelMode, sizeof(EPROCESS), (PVOID *)&system);
    memset(system, 0, sizeof(*system));
    system->Pcb.Header.Type = ProcessObject;
    InitializeListHead(&system->Pcb.Header.WaitListHead);
    InitializeListHead(&system->Pcb.ThreadListHead);
    InitializeListHead(&system->ThreadListHead);
    ObInitializeHandleTable(&system->HandleTable);
    system->HandleTable.QuotaProcess = system;
    system->HandleTable.UniqueProcessId = 4u;
    system->ObjectTable = &system->HandleTable;
    system->SystemProcess = TRUE;
    system->Protection = 0x72;
    system->Pcb.BasePriority = 8;
    system->PriorityClass = PROCESS_PRIORITY_CLASS_NORMAL;
    system->UniqueProcessId = (HANDLE)4;
    /* the system process is as old as the boot. */
    system->CreateTime = HalBootInfo->boot_filetime;
    g_cid_table[1] = system;
    win_cid_set(1, system);
    memcpy(system->ImageFileName, "System", 7);
    /* the mode every process starts from: hard errors raise their box. the win32 side shows the bit inverted. */
    system->DefaultHardErrorMode = 1;
    g_system_root = MiCreateSystemRoot();
    system->Pcb.DirectoryTableBase = g_system_root;
    /* the user half of the system root is the system process's own, where drivers map views as on windows. */
    ExInitializeFastMutex(&system->AddressSpace.Lock);
    ExInitializeFastMutex(&system->AddressSpace.ShadowLock);
    system->AddressSpace.CreationLock = &system->AddressCreationLock;
    system->AddressSpace.RootPhys = g_system_root;
    system->AddressSpace.Root = HalPhysmap(g_system_root);
    MiMapSharedPages(&system->AddressSpace);
    KeInitializeEvent(&system->ExitEvent, NotificationEvent, FALSE);
    InsertTailList(PsActiveProcessList(), &system->ActiveProcessLinks);
    PsInitialSystemProcess = system;
    PsIdleProcess = system;
    KiSwitchAddressSpace(&system->Pcb);
    /* its first handle is itself, as on windows. */
    HANDLE self;
    ObCreateHandle(system, system, PROCESS_ALL_ACCESS, OBJ_KERNEL_HANDLE, &self);

    PsInitializeIdleThread();
}

typedef struct _PROCESS_STATE_CHANGE {
  PEPROCESS Process;
  BOOLEAN Active;
} PROCESS_STATE_CHANGE;

static POBJECT_TYPE g_proc_state_type;
static POBJECT_TYPE g_activity_ref_type;
static EX_PUSH_LOCK g_proc_state_lock;

static void proc_state_delete(PVOID obj)
{
  PROCESS_STATE_CHANGE *sc = (PROCESS_STATE_CHANGE *)obj;
  if (sc->Process)
    ObDereferenceObject(sc->Process);
}

static POBJECT_TYPE ensure_proc_state_type(void)
{
  POBJECT_TYPE t = __atomic_load_n(&g_proc_state_type, __ATOMIC_ACQUIRE);
  if (t)
    return t;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_proc_state_lock);
  t = g_proc_state_type;
  if (!t) {
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = STANDARD_RIGHTS_ALL | 0xFFFF;
    init.DeleteProcedure = proc_state_delete;
    ObSetGenericMapping(&init, STANDARD_RIGHTS_READ, STANDARD_RIGHTS_WRITE,
                        STANDARD_RIGHTS_EXECUTE, STANDARD_RIGHTS_ALL | 0xFFFF);
    t = ObCreateObjectType(L"ProcessStateChange", &init);
    __atomic_store_n(&g_proc_state_type, t, __ATOMIC_RELEASE);
  }
  ExfReleasePushLockExclusive(&g_proc_state_lock);
  KeLeaveCriticalRegion();
  return t;
}

static POBJECT_TYPE ensure_activity_ref_type(void)
{
  POBJECT_TYPE t = __atomic_load_n(&g_activity_ref_type, __ATOMIC_ACQUIRE);
  if (t)
    return t;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&g_proc_state_lock);
  t = g_activity_ref_type;
  if (!t) {
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = STANDARD_RIGHTS_ALL | 0xFFFF;
    init.DeleteProcedure = proc_state_delete;
    ObSetGenericMapping(&init, STANDARD_RIGHTS_READ, STANDARD_RIGHTS_WRITE,
                        STANDARD_RIGHTS_EXECUTE, STANDARD_RIGHTS_ALL | 0xFFFF);
    t = ObCreateObjectType(L"ActivityReference", &init);
    __atomic_store_n(&g_activity_ref_type, t, __ATOMIC_RELEASE);
  }
  ExfReleasePushLockExclusive(&g_proc_state_lock);
  KeLeaveCriticalRegion();
  return t;
}

NTSTATUS NTAPI NtCreateProcessStateChange(PHANDLE handle, ACCESS_MASK access,
                                          POBJECT_ATTRIBUTES attributes,
                                          HANDLE process_handle, ULONG64 flags)
{
  if (!handle || flags)
    return STATUS_INVALID_PARAMETER;
  POBJECT_TYPE type = ensure_proc_state_type();
  if (!type)
    return STATUS_INSUFFICIENT_RESOURCES;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  PEPROCESS process = nullptr;
  NTSTATUS status = PsReferenceProcessHandle(process_handle,
                                             PROCESS_SUSPEND_RESUME, &process);
  if (!NT_SUCCESS(status))
    return status;

  OBJECT_ATTRIBUTES oa;
  UNICODE_STRING name = {};
  status = ObCaptureObjectAttributes(attributes, &oa, &name);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(process);
    return status;
  }

  PROCESS_STATE_CHANGE *sc = nullptr;
  status = ObCreateObject(type, attributes ? &oa : nullptr, mode, sizeof(*sc),
                          (PVOID *)&sc);
  if (!NT_SUCCESS(status)) {
    KiFreeCapturedString(&name);
    ObDereferenceObject(process);
    return status;
  }
  sc->Process = process;
  sc->Active = FALSE;

  HANDLE h = nullptr;
  ACCESS_MASK granted = access ? access : (STANDARD_RIGHTS_ALL | 0xFFFF);
  status = ObInsertObjectNamed(sc, attributes ? &oa : nullptr, granted, mode,
                               &h);
  KiFreeCapturedString(&name);
  if (NT_SUCCESS(status))
    status = ObStoreHandle(handle, h);
  return status;
}

NTSTATUS NTAPI NtChangeProcessState(HANDLE state_handle, HANDLE process_handle,
                                    ULONG action, PVOID ext_info,
                                    SIZE_T ext_len, ULONG64 flags)
{
  (void)ext_info;
  (void)ext_len;
  if (flags)
    return STATUS_INVALID_PARAMETER;
  POBJECT_TYPE type = ensure_proc_state_type();
  if (!type)
    return STATUS_INVALID_HANDLE;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  PROCESS_STATE_CHANGE *sc = nullptr;
  NTSTATUS status = ObReferenceHandleFor(state_handle, 0, type, mode,
                                         (PVOID *)&sc);
  if (!NT_SUCCESS(status))
    return status;

  PEPROCESS target = nullptr;
  status = PsReferenceProcessHandle(process_handle, PROCESS_SUSPEND_RESUME,
                                    &target);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(sc);
    return status;
  }
  if (target != sc->Process) {
    ObDereferenceObject(target);
    ObDereferenceObject(sc);
    return STATUS_INVALID_PARAMETER;
  }
  ObDereferenceObject(target);

  if (action == 0) {
    if (!sc->Active) {
      sc->Active = TRUE;
      status = NtSuspendProcess(process_handle);
    }
  }
  else if (action == 1) {
    if (sc->Active) {
      sc->Active = FALSE;
      status = NtResumeProcess(process_handle);
    }
  }
  else {
    status = STATUS_INVALID_PARAMETER;
  }

  ObDereferenceObject(sc);
  return status;
}

NTSTATUS NTAPI NtAcquireProcessActivityReference(PHANDLE activity_ref,
                                                 HANDLE parent_process,
                                                 ULONG flags)
{
  if (!activity_ref || flags > 1)
    return STATUS_INVALID_PARAMETER;
  POBJECT_TYPE type = ensure_activity_ref_type();
  if (!type)
    return STATUS_INSUFFICIENT_RESOURCES;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  PEPROCESS process = nullptr;
  NTSTATUS status = PsReferenceProcessHandle(parent_process,
                                             PROCESS_QUERY_LIMITED_INFORMATION,
                                             &process);
  if (!NT_SUCCESS(status))
    return status;

  PROCESS_STATE_CHANGE *ref = nullptr;
  status = ObCreateObject(type, nullptr, mode, sizeof(*ref), (PVOID *)&ref);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(process);
    return status;
  }
  ref->Process = process;
  ref->Active = TRUE;

  HANDLE h = nullptr;
  status = ObInsertObject(ref, STANDARD_RIGHTS_ALL | 0xFFFF, 0, &h);
  if (NT_SUCCESS(status))
    status = ObStoreHandle(activity_ref, h);
  return status;
}
