/*
 * win32k entry point, the user lock, per process and per thread state,
 * atoms and small helpers.
 */
#include "win32k.h"

#define W32K_TAG W32_TAG('W', '3', '2', 'k')

#ifndef __x86_64__
void Win32kInitializeServices(PKSERVICE_DESCRIPTOR table);
extern ULONG Win32kServiceCount;

static KSERVICE_DESCRIPTOR g_services[2048];
#endif

/* x64 code using floating point refers to it, as with msvc. */
#ifdef __x86_64__
int _fltused = 0x9875;
#endif
LIST_ENTRY W32Processes = {&W32Processes, &W32Processes};
static LIST_ENTRY g_threads = {&g_threads, &g_threads};

/* ------------------------------------------------------------------ memory */

void *W32Alloc(SIZE_T size)
{
    void *p = ExAllocatePool2(POOL_FLAG_NON_PAGED, size ? size : 1, W32K_TAG);
    if (p)
        memset(p, 0, size);
    return p;
}

void W32Free(void *p)
{
    if (p)
        ExFreePool(p);
}

PWSTR W32StrDup(PCWSTR s, SIZE_T chars)
{
    PWSTR copy = W32Alloc((chars + 1) * sizeof(WCHAR));
    if (copy && chars)
        memcpy(copy, s, chars * sizeof(WCHAR));
    return copy;
}

/* rtl hooks used by the shared string code. */
PVOID MimeRtlAllocate(SIZE_T size)
{
    return W32Alloc(size);
}

void MimeRtlFree(PVOID p)
{
    W32Free(p);
}

NTSTATUS W32CaptureString(PUNICODE_STRING user, PWSTR *out, SIZE_T *chars)
{
    UNICODE_STRING s;
    *out = nullptr;
    if (chars)
        *chars = 0;
    if (!user)
        return STATUS_SUCCESS;
    if (!NT_SUCCESS(MimeCopyFromUser(&s, user, sizeof(s))))
        return STATUS_ACCESS_VIOLATION;
    SIZE_T n = s.Length / sizeof(WCHAR);
    PWSTR copy = W32Alloc((n + 1) * sizeof(WCHAR));
    if (!copy)
        return STATUS_NO_MEMORY;
    if (n && !NT_SUCCESS(MimeCopyFromUser(copy, s.Buffer, n * sizeof(WCHAR)))) {
        W32Free(copy);
        return STATUS_ACCESS_VIOLATION;
    }
    *out = copy;
    if (chars)
        *chars = n;
    return STATUS_SUCCESS;
}

/*
 * UserSetLastError of win32kbase: the error goes in the teb, and for a 32-bit program in the teb of its 32-bit
 * code too, 0x2000 further, where its LastErrorValue is at 0x34.
 */
void W32SetLastError(ULONG error)
{
    PUCHAR teb = PsGetCurrentThreadTeb();
    if (!teb)
        return;
    MimeCopyToUser(teb + FIELD_OFFSET(TEB, LastErrorValue), &error, sizeof(error));
    if (PsGetProcessWow64Process(PsGetCurrentProcess()))
        MimeCopyToUser(teb + 0x2000 + 0x34, &error, sizeof(error));
}

DWORD W32TickCount(void)
{
    return NtGetTickCount();
}

/* ------------------------------------------------------------------ the user lock */

static KEVENT g_lock_event;
static PKTHREAD volatile g_lock_owner;
static ULONG g_lock_depth;
static volatile LONG g_lock_waiters;

#ifdef __x86_64__
NTKERNELAPI PVOID *NTAPI
MiGetWin32kLeaveCritCallback(PVOID base_api_set_table);
NTKERNELAPI ULONG NTAPI PsGetProcessSessionIdEx(PEPROCESS process);
PVOID NTAPI W32GetSessionStateForSession(ULONG session);

static PVOID g_base_apiset_table;
static PKTHREAD volatile g_leave_cb_active[16];

static void init_base_apiset_table(void)
{
  PUCHAR tbl = W32Alloc(0x60u);
  PVOID sub18 = W32Alloc(0x1000u);
  PVOID sub30 = W32Alloc(0x2000u);
  if (!tbl || !sub18 || !sub30)
    return;
  *(PVOID *)(tbl + 0x18u) = sub18;
  *(PVOID *)(tbl + 0x30u) = sub30;
  __atomic_store_n(&g_base_apiset_table, tbl, __ATOMIC_RELEASE);
  for (ULONG s = 0; s < 2u; s++) {
    PUCHAR state = (PUCHAR)W32GetSessionStateForSession(s);
    if (state)
      __atomic_store_n((PVOID *)(state + 0x98u), tbl, __ATOMIC_RELEASE);
  }
}

static PVOID current_base_apiset_table(void)
{
  ULONG session = PsGetProcessSessionIdEx(PsGetCurrentProcess());
  if (session < 2u) {
    PUCHAR state = (PUCHAR)W32GetSessionStateForSession(session);
    if (state) {
      PVOID tbl = __atomic_load_n((PVOID *)(state + 0x98u), __ATOMIC_ACQUIRE);
      if (tbl)
        return tbl;
    }
  }
  return __atomic_load_n(&g_base_apiset_table, __ATOMIC_ACQUIRE);
}

static void dispatch_leave_crit_callback(PKTHREAD self)
{
  if (KeGetCurrentIrql() >= DISPATCH_LEVEL)
    return;
  PVOID *slot = MiGetWin32kLeaveCritCallback(current_base_apiset_table());
  if (!slot)
    return;
  PVOID fn = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
  if (!fn || (ULONG_PTR)fn <= 0xFFFF800000000000ull || !MmIsAddressValid(fn))
    return;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_leave_cb_active); i++) {
    if (__atomic_load_n(&g_leave_cb_active[i], __ATOMIC_ACQUIRE) == self)
      return;
  }
  ULONG claimed = RTL_NUMBER_OF(g_leave_cb_active);
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_leave_cb_active); i++) {
    PKTHREAD expected = nullptr;
    if (__atomic_compare_exchange_n(&g_leave_cb_active[i], &expected, self,
                                    FALSE, __ATOMIC_ACQ_REL,
                                    __ATOMIC_RELAXED)) {
      claimed = i;
      break;
    }
  }
  if (claimed == RTL_NUMBER_OF(g_leave_cb_active))
    return;
  ((void(NTAPI *)(void))fn)();
  __atomic_store_n(&g_leave_cb_active[claimed], nullptr, __ATOMIC_RELEASE);
}
#endif

void UserEnter(void)
{
    PKTHREAD self = KeGetCurrentThread();
    if (g_lock_owner == self) {
        g_lock_depth++;
        return;
    }
    for (;;) {
        PKTHREAD expected = nullptr;
        if (__atomic_compare_exchange_n(&g_lock_owner, &expected, self, FALSE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            break;
        __atomic_add_fetch(&g_lock_waiters, 1, __ATOMIC_RELAXED);
        /* recheck after announcing ourselves, then sleep until a release. */
        expected = nullptr;
        if (__atomic_compare_exchange_n(&g_lock_owner, &expected, self, FALSE, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            __atomic_sub_fetch(&g_lock_waiters, 1, __ATOMIC_RELAXED);
            break;
        }
        KeWaitForSingleObject(&g_lock_event, Executive, KernelMode, FALSE, nullptr);
        __atomic_sub_fetch(&g_lock_waiters, 1, __ATOMIC_RELAXED);
    }
    g_lock_depth = 1;
}

void UserLeave(void)
{
  PKTHREAD self = KeGetCurrentThread();
  if (g_lock_owner != self)
    KeBugCheckEx(0x000000E3, 0x55534552, 0, 0, 0);
  if (g_lock_depth == 1) {
    DcAttrFlush();
    DeskSync();
  }
  if (--g_lock_depth)
    return;
  __atomic_store_n(&g_lock_owner, nullptr, __ATOMIC_RELEASE);
  if (__atomic_load_n(&g_lock_waiters, __ATOMIC_RELAXED))
    KeSetEvent(&g_lock_event, 0, FALSE);
#ifdef __x86_64__
  dispatch_leave_crit_callback(self);
#endif
}

ULONG UserLeaveAll(void)
{
    if (g_lock_owner != KeGetCurrentThread())
        return 0;
    ULONG depth = g_lock_depth;
    g_lock_depth = 1;
    UserLeave();
    return depth;
}

void UserReenter(ULONG depth)
{
    if (!depth)
        return;
    UserEnter();
    g_lock_depth = depth;
}


BOOLEAN UserIsOwner(void)
{
    return g_lock_owner == KeGetCurrentThread();
}

/* ------------------------------------------------------------------ atoms */

typedef struct ATOM_ENTRY {
    PWSTR Name;
    ULONG Refs;
} ATOM_ENTRY;

#define ATOM_BASE 0xC000
#define MAX_ATOMS 4096
static ATOM_ENTRY g_atoms[MAX_ATOMS];

/*
 * the atoms windows 11 has from its start, 0xc001 on, read with GetClipboardFormatName: user32 compares the atoms of
 * its classes with the ones the server information names, and gives some of them to properties.
 */
static const PCWSTR g_boot_atoms[] = {
    L"USER32", L"ObjectLink", L"OwnerLink", L"Native", L"Binary", L"FileName", L"FileNameW", L"NetworkName",
    L"DataObject", L"Embedded Object", L"Embed Source", L"Custom Link Source", L"Link Source", L"Object Descriptor",
    L"Link Source Descriptor", L"OleDraw", L"PBrush", L"MSDraw", L"Ole Private Data", L"Screen Picture",
    L"OleClipboardPersistOnFlush", L"MoreOlePrivateData", L"AdditionalFGBoostProp", L"Button", L"Edit",
    L"Static", L"ListBox", L"ScrollBar", L"ComboBox", L"MDIClient", L"ComboLBox", L"DDEMLEvent", L"DDEMLMom",
    L"DMGClass", L"DDEMLAnsiClient", L"DDEMLUnicodeClient", L"DDEMLAnsiServer", L"DDEMLUnicodeServer", L"IME",
    L"Ghost", L"SHELLHOOK", L"SysFrostedWindow", L"SysCP", L"SysDT", L"SysQOS", L"SysDDEI", L"SysWNDO", L"SysIMEL",
    L"SysLayer", L"SysDispAffinity", L"SysSwapChain", L"SysDCompHwndTargets", L"SysVisRgnTracker",
    L"SysDCompHwndBitmap", L"SysCompositionInputQueue", L"SysWndMargin", L"ACTIVATESHELLWINDOW",
    L"OTHERWINDOWCREATED", L"OTHERWINDOWDESTROYED", L"Message", L"SysShadow", L"OleMainThreadWndClass",
    L"FlashWState", L"SysTouchFlags", L"MicrosoftWindowsTargetingWindow", L"SysFeedbackSettings",
    L"ShutdownBlockingReason", L"BrokeredForeground", L"MiPFlags", L"CoreWindowProp",
};

static void atoms_initialize(void)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_boot_atoms); i++) {
        g_atoms[i + 1].Name = W32StrDup(g_boot_atoms[i], wcslen(g_boot_atoms[i]));
        g_atoms[i + 1].Refs = 1;
    }
}

ATOM AtomFind(PCWSTR name)
{
    for (ULONG i = 0; i < MAX_ATOMS; i++)
        if (g_atoms[i].Name && !_wcsicmp(g_atoms[i].Name, name))
            return (ATOM)(ATOM_BASE + i);
    return 0;
}

ATOM AtomAdd(PCWSTR name)
{
    ATOM a = AtomFind(name);
    if (a) {
        g_atoms[a - ATOM_BASE].Refs++;
        return a;
    }
    /* windows never gives 0xc000. */
    for (ULONG i = 1; i < MAX_ATOMS; i++) {
        if (!g_atoms[i].Name) {
            g_atoms[i].Name = W32StrDup(name, wcslen(name));
            if (!g_atoms[i].Name)
                return 0;
            g_atoms[i].Refs = 1;
            return (ATOM)(ATOM_BASE + i);
        }
    }
    return 0;
}

void AtomDelete(ATOM atom)
{
    if (atom < ATOM_BASE || atom >= ATOM_BASE + MAX_ATOMS || !g_atoms[atom - ATOM_BASE].Name)
        return;
    if (--g_atoms[atom - ATOM_BASE].Refs == 0) {
        W32Free(g_atoms[atom - ATOM_BASE].Name);
        g_atoms[atom - ATOM_BASE].Name = nullptr;
    }
}

ULONG AtomGetName(ATOM atom, PWSTR buffer, ULONG chars)
{
    if (atom < ATOM_BASE || atom >= ATOM_BASE + MAX_ATOMS || !g_atoms[atom - ATOM_BASE].Name || !chars)
        return 0;
    PCWSTR name = g_atoms[atom - ATOM_BASE].Name;
    ULONG n = (ULONG)wcslen(name);
    if (n >= chars)
        n = chars - 1;
    memcpy(buffer, name, n * sizeof(WCHAR));
    buffer[n] = 0;
    return n;
}

/*
 * the name of an atom of the window manager into the buffer of a UNICODE_STRING, the characters written are the
 * answer. an integer atom, below 0xc000, is named by its number after a #, as the classes #32770 and the like.
 */
ULONG NTAPI NtUserGetAtomName(ATOM atom, PUNICODE_STRING user_name)
{
    UNICODE_STRING s;
    if (!user_name || !NT_SUCCESS(MimeCopyFromUser(&s, user_name, sizeof(s))) || s.MaximumLength < sizeof(WCHAR))
        return 0;
    WCHAR name[256];
    ULONG n = 0;
    if (atom && atom < ATOM_BASE) {
        char digits[8];
        int k = 0;
        for (ULONG v = atom; v; v /= 10)
            digits[k++] = (char)('0' + v % 10);
        name[n++] = L'#';
        while (k)
            name[n++] = (WCHAR)digits[--k];
        name[n] = 0;
    } else {
        UserEnter();
        n = AtomGetName(atom, name, RTL_NUMBER_OF(name));
        UserLeave();
    }
    if (!n) {
        W32SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    ULONG room = s.MaximumLength / sizeof(WCHAR) - 1;
    if (n > room)
        n = room;
    name[n] = 0;
    if (!NT_SUCCESS(MimeCopyToUser(s.Buffer, name, (n + 1) * sizeof(WCHAR))))
        return 0;
    s.Length = (USHORT)(n * sizeof(WCHAR));
    MimeCopyToUser(&user_name->Length, &s.Length, sizeof(s.Length));
    return n;
}

UINT NTAPI NtUserRegisterWindowMessage(PUNICODE_STRING user_name)
{
    PWSTR name;
    if (!NT_SUCCESS(W32CaptureString(user_name, &name, nullptr)) || !name)
        return 0;
    UserEnter();
    ATOM a = *name ? AtomAdd(name) : 0;
    UserLeave();
    W32Free(name);
    return a;
}

/* ------------------------------------------------------------------ processes and threads */

static W32PROCESS *g_system_process;

W32PROCESS *W32GetProcess(void)
{
    PEPROCESS process = PsGetCurrentProcess();
    if (process == PsInitialSystemProcess && g_system_process)
        return g_system_process;
    W32PROCESS *p = PsGetProcessWin32Process(process);
    if (p)
        return p;
    p = W32Alloc(sizeof(W32PROCESS));
    if (!p)
        return nullptr;
    p->Process = process;
    p->Pid = PsGetCurrentProcessId();
    PPEB peb = PsGetProcessPeb(process);
    PRTL_USER_PROCESS_PARAMETERS params = nullptr;
    UNICODE_STRING image;
    if (peb && NT_SUCCESS(MimeCopyFromUser(&params, &peb->ProcessParameters, sizeof(params))) && params &&
        NT_SUCCESS(MimeCopyFromUser(&image, &params->ImagePathName, sizeof(image)))) {
        ULONG chars = image.Length / sizeof(WCHAR);
        if (chars >= RTL_NUMBER_OF(p->ImagePath))
            chars = RTL_NUMBER_OF(p->ImagePath) - 1;
        if (NT_SUCCESS(MimeCopyFromUser(p->ImagePath, image.Buffer, chars * sizeof(WCHAR))))
            p->ImageChars = chars;
        UNICODE_STRING desktop;
        if (NT_SUCCESS(MimeCopyFromUser(&desktop, &params->DesktopInfo, sizeof(desktop)))) {
            chars = desktop.Length / sizeof(WCHAR);
            if (chars >= RTL_NUMBER_OF(p->DesktopInfo))
                chars = 0;
            if (chars && !NT_SUCCESS(MimeCopyFromUser(p->DesktopInfo, desktop.Buffer, chars * sizeof(WCHAR))))
                chars = 0;
            p->DesktopInfo[chars] = 0;
        }
    }
    InitializeListHead(&p->Classes);
    p->Wow = PsGetProcessWow64Process(process) != nullptr;
    /* a program is dpi unaware until its manifest or a call says otherwise. */
    p->DpiAwareness = DPI_AWARE_UNAWARE;
    InsertTailList(&W32Processes, &p->Links);
    if (process == PsInitialSystemProcess)
        g_system_process = p;
    else
        PsSetProcessWin32Process(process, p, nullptr);
    return p;
}

W32THREAD *W32GetThread(void)
{
    W32THREAD *t = PsGetCurrentThreadWin32Thread();
    if (t)
        return t;
    W32PROCESS *p = W32GetProcess();
    if (!p)
        return nullptr;
    t = W32Alloc(sizeof(W32THREAD));
    if (!t)
        return nullptr;
    /* the modes of the far east keyboards windows starts every thread in: alphanumeric, single byte, no roman, no code. */
    t->KeyState[0xF0] = t->KeyState[0xF3] = t->KeyState[0xF6] = t->KeyState[0xFB] = 1;
    t->Thread = PsGetCurrentThread();
    t->Tid = PsGetCurrentThreadId();
    t->Process = p;
    KeInitializeEvent(&t->Event, SynchronizationEvent, FALSE);
    InitializeListHead(&t->Posted);
    InitializeListHead(&t->Input);
    InitializeListHead(&t->Sent);
    InitializeListHead(&t->Presents);
    t->CursorShowCount = 0;
    t->LastRead = W32TickCount();
    InsertTailList(&g_threads, &t->Links);
    if (!p->Threaded) {
        p->Threaded = TRUE;
        CursorStartThread(p->Process);
    }
    PsSetThreadWin32Thread(PsGetCurrentThread(), t, nullptr);
    DeskAttachThread(p);
    return t;
}

/* the threads of the window manager one after another, from null. the lock is held. */
W32THREAD *W32NextThread(W32THREAD *previous)
{
    PLIST_ENTRY e = previous ? previous->Links.Flink : g_threads.Flink;
    return e == &g_threads ? nullptr : CONTAINING_RECORD(e, W32THREAD, Links);
}

W32THREAD *W32LookupThread(HANDLE tid)
{
    for (PLIST_ENTRY e = g_threads.Flink; e != &g_threads; e = e->Flink) {
        W32THREAD *t = CONTAINING_RECORD(e, W32THREAD, Links);
        if (t->Tid == tid && !t->Destroying)
            return t;
    }
    return nullptr;
}

/* threads attached by AttachThreadInput, so that lookups of shared state skip the walk while there are none. */
static ULONG g_attached;

/* gives every thread that reads the state of from the state of to instead. */
static void move_sharers(W32THREAD *from, W32THREAD *to)
{
    InputKeysChanged();
    for (PLIST_ENTRY e = g_threads.Flink; e != &g_threads; e = e->Flink) {
        W32THREAD *x = CONTAINING_RECORD(e, W32THREAD, Links);
        if (x != to && (x == from || x->InputShare == from)) {
            if (!x->InputShare)
                g_attached++;
            x->InputShare = to;
        }
        if (x == to && x->InputShare) {
            x->InputShare = nullptr;
            g_attached--;
        }
    }
}

static void detach(W32THREAD *t)
{
    memcpy(t->KeyState, t->InputShare->KeyState, sizeof(t->KeyState));
    t->InputShare = nullptr;
    g_attached--;
    InputKeysChanged();
}

/*
 * attached threads share one input state, as windows shares their queue: the key state lives in the thread the group is
 * attached to, and the focus, active window and capture read as the group's.
 */
BOOL W32AttachInput(W32THREAD *a, W32THREAD *b, BOOL attach)
{
    W32THREAD *ra = W32InputOwner(a), *rb = W32InputOwner(b);
    if (attach) {
        if (ra != rb) {
            CursorAttached(ra, rb);
            move_sharers(ra, rb);
            CursorUpdateImage();
        }
        return TRUE;
    }
    if (ra != rb)
        return FALSE;
    W32THREAD *gone = a->InputShare ? a : b;
    detach(gone);
    CursorDetached(gone, a);
    return TRUE;
}

/* a window handle field of the thread, or of the first thread of its attached group that has one. */
HWND W32SharedWindow(W32THREAD *t, SIZE_T offset)
{
    HWND own = *(HWND *)((char *)t + offset);
    if (own || !g_attached)
        return own;
    W32THREAD *owner = W32InputOwner(t);
    for (PLIST_ENTRY e = g_threads.Flink; e != &g_threads; e = e->Flink) {
        W32THREAD *x = CONTAINING_RECORD(e, W32THREAD, Links);
        HWND h = *(HWND *)((char *)x + offset);
        if (h && !x->Destroying && W32InputOwner(x) == owner)
            return h;
    }
    return nullptr;
}

/* an ending thread leaves its group: its sharers take the first of them as the holder of their state. */
static void leave_group(W32THREAD *t)
{
    InputKeysChanged();
    if (t->InputShare) {
        W32THREAD *queue = t->InputShare;
        t->InputShare = nullptr;
        g_attached--;
        /* its count leaves the sum of the queue. */
        if (queue == InputCursorQueue)
            CursorUpdateImage();
        return;
    }
    W32THREAD *heir = nullptr;
    for (PLIST_ENTRY e = g_threads.Flink; e != &g_threads && !heir; e = e->Flink) {
        W32THREAD *x = CONTAINING_RECORD(e, W32THREAD, Links);
        if (x->InputShare == t)
            heir = x;
    }
    if (!heir)
        return;
    memcpy(heir->KeyState, t->KeyState, sizeof(t->KeyState));
    CursorHeir(t, heir);
    move_sharers(t, heir);
    /* move_sharers counted t as a sharer it is not. */
    t->InputShare = nullptr;
    g_attached--;
}

/* the live threads of a process, in creation order. */
ULONG W32ProcessThreads(W32PROCESS *p, HANDLE *tids, ULONG max)
{
    ULONG n = 0;
    for (PLIST_ENTRY e = g_threads.Flink; e != &g_threads && n < max; e = e->Flink) {
        W32THREAD *t = CONTAINING_RECORD(e, W32THREAD, Links);
        if (t->Process == p && !t->Destroying)
            tids[n++] = t->Tid;
    }
    return n;
}

static void free_message_list(PLIST_ENTRY list)
{
    while (!IsListEmpty(list))
        W32Free(CONTAINING_RECORD(RemoveHeadList(list), QUEUED_MESSAGE, Links));
}

static NTSTATUS NTAPI thread_callout(PETHREAD thread, BOOLEAN initialize)
{
    if (initialize) {
        UserEnter();
        W32THREAD *made = W32GetThread();
        UserLeave();
        if (made && !made->ClientSetup) {
            made->ClientSetup = TRUE;
            ClientThreadSetup();
        }
        return STATUS_SUCCESS;
    }
    W32THREAD *t = PsGetThreadWin32Thread(thread);
    if (!t)
        return STATUS_SUCCESS;
    if (thread == PsGetCurrentThread())
        GdiThreadExitBatch();
    UserEnter();
    t->Destroying = TRUE;
    WndDestroyThreadWindows(t);
    ClipboardThreadDestroyed(t);
    InputBlockThreadGone(t);
    LayoutThreadDestroyed(t);
    DndThreadDestroyed(t);
    CaretDestroyThread(t);
    TimerRemoveThread(t);
    MenuThreadGone(t);
    HotkeyRemoveThread(t);
    HookRemoveThread(t);
    CoreMsgDestroyThread(t);
    WndPosThreadGone(t);
    leave_group(t);
    free_message_list(&t->Posted);
    free_message_list(&t->Input);
    /* a thread that ends inside a procedure called for a sent message never answers it. */
    for (SENT_MESSAGE *sm = t->Receiving; sm;) {
        SENT_MESSAGE *outer = sm->Outer;
        if (sm->Notify) {
            if (sm->Owned)
                W32Free((PVOID)sm->Lparam);
            W32Free(sm);
        } else if (!sm->Completed) {
            sm->Completed = TRUE;
            sm->Aborted = TRUE;
            sm->Result = 0;
            KeSetEvent(&sm->Done, 0, FALSE);
        }
        sm = outer;
    }
    t->Receiving = nullptr;
    /* release senders waiting on this thread. */
    while (!IsListEmpty(&t->Sent)) {
        SENT_MESSAGE *sm = CONTAINING_RECORD(RemoveHeadList(&t->Sent), SENT_MESSAGE, Links);
        if (sm->Notify) {
            if (sm->Owned)
                W32Free((PVOID)sm->Lparam);
            W32Free(sm);
            continue;
        }
        sm->Completed = TRUE;
        sm->Aborted = TRUE;
        sm->Result = 0;
        KeSetEvent(&sm->Done, 0, FALSE);
    }
    if (InputForeground && InputForeground->Thread == t) {
        InputForeground = nullptr;
        UserSharedForeground(nullptr);
    }
    InputKeysChanged();
    HostReleaseCursor(thread);
    InputCursorThreadGone(t);
    CursorFreeThread(t);
    WinStaFreeThread(t);
    DeskThreadFreed(t);
    RemoveEntryList(&t->Links);
    PsSetThreadWin32Thread(thread, nullptr, t);
    UserLeave();
    W32Free(t);
    return STATUS_SUCCESS;
}

/* UserNotifyProcessCreate of winsrv, which basesrv calls for a process CreateProcess made, before it runs. */
static void NTAPI process_starting(PEPROCESS process, BOOLEAN feedback)
{
    UserEnter();
    CursorStartProcess(process, feedback);
    UserLeave();
}

static NTSTATUS NTAPI process_callout(PEPROCESS process, BOOLEAN initialize)
{
    if (initialize) {
        UserEnter();
        W32GetProcess();
        WndLaunchPolicyDone(process, FALSE);
        UserLeave();
        return STATUS_SUCCESS;
    }
    W32PROCESS *p = PsGetProcessWin32Process(process);
    UserEnter();
    WndLaunchPolicyDone(process, TRUE);
    CursorStartGone(process);
    GdiReleaseProcessObjects(PsGetProcessId(process));
    FontReleaseProcess(PsGetProcessId(process));
    DisplayProcessExited(PsGetProcessId(process));
    if (p) {
        GpuFreeProcess(p);
        WddmFreeProcess(p);
        VkFreeProcess(p);
        CaptureFreeProcess(p);
        AudioFreeProcess(p);
        GfxShareFreeProcess(p);
        RawFreeProcess(p);
        ShellFreeProcess(p);
        TrayFreeProcess(p);
        MenuFreeProcess(p);
        ClassFreeProcess(p);
        CursorFreeProcess(p);
        DeskProcessExited(p);
        WinStaFreeProcess(p);
        RemoveEntryList(&p->Links);
        PsSetProcessWin32Process(process, nullptr, p);
    }
    UserLeave();
    W32Free(p);
    return STATUS_SUCCESS;
}


/* ------------------------------------------------------------------ client registration */

/*
 * ClientThreadSetup of user32 calls it in a server process only, with the tables RtlRetrieveNtUserPfn gives and
 * the module of user32. win32k takes the procedures from the tables of ntdll instead, which are the same in every
 * process, see ClientPfn.
 */
NTSTATUS NTAPI NtUserInitializeClientPfnArrays(PVOID ansi, PVOID unicode, PVOID workers, HINSTANCE user32)
{
    (void)ansi, (void)unicode, (void)workers, (void)user32;
    return STATUS_SUCCESS;
}

/*
 * ClientThreadSetup asks it once per thread and only tells 1, a session without its display, from the others. the
 * console session of the reference machine answers 3.
 */
ULONG NTAPI NtUserRemoteConnectState(void)
{
    return 3;
}

/* the process uses the library of complex scripts, which win32k keeps for its text calls. */
BOOL NTAPI NtUserRegisterLPK(DWORD flags)
{
    UserEnter();
    W32PROCESS *p = W32GetProcess();
    if (p)
        p->LpkFlags = flags;
    UserLeave();
    return TRUE;
}

/*
 * the kind of user interface a process has, PROCESS_UICONTEXT_DESKTOP for every program of mime, and its flags.
 * the reference machine answers 1 and two zeros for a program of its desktop.
 */
BOOL NTAPI NtUserGetProcessUIContextInformation(HANDLE process, PULONG info)
{
    if (process != (HANDLE)-1) {
        PEPROCESS object;
        if (!NT_SUCCESS(ObReferenceObjectByHandle(process, 0x1000, PsProcessType, UserMode, (PVOID *)&object, nullptr))) {
            W32SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        ObDereferenceObject(object);
    }
    ULONG none[2] = {0, 0};
    return NT_SUCCESS(MimeCopyToUser(info, none, sizeof(none)));
}

/* the flags of the queue of the thread user32 sets, as QF_DIALOGACTIVE around a dialog loop: those of mask take
 * the values of flags, and the old ones come back. */
DWORD NTAPI NtUserSetThreadState(DWORD flags, DWORD mask)
{
    UserEnter();
    W32THREAD *t = W32GetThread();
    DWORD old = t ? t->StateFlags : 0;
    if (t)
        t->StateFlags = (old & ~mask) | (flags & mask);
    UserLeave();
    return old;
}

/* ------------------------------------------------------------------ waiting for a process to be idle */

#define WIDLE_TIMEOUT 0x102u
#define WIDLE_FAILED 0xFFFFFFFFu
#define WIDLE_POLL_MS 10

/* a thread that sleeps in a message wait with nothing to read has nothing to do. */
static BOOLEAN thread_idle(W32THREAD *t)
{
    return t->InWait && IsListEmpty(&t->Input) && IsListEmpty(&t->Posted) && !t->QuitPosted;
}

/* the subsystem from the process image, 0 when it cannot be read. */
static ULONG image_subsystem(HANDLE pid)
{
    PEPROCESS process;
    if (!NT_SUCCESS(PsLookupProcessByProcessId(pid, &process)))
        return 0;
    ULONG subsystem = 0;
    PPEB peb = PsGetProcessPeb(process);
    if (peb) {
        PVOID state[6];
        KeStackAttachProcess((PRKPROCESS)process, state);
        MimeCopyFromUser(&subsystem, &peb->ImageSubsystem, sizeof(subsystem));
        KeUnstackDetachProcess(state);
    }
    ObDereferenceObject(process);
    return subsystem;
}

/*
 * WaitForInputIdle: waits until a thread of the process waits for input with nothing to read, which only happens
 * once. a process outside the graphical subsystem, or without a message queue, has nothing to wait for, but a
 * graphical one that has not made its queue yet is still waited for, and fails the wait if it ends.
 */
ULONG NTAPI NtUserWaitForInputIdle(ULONG_PTR process_id, DWORD timeout, BOOL remote_handle)
{
    HANDLE pid = (HANDLE)process_id;
    LONG64 deadline = timeout == 0xFFFFFFFFu ? -1 : (LONG64)W32TickCount() + timeout;
    PEPROCESS target = nullptr;
    if (!NT_SUCCESS(PsLookupProcessByProcessId(pid, &target))) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return WIDLE_FAILED;
    }
    /* a console program does not wait, even once it has loaded user32 and has a queue. */
    BOOLEAN graphical = image_subsystem(pid) == 2; /* IMAGE_SUBSYSTEM_WINDOWS_GUI */
    ULONG result = 0;
    for (;;) {
        if (PsGetProcessExitStatus(target) != STATUS_PENDING) {
            W32SetLastError(ERROR_INVALID_PARAMETER);
            result = WIDLE_FAILED;
            break;
        }
        if (!graphical)
            break;
        UserEnter();
        W32PROCESS *wp = nullptr;
        for (PLIST_ENTRY e = W32Processes.Flink; e != &W32Processes; e = e->Flink) {
            W32PROCESS *candidate = CONTAINING_RECORD(e, W32PROCESS, Links);
            if (candidate->Pid == pid) {
                wp = candidate;
                break;
            }
        }
        BOOLEAN idle = FALSE;
        if (wp) {
            idle = wp->InputIdle;
            for (PLIST_ENTRY e = g_threads.Flink; e != &g_threads && !idle; e = e->Flink) {
                W32THREAD *t = CONTAINING_RECORD(e, W32THREAD, Links);
                if (t->Process == wp && !t->Destroying && thread_idle(t))
                    idle = TRUE;
            }
            if (idle)
                wp->InputIdle = TRUE;
        }
        UserLeave();
        if (idle) {
            result = 0;
            break;
        }
        LARGE_INTEGER step;
        step.QuadPart = -(LONGLONG)WIDLE_POLL_MS * 10000;
        if (deadline >= 0) {
            LONG64 left = deadline - (LONG64)W32TickCount();
            if (left <= 0) {
                result = WIDLE_TIMEOUT;
                break;
            }
            if (left < WIDLE_POLL_MS)
                step.QuadPart = -left * 10000;
        }
        KeDelayExecutionThread(UserMode, FALSE, &step);
    }
    ObDereferenceObject(target);
    return result;
}

/* ------------------------------------------------------------------ driver entry */

#ifndef __x86_64__
ULONG Win32kServiceCount = 2048;
#endif

/*
 * runs before every service of a thread of the window manager. a thread that connected through csr is one before its
 * first service, and windows converts it at that service: user32 has set its table of callbacks by then, which it
 * has not when it connects.
 */
static void NTAPI service_enter(void)
{
    W32THREAD *t = PsGetCurrentThreadWin32Thread();
    if (t && !t->ClientSetup) {
        t->ClientSetup = TRUE;
        ClientThreadSetup();
    }
    GdiFlushUserBatch();
}

static void eng_subsystem_init(void);

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
  (void)driver, (void)registry;
  KeInitializeEvent(&g_lock_event, SynchronizationEvent, FALSE);
  eng_subsystem_init();
  ShellInitialize();
  VkInitialize();
  static WIN32_CALLOUTS callouts = {
    process_callout, thread_callout, W32ShutdownProcess, W32TimeChange,
    W32FastService,  service_enter,  process_starting,   nullptr,
    0,               nullptr,        0,                  0,
    nullptr,         0,              nullptr,            nullptr,
    nullptr,         0,              nullptr,            nullptr,
    nullptr,         VkGpuInterrupt,
  };
#ifdef __x86_64__
  if (!W32DispatchInitialize(&callouts)) {
    DbgPrint("win32k: cannot register the system service table\n");
    return STATUS_UNSUCCESSFUL;
  }
  init_base_apiset_table();
#else
  Win32kInitializeServices(g_services);
  if (!KeAddSystemServiceTable(g_services, nullptr, Win32kServiceCount, nullptr,
                               1)) {
    DbgPrint("win32k: cannot register the system service table\n");
    return STATUS_UNSUCCESSFUL;
  }
#endif
  callouts.SystemImageCalls =
      KmtSystemImageCalls(&callouts.SystemImageCallCount);
  PsEstablishWin32Callouts(&callouts);
    UserSharedInitialize();

    UserEnter();
    atoms_initialize();
    MetricsInitialize();
    GdiInitializeStockObjects();
    FontInitialize();
    ClassInitialize();
    CursorInitialize();
    UserLeave();
    InputInitialize();
    return STATUS_SUCCESS;
}

BOOL NTAPI NtUserNotifyProcessCreate(DWORD pid, DWORD parent_tid,
                                     ULONG_PTR data, DWORD flags)
{
  (void)parent_tid;
  (void)data;
  if (!pid) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  UserEnter();
  for (PLIST_ENTRY e = W32Processes.Flink; e != &W32Processes; e = e->Flink) {
    W32PROCESS *p = CONTAINING_RECORD(e, W32PROCESS, Links);
    if ((DWORD)(ULONG_PTR)p->Pid == pid) {
      p->StartupFlags |= flags;
      break;
    }
  }
  UserLeave();
  return TRUE;
}

NTSTATUS NTAPI NtUserConsoleControl(ULONG cmd, PVOID user_info, ULONG info_len)
{
  if (cmd > 6u || info_len > 0x18u) {
    return STATUS_INVALID_PARAMETER;
  }

  UCHAR buf[0x18];
  if (user_info && info_len) {
    if (!NT_SUCCESS(MimeCopyFromUser(buf, user_info, info_len))) {
      return STATUS_ACCESS_VIOLATION;
    }
  }

  if (cmd == 6u && info_len >= 8u) {
    DWORD pid = *(DWORD *)buf;
    DWORD allow = *(DWORD *)(buf + 4);
    if (allow) {
      UserEnter();
      WND *desktop = WndDesktop();
      for (WND *c = desktop ? desktop->FirstChild : nullptr; c; c = c->Next) {
        if (c->Thread && c->Thread->Process &&
            (DWORD)(ULONG_PTR)c->Thread->Process->Pid == pid &&
            (c->Style & WS_VISIBLE)) {
          InputSetForeground(c);
          break;
        }
      }
      UserLeave();
    }
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserSetInformationThread(HANDLE thread_handle,
                                          ULONG info_class, PVOID user_info,
                                          ULONG info_len)
{
  if (info_len > 0x40u) {
    return STATUS_INFO_LENGTH_MISMATCH;
  }

  UCHAR buf[0x40];
  if (user_info && info_len) {
    if (!NT_SUCCESS(MimeCopyFromUser(buf, user_info, info_len))) {
      return STATUS_ACCESS_VIOLATION;
    }
  }

  if (info_class == 0u && info_len >= sizeof(DWORD)) {
    UserEnter();
    W32THREAD *t = W32GetThread();
    if (t) {
      t->StateFlags = *(DWORD *)buf;
    }
    UserLeave();
  }

  (void)thread_handle;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserQueryInformationThread(HANDLE thread_handle,
                                            ULONG info_class, PVOID user_info,
                                            ULONG info_len)
{
  if (info_len > 0x40u) {
    return STATUS_INFO_LENGTH_MISMATCH;
  }

  UCHAR buf[0x40];
  memset(buf, 0, sizeof(buf));

  if (info_class == 0u && info_len >= sizeof(DWORD)) {
    UserEnter();
    W32THREAD *t = W32GetThread();
    if (t) {
      *(DWORD *)buf = t->StateFlags;
    }
    UserLeave();
  }

  (void)thread_handle;
  if (user_info && info_len) {
    if (!NT_SUCCESS(MimeCopyToUser(user_info, buf, info_len))) {
      return STATUS_ACCESS_VIOLATION;
    }
  }

  return STATUS_SUCCESS;
}

BOOL NTAPI NtUserCheckProcessSession(DWORD pid)
{
  if (!pid) {
    return FALSE;
  }

  UserEnter();
  BOOL found = FALSE;
  for (PLIST_ENTRY e = W32Processes.Flink; e != &W32Processes; e = e->Flink) {
    W32PROCESS *p = CONTAINING_RECORD(e, W32PROCESS, Links);
    if ((DWORD)(ULONG_PTR)p->Pid == pid) {
      found = TRUE;
      break;
    }
  }
  UserLeave();
  return found || pid == (DWORD)(ULONG_PTR)PsGetCurrentProcessId();
}

NTSTATUS NTAPI NtUserTestForInteractiveUser(PLUID luid)
{
  if (!luid) {
    return STATUS_INVALID_PARAMETER;
  }

  LUID id;
  if (!NT_SUCCESS(MimeCopyFromUser(&id, luid, sizeof(id)))) {
    return STATUS_ACCESS_VIOLATION;
  }

  return STATUS_SUCCESS;
}

BOOL NTAPI NtUserUpdatePerUserSystemParameters(ULONG flags)
{
  (void)flags;
  UserEnter();
  UserSharedMetricsChanged();
  UserLeave();
  return TRUE;
}

BOOL NTAPI NtUserBroadcastThemeChangeEvent(WPARAM wparam, LPARAM lparam)
{
  UserEnter();
  WND *desktop = WndDesktop();
  for (WND *c = desktop ? desktop->FirstChild : nullptr; c; c = c->Next) {
    if (c->Thread) {
      QueuePost(c->Thread, WndHandle(c), WM_THEMECHANGED, wparam, lparam);
    }
  }
  UserLeave();
  return TRUE;
}

BOOL NTAPI NtUserSoundSentry(void)
{
  return TRUE;
}

NTSTATUS NTAPI NtUserDoSoundConnect(void)
{
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserDoSoundDisconnect(void)
{
  return STATUS_SUCCESS;
}

static HWND g_intercept_wnds[32];
static ULONG g_tsf_event_state;
static BOOLEAN g_numpad_forced;
static BOOLEAN g_mmcss_enabled;
static BOOLEAN g_wait_queue_attach;
static ULONG g_input_svc_state;

BOOL NTAPI NtUserConvertToInterceptWindow(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  BOOL ok = FALSE;
  if (w) {
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_intercept_wnds); i++) {
      if (g_intercept_wnds[i] == hwnd || !g_intercept_wnds[i]) {
        g_intercept_wnds[i] = hwnd;
        ok = TRUE;
        break;
      }
    }
  }
  UserLeave();
  return ok;
}

BOOL NTAPI NtUserIsInterceptWindow(HWND hwnd, PBOOL user_out)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  BOOL found = FALSE;
  if (w) {
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_intercept_wnds); i++) {
      if (g_intercept_wnds[i] == hwnd) {
        found = TRUE;
        break;
      }
    }
  }
  UserLeave();

  if (!w) {
    W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    return FALSE;
  }

  if (user_out) {
    return NT_SUCCESS(MimeCopyToUser(user_out, &found, sizeof(found)));
  }

  return found;
}

BOOL NTAPI NtUserNavigateFocus(HWND hwnd, ULONG dir)
{
  (void)dir;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserGetWindowTrackInfoAsync(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserUpdateWindowTrackingInfo(HWND hwnd, PVOID a, PVOID b)
{
  (void)a;
  (void)b;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserPostKeyboardInputMessage(ULONG a, PVOID b, PVOID c)
{
  (void)a;
  (void)b;
  (void)c;
  return TRUE;
}

BOOL NTAPI NtUserForceEnableNumpadTranslation(BOOL enable)
{
  g_numpad_forced = enable != FALSE;
  return g_numpad_forced || !enable;
}

BOOL NTAPI NtUserNlsKbdSendIMENotification(ULONG a, ULONG b)
{
  (void)a;
  (void)b;
  return TRUE;
}

BOOL NTAPI NtUserNotifyIMEStatus(HWND hwnd, ULONG open, ULONG conv)
{
  (void)open;
  (void)conv;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserSetTSFEventState(ULONG state)
{
  g_tsf_event_state = state;
  return g_tsf_event_state == state;
}

BOOL NTAPI NtUserEvent(HANDLE event)
{
  return event != nullptr;
}

BOOL NTAPI NtUserSendEventMessage(HWND hwnd, ULONG msg, WPARAM wparam,
                                  LPARAM lparam)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  if (w && w->Thread) {
    QueuePost(w->Thread, hwnd, msg, wparam, lparam);
  }
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserPlayEventSound(ULONG sound)
{
  HostBeep(sound);
  return TRUE;
}

BOOL NTAPI NtUserCitSetInfo(PVOID a, PVOID b)
{
  (void)a;
  (void)b;
  return TRUE;
}

BOOL NTAPI NtUserEnableSessionForMMCSS(BOOL enable)
{
  g_mmcss_enabled = enable != FALSE;
  return g_mmcss_enabled || !enable;
}

BOOL NTAPI NtUserRegisterEdgy(ULONG a, HWND hwnd, ULONG b)
{
  (void)a;
  (void)b;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserReleaseDwmHitTestWaiters(void)
{
  return TRUE;
}

BOOL NTAPI NtUserRequestLowLatencyProfile(HANDLE proc, BOOL enable)
{
  (void)proc;
  (void)enable;
  return TRUE;
}

BOOL NTAPI NtUserSetGUISystemInformation(ULONG info_class, PVOID buf, ULONG len)
{
  (void)info_class;
  return !len || buf != nullptr;
}

BOOL NTAPI NtUserSetInputServiceState(ULONG state, ULONG flags)
{
  (void)flags;
  g_input_svc_state = state;
  return g_input_svc_state == state;
}

BOOL NTAPI NtUserSetTargetForResourceBrokering(ULONG a, ULONG b)
{
  (void)a;
  (void)b;
  return TRUE;
}

BOOL NTAPI NtUserSetThreadQueueMergeSetting(DWORD tid, ULONG setting)
{
  (void)setting;
  UserEnter();
  W32THREAD *t =
      tid ? W32LookupThread((HANDLE)(ULONG_PTR)tid) : W32GetThread();
  UserLeave();
  return t != nullptr;
}

BOOL NTAPI NtUserSetWaitForQueueAttach(BOOL wait)
{
  g_wait_queue_attach = wait != FALSE;
  return g_wait_queue_attach || !wait;
}

BOOL NTAPI NtUserSetWatermarkStrings(PVOID strings)
{
  return strings != nullptr;
}

BOOL NTAPI NtUserShowStartGlass(ULONG flags)
{
  (void)flags;
  return TRUE;
}

NTSTATUS NTAPI NtUserSlicerControl(HWND hwnd, ULONG cmd, PVOID data, ULONG size)
{
  (void)cmd;
  (void)data;
  (void)size;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtUserUpdateInstance(HANDLE h, PULONG user_flags, ULONG cmd)
{
  (void)h;
  (void)cmd;
  if (user_flags) {
    ULONG zero = 0u;
    return MimeCopyToUser(user_flags, &zero, sizeof(zero));
  }
  return STATUS_SUCCESS;
}

extern PVOID NTAPI EngAllocMem(ULONG fl, ULONG cj, ULONG tag);
extern VOID NTAPI EngFreeMem(PVOID pv);
extern HSEMAPHORE NTAPI EngCreateSemaphore(void);
extern VOID NTAPI EngDeleteSemaphore(HSEMAPHORE hsem);

NTKERNELAPI HANDLE NTAPI MmSecureVirtualMemory(PVOID address, SIZE_T size,
                                               ULONG probe);
NTKERNELAPI VOID NTAPI ExSystemTimeToLocalTime(PLARGE_INTEGER system,
                                               PLARGE_INTEGER local);
NTKERNELAPI NTSTATUS NTAPI KeSaveFloatingPointState(PVOID state);
NTKERNELAPI NTSTATUS NTAPI KeRestoreFloatingPointState(PVOID state);
NTKERNELAPI ULONG vDbgPrintExWithPrefix(PCSTR prefix, ULONG component,
                                        ULONG level, PCSTR format, va_list ap);
NTKERNELAPI NTSTATUS NTAPI ZwDeleteFile(POBJECT_ATTRIBUTES attributes);
NTKERNELAPI NTSTATUS NTAPI ZwFsControlFile(HANDLE handle, HANDLE event,
                                           PIO_APC_ROUTINE apc,
                                           PVOID apc_context,
                                           PIO_STATUS_BLOCK iosb, ULONG code,
                                           PVOID input, ULONG in_len,
                                           PVOID output, ULONG out_len);
NTKERNELAPI NTSTATUS NTAPI ZwSetInformationFile(HANDLE handle,
                                                PIO_STATUS_BLOCK iosb,
                                                PVOID info, ULONG length,
                                                FILE_INFORMATION_CLASS klass);
NTKERNELAPI ULONG NTAPI RtlNtStatusToDosError(NTSTATUS status);

enum {
  ENG_SLOT_EMPTY = 0,
  ENG_SLOT_OCCUPIED = 1,
  ENG_SLOT_TOMBSTONE = 2,
};

static FAST_MUTEX g_safe_sem_mutex;
static FAST_MUTEX g_sec_mutex;
static FAST_MUTEX g_io_mutex;
static FAST_MUTEX g_font_mutex;
static FAST_MUTEX g_printer_mutex;

static KSPIN_LOCK g_err_lock;
static KSPIN_LOCK g_umem_lock;
static KSPIN_LOCK g_fnt_cache_lock;
static KSPIN_LOCK g_drvobj_lock;
static KSPIN_LOCK g_ddsurf_lock;
static KSPIN_LOCK g_vidmem_lock;
static KSPIN_LOCK g_hang_lock;

static ULONG eng_hash_u64(ULONG64 key)
{
  key ^= key >> 33;
  key *= 0xFF51AFD7ED558CCDull;
  key ^= key >> 33;
  key *= 0xC4CEB9FE1A85EC53ull;
  key ^= key >> 33;
  return (ULONG)key;
}

static ULONG eng_hash_wstr_ci(PCWSTR s)
{
  ULONG h = 2166136261u;
  if (!s) {
    return h;
  }

  for (PCWSTR p = s; *p; p++) {
    WCHAR c = *p;
    if (c >= L'A' && c <= L'Z') {
      c = (WCHAR)(c + (L'a' - L'A'));
    }
    h ^= (ULONG)c;
    h *= 16777619u;
  }

  return h;
}

static void eng_subsystem_init(void)
{
  ExInitializeFastMutex(&g_safe_sem_mutex);
  ExInitializeFastMutex(&g_sec_mutex);
  ExInitializeFastMutex(&g_io_mutex);
  ExInitializeFastMutex(&g_font_mutex);
  ExInitializeFastMutex(&g_printer_mutex);

  KeInitializeSpinLock(&g_err_lock);
  KeInitializeSpinLock(&g_umem_lock);
  KeInitializeSpinLock(&g_fnt_cache_lock);
  KeInitializeSpinLock(&g_drvobj_lock);
  KeInitializeSpinLock(&g_ddsurf_lock);
  KeInitializeSpinLock(&g_vidmem_lock);
  KeInitializeSpinLock(&g_hang_lock);
}

typedef PFAST_MUTEX HFASTMUTEX;

HFASTMUTEX NTAPI EngCreateFastMutex(void)
{
  PFAST_MUTEX fm = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(FAST_MUTEX),
                                         W32_TAG('G', 'F', 'm', 'x'));
  if (!fm) {
    return nullptr;
  }

  memset(fm, 0, sizeof(FAST_MUTEX));
  ExInitializeFastMutex(fm);
  return fm;
}

VOID NTAPI EngDeleteFastMutex(HFASTMUTEX hfm)
{
  if (hfm) {
    ExFreePool(hfm);
  }
}

VOID NTAPI EngAcquireFastMutex(HFASTMUTEX hfm)
{
  if (hfm) {
    ExAcquireFastMutex(hfm);
  }
}

VOID NTAPI EngReleaseFastMutex(HFASTMUTEX hfm)
{
  if (hfm) {
    ExReleaseFastMutex(hfm);
  }
}

typedef struct _ENGSAFESEMAPHORE {
  HSEMAPHORE hsem;
  LONG lCount;
} ENGSAFESEMAPHORE;

VOID NTAPI EngAcquireSemaphoreShared(HSEMAPHORE hsem)
{
  if (!hsem) {
    return;
  }

  KeEnterCriticalRegion();
  ExAcquireResourceSharedLite((PERESOURCE)hsem, TRUE);
}

BOOL NTAPI EngInitializeSafeSemaphore(ENGSAFESEMAPHORE *pssem)
{
  if (!pssem) {
    return FALSE;
  }

  ExAcquireFastMutex(&g_safe_sem_mutex);
  if (pssem->lCount == 0 || !pssem->hsem) {
    HSEMAPHORE sem = EngCreateSemaphore();
    if (!sem) {
      ExReleaseFastMutex(&g_safe_sem_mutex);
      return FALSE;
    }
    pssem->hsem = sem;
  }

  pssem->lCount++;
  ExReleaseFastMutex(&g_safe_sem_mutex);
  return TRUE;
}

VOID NTAPI EngDeleteSafeSemaphore(ENGSAFESEMAPHORE *pssem)
{
  if (!pssem) {
    return;
  }

  HSEMAPHORE to_delete = nullptr;
  ExAcquireFastMutex(&g_safe_sem_mutex);
  if (pssem->lCount > 0) {
    pssem->lCount--;
    if (pssem->lCount == 0) {
      to_delete = pssem->hsem;
      pssem->hsem = nullptr;
    }
  }
  ExReleaseFastMutex(&g_safe_sem_mutex);

  if (to_delete) {
    EngDeleteSemaphore(to_delete);
  }
}

#define ENG_EVENT_USERMAPPED 0x00000001u

typedef struct _ENG_EVENT {
  PKEVENT pKEvent;
  ULONG fFlags;
  KEVENT Event;
} ENG_EVENT, *PEVENT;

BOOL NTAPI EngCreateEvent(PEVENT *ppEvent)
{
  if (!ppEvent) {
    return FALSE;
  }

  *ppEvent = nullptr;
  PEVENT ev = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(ENG_EVENT),
                                    W32_TAG('G', 'E', 'v', 't'));
  if (!ev) {
    return FALSE;
  }

  memset(ev, 0, sizeof(ENG_EVENT));
  KeInitializeEvent(&ev->Event, SynchronizationEvent, FALSE);
  ev->pKEvent = &ev->Event;
  ev->fFlags = 0u;
  *ppEvent = ev;
  return TRUE;
}

BOOL NTAPI EngDeleteEvent(PEVENT pEvent)
{
  if (!pEvent || (pEvent->fFlags & ENG_EVENT_USERMAPPED)) {
    return FALSE;
  }

  ExFreePool(pEvent);
  return TRUE;
}

LONG NTAPI EngSetEvent(PEVENT pEvent)
{
  if (!pEvent || !pEvent->pKEvent) {
    return 0;
  }

  return KeSetEvent(pEvent->pKEvent, 0, FALSE);
}

VOID NTAPI EngClearEvent(PEVENT pEvent)
{
  if (!pEvent || !pEvent->pKEvent) {
    return;
  }

  KeClearEvent(pEvent->pKEvent);
}

LONG NTAPI EngReadStateEvent(PEVENT pEvent)
{
  if (!pEvent || !pEvent->pKEvent) {
    return 0;
  }

  return KeReadStateEvent(pEvent->pKEvent);
}

BOOL NTAPI EngWaitForSingleObject(PEVENT pEvent, PLARGE_INTEGER pTimeOut)
{
  if (!pEvent || !pEvent->pKEvent) {
    return FALSE;
  }

  NTSTATUS st = KeWaitForSingleObject(pEvent->pKEvent, Executive, KernelMode,
                                      FALSE, pTimeOut);
  return st == STATUS_SUCCESS ? TRUE : FALSE;
}

PEVENT NTAPI EngMapEvent(HDEV hDev, HANDLE hUserObject, PVOID Reserved1,
                         PVOID Reserved2, PVOID Reserved3)
{
  (void)hDev;
  (void)Reserved1;
  (void)Reserved2;
  (void)Reserved3;

  if (!hUserObject) {
    return nullptr;
  }

  PVOID obj = nullptr;
  NTSTATUS st = ObReferenceObjectByHandle(hUserObject,
                                          EVENT_MODIFY_STATE | SYNCHRONIZE,
                                          ExEventObjectType, UserMode, &obj,
                                          nullptr);
  if (!NT_SUCCESS(st) && ExGetPreviousMode() == KernelMode) {
    st = ObReferenceObjectByHandle(hUserObject, 0u, ExEventObjectType,
                                   KernelMode, &obj, nullptr);
  }

  if (!NT_SUCCESS(st) || !obj) {
    return nullptr;
  }

  PEVENT ev = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(ENG_EVENT),
                                    W32_TAG('G', 'E', 'v', 't'));
  if (!ev) {
    ObfDereferenceObject(obj);
    return nullptr;
  }

  memset(ev, 0, sizeof(ENG_EVENT));
  ev->pKEvent = (PKEVENT)obj;
  ev->fFlags = ENG_EVENT_USERMAPPED;
  return ev;
}

BOOL NTAPI EngUnmapEvent(PEVENT pEvent)
{
  if (!pEvent || !(pEvent->fFlags & ENG_EVENT_USERMAPPED) || !pEvent->pKEvent) {
    return FALSE;
  }

  ObfDereferenceObject(pEvent->pKEvent);
  ExFreePool(pEvent);
  return TRUE;
}

#define ENG_UMEM_SLOTS 512u
#define ENG_UMEM_MASK (ENG_UMEM_SLOTS - 1u)

typedef struct ENG_UMEM_ENTRY {
  PVOID Base;
  PEPROCESS Process;
  SIZE_T Size;
  PVOID Owner;
  ULONG Tag;
  UCHAR State;
} ENG_UMEM_ENTRY;

static ENG_UMEM_ENTRY g_umem_table[ENG_UMEM_SLOTS];
static ENG_UMEM_ENTRY g_umem_tmp[ENG_UMEM_SLOTS];
static ULONG g_umem_count;
static ULONG g_umem_tombs;

static void umem_rehash_locked(void)
{
  ULONG n = 0u;
  for (ULONG i = 0u; i < ENG_UMEM_SLOTS; i++) {
    if (g_umem_table[i].State == ENG_SLOT_OCCUPIED) {
      g_umem_tmp[n++] = g_umem_table[i];
    }
    memset(&g_umem_table[i], 0, sizeof(g_umem_table[i]));
  }

  g_umem_count = 0u;
  g_umem_tombs = 0u;

  for (ULONG i = 0u; i < n; i++) {
    ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)g_umem_tmp[i].Base) &
                ENG_UMEM_MASK;
    for (ULONG p = 0u; p < ENG_UMEM_SLOTS; p++) {
      if (g_umem_table[idx].State == ENG_SLOT_EMPTY) {
        g_umem_table[idx] = g_umem_tmp[i];
        g_umem_count++;
        break;
      }
      idx = (idx + 1u) & ENG_UMEM_MASK;
    }
  }
}

static BOOLEAN umem_insert(PVOID base, SIZE_T size, ULONG tag, PVOID owner)
{
  KIRQL irql;
  KeAcquireSpinLock(&g_umem_lock, &irql);
  if (g_umem_tombs &&
      (g_umem_count + g_umem_tombs) >= ((ENG_UMEM_SLOTS * 3u) / 4u)) {
    umem_rehash_locked();
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)base) & ENG_UMEM_MASK;
  ULONG tomb = ENG_UMEM_SLOTS;
  BOOLEAN ok = FALSE;

  for (ULONG p = 0u; p < ENG_UMEM_SLOTS; p++) {
    ENG_UMEM_ENTRY *e = &g_umem_table[idx];
    if (e->State == ENG_SLOT_EMPTY) {
      if (tomb < ENG_UMEM_SLOTS) {
        e = &g_umem_table[tomb];
        g_umem_tombs--;
      }
      e->Base = base;
      e->Process = PsGetCurrentProcess();
      e->Size = size;
      e->Owner = owner;
      e->Tag = tag;
      e->State = ENG_SLOT_OCCUPIED;
      g_umem_count++;
      ok = TRUE;
      break;
    }
    if (e->State == ENG_SLOT_OCCUPIED && e->Base == base) {
      e->Process = PsGetCurrentProcess();
      e->Size = size;
      e->Owner = owner;
      e->Tag = tag;
      ok = TRUE;
      break;
    }
    if (e->State == ENG_SLOT_TOMBSTONE && tomb == ENG_UMEM_SLOTS) {
      tomb = idx;
    }
    idx = (idx + 1u) & ENG_UMEM_MASK;
  }

  if (!ok && tomb < ENG_UMEM_SLOTS) {
    ENG_UMEM_ENTRY *e = &g_umem_table[tomb];
    g_umem_tombs--;
    e->Base = base;
    e->Process = PsGetCurrentProcess();
    e->Size = size;
    e->Owner = owner;
    e->Tag = tag;
    e->State = ENG_SLOT_OCCUPIED;
    g_umem_count++;
    ok = TRUE;
  }

  KeReleaseSpinLock(&g_umem_lock, irql);
  return ok;
}

static void umem_remove(PVOID base)
{
  KIRQL irql;
  KeAcquireSpinLock(&g_umem_lock, &irql);
  if (g_umem_count) {
    ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)base) & ENG_UMEM_MASK;
    for (ULONG p = 0u; p < ENG_UMEM_SLOTS; p++) {
      ENG_UMEM_ENTRY *e = &g_umem_table[idx];
      if (e->State == ENG_SLOT_EMPTY) {
        break;
      }
      if (e->State == ENG_SLOT_OCCUPIED && e->Base == base) {
        memset(e, 0, sizeof(*e));
        e->State = ENG_SLOT_TOMBSTONE;
        g_umem_count--;
        g_umem_tombs++;
        if (g_umem_tombs >= (ENG_UMEM_SLOTS / 4u)) {
          umem_rehash_locked();
        }
        break;
      }
      idx = (idx + 1u) & ENG_UMEM_MASK;
    }
  }
  KeReleaseSpinLock(&g_umem_lock, irql);
}

static PVOID eng_alloc_user_mem_common(SIZE_T cj, ULONG tag, PVOID owner)
{
  if (!cj) {
    return nullptr;
  }

  PVOID base = nullptr;
  SIZE_T region = cj;
  NTSTATUS st = ZwAllocateVirtualMemory((HANDLE)-1, &base, 0, &region,
                                        MEM_COMMIT | MEM_RESERVE,
                                        PAGE_READWRITE);
  if (!NT_SUCCESS(st) || !base) {
    return nullptr;
  }

  if (!umem_insert(base, region, tag, owner)) {
    SIZE_T free_sz = 0;
    ZwFreeVirtualMemory((HANDLE)-1, &base, &free_sz, MEM_RELEASE);
    return nullptr;
  }

  return base;
}

PVOID NTAPI EngAllocUserMem(SIZE_T cj, ULONG tag)
{
  return eng_alloc_user_mem_common(cj, tag, nullptr);
}

VOID NTAPI EngFreeUserMem(PVOID pv)
{
  if (!pv) {
    return;
  }

  umem_remove(pv);
  PVOID base = pv;
  SIZE_T sz = 0;
  ZwFreeVirtualMemory((HANDLE)-1, &base, &sz, MEM_RELEASE);
}

PVOID NTAPI EngAllocPrivateUserMem(PVOID psl, SIZE_T cj, ULONG tag)
{
  return eng_alloc_user_mem_common(cj, tag, psl);
}

VOID NTAPI EngFreePrivateUserMem(PVOID psl, PVOID pv)
{
  (void)psl;
  EngFreeUserMem(pv);
}

#define ENG_SEC_SLOTS 256u
#define ENG_SEC_MASK (ENG_SEC_SLOTS - 1u)

typedef struct ENG_SEC_ENTRY {
  PVOID SectionObj;
  HANDLE SectionHandle;
  PVOID Base;
  SIZE_T Size;
  ULONG Tag;
  BOOLEAN SystemView;
  UCHAR State;
} ENG_SEC_ENTRY;

typedef struct ENG_SEC_BASE_IDX {
  PVOID Base;
  PVOID SectionObj;
  UCHAR State;
} ENG_SEC_BASE_IDX;

static ENG_SEC_ENTRY g_sec_table[ENG_SEC_SLOTS];
static ENG_SEC_ENTRY g_sec_tmp[ENG_SEC_SLOTS];
static ENG_SEC_BASE_IDX g_sec_base_idx[ENG_SEC_SLOTS];
static ULONG g_sec_count;
static ULONG g_sec_tombs;

static void sec_base_insert_locked(PVOID base, PVOID sec_obj)
{
  if (!base || !sec_obj) {
    return;
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)base) & ENG_SEC_MASK;
  ULONG tomb = ENG_SEC_SLOTS;
  for (ULONG p = 0u; p < ENG_SEC_SLOTS; p++) {
    ENG_SEC_BASE_IDX *b = &g_sec_base_idx[idx];
    if (b->State == ENG_SLOT_EMPTY) {
      if (tomb < ENG_SEC_SLOTS) {
        b = &g_sec_base_idx[tomb];
      }
      b->Base = base;
      b->SectionObj = sec_obj;
      b->State = ENG_SLOT_OCCUPIED;
      return;
    }
    if (b->State == ENG_SLOT_OCCUPIED && b->Base == base) {
      b->SectionObj = sec_obj;
      return;
    }
    if (b->State == ENG_SLOT_TOMBSTONE && tomb == ENG_SEC_SLOTS) {
      tomb = idx;
    }
    idx = (idx + 1u) & ENG_SEC_MASK;
  }

  if (tomb < ENG_SEC_SLOTS) {
    g_sec_base_idx[tomb].Base = base;
    g_sec_base_idx[tomb].SectionObj = sec_obj;
    g_sec_base_idx[tomb].State = ENG_SLOT_OCCUPIED;
  }
}

static PVOID sec_base_find_locked(PVOID base)
{
  if (!base || !g_sec_count) {
    return nullptr;
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)base) & ENG_SEC_MASK;
  for (ULONG p = 0u; p < ENG_SEC_SLOTS; p++) {
    ENG_SEC_BASE_IDX *b = &g_sec_base_idx[idx];
    if (b->State == ENG_SLOT_EMPTY) {
      return nullptr;
    }
    if (b->State == ENG_SLOT_OCCUPIED && b->Base == base) {
      return b->SectionObj;
    }
    idx = (idx + 1u) & ENG_SEC_MASK;
  }

  return nullptr;
}

static void sec_base_remove_locked(PVOID base)
{
  if (!base) {
    return;
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)base) & ENG_SEC_MASK;
  for (ULONG p = 0u; p < ENG_SEC_SLOTS; p++) {
    ENG_SEC_BASE_IDX *b = &g_sec_base_idx[idx];
    if (b->State == ENG_SLOT_EMPTY) {
      return;
    }
    if (b->State == ENG_SLOT_OCCUPIED && b->Base == base) {
      b->Base = nullptr;
      b->SectionObj = nullptr;
      b->State = ENG_SLOT_TOMBSTONE;
      return;
    }
    idx = (idx + 1u) & ENG_SEC_MASK;
  }
}

static void sec_rehash_locked(void)
{
  ULONG n = 0u;
  for (ULONG i = 0u; i < ENG_SEC_SLOTS; i++) {
    if (g_sec_table[i].State == ENG_SLOT_OCCUPIED) {
      g_sec_tmp[n++] = g_sec_table[i];
    }
    memset(&g_sec_table[i], 0, sizeof(g_sec_table[i]));
    memset(&g_sec_base_idx[i], 0, sizeof(g_sec_base_idx[i]));
  }

  g_sec_count = 0u;
  g_sec_tombs = 0u;

  for (ULONG i = 0u; i < n; i++) {
    ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)g_sec_tmp[i].SectionObj) &
                ENG_SEC_MASK;
    for (ULONG p = 0u; p < ENG_SEC_SLOTS; p++) {
      if (g_sec_table[idx].State == ENG_SLOT_EMPTY) {
        g_sec_table[idx] = g_sec_tmp[i];
        sec_base_insert_locked(g_sec_tmp[i].Base, g_sec_tmp[i].SectionObj);
        g_sec_count++;
        break;
      }
      idx = (idx + 1u) & ENG_SEC_MASK;
    }
  }
}

static ENG_SEC_ENTRY *sec_find_locked(PVOID sec_obj)
{
  if (!sec_obj || !g_sec_count) {
    return nullptr;
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)sec_obj) & ENG_SEC_MASK;
  for (ULONG p = 0u; p < ENG_SEC_SLOTS; p++) {
    ENG_SEC_ENTRY *e = &g_sec_table[idx];
    if (e->State == ENG_SLOT_EMPTY) {
      return nullptr;
    }
    if (e->State == ENG_SLOT_OCCUPIED && e->SectionObj == sec_obj) {
      return e;
    }
    idx = (idx + 1u) & ENG_SEC_MASK;
  }

  return nullptr;
}

PVOID NTAPI EngAllocSectionMem(PVOID *ppvSectionObject, ULONG fl,
                               SIZE_T cjSize, ULONG ulTag)
{
  if (!ppvSectionObject || !cjSize) {
    return nullptr;
  }

  *ppvSectionObject = nullptr;
  LARGE_INTEGER max_size;
  max_size.QuadPart = (LONGLONG)cjSize;
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, nullptr, OBJ_KERNEL_HANDLE, nullptr, nullptr);

  HANDLE hsec = nullptr;
  NTSTATUS st = ZwCreateSection(&hsec, SECTION_ALL_ACCESS, &oa, &max_size,
                                PAGE_READWRITE, SEC_COMMIT, nullptr);
  if (!NT_SUCCESS(st) || !hsec) {
    return nullptr;
  }

  PVOID sec_obj = nullptr;
  st = ObReferenceObjectByHandle(hsec, SECTION_ALL_ACCESS, MmSectionObjectType,
                                 KernelMode, &sec_obj, nullptr);
  if (!NT_SUCCESS(st) || !sec_obj) {
    ZwClose(hsec);
    return nullptr;
  }

  PVOID base = nullptr;
  SIZE_T view_sz = cjSize;
  BOOLEAN sys_view = TRUE;
  st = MmMapViewInSystemSpace(sec_obj, &base, &view_sz);
  if (!NT_SUCCESS(st) || !base) {
    base = nullptr;
    view_sz = cjSize;
    sys_view = FALSE;
    st = ZwMapViewOfSection(hsec, (HANDLE)-1, &base, 0, 0, nullptr, &view_sz,
                            ViewUnmap, 0, PAGE_READWRITE);
    if (!NT_SUCCESS(st) || !base) {
      ObfDereferenceObject(sec_obj);
      ZwClose(hsec);
      return nullptr;
    }
  }

  if (fl & FL_ZERO_MEMORY) {
    memset(base, 0, cjSize);
  }

  ExAcquireFastMutex(&g_sec_mutex);
  if (g_sec_tombs &&
      (g_sec_count + g_sec_tombs) >= ((ENG_SEC_SLOTS * 3u) / 4u)) {
    sec_rehash_locked();
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)sec_obj) & ENG_SEC_MASK;
  ULONG tomb = ENG_SEC_SLOTS;
  BOOLEAN stored = FALSE;
  for (ULONG p = 0u; p < ENG_SEC_SLOTS; p++) {
    ENG_SEC_ENTRY *e = &g_sec_table[idx];
    if (e->State == ENG_SLOT_EMPTY) {
      if (tomb < ENG_SEC_SLOTS) {
        e = &g_sec_table[tomb];
        g_sec_tombs--;
      }
      e->SectionObj = sec_obj;
      e->SectionHandle = hsec;
      e->Base = base;
      e->Size = cjSize;
      e->Tag = ulTag;
      e->SystemView = sys_view;
      e->State = ENG_SLOT_OCCUPIED;
      sec_base_insert_locked(base, sec_obj);
      g_sec_count++;
      stored = TRUE;
      break;
    }
    if (e->State == ENG_SLOT_TOMBSTONE && tomb == ENG_SEC_SLOTS) {
      tomb = idx;
    }
    idx = (idx + 1u) & ENG_SEC_MASK;
  }
  ExReleaseFastMutex(&g_sec_mutex);

  if (!stored) {
    if (sys_view) {
      MmUnmapViewInSystemSpace(base);
    }
    else {
      ZwUnmapViewOfSection((HANDLE)-1, base);
    }
    ObfDereferenceObject(sec_obj);
    ZwClose(hsec);
    return nullptr;
  }

  *ppvSectionObject = sec_obj;
  return base;
}

BOOL NTAPI EngFreeSectionMem(PVOID pvSectionObject, PVOID pvMappedBase)
{
  if (!pvSectionObject && !pvMappedBase) {
    return FALSE;
  }

  HANDLE hsec = nullptr;
  PVOID sec_obj = nullptr;
  PVOID base = nullptr;
  BOOLEAN sys_view = FALSE;

  ExAcquireFastMutex(&g_sec_mutex);
  PVOID key = pvSectionObject ? pvSectionObject
                              : sec_base_find_locked(pvMappedBase);
  ENG_SEC_ENTRY *e = sec_find_locked(key);
  if (e) {
    sec_obj = e->SectionObj;
    hsec = e->SectionHandle;
    base = pvMappedBase ? pvMappedBase : e->Base;
    sys_view = e->SystemView;
    sec_base_remove_locked(e->Base);
    memset(e, 0, sizeof(*e));
    e->State = ENG_SLOT_TOMBSTONE;
    g_sec_count--;
    g_sec_tombs++;
    if (g_sec_tombs >= (ENG_SEC_SLOTS / 4u)) {
      sec_rehash_locked();
    }
  }
  ExReleaseFastMutex(&g_sec_mutex);

  if (!sec_obj) {
    if (pvMappedBase) {
      MmUnmapViewInSystemSpace(pvMappedBase);
    }
    return pvMappedBase != nullptr;
  }

  if (base) {
    if (sys_view) {
      MmUnmapViewInSystemSpace(base);
    }
    else {
      ZwUnmapViewOfSection((HANDLE)-1, base);
    }
  }

  ObfDereferenceObject(sec_obj);
  if (hsec) {
    ZwClose(hsec);
  }

  return TRUE;
}

BOOL NTAPI EngMapSection(PVOID pvSection, BOOL bMap, HANDLE hProcess,
                         PVOID *pvBaseAddress)
{
  if (!pvBaseAddress) {
    return FALSE;
  }

  HANDLE target = hProcess ? hProcess : (HANDLE)-1;
  if (!bMap) {
    if (!*pvBaseAddress) {
      return FALSE;
    }
    NTSTATUS st = ZwUnmapViewOfSection(target, *pvBaseAddress);
    return NT_SUCCESS(st) ? TRUE : FALSE;
  }

  if (!pvSection) {
    return FALSE;
  }

  HANDLE hsec = nullptr;
  SIZE_T view_sz = 0;
  ExAcquireFastMutex(&g_sec_mutex);
  ENG_SEC_ENTRY *e = sec_find_locked(pvSection);
  if (e) {
    hsec = e->SectionHandle;
    view_sz = e->Size;
  }
  ExReleaseFastMutex(&g_sec_mutex);

  if (!hsec) {
    return FALSE;
  }

  *pvBaseAddress = nullptr;
  NTSTATUS st = ZwMapViewOfSection(hsec, target, pvBaseAddress, 0, 0, nullptr,
                                   &view_sz, ViewUnmap, 0, PAGE_READWRITE);
  return NT_SUCCESS(st) ? TRUE : FALSE;
}

HANDLE NTAPI EngSecureMem(PVOID Address, ULONG cjLength)
{
  if (!Address || !cjLength) {
    return nullptr;
  }

  return MmSecureVirtualMemory(Address, (SIZE_T)cjLength, PAGE_READWRITE);
}

ULONG NTAPI EngGetTickCount(void)
{
  LARGE_INTEGER ticks;
  KeQueryTickCount(&ticks);
  ULONG inc = KeQueryTimeIncrement();
  return (ULONG)(((ULONGLONG)ticks.QuadPart * (ULONGLONG)inc) / 10000ull);
}

typedef struct _ENG_TIME_FIELDS {
  USHORT usYear;
  USHORT usMonth;
  USHORT usWeekday;
  USHORT usDay;
  USHORT usHour;
  USHORT usMinute;
  USHORT usSecond;
  USHORT usMilliseconds;
} ENG_TIME_FIELDS, *PENG_TIME_FIELDS;

VOID NTAPI EngQueryLocalTime(PENG_TIME_FIELDS ptf)
{
  if (!ptf) {
    return;
  }

  LARGE_INTEGER sys_time;
  LARGE_INTEGER loc_time;
  TIME_FIELDS tf;
  KeQuerySystemTime(&sys_time);
  ExSystemTimeToLocalTime(&sys_time, &loc_time);
  RtlTimeToTimeFields(&loc_time, &tf);

  ptf->usYear = (USHORT)tf.Year;
  ptf->usMonth = (USHORT)tf.Month;
  ptf->usWeekday = (USHORT)tf.Weekday;
  ptf->usDay = (USHORT)tf.Day;
  ptf->usHour = (USHORT)tf.Hour;
  ptf->usMinute = (USHORT)tf.Minute;
  ptf->usSecond = (USHORT)tf.Second;
  ptf->usMilliseconds = (USHORT)tf.Milliseconds;
}

VOID NTAPI EngQueryPerformanceCounter(LONGLONG *pPerformanceCount)
{
  if (!pPerformanceCount) {
    return;
  }

  LARGE_INTEGER cnt = KeQueryPerformanceCounter(nullptr);
  *pPerformanceCount = cnt.QuadPart;
}

VOID NTAPI EngQueryPerformanceFrequency(LONGLONG *pFrequency)
{
  if (!pFrequency) {
    return;
  }

  LARGE_INTEGER freq;
  freq.QuadPart = 0;
  KeQueryPerformanceCounter(&freq);
  *pFrequency = freq.QuadPart;
}

#define ENG_ERR_SLOTS 256u
#define ENG_ERR_MASK (ENG_ERR_SLOTS - 1u)

typedef struct ENG_ERR_ENTRY {
  HANDLE Tid;
  ULONG Error;
  UCHAR State;
} ENG_ERR_ENTRY;

static ENG_ERR_ENTRY g_err_table[ENG_ERR_SLOTS];

ULONG NTAPI EngGetLastError(void)
{
  PUCHAR teb = PsGetCurrentThreadTeb();
  if (teb) {
    ULONG err = 0u;
    if (NT_SUCCESS(MimeCopyFromUser(&err,
                                    teb + FIELD_OFFSET(TEB, LastErrorValue),
                                    sizeof(err)))) {
      return err;
    }
  }

  HANDLE tid = PsGetCurrentThreadId();
  ULONG found = 0u;
  KIRQL irql;
  KeAcquireSpinLock(&g_err_lock, &irql);
  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)tid) & ENG_ERR_MASK;
  for (ULONG p = 0u; p < ENG_ERR_SLOTS; p++) {
    ENG_ERR_ENTRY *e = &g_err_table[idx];
    if (e->State == ENG_SLOT_EMPTY) {
      break;
    }
    if (e->State == ENG_SLOT_OCCUPIED && e->Tid == tid) {
      found = e->Error;
      break;
    }
    idx = (idx + 1u) & ENG_ERR_MASK;
  }
  KeReleaseSpinLock(&g_err_lock, irql);
  return found;
}

VOID NTAPI EngSetLastError(ULONG iError)
{
  if (PsGetCurrentThreadTeb()) {
    W32SetLastError(iError);
    return;
  }

  HANDLE tid = PsGetCurrentThreadId();
  KIRQL irql;
  KeAcquireSpinLock(&g_err_lock, &irql);
  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)tid) & ENG_ERR_MASK;
  for (ULONG p = 0u; p < ENG_ERR_SLOTS; p++) {
    ENG_ERR_ENTRY *e = &g_err_table[idx];
    if (e->State == ENG_SLOT_EMPTY ||
        (e->State == ENG_SLOT_OCCUPIED && e->Tid == tid)) {
      e->Tid = tid;
      e->Error = iError;
      e->State = ENG_SLOT_OCCUPIED;
      break;
    }
    idx = (idx + 1u) & ENG_ERR_MASK;
  }
  KeReleaseSpinLock(&g_err_lock, irql);
}

HANDLE NTAPI EngGetProcessHandle(void)
{
  return (HANDLE)PsGetCurrentProcess();
}

#define ENG_QSA_MMX 0x00000100u
#define ENG_QSA_SSE 0x00002000u
#define ENG_QSA_3DNOW 0x00004000u
#define ENG_QSA_SSE2 0x00010000u
#define ENG_QSA_SSE3 0x00080000u

BOOL NTAPI EngQuerySystemAttribute(ULONG CapNum, PDWORD pCapability)
{
  if (!pCapability) {
    return FALSE;
  }

  if (CapNum == 1u) {
    SYSTEM_PROCESSOR_INFORMATION spi;
    memset(&spi, 0, sizeof(spi));
    ULONG bits = ENG_QSA_MMX | ENG_QSA_SSE | ENG_QSA_SSE2 | ENG_QSA_SSE3;
    if (NT_SUCCESS(ZwQuerySystemInformation(SystemProcessorInformation, &spi,
                                            sizeof(spi), nullptr))) {
      bits |= spi.ProcessorFeatureBits &
              (ENG_QSA_MMX | ENG_QSA_SSE | ENG_QSA_3DNOW | ENG_QSA_SSE2 |
               ENG_QSA_SSE3);
    }
    *pCapability = bits;
    return TRUE;
  }

  if (CapNum == 2u) {
    SYSTEM_BASIC_INFORMATION sbi;
    memset(&sbi, 0, sizeof(sbi));
    DWORD cpus = 1u;
    if (NT_SUCCESS(ZwQuerySystemInformation(SystemBasicInformation, &sbi,
                                            sizeof(sbi), nullptr)) &&
        sbi.NumberOfProcessors > 0) {
      cpus = (DWORD)(UCHAR)sbi.NumberOfProcessors;
    }
    *pCapability = cpus;
    return TRUE;
  }

  if (CapNum == 3u) {
    *pCapability = 0x40000000u;
    return TRUE;
  }

  if (CapNum == 4u) {
    *pCapability = 0x20000000u;
    return TRUE;
  }

  return FALSE;
}

BOOL NTAPI EngQueryDeviceAttribute(HDEV hdev, ULONG devAttr, VOID *pvIn,
                                   ULONG cjInSize, VOID *pvOut,
                                   ULONG cjOutSize)
{
  (void)hdev;
  (void)pvIn;
  (void)cjInSize;

  if (!pvOut || cjOutSize < sizeof(ULONG)) {
    return FALSE;
  }

  if (devAttr == 0u || devAttr == 1u) {
    *(PULONG)pvOut = 0u;
    return TRUE;
  }

  return FALSE;
}

DWORD NTAPI EngLpkInstalled(void)
{
  W32PROCESS *p = PsGetProcessWin32Process(PsGetCurrentProcess());
  return p ? p->LpkFlags : 0u;
}

VOID NTAPI EngGetCurrentCodePage(PUSHORT OemCodePage, PUSHORT AnsiCodePage)
{
  if (OemCodePage) {
    *OemCodePage = 437u;
  }
  if (AnsiCodePage) {
    *AnsiCodePage = 1252u;
  }
}

typedef struct ENG_FLOATING_SAVE {
  ULONG ControlWord;
  ULONG StatusWord;
  ULONG ErrorOffset;
  ULONG ErrorSelector;
  ULONG DataOffset;
  ULONG DataSelector;
  ULONG Cr0NpxState;
  ULONG Spare1;
} ENG_FLOATING_SAVE;

ULONG NTAPI EngSaveFloatingPointState(VOID *pBuffer, ULONG cjBufferSize)
{
  if (!pBuffer || cjBufferSize == 0u) {
    return (ULONG)sizeof(ENG_FLOATING_SAVE);
  }

  if (cjBufferSize < sizeof(ENG_FLOATING_SAVE)) {
    return 0u;
  }

  NTSTATUS st = KeSaveFloatingPointState(pBuffer);
  return NT_SUCCESS(st) ? 1u : 0u;
}

BOOL NTAPI EngRestoreFloatingPointState(VOID *pBuffer)
{
  if (!pBuffer) {
    return FALSE;
  }

  NTSTATUS st = KeRestoreFloatingPointState(pBuffer);
  return NT_SUCCESS(st) ? TRUE : FALSE;
}

INT NTAPI EngMulDiv(INT a, INT b, INT c)
{
  if (c == 0) {
    return ((a ^ b) < 0) ? (-2147483647 - 1) : 2147483647;
  }

  LONGLONG num = (LONGLONG)a * (LONGLONG)b;
  LONGLONG den = (LONGLONG)c;
  if (den < 0) {
    num = -num;
    den = -den;
  }

  LONGLONG half = den / 2;
  LONGLONG q = num >= 0 ? (num + half) / den : (num - half) / den;
  if (q > 2147483647LL) {
    return 2147483647;
  }
  if (q < (-2147483647LL - 1LL)) {
    return -2147483647 - 1;
  }

  return (INT)q;
}

typedef int(__cdecl *ENG_SORTCOMP)(const void *pv1, const void *pv2);

static void eng_swap_bytes(PBYTE a, PBYTE b, ULONG len)
{
  if (a == b) {
    return;
  }

  while (len >= sizeof(ULONG64)) {
    ULONG64 t;
    memcpy(&t, a, sizeof(t));
    memcpy(a, b, sizeof(t));
    memcpy(b, &t, sizeof(t));
    a += sizeof(ULONG64);
    b += sizeof(ULONG64);
    len -= (ULONG)sizeof(ULONG64);
  }

  while (len--) {
    BYTE t = *a;
    *a++ = *b;
    *b++ = t;
  }
}

static void eng_sift_down(PBYTE base, ULONG start, ULONG end, ULONG cj,
                          ENG_SORTCOMP cmp)
{
  ULONG root = start;
  while ((root * 2u + 1u) < end) {
    ULONG child = root * 2u + 1u;
    if ((child + 1u) < end &&
        cmp(base + (SIZE_T)child * cj, base + (SIZE_T)(child + 1u) * cj) < 0) {
      child++;
    }
    if (cmp(base + (SIZE_T)root * cj, base + (SIZE_T)child * cj) < 0) {
      eng_swap_bytes(base + (SIZE_T)root * cj, base + (SIZE_T)child * cj, cj);
      root = child;
    }
    else {
      break;
    }
  }
}

static void eng_heapsort_range(PBYTE base, ULONG count, ULONG cj,
                               ENG_SORTCOMP cmp)
{
  if (count < 2u) {
    return;
  }

  for (ULONG i = count / 2u; i > 0u; i--) {
    eng_sift_down(base, i - 1u, count, cj, cmp);
  }

  for (ULONG end = count - 1u; end > 0u; end--) {
    eng_swap_bytes(base, base + (SIZE_T)end * cj, cj);
    eng_sift_down(base, 0u, end, cj, cmp);
  }
}

static void eng_insertion_sort(PBYTE base, ULONG count, ULONG cj,
                               ENG_SORTCOMP cmp)
{
  for (ULONG i = 1u; i < count; i++) {
    ULONG j = i;
    while (j > 0u &&
           cmp(base + (SIZE_T)(j - 1u) * cj, base + (SIZE_T)j * cj) > 0) {
      eng_swap_bytes(base + (SIZE_T)(j - 1u) * cj, base + (SIZE_T)j * cj, cj);
      j--;
    }
  }
}

VOID NTAPI EngSort(PBYTE pjBuf, ULONG c, ULONG cjElem, ENG_SORTCOMP pfnComp)
{
  if (!pjBuf || c < 2u || cjElem == 0u || !pfnComp) {
    return;
  }

  typedef struct ENG_SORT_FRAME {
    ULONG Lo;
    ULONG Hi;
    ULONG Depth;
  } ENG_SORT_FRAME;

  ENG_SORT_FRAME stack[64];
  ULONG sp = 0u;
  ULONG max_depth = 0u;
  for (ULONG tmp = c; tmp > 1u; tmp >>= 1) {
    max_depth += 2u;
  }

  stack[sp].Lo = 0u;
  stack[sp].Hi = c;
  stack[sp].Depth = max_depth;
  sp++;

  while (sp > 0u) {
    ENG_SORT_FRAME cur = stack[--sp];
    ULONG n = cur.Hi - cur.Lo;
    PBYTE seg = pjBuf + (SIZE_T)cur.Lo * cjElem;

    if (n <= 16u) {
      eng_insertion_sort(seg, n, cjElem, pfnComp);
      continue;
    }

    if (cur.Depth == 0u || sp + 2u >= RTL_NUMBER_OF(stack)) {
      eng_heapsort_range(seg, n, cjElem, pfnComp);
      continue;
    }

    ULONG mid = n / 2u;
    if (pfnComp(seg + (SIZE_T)mid * cjElem, seg) < 0) {
      eng_swap_bytes(seg + (SIZE_T)mid * cjElem, seg, cjElem);
    }
    if (pfnComp(seg + (SIZE_T)(n - 1u) * cjElem, seg) < 0) {
      eng_swap_bytes(seg + (SIZE_T)(n - 1u) * cjElem, seg, cjElem);
    }
    if (pfnComp(seg + (SIZE_T)(n - 1u) * cjElem,
                seg + (SIZE_T)mid * cjElem) < 0) {
      eng_swap_bytes(seg + (SIZE_T)(n - 1u) * cjElem,
                     seg + (SIZE_T)mid * cjElem, cjElem);
    }

    eng_swap_bytes(seg + (SIZE_T)mid * cjElem,
                   seg + (SIZE_T)(n - 1u) * cjElem, cjElem);
    PBYTE pivot = seg + (SIZE_T)(n - 1u) * cjElem;
    ULONG i = 0u;
    for (ULONG j = 0u; j < n - 1u; j++) {
      if (pfnComp(seg + (SIZE_T)j * cjElem, pivot) <= 0) {
        eng_swap_bytes(seg + (SIZE_T)i * cjElem, seg + (SIZE_T)j * cjElem,
                       cjElem);
        i++;
      }
    }
    eng_swap_bytes(seg + (SIZE_T)i * cjElem, pivot, cjElem);

    ULONG left_n = i;
    ULONG right_n = n - i - 1u;
    if (left_n > right_n) {
      if (left_n > 1u) {
        stack[sp].Lo = cur.Lo;
        stack[sp].Hi = cur.Lo + i;
        stack[sp].Depth = cur.Depth - 1u;
        sp++;
      }
      if (right_n > 1u) {
        stack[sp].Lo = cur.Lo + i + 1u;
        stack[sp].Hi = cur.Hi;
        stack[sp].Depth = cur.Depth - 1u;
        sp++;
      }
    }
    else {
      if (right_n > 1u) {
        stack[sp].Lo = cur.Lo + i + 1u;
        stack[sp].Hi = cur.Hi;
        stack[sp].Depth = cur.Depth - 1u;
        sp++;
      }
      if (left_n > 1u) {
        stack[sp].Lo = cur.Lo;
        stack[sp].Hi = cur.Lo + i;
        stack[sp].Depth = cur.Depth - 1u;
        sp++;
      }
    }
  }
}

VOID __cdecl EngDebugPrint(PCHAR StandardPrefix, PCHAR DebugMessage,
                           va_list ap)
{
  if (!DebugMessage) {
    return;
  }

  vDbgPrintExWithPrefix(StandardPrefix ? StandardPrefix : "", 0x70u, 0u,
                        DebugMessage, ap);
}

static const WCHAR g_cp1252_80_9f[32] = {
  0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
  0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
  0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
  0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

static INT eng_utf8_to_utf16(const UCHAR *src, INT src_len, LPWSTR dst,
                             INT dst_chars)
{
  INT out = 0;
  INT i = 0;
  while (i < src_len) {
    ULONG cp = 0u;
    UCHAR b0 = src[i++];
    if (b0 < 0x80u) {
      cp = b0;
    }
    else if ((b0 & 0xE0u) == 0xC0u && i < src_len &&
             (src[i] & 0xC0u) == 0x80u) {
      cp = ((ULONG)(b0 & 0x1Fu) << 6) | (ULONG)(src[i++] & 0x3Fu);
    }
    else if ((b0 & 0xF0u) == 0xE0u && i + 1 < src_len &&
             (src[i] & 0xC0u) == 0x80u && (src[i + 1] & 0xC0u) == 0x80u) {
      cp = ((ULONG)(b0 & 0x0Fu) << 12) | ((ULONG)(src[i] & 0x3Fu) << 6) |
           (ULONG)(src[i + 1] & 0x3Fu);
      i += 2;
    }
    else if ((b0 & 0xF8u) == 0xF0u && i + 2 < src_len &&
             (src[i] & 0xC0u) == 0x80u && (src[i + 1] & 0xC0u) == 0x80u &&
             (src[i + 2] & 0xC0u) == 0x80u) {
      cp = ((ULONG)(b0 & 0x07u) << 18) | ((ULONG)(src[i] & 0x3Fu) << 12) |
           ((ULONG)(src[i + 1] & 0x3Fu) << 6) | (ULONG)(src[i + 2] & 0x3Fu);
      i += 3;
    }
    else {
      cp = 0xFFFDu;
    }

    if (cp <= 0xFFFFu) {
      if (dst && dst_chars > 0) {
        if (out >= dst_chars) {
          break;
        }
        dst[out] = (WCHAR)cp;
      }
      out++;
    }
    else if (cp <= 0x10FFFFu) {
      ULONG v = cp - 0x10000u;
      if (dst && dst_chars > 0) {
        if (out + 1 >= dst_chars) {
          break;
        }
        dst[out] = (WCHAR)(0xD800u + (v >> 10));
        dst[out + 1] = (WCHAR)(0xDC00u + (v & 0x3FFu));
      }
      out += 2;
    }
  }

  return out * (INT)sizeof(WCHAR);
}

static INT eng_utf16_to_utf8(const WCHAR *src, INT src_chars, LPSTR dst,
                             INT dst_bytes)
{
  INT out = 0;
  INT i = 0;
  while (i < src_chars) {
    ULONG cp = src[i++];
    if (cp >= 0xD800u && cp <= 0xDBFFu && i < src_chars &&
        src[i] >= 0xDC00u && src[i] <= 0xDFFFu) {
      cp = 0x10000u + (((cp - 0xD800u) << 10) | ((ULONG)src[i++] - 0xDC00u));
    }

    UCHAR enc[4];
    INT len = 0;
    if (cp < 0x80u) {
      enc[0] = (UCHAR)cp;
      len = 1;
    }
    else if (cp < 0x800u) {
      enc[0] = (UCHAR)(0xC0u | (cp >> 6));
      enc[1] = (UCHAR)(0x80u | (cp & 0x3Fu));
      len = 2;
    }
    else if (cp < 0x10000u) {
      enc[0] = (UCHAR)(0xE0u | (cp >> 12));
      enc[1] = (UCHAR)(0x80u | ((cp >> 6) & 0x3Fu));
      enc[2] = (UCHAR)(0x80u | (cp & 0x3Fu));
      len = 3;
    }
    else {
      enc[0] = (UCHAR)(0xF0u | (cp >> 18));
      enc[1] = (UCHAR)(0x80u | ((cp >> 12) & 0x3Fu));
      enc[2] = (UCHAR)(0x80u | ((cp >> 6) & 0x3Fu));
      enc[3] = (UCHAR)(0x80u | (cp & 0x3Fu));
      len = 4;
    }

    if (dst && dst_bytes > 0) {
      if (out + len > dst_bytes) {
        break;
      }
      memcpy(dst + out, enc, (SIZE_T)len);
    }
    out += len;
  }

  return out;
}

INT NTAPI EngMultiByteToWideChar(UINT CodePage, LPWSTR WideCharString,
                                 INT BytesInWideCharString,
                                 LPSTR MultiByteString,
                                 INT BytesInMultiByteString)
{
  if (!MultiByteString) {
    return -1;
  }

  INT src_len = BytesInMultiByteString;
  if (src_len < 0) {
    src_len = (INT)strlen(MultiByteString) + 1;
  }

  if (src_len == 0) {
    return 0;
  }

  if (CodePage == 65001u) {
    INT dst_chars = (WideCharString && BytesInWideCharString > 0)
                        ? (BytesInWideCharString / (INT)sizeof(WCHAR))
                        : 0;
    return eng_utf8_to_utf16((const UCHAR *)MultiByteString, src_len,
                             WideCharString, dst_chars);
  }

  if (!WideCharString || BytesInWideCharString <= 0) {
    return src_len * (INT)sizeof(WCHAR);
  }

  if (CodePage == 1252u || CodePage == 0u) {
    INT max_chars = BytesInWideCharString / (INT)sizeof(WCHAR);
    INT n = src_len < max_chars ? src_len : max_chars;
    const UCHAR *src = (const UCHAR *)MultiByteString;
    for (INT i = 0; i < n; i++) {
      UCHAR b = src[i];
      WideCharString[i] = (b >= 0x80u && b <= 0x9Fu) ? g_cp1252_80_9f[b - 0x80u]
                                                     : (WCHAR)b;
    }
    return n * (INT)sizeof(WCHAR);
  }

  ULONG written = 0u;
  NTSTATUS st = RtlMultiByteToUnicodeN(WideCharString,
                                       (ULONG)BytesInWideCharString, &written,
                                       MultiByteString, (ULONG)src_len);
  return NT_SUCCESS(st) ? (INT)written : -1;
}

INT NTAPI EngWideCharToMultiByte(UINT CodePage, LPWSTR WideCharString,
                                 INT BytesInWideCharString,
                                 LPSTR MultiByteString,
                                 INT BytesInMultiByteString)
{
  if (!WideCharString) {
    return -1;
  }

  INT src_bytes = BytesInWideCharString;
  if (src_bytes < 0) {
    src_bytes = (INT)((wcslen(WideCharString) + 1u) * sizeof(WCHAR));
  }

  INT src_chars = src_bytes / (INT)sizeof(WCHAR);
  if (src_chars == 0) {
    return 0;
  }

  if (CodePage == 65001u) {
    return eng_utf16_to_utf8(WideCharString, src_chars, MultiByteString,
                             MultiByteString ? BytesInMultiByteString : 0);
  }

  if (!MultiByteString || BytesInMultiByteString <= 0) {
    return src_chars;
  }

  if (CodePage == 1252u || CodePage == 0u) {
    INT n = src_chars < BytesInMultiByteString ? src_chars
                                               : BytesInMultiByteString;
    for (INT i = 0; i < n; i++) {
      WCHAR wc = WideCharString[i];
      if (wc < 0x80u || (wc >= 0xA0u && wc <= 0xFFu)) {
        MultiByteString[i] = (CHAR)wc;
      }
      else {
        CHAR mapped = '?';
        for (ULONG k = 0u; k < 32u; k++) {
          if (g_cp1252_80_9f[k] == wc) {
            mapped = (CHAR)(0x80u + k);
            break;
          }
        }
        MultiByteString[i] = mapped;
      }
    }
    return n;
  }

  ULONG written = 0u;
  NTSTATUS st = RtlUnicodeToMultiByteN(MultiByteString,
                                       (ULONG)BytesInMultiByteString, &written,
                                       WideCharString, (ULONG)src_bytes);
  return NT_SUCCESS(st) ? (INT)written : -1;
}

static BOOLEAN eng_build_nt_path(PCWSTR in, BOOLEAN use_sys32, PWSTR out,
                                 ULONG cap)
{
  if (!in || !in[0] || !out || cap < 32u) {
    return FALSE;
  }

  PCWSTR prefix = L"";
  if (in[0] == L'\\') {
    prefix = L"";
  }
  else if (in[1] == L':') {
    prefix = L"\\??\\";
  }
  else if (use_sys32) {
    prefix = L"\\SystemRoot\\System32\\";
  }
  else {
    prefix = L"\\??\\";
  }

  SIZE_T plen = wcslen(prefix);
  SIZE_T ilen = wcslen(in);
  if (plen + ilen + 1u > cap) {
    return FALSE;
  }

  if (plen) {
    memcpy(out, prefix, plen * sizeof(WCHAR));
  }
  memcpy(out + plen, in, (ilen + 1u) * sizeof(WCHAR));
  return TRUE;
}

static BOOLEAN eng_read_entire_file(HANDLE hfile, PVOID *out_buf,
                                    ULONG *out_size)
{
  FILE_STANDARD_INFORMATION fsi;
  IO_STATUS_BLOCK iosb;
  memset(&fsi, 0, sizeof(fsi));
  memset(&iosb, 0, sizeof(iosb));
  NTSTATUS st = ZwQueryInformationFile(hfile, &iosb, &fsi, sizeof(fsi),
                                       FileStandardInformation);
  if (!NT_SUCCESS(st)) {
    return FALSE;
  }

  if (fsi.EndOfFile.QuadPart < 0 || fsi.EndOfFile.QuadPart > 0x10000000LL) {
    return FALSE;
  }

  ULONG sz = (ULONG)fsi.EndOfFile.QuadPart;
  PVOID buf = ExAllocatePoolWithTag(NonPagedPoolNx, sz ? sz : 1u,
                                    W32_TAG('G', 'M', 'o', 'd'));
  if (!buf) {
    return FALSE;
  }

  memset(buf, 0, sz ? sz : 1u);
  ULONG done = 0u;
  while (done < sz) {
    LARGE_INTEGER off;
    off.QuadPart = (LONGLONG)done;
    memset(&iosb, 0, sizeof(iosb));
    st = ZwReadFile(hfile, nullptr, nullptr, nullptr, &iosb,
                    (PUCHAR)buf + done, sz - done, &off, nullptr);
    if (!NT_SUCCESS(st) || iosb.Information == 0) {
      break;
    }
    done += (ULONG)iosb.Information;
  }

  *out_buf = buf;
  *out_size = done;
  return TRUE;
}

static BOOLEAN eng_pe_get_dirs(const UCHAR *base, ULONG size, BOOLEAN mapped,
                               IMAGE_DATA_DIRECTORY **out_dirs,
                               ULONG *out_num_dirs,
                               IMAGE_SECTION_HEADER **out_sects,
                               USHORT *out_num_sects)
{
  if (!base || size < sizeof(IMAGE_DOS_HEADER)) {
    return FALSE;
  }

  const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
  if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0) {
    return FALSE;
  }

  ULONG lfanew = (ULONG)dos->e_lfanew;
  if (lfanew + sizeof(ULONG) + sizeof(IMAGE_FILE_HEADER) + 2u > size) {
    return FALSE;
  }

  const IMAGE_NT_HEADERS64 *nt64 = (const IMAGE_NT_HEADERS64 *)(base + lfanew);
  if (nt64->Signature != IMAGE_NT_SIGNATURE) {
    return FALSE;
  }

  USHORT magic = nt64->OptionalHeader.Magic;
  USHORT nsect = nt64->FileHeader.NumberOfSections;
  ULONG opt_off = (ULONG)offsetof(IMAGE_NT_HEADERS64, OptionalHeader);
  ULONG sect_off = lfanew + opt_off + nt64->FileHeader.SizeOfOptionalHeader;
  if (sect_off + (ULONG)nsect * (ULONG)sizeof(IMAGE_SECTION_HEADER) > size) {
    return FALSE;
  }

  *out_sects = (IMAGE_SECTION_HEADER *)(base + sect_off);
  *out_num_sects = nsect;
  (void)mapped;

  if (magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
    if (lfanew + sizeof(IMAGE_NT_HEADERS64) > size) {
      return FALSE;
    }
    *out_dirs = (IMAGE_DATA_DIRECTORY *)nt64->OptionalHeader.DataDirectory;
    *out_num_dirs = nt64->OptionalHeader.NumberOfRvaAndSizes;
    return TRUE;
  }

  if (magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
    const IMAGE_NT_HEADERS32 *nt32 =
        (const IMAGE_NT_HEADERS32 *)(base + lfanew);
    if (lfanew + sizeof(IMAGE_NT_HEADERS32) > size) {
      return FALSE;
    }
    *out_dirs = (IMAGE_DATA_DIRECTORY *)nt32->OptionalHeader.DataDirectory;
    *out_num_dirs = nt32->OptionalHeader.NumberOfRvaAndSizes;
    return TRUE;
  }

  return FALSE;
}

static BOOLEAN eng_pe_rva_to_off(ULONG rva, ULONG size, BOOLEAN mapped,
                                 const IMAGE_SECTION_HEADER *sects,
                                 USHORT nsect, ULONG *out_off)
{
  if (mapped) {
    if (rva >= size) {
      return FALSE;
    }
    *out_off = rva;
    return TRUE;
  }

  for (USHORT i = 0u; i < nsect; i++) {
    ULONG va = sects[i].VirtualAddress;
    ULONG span = sects[i].Misc.VirtualSize;
    if (sects[i].SizeOfRawData > span) {
      span = sects[i].SizeOfRawData;
    }
    if (rva >= va && rva < va + span) {
      ULONG delta = rva - va;
      if (delta >= sects[i].SizeOfRawData) {
        return FALSE;
      }
      ULONG off = sects[i].PointerToRawData + delta;
      if (off >= size) {
        return FALSE;
      }
      *out_off = off;
      return TRUE;
    }
  }

  if (rva < size) {
    *out_off = rva;
    return TRUE;
  }

  return FALSE;
}

static const IMAGE_RESOURCE_DIRECTORY_ENTRY *
eng_rsrc_find_id(const UCHAR *rsrc, ULONG rsrc_sz, ULONG dir_off, USHORT id,
                 BOOLEAN match_any)
{
  if (dir_off + sizeof(IMAGE_RESOURCE_DIRECTORY) > rsrc_sz) {
    return nullptr;
  }

  const IMAGE_RESOURCE_DIRECTORY *dir =
      (const IMAGE_RESOURCE_DIRECTORY *)(rsrc + dir_off);
  ULONG total = (ULONG)dir->NumberOfNamedEntries +
                (ULONG)dir->NumberOfIdEntries;
  ULONG ent_off = dir_off + (ULONG)sizeof(IMAGE_RESOURCE_DIRECTORY);
  if (ent_off + total * sizeof(IMAGE_RESOURCE_DIRECTORY_ENTRY) > rsrc_sz) {
    return nullptr;
  }

  const IMAGE_RESOURCE_DIRECTORY_ENTRY *ents =
      (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(rsrc + ent_off);
  if (match_any && total > 0u) {
    return &ents[0];
  }

  for (ULONG i = dir->NumberOfNamedEntries; i < total; i++) {
    if ((ents[i].Name & 0x80000000u) == 0u &&
        (USHORT)(ents[i].Name & 0xFFFFu) == id) {
      return &ents[i];
    }
  }

  return nullptr;
}

static PVOID eng_pe_find_resource(const UCHAR *base, ULONG size,
                                  BOOLEAN mapped, INT iName, INT iType,
                                  PULONG pulSize)
{
  IMAGE_DATA_DIRECTORY *dirs = nullptr;
  ULONG ndirs = 0u;
  IMAGE_SECTION_HEADER *sects = nullptr;
  USHORT nsect = 0u;

  if (!eng_pe_get_dirs(base, size, mapped, &dirs, &ndirs, &sects, &nsect)) {
    return nullptr;
  }

  if (ndirs <= IMAGE_DIRECTORY_ENTRY_RESOURCE) {
    return nullptr;
  }

  ULONG rsrc_rva = dirs[IMAGE_DIRECTORY_ENTRY_RESOURCE].VirtualAddress;
  ULONG rsrc_sz = dirs[IMAGE_DIRECTORY_ENTRY_RESOURCE].Size;
  if (!rsrc_rva || !rsrc_sz) {
    return nullptr;
  }

  ULONG rsrc_off = 0u;
  if (!eng_pe_rva_to_off(rsrc_rva, size, mapped, sects, nsect, &rsrc_off)) {
    return nullptr;
  }

  if (rsrc_off + rsrc_sz > size) {
    rsrc_sz = size - rsrc_off;
  }

  const UCHAR *rsrc = base + rsrc_off;
  const IMAGE_RESOURCE_DIRECTORY_ENTRY *e1 =
      eng_rsrc_find_id(rsrc, rsrc_sz, 0u, (USHORT)iType, FALSE);
  if (!e1 || !(e1->OffsetToData & 0x80000000u)) {
    return nullptr;
  }

  const IMAGE_RESOURCE_DIRECTORY_ENTRY *e2 = eng_rsrc_find_id(
      rsrc, rsrc_sz, e1->OffsetToData & 0x7FFFFFFFu, (USHORT)iName, FALSE);
  if (!e2 || !(e2->OffsetToData & 0x80000000u)) {
    return nullptr;
  }

  const IMAGE_RESOURCE_DIRECTORY_ENTRY *e3 = eng_rsrc_find_id(
      rsrc, rsrc_sz, e2->OffsetToData & 0x7FFFFFFFu, 0u, TRUE);
  if (!e3 || (e3->OffsetToData & 0x80000000u)) {
    return nullptr;
  }

  ULONG data_ent_off = e3->OffsetToData;
  if (data_ent_off + sizeof(IMAGE_RESOURCE_DATA_ENTRY) > rsrc_sz) {
    return nullptr;
  }

  const IMAGE_RESOURCE_DATA_ENTRY *de =
      (const IMAGE_RESOURCE_DATA_ENTRY *)(rsrc + data_ent_off);
  ULONG data_off = 0u;
  if (!eng_pe_rva_to_off(de->OffsetToData, size, mapped, sects, nsect,
                         &data_off)) {
    return nullptr;
  }

  if (data_off + de->Size > size) {
    return nullptr;
  }

  if (pulSize) {
    *pulSize = de->Size;
  }

  return (PVOID)(base + data_off);
}

static PVOID eng_pe_find_export(const UCHAR *base, ULONG size, BOOLEAN mapped,
                                LPCSTR proc_name)
{
  IMAGE_DATA_DIRECTORY *dirs = nullptr;
  ULONG ndirs = 0u;
  IMAGE_SECTION_HEADER *sects = nullptr;
  USHORT nsect = 0u;

  if (!proc_name ||
      !eng_pe_get_dirs(base, size, mapped, &dirs, &ndirs, &sects, &nsect)) {
    return nullptr;
  }

  if (ndirs <= IMAGE_DIRECTORY_ENTRY_EXPORT) {
    return nullptr;
  }

  ULONG exp_rva = dirs[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress;
  if (!exp_rva) {
    return nullptr;
  }

  ULONG exp_off = 0u;
  if (!eng_pe_rva_to_off(exp_rva, size, mapped, sects, nsect, &exp_off) ||
      exp_off + sizeof(IMAGE_EXPORT_DIRECTORY) > size) {
    return nullptr;
  }

  const IMAGE_EXPORT_DIRECTORY *exp =
      (const IMAGE_EXPORT_DIRECTORY *)(base + exp_off);
  ULONG funcs_off = 0u;
  if (!eng_pe_rva_to_off(exp->AddressOfFunctions, size, mapped, sects, nsect,
                         &funcs_off)) {
    return nullptr;
  }

  if (funcs_off + exp->NumberOfFunctions * sizeof(ULONG) > size) {
    return nullptr;
  }

  const ULONG *funcs = (const ULONG *)(base + funcs_off);
  ULONG func_idx = exp->NumberOfFunctions;

  if (((ULONG_PTR)proc_name >> 16) == 0u) {
    ULONG ord = (ULONG)(ULONG_PTR)proc_name;
    if (ord >= exp->Base && (ord - exp->Base) < exp->NumberOfFunctions) {
      func_idx = ord - exp->Base;
    }
  }
  else {
    ULONG names_off = 0u;
    ULONG ords_off = 0u;
    if (!eng_pe_rva_to_off(exp->AddressOfNames, size, mapped, sects, nsect,
                           &names_off) ||
        !eng_pe_rva_to_off(exp->AddressOfNameOrdinals, size, mapped, sects,
                           nsect, &ords_off)) {
      return nullptr;
    }

    if (names_off + exp->NumberOfNames * sizeof(ULONG) > size ||
        ords_off + exp->NumberOfNames * sizeof(USHORT) > size) {
      return nullptr;
    }

    const ULONG *names = (const ULONG *)(base + names_off);
    const USHORT *ords = (const USHORT *)(base + ords_off);
    ULONG lo = 0u;
    ULONG hi = exp->NumberOfNames;

    while (lo < hi) {
      ULONG mid = lo + (hi - lo) / 2u;
      ULONG n_off = 0u;
      if (!eng_pe_rva_to_off(names[mid], size, mapped, sects, nsect, &n_off)) {
        break;
      }
      int cmp = strcmp(proc_name, (const char *)(base + n_off));
      if (cmp == 0) {
        if (ords[mid] < exp->NumberOfFunctions) {
          func_idx = ords[mid];
        }
        break;
      }
      if (cmp < 0) {
        hi = mid;
      }
      else {
        lo = mid + 1u;
      }
    }
  }

  if (func_idx >= exp->NumberOfFunctions) {
    return nullptr;
  }

  ULONG fn_off = 0u;
  if (!eng_pe_rva_to_off(funcs[func_idx], size, mapped, sects, nsect,
                         &fn_off)) {
    return nullptr;
  }

  return (PVOID)(base + fn_off);
}

#define ENG_MOD_SLOTS 256u
#define ENG_MOD_MASK (ENG_MOD_SLOTS - 1u)

typedef struct ENG_MODULE {
  HANDLE FileHandle;
  PVOID Data;
  ULONG Size;
  BOOLEAN Writable;
  WCHAR Path[261];
} ENG_MODULE;

typedef struct ENG_MOD_SLOT {
  HANDLE Key;
  ENG_MODULE *Mod;
  UCHAR State;
} ENG_MOD_SLOT;

static ENG_MOD_SLOT g_mod_table[ENG_MOD_SLOTS];
static ENG_MOD_SLOT g_mod_tmp[ENG_MOD_SLOTS];
static ULONG g_mod_count;
static ULONG g_mod_tombs;

static void mod_rehash_locked(void)
{
  ULONG n = 0u;
  for (ULONG i = 0u; i < ENG_MOD_SLOTS; i++) {
    if (g_mod_table[i].State == ENG_SLOT_OCCUPIED) {
      g_mod_tmp[n++] = g_mod_table[i];
    }
    memset(&g_mod_table[i], 0, sizeof(g_mod_table[i]));
  }

  g_mod_count = 0u;
  g_mod_tombs = 0u;

  for (ULONG i = 0u; i < n; i++) {
    ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)g_mod_tmp[i].Key) &
                ENG_MOD_MASK;
    for (ULONG p = 0u; p < ENG_MOD_SLOTS; p++) {
      if (g_mod_table[idx].State == ENG_SLOT_EMPTY) {
        g_mod_table[idx] = g_mod_tmp[i];
        g_mod_count++;
        break;
      }
      idx = (idx + 1u) & ENG_MOD_MASK;
    }
  }
}

static BOOLEAN mod_insert_locked(HANDLE key, ENG_MODULE *mod)
{
  if (g_mod_tombs &&
      (g_mod_count + g_mod_tombs) >= ((ENG_MOD_SLOTS * 3u) / 4u)) {
    mod_rehash_locked();
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)key) & ENG_MOD_MASK;
  ULONG tomb = ENG_MOD_SLOTS;
  for (ULONG p = 0u; p < ENG_MOD_SLOTS; p++) {
    ENG_MOD_SLOT *s = &g_mod_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      if (tomb < ENG_MOD_SLOTS) {
        s = &g_mod_table[tomb];
        g_mod_tombs--;
      }
      s->Key = key;
      s->Mod = mod;
      s->State = ENG_SLOT_OCCUPIED;
      g_mod_count++;
      return TRUE;
    }
    if (s->State == ENG_SLOT_TOMBSTONE && tomb == ENG_MOD_SLOTS) {
      tomb = idx;
    }
    idx = (idx + 1u) & ENG_MOD_MASK;
  }

  if (tomb < ENG_MOD_SLOTS) {
    g_mod_tombs--;
    g_mod_table[tomb].Key = key;
    g_mod_table[tomb].Mod = mod;
    g_mod_table[tomb].State = ENG_SLOT_OCCUPIED;
    g_mod_count++;
    return TRUE;
  }

  return FALSE;
}

static ENG_MODULE *mod_find_locked(HANDLE key)
{
  if (!key || !g_mod_count) {
    return nullptr;
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)key) & ENG_MOD_MASK;
  for (ULONG p = 0u; p < ENG_MOD_SLOTS; p++) {
    ENG_MOD_SLOT *s = &g_mod_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      return nullptr;
    }
    if (s->State == ENG_SLOT_OCCUPIED && s->Key == key) {
      return s->Mod;
    }
    idx = (idx + 1u) & ENG_MOD_MASK;
  }

  return nullptr;
}

static ENG_MODULE *mod_remove_locked(HANDLE key)
{
  if (!key || !g_mod_count) {
    return nullptr;
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)key) & ENG_MOD_MASK;
  for (ULONG p = 0u; p < ENG_MOD_SLOTS; p++) {
    ENG_MOD_SLOT *s = &g_mod_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      return nullptr;
    }
    if (s->State == ENG_SLOT_OCCUPIED && s->Key == key) {
      ENG_MODULE *mod = s->Mod;
      s->Key = nullptr;
      s->Mod = nullptr;
      s->State = ENG_SLOT_TOMBSTONE;
      g_mod_count--;
      g_mod_tombs++;
      if (g_mod_tombs >= (ENG_MOD_SLOTS / 4u)) {
        mod_rehash_locked();
      }
      return mod;
    }
    idx = (idx + 1u) & ENG_MOD_MASK;
  }

  return nullptr;
}

static HANDLE eng_load_module_internal(LPWSTR pwsz, BOOLEAN writable,
                                       ULONG alloc_size)
{
  WCHAR nt_path[261];
  if (!eng_build_nt_path(pwsz, TRUE, nt_path, RTL_NUMBER_OF(nt_path))) {
    return nullptr;
  }

  UNICODE_STRING us;
  us.Buffer = nt_path;
  us.Length = (USHORT)(wcslen(nt_path) * sizeof(WCHAR));
  us.MaximumLength = (USHORT)(us.Length + sizeof(WCHAR));

  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                             nullptr, nullptr);

  IO_STATUS_BLOCK iosb;
  memset(&iosb, 0, sizeof(iosb));
  HANDLE hfile = nullptr;
  ACCESS_MASK access = writable ? (GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE)
                                : (GENERIC_READ | SYNCHRONIZE);
  ULONG disp = writable ? (alloc_size ? FILE_OVERWRITE_IF : FILE_OPEN_IF)
                        : FILE_OPEN;
  NTSTATUS st = ZwCreateFile(&hfile, access, &oa, &iosb, nullptr,
                             FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, disp,
                             FILE_SYNCHRONOUS_IO_NONALERT |
                                 FILE_NON_DIRECTORY_FILE,
                             nullptr, 0u);
  if (!NT_SUCCESS(st) || !hfile) {
    return nullptr;
  }

  PVOID data = nullptr;
  ULONG sz = 0u;
  if (writable && alloc_size > 0u) {
    data = ExAllocatePoolWithTag(NonPagedPoolNx, alloc_size,
                                 W32_TAG('G', 'M', 'o', 'd'));
    if (!data) {
      ZwClose(hfile);
      return nullptr;
    }
    memset(data, 0, alloc_size);
    sz = alloc_size;
  }
  else {
    if (!eng_read_entire_file(hfile, &data, &sz)) {
      ZwClose(hfile);
      return nullptr;
    }
  }

  ENG_MODULE *mod = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(ENG_MODULE),
                                          W32_TAG('G', 'M', 'o', 'd'));
  if (!mod) {
    ExFreePool(data);
    ZwClose(hfile);
    return nullptr;
  }

  memset(mod, 0, sizeof(*mod));
  mod->FileHandle = hfile;
  mod->Data = data;
  mod->Size = sz;
  mod->Writable = writable;
  memcpy(mod->Path, nt_path, (wcslen(nt_path) + 1u) * sizeof(WCHAR));

  HANDLE handle = (HANDLE)mod;
  ExAcquireFastMutex(&g_io_mutex);
  BOOLEAN ok = mod_insert_locked(handle, mod);
  ExReleaseFastMutex(&g_io_mutex);

  if (!ok) {
    ExFreePool(mod->Data);
    ZwClose(mod->FileHandle);
    ExFreePool(mod);
    return nullptr;
  }

  return handle;
}

HANDLE NTAPI EngLoadModule(LPWSTR pwsz)
{
  return eng_load_module_internal(pwsz, FALSE, 0u);
}

HANDLE NTAPI EngLoadModuleForWrite(LPWSTR pwsz, ULONG cjSizeOfModule)
{
  return eng_load_module_internal(pwsz, TRUE, cjSizeOfModule);
}

PVOID NTAPI EngMapModule(HANDLE h, PULONG pSize)
{
  if (!h) {
    return nullptr;
  }

  PVOID data = nullptr;
  ULONG sz = 0u;
  ExAcquireFastMutex(&g_io_mutex);
  ENG_MODULE *mod = mod_find_locked(h);
  if (mod) {
    data = mod->Data;
    sz = mod->Size;
  }
  ExReleaseFastMutex(&g_io_mutex);

  if (pSize) {
    *pSize = sz;
  }

  return data;
}

VOID NTAPI EngFreeModule(HANDLE h)
{
  if (!h) {
    return;
  }

  ExAcquireFastMutex(&g_io_mutex);
  ENG_MODULE *mod = mod_remove_locked(h);
  ExReleaseFastMutex(&g_io_mutex);

  if (!mod) {
    return;
  }

  if (mod->Writable && mod->FileHandle && mod->Data && mod->Size) {
    LARGE_INTEGER off;
    off.QuadPart = 0;
    IO_STATUS_BLOCK iosb;
    memset(&iosb, 0, sizeof(iosb));
    ZwWriteFile(mod->FileHandle, nullptr, nullptr, nullptr, &iosb, mod->Data,
                mod->Size, &off, nullptr);
  }

  if (mod->FileHandle) {
    ZwClose(mod->FileHandle);
  }
  if (mod->Data) {
    ExFreePool(mod->Data);
  }
  ExFreePool(mod);
}

#define ENG_IMG_SLOTS 128u
#define ENG_IMG_MASK (ENG_IMG_SLOTS - 1u)

typedef struct ENG_IMAGE {
  PVOID Base;
  ULONG Size;
  ULONG RefCount;
  ULONG PathHash;
  BOOLEAN Mapped;
  WCHAR Path[261];
} ENG_IMAGE;

typedef struct ENG_IMG_SLOT {
  HANDLE Key;
  ENG_IMAGE *Img;
  UCHAR State;
} ENG_IMG_SLOT;

static ENG_IMG_SLOT g_img_table[ENG_IMG_SLOTS];
static ENG_IMG_SLOT g_img_tmp[ENG_IMG_SLOTS];
static ULONG g_img_count;
static ULONG g_img_tombs;

static void img_rehash_locked(void)
{
  ULONG n = 0u;
  for (ULONG i = 0u; i < ENG_IMG_SLOTS; i++) {
    if (g_img_table[i].State == ENG_SLOT_OCCUPIED) {
      g_img_tmp[n++] = g_img_table[i];
    }
    memset(&g_img_table[i], 0, sizeof(g_img_table[i]));
  }

  g_img_count = 0u;
  g_img_tombs = 0u;

  for (ULONG i = 0u; i < n; i++) {
    ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)g_img_tmp[i].Key) &
                ENG_IMG_MASK;
    for (ULONG p = 0u; p < ENG_IMG_SLOTS; p++) {
      if (g_img_table[idx].State == ENG_SLOT_EMPTY) {
        g_img_table[idx] = g_img_tmp[i];
        g_img_count++;
        break;
      }
      idx = (idx + 1u) & ENG_IMG_MASK;
    }
  }
}

static ENG_IMAGE *img_find_locked(HANDLE key)
{
  if (!key || !g_img_count) {
    return nullptr;
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)key) & ENG_IMG_MASK;
  for (ULONG p = 0u; p < ENG_IMG_SLOTS; p++) {
    ENG_IMG_SLOT *s = &g_img_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      return nullptr;
    }
    if (s->State == ENG_SLOT_OCCUPIED && s->Key == key) {
      return s->Img;
    }
    idx = (idx + 1u) & ENG_IMG_MASK;
  }

  return nullptr;
}

static PVOID eng_map_pe_image(const UCHAR *raw, ULONG raw_sz, ULONG *out_sz,
                              BOOLEAN *out_mapped)
{
  if (raw_sz >= sizeof(IMAGE_DOS_HEADER)) {
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)raw;
    if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew >= 0 &&
        (ULONG)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) <= raw_sz) {
      const IMAGE_NT_HEADERS64 *nt =
          (const IMAGE_NT_HEADERS64 *)(raw + dos->e_lfanew);
      if (nt->Signature == IMAGE_NT_SIGNATURE &&
          nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
          nt->OptionalHeader.SizeOfImage > 0u &&
          nt->OptionalHeader.SizeOfImage <= 0x10000000u) {
        ULONG img_sz = nt->OptionalHeader.SizeOfImage;
        PUCHAR img = ExAllocatePoolWithTag(NonPagedPoolNx, img_sz,
                                           W32_TAG('G', 'I', 'm', 'g'));
        if (img) {
          memset(img, 0, img_sz);
          ULONG hdrs = nt->OptionalHeader.SizeOfHeaders;
          if (hdrs > raw_sz) {
            hdrs = raw_sz;
          }
          if (hdrs > img_sz) {
            hdrs = img_sz;
          }
          memcpy(img, raw, hdrs);

          const IMAGE_SECTION_HEADER *sects = IMAGE_FIRST_SECTION(nt);
          USHORT nsect = nt->FileHeader.NumberOfSections;
          ULONG sect_end = (ULONG)((const UCHAR *)(sects + nsect) - raw);
          if (sect_end <= raw_sz) {
            for (USHORT i = 0u; i < nsect; i++) {
              ULONG dst_va = sects[i].VirtualAddress;
              ULONG src_off = sects[i].PointerToRawData;
              ULONG copy_sz = sects[i].SizeOfRawData;
              if (copy_sz && dst_va < img_sz && src_off < raw_sz) {
                if (dst_va + copy_sz > img_sz) {
                  copy_sz = img_sz - dst_va;
                }
                if (src_off + copy_sz > raw_sz) {
                  copy_sz = raw_sz - src_off;
                }
                memcpy(img + dst_va, raw + src_off, copy_sz);
              }
            }
          }

          *out_sz = img_sz;
          *out_mapped = TRUE;
          return img;
        }
      }
    }
  }

  *out_sz = raw_sz;
  *out_mapped = FALSE;
  return nullptr;
}

PVOID NTAPI EngFindResource(HANDLE h, INT iName, INT iType, PULONG pulSize)
{
  if (!h) {
    return nullptr;
  }

  const UCHAR *base = nullptr;
  ULONG sz = 0u;
  BOOLEAN mapped = FALSE;

  ExAcquireFastMutex(&g_io_mutex);
  ENG_MODULE *mod = mod_find_locked(h);
  if (mod) {
    base = (const UCHAR *)mod->Data;
    sz = mod->Size;
    mapped = FALSE;
  }
  else {
    ENG_IMAGE *img = img_find_locked(h);
    if (img) {
      base = (const UCHAR *)img->Base;
      sz = img->Size;
      mapped = img->Mapped;
    }
  }
  ExReleaseFastMutex(&g_io_mutex);

  if (!base || !sz) {
    return nullptr;
  }

  return eng_pe_find_resource(base, sz, mapped, iName, iType, pulSize);
}

HANDLE NTAPI EngLoadImage(LPWSTR pwszDriver)
{
  WCHAR nt_path[261];
  if (!eng_build_nt_path(pwszDriver, TRUE, nt_path, RTL_NUMBER_OF(nt_path))) {
    return nullptr;
  }

  ULONG phash = eng_hash_wstr_ci(nt_path);
  ExAcquireFastMutex(&g_io_mutex);
  if (g_img_count) {
    for (ULONG i = 0u; i < ENG_IMG_SLOTS; i++) {
      if (g_img_table[i].State == ENG_SLOT_OCCUPIED &&
          g_img_table[i].Img->PathHash == phash &&
          _wcsicmp(g_img_table[i].Img->Path, nt_path) == 0) {
        g_img_table[i].Img->RefCount++;
        HANDLE existing = g_img_table[i].Key;
        ExReleaseFastMutex(&g_io_mutex);
        return existing;
      }
    }
  }
  ExReleaseFastMutex(&g_io_mutex);

  UNICODE_STRING us;
  us.Buffer = nt_path;
  us.Length = (USHORT)(wcslen(nt_path) * sizeof(WCHAR));
  us.MaximumLength = (USHORT)(us.Length + sizeof(WCHAR));
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                             nullptr, nullptr);

  IO_STATUS_BLOCK iosb;
  memset(&iosb, 0, sizeof(iosb));
  HANDLE hfile = nullptr;
  NTSTATUS st = ZwCreateFile(&hfile, GENERIC_READ | SYNCHRONIZE, &oa, &iosb,
                             nullptr, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                             FILE_OPEN,
                             FILE_SYNCHRONOUS_IO_NONALERT |
                                 FILE_NON_DIRECTORY_FILE,
                             nullptr, 0u);
  if (!NT_SUCCESS(st) || !hfile) {
    return nullptr;
  }

  PVOID raw = nullptr;
  ULONG raw_sz = 0u;
  BOOLEAN rd_ok = eng_read_entire_file(hfile, &raw, &raw_sz);
  ZwClose(hfile);
  if (!rd_ok || !raw) {
    return nullptr;
  }

  ULONG final_sz = 0u;
  BOOLEAN mapped = FALSE;
  PVOID mapped_buf = eng_map_pe_image((const UCHAR *)raw, raw_sz, &final_sz,
                                      &mapped);
  PVOID base = mapped_buf ? mapped_buf : raw;
  if (mapped_buf) {
    ExFreePool(raw);
  }

  ENG_IMAGE *img = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(ENG_IMAGE),
                                         W32_TAG('G', 'I', 'm', 'g'));
  if (!img) {
    ExFreePool(base);
    return nullptr;
  }

  memset(img, 0, sizeof(*img));
  img->Base = base;
  img->Size = final_sz;
  img->RefCount = 1u;
  img->PathHash = phash;
  img->Mapped = mapped;
  memcpy(img->Path, nt_path, (wcslen(nt_path) + 1u) * sizeof(WCHAR));

  HANDLE handle = (HANDLE)img;
  ExAcquireFastMutex(&g_io_mutex);
  if (g_img_tombs &&
      (g_img_count + g_img_tombs) >= ((ENG_IMG_SLOTS * 3u) / 4u)) {
    img_rehash_locked();
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)handle) & ENG_IMG_MASK;
  ULONG tomb = ENG_IMG_SLOTS;
  BOOLEAN stored = FALSE;
  for (ULONG p = 0u; p < ENG_IMG_SLOTS; p++) {
    ENG_IMG_SLOT *s = &g_img_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      if (tomb < ENG_IMG_SLOTS) {
        s = &g_img_table[tomb];
        g_img_tombs--;
      }
      s->Key = handle;
      s->Img = img;
      s->State = ENG_SLOT_OCCUPIED;
      g_img_count++;
      stored = TRUE;
      break;
    }
    if (s->State == ENG_SLOT_TOMBSTONE && tomb == ENG_IMG_SLOTS) {
      tomb = idx;
    }
    idx = (idx + 1u) & ENG_IMG_MASK;
  }
  ExReleaseFastMutex(&g_io_mutex);

  if (!stored) {
    ExFreePool(img->Base);
    ExFreePool(img);
    return nullptr;
  }

  return handle;
}

VOID NTAPI EngUnloadImage(HANDLE hModule)
{
  if (!hModule) {
    return;
  }

  ENG_IMAGE *to_free = nullptr;
  ExAcquireFastMutex(&g_io_mutex);
  if (g_img_count) {
    ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)hModule) & ENG_IMG_MASK;
    for (ULONG p = 0u; p < ENG_IMG_SLOTS; p++) {
      ENG_IMG_SLOT *s = &g_img_table[idx];
      if (s->State == ENG_SLOT_EMPTY) {
        break;
      }
      if (s->State == ENG_SLOT_OCCUPIED && s->Key == hModule) {
        if (s->Img->RefCount > 1u) {
          s->Img->RefCount--;
        }
        else {
          to_free = s->Img;
          s->Key = nullptr;
          s->Img = nullptr;
          s->State = ENG_SLOT_TOMBSTONE;
          g_img_count--;
          g_img_tombs++;
          if (g_img_tombs >= (ENG_IMG_SLOTS / 4u)) {
            img_rehash_locked();
          }
        }
        break;
      }
      idx = (idx + 1u) & ENG_IMG_MASK;
    }
  }
  ExReleaseFastMutex(&g_io_mutex);

  if (to_free) {
    if (to_free->Base) {
      ExFreePool(to_free->Base);
    }
    ExFreePool(to_free);
  }
}

PVOID NTAPI EngFindImageProcAddress(HANDLE hModule, LPSTR lpProcName)
{
  if (!hModule || !lpProcName) {
    return nullptr;
  }

  const UCHAR *base = nullptr;
  ULONG sz = 0u;
  BOOLEAN mapped = FALSE;

  ExAcquireFastMutex(&g_io_mutex);
  ENG_IMAGE *img = img_find_locked(hModule);
  if (img) {
    base = (const UCHAR *)img->Base;
    sz = img->Size;
    mapped = img->Mapped;
  }
  else {
    ENG_MODULE *mod = mod_find_locked(hModule);
    if (mod) {
      base = (const UCHAR *)mod->Data;
      sz = mod->Size;
      mapped = FALSE;
    }
  }
  ExReleaseFastMutex(&g_io_mutex);

  if (!base || !sz) {
    return nullptr;
  }

  return eng_pe_find_export(base, sz, mapped, lpProcName);
}

#define ENG_FILE_SLOTS 256u
#define ENG_FILE_MASK (ENG_FILE_SLOTS - 1u)

typedef struct ENG_MAPPED_FILE {
  ULONG_PTR Id;
  HANDLE FileHandle;
  HANDLE SectionHandle;
  PVOID SectionObj;
  PVOID Base;
  ULONG Size;
  BOOLEAN IsSection;
  BOOLEAN Writable;
  WCHAR Path[261];
} ENG_MAPPED_FILE;

typedef struct ENG_FILE_SLOT {
  ULONG_PTR Key;
  ENG_MAPPED_FILE *File;
  UCHAR State;
} ENG_FILE_SLOT;

static ENG_FILE_SLOT g_file_table[ENG_FILE_SLOTS];
static ENG_FILE_SLOT g_file_tmp[ENG_FILE_SLOTS];
static ULONG g_file_count;
static ULONG g_file_tombs;
static volatile ULONG64 g_next_file_id;

static void file_rehash_locked(void)
{
  ULONG n = 0u;
  for (ULONG i = 0u; i < ENG_FILE_SLOTS; i++) {
    if (g_file_table[i].State == ENG_SLOT_OCCUPIED) {
      g_file_tmp[n++] = g_file_table[i];
    }
    memset(&g_file_table[i], 0, sizeof(g_file_table[i]));
  }

  g_file_count = 0u;
  g_file_tombs = 0u;

  for (ULONG i = 0u; i < n; i++) {
    ULONG idx = eng_hash_u64((ULONG64)g_file_tmp[i].Key) & ENG_FILE_MASK;
    for (ULONG p = 0u; p < ENG_FILE_SLOTS; p++) {
      if (g_file_table[idx].State == ENG_SLOT_EMPTY) {
        g_file_table[idx] = g_file_tmp[i];
        g_file_count++;
        break;
      }
      idx = (idx + 1u) & ENG_FILE_MASK;
    }
  }
}

static ENG_MAPPED_FILE *file_find_locked(ULONG_PTR id)
{
  if (!id || !g_file_count) {
    return nullptr;
  }

  ULONG idx = eng_hash_u64((ULONG64)id) & ENG_FILE_MASK;
  for (ULONG p = 0u; p < ENG_FILE_SLOTS; p++) {
    ENG_FILE_SLOT *s = &g_file_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      return nullptr;
    }
    if (s->State == ENG_SLOT_OCCUPIED && s->Key == id) {
      return s->File;
    }
    idx = (idx + 1u) & ENG_FILE_MASK;
  }

  return nullptr;
}

PVOID NTAPI EngMapFile(LPWSTR pwsz, ULONG cjSize, ULONG_PTR *piFile)
{
  if (!pwsz || !piFile) {
    return nullptr;
  }

  *piFile = 0u;
  WCHAR nt_path[261];
  if (!eng_build_nt_path(pwsz, FALSE, nt_path, RTL_NUMBER_OF(nt_path))) {
    return nullptr;
  }

  UNICODE_STRING us;
  us.Buffer = nt_path;
  us.Length = (USHORT)(wcslen(nt_path) * sizeof(WCHAR));
  us.MaximumLength = (USHORT)(us.Length + sizeof(WCHAR));
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                             nullptr, nullptr);

  BOOLEAN writable = cjSize > 0u;
  ACCESS_MASK access = writable ? (GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE)
                                : (GENERIC_READ | SYNCHRONIZE);
  ULONG disp = writable ? FILE_OPEN_IF : FILE_OPEN;
  IO_STATUS_BLOCK iosb;
  memset(&iosb, 0, sizeof(iosb));
  HANDLE hfile = nullptr;
  NTSTATUS st = ZwCreateFile(&hfile, access, &oa, &iosb, nullptr,
                             FILE_ATTRIBUTE_NORMAL,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, disp,
                             FILE_SYNCHRONOUS_IO_NONALERT |
                                 FILE_NON_DIRECTORY_FILE,
                             nullptr, 0u);
  if (!NT_SUCCESS(st) || !hfile) {
    return nullptr;
  }

  FILE_STANDARD_INFORMATION fsi;
  memset(&fsi, 0, sizeof(fsi));
  memset(&iosb, 0, sizeof(iosb));
  ULONG map_sz = cjSize;
  if (NT_SUCCESS(ZwQueryInformationFile(hfile, &iosb, &fsi, sizeof(fsi),
                                        FileStandardInformation))) {
    if (map_sz == 0u && fsi.EndOfFile.QuadPart > 0) {
      map_sz = (ULONG)fsi.EndOfFile.QuadPart;
    }
    else if (writable && (LONGLONG)map_sz > fsi.EndOfFile.QuadPart) {
      FILE_END_OF_FILE_INFORMATION eof;
      eof.EndOfFile.QuadPart = (LONGLONG)map_sz;
      memset(&iosb, 0, sizeof(iosb));
      ZwSetInformationFile(hfile, &iosb, &eof, sizeof(eof),
                           FileEndOfFileInformation);
    }
  }

  if (map_sz == 0u) {
    ZwClose(hfile);
    return nullptr;
  }

  HANDLE hsec = nullptr;
  PVOID sec_obj = nullptr;
  PVOID base = nullptr;
  BOOLEAN is_sec = FALSE;

  OBJECT_ATTRIBUTES sec_oa;
  InitializeObjectAttributes(&sec_oa, nullptr, OBJ_KERNEL_HANDLE, nullptr,
                             nullptr);
  LARGE_INTEGER sec_sz;
  sec_sz.QuadPart = (LONGLONG)map_sz;
  st = ZwCreateSection(&hsec, SECTION_ALL_ACCESS, &sec_oa, &sec_sz,
                       writable ? PAGE_READWRITE : PAGE_READONLY, SEC_COMMIT,
                       hfile);
  if (NT_SUCCESS(st) && hsec) {
    st = ObReferenceObjectByHandle(hsec, SECTION_ALL_ACCESS,
                                   MmSectionObjectType, KernelMode, &sec_obj,
                                   nullptr);
    if (NT_SUCCESS(st) && sec_obj) {
      SIZE_T view_sz = map_sz;
      st = MmMapViewInSystemSpace(sec_obj, &base, &view_sz);
      if (NT_SUCCESS(st) && base) {
        is_sec = TRUE;
      }
      else {
        ObfDereferenceObject(sec_obj);
        sec_obj = nullptr;
        ZwClose(hsec);
        hsec = nullptr;
      }
    }
    else {
      ZwClose(hsec);
      hsec = nullptr;
    }
  }

  if (!is_sec) {
    ULONG read_sz = 0u;
    if (!eng_read_entire_file(hfile, &base, &read_sz)) {
      base = ExAllocatePoolWithTag(NonPagedPoolNx, map_sz,
                                   W32_TAG('G', 'F', 'i', 'l'));
      if (!base) {
        ZwClose(hfile);
        return nullptr;
      }
      memset(base, 0, map_sz);
    }
    else if (read_sz < map_sz) {
      PVOID grown = ExAllocatePoolWithTag(NonPagedPoolNx, map_sz,
                                          W32_TAG('G', 'F', 'i', 'l'));
      if (grown) {
        memset(grown, 0, map_sz);
        memcpy(grown, base, read_sz);
        ExFreePool(base);
        base = grown;
      }
    }
  }

  ENG_MAPPED_FILE *mf = ExAllocatePoolWithTag(NonPagedPoolNx,
                                              sizeof(ENG_MAPPED_FILE),
                                              W32_TAG('G', 'F', 'i', 'l'));
  if (!mf) {
    if (is_sec) {
      MmUnmapViewInSystemSpace(base);
      ObfDereferenceObject(sec_obj);
      ZwClose(hsec);
    }
    else {
      ExFreePool(base);
    }
    ZwClose(hfile);
    return nullptr;
  }

  memset(mf, 0, sizeof(*mf));
  ULONG_PTR id = (ULONG_PTR)__atomic_add_fetch(&g_next_file_id, 1ull,
                                               __ATOMIC_RELAXED);
  mf->Id = id;
  mf->FileHandle = hfile;
  mf->SectionHandle = hsec;
  mf->SectionObj = sec_obj;
  mf->Base = base;
  mf->Size = map_sz;
  mf->IsSection = is_sec;
  mf->Writable = writable;
  memcpy(mf->Path, nt_path, (wcslen(nt_path) + 1u) * sizeof(WCHAR));

  ExAcquireFastMutex(&g_io_mutex);
  if (g_file_tombs &&
      (g_file_count + g_file_tombs) >= ((ENG_FILE_SLOTS * 3u) / 4u)) {
    file_rehash_locked();
  }

  ULONG idx = eng_hash_u64((ULONG64)id) & ENG_FILE_MASK;
  ULONG tomb = ENG_FILE_SLOTS;
  BOOLEAN stored = FALSE;
  for (ULONG p = 0u; p < ENG_FILE_SLOTS; p++) {
    ENG_FILE_SLOT *s = &g_file_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      if (tomb < ENG_FILE_SLOTS) {
        s = &g_file_table[tomb];
        g_file_tombs--;
      }
      s->Key = id;
      s->File = mf;
      s->State = ENG_SLOT_OCCUPIED;
      g_file_count++;
      stored = TRUE;
      break;
    }
    if (s->State == ENG_SLOT_TOMBSTONE && tomb == ENG_FILE_SLOTS) {
      tomb = idx;
    }
    idx = (idx + 1u) & ENG_FILE_MASK;
  }
  ExReleaseFastMutex(&g_io_mutex);

  if (!stored) {
    if (is_sec) {
      MmUnmapViewInSystemSpace(base);
      ObfDereferenceObject(sec_obj);
      ZwClose(hsec);
    }
    else {
      ExFreePool(base);
    }
    ZwClose(hfile);
    ExFreePool(mf);
    return nullptr;
  }

  *piFile = id;
  return base;
}

BOOL NTAPI EngUnmapFile(ULONG_PTR iFile)
{
  if (!iFile) {
    return FALSE;
  }

  ENG_MAPPED_FILE *mf = nullptr;
  ExAcquireFastMutex(&g_io_mutex);
  if (g_file_count) {
    ULONG idx = eng_hash_u64((ULONG64)iFile) & ENG_FILE_MASK;
    for (ULONG p = 0u; p < ENG_FILE_SLOTS; p++) {
      ENG_FILE_SLOT *s = &g_file_table[idx];
      if (s->State == ENG_SLOT_EMPTY) {
        break;
      }
      if (s->State == ENG_SLOT_OCCUPIED && s->Key == iFile) {
        mf = s->File;
        s->Key = 0u;
        s->File = nullptr;
        s->State = ENG_SLOT_TOMBSTONE;
        g_file_count--;
        g_file_tombs++;
        if (g_file_tombs >= (ENG_FILE_SLOTS / 4u)) {
          file_rehash_locked();
        }
        break;
      }
      idx = (idx + 1u) & ENG_FILE_MASK;
    }
  }
  ExReleaseFastMutex(&g_io_mutex);

  if (!mf) {
    return FALSE;
  }

  if (mf->IsSection) {
    if (mf->Base) {
      MmUnmapViewInSystemSpace(mf->Base);
    }
    if (mf->SectionObj) {
      ObfDereferenceObject(mf->SectionObj);
    }
    if (mf->SectionHandle) {
      ZwClose(mf->SectionHandle);
    }
  }
  else {
    if (mf->Writable && mf->FileHandle && mf->Base && mf->Size) {
      LARGE_INTEGER off;
      off.QuadPart = 0;
      IO_STATUS_BLOCK iosb;
      memset(&iosb, 0, sizeof(iosb));
      ZwWriteFile(mf->FileHandle, nullptr, nullptr, nullptr, &iosb, mf->Base,
                  mf->Size, &off, nullptr);
    }
    if (mf->Base) {
      ExFreePool(mf->Base);
    }
  }

  if (mf->FileHandle) {
    ZwClose(mf->FileHandle);
  }
  ExFreePool(mf);
  return TRUE;
}

BOOL NTAPI EngDeleteFile(LPWSTR pwszFileName)
{
  WCHAR nt_path[261];
  if (!eng_build_nt_path(pwszFileName, FALSE, nt_path,
                         RTL_NUMBER_OF(nt_path))) {
    return FALSE;
  }

  UNICODE_STRING us;
  us.Buffer = nt_path;
  us.Length = (USHORT)(wcslen(nt_path) * sizeof(WCHAR));
  us.MaximumLength = (USHORT)(us.Length + sizeof(WCHAR));
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                             nullptr, nullptr);

  NTSTATUS st = ZwDeleteFile(&oa);
  return NT_SUCCESS(st) ? TRUE : FALSE;
}

static HANDLE eng_resolve_file_handle(HANDLE h)
{
  if (!h) {
    return nullptr;
  }

  HANDLE resolved = h;
  ExAcquireFastMutex(&g_io_mutex);
  ENG_MAPPED_FILE *mf = file_find_locked((ULONG_PTR)h);
  if (mf && mf->FileHandle) {
    resolved = mf->FileHandle;
  }
  else {
    ENG_MODULE *mod = mod_find_locked(h);
    if (mod && mod->FileHandle) {
      resolved = mod->FileHandle;
    }
  }
  ExReleaseFastMutex(&g_io_mutex);
  return resolved;
}

BOOL NTAPI EngFileWrite(PVOID pFile, PVOID pvBuf, SIZE_T nLength,
                        PSIZE_T pnWritten)
{
  if (pnWritten) {
    *pnWritten = 0;
  }

  if (!pFile || (!pvBuf && nLength > 0)) {
    return FALSE;
  }

  HANDLE hfile = eng_resolve_file_handle((HANDLE)pFile);
  IO_STATUS_BLOCK iosb;
  memset(&iosb, 0, sizeof(iosb));
  NTSTATUS st = ZwWriteFile(hfile, nullptr, nullptr, nullptr, &iosb, pvBuf,
                            (ULONG)nLength, nullptr, nullptr);
  if (pnWritten) {
    *pnWritten = iosb.Information;
  }

  return NT_SUCCESS(st) ? TRUE : FALSE;
}

NTSTATUS NTAPI EngFileIoControl(HANDLE hFile, DWORD dwIoControlCode,
                                LPVOID lpInBuffer, DWORD nInBufferSize,
                                LPVOID lpOutBuffer, DWORD nOutBufferSize,
                                LPDWORD lpBytesReturned)
{
  if (lpBytesReturned) {
    *lpBytesReturned = 0u;
  }

  if (!hFile) {
    return STATUS_INVALID_HANDLE;
  }

  HANDLE real_h = eng_resolve_file_handle(hFile);
  IO_STATUS_BLOCK iosb;
  memset(&iosb, 0, sizeof(iosb));
  NTSTATUS st = ZwFsControlFile(real_h, nullptr, nullptr, nullptr, &iosb,
                                dwIoControlCode, lpInBuffer, nInBufferSize,
                                lpOutBuffer, nOutBufferSize);
  if (st == STATUS_INVALID_DEVICE_REQUEST) {
    memset(&iosb, 0, sizeof(iosb));
    st = ZwDeviceIoControlFile(real_h, nullptr, nullptr, nullptr, &iosb,
                               dwIoControlCode, lpInBuffer, nInBufferSize,
                               lpOutBuffer, nOutBufferSize);
  }

  if (lpBytesReturned) {
    *lpBytesReturned = (DWORD)iosb.Information;
  }

  return st;
}

BOOL NTAPI EngGetFilePath(HANDLE h, WCHAR (*pDest)[261])
{
  if (!h || !pDest) {
    return FALSE;
  }

  BOOLEAN found = FALSE;
  ExAcquireFastMutex(&g_io_mutex);
  ENG_MAPPED_FILE *mf = file_find_locked((ULONG_PTR)h);
  if (mf) {
    memcpy(*pDest, mf->Path, sizeof(mf->Path));
    found = TRUE;
  }
  else {
    ENG_MODULE *mod = mod_find_locked(h);
    if (mod) {
      memcpy(*pDest, mod->Path, sizeof(mod->Path));
      found = TRUE;
    }
  }
  ExReleaseFastMutex(&g_io_mutex);

  if (found) {
    return TRUE;
  }

  UCHAR buf[sizeof(FILE_NAME_INFORMATION) + 260u * sizeof(WCHAR)];
  memset(buf, 0, sizeof(buf));
  IO_STATUS_BLOCK iosb;
  memset(&iosb, 0, sizeof(iosb));
  NTSTATUS st = ZwQueryInformationFile(h, &iosb, buf, sizeof(buf),
                                       FileNameInformation);
  if (!NT_SUCCESS(st)) {
    return FALSE;
  }

  FILE_NAME_INFORMATION *fni = (FILE_NAME_INFORMATION *)buf;
  ULONG chars = fni->FileNameLength / sizeof(WCHAR);
  if (chars > 260u) {
    chars = 260u;
  }

  memcpy(*pDest, fni->FileName, chars * sizeof(WCHAR));
  (*pDest)[chars] = 0;
  return TRUE;
}

BOOL NTAPI EngGetFileChangeTime(HANDLE h, LARGE_INTEGER *pChangeTime)
{
  if (!h || !pChangeTime) {
    return FALSE;
  }

  HANDLE real_h = eng_resolve_file_handle(h);
  FILE_BASIC_INFORMATION fbi;
  IO_STATUS_BLOCK iosb;
  memset(&fbi, 0, sizeof(fbi));
  memset(&iosb, 0, sizeof(iosb));

  NTSTATUS st = ZwQueryInformationFile(real_h, &iosb, &fbi, sizeof(fbi),
                                       FileBasicInformation);
  if (!NT_SUCCESS(st)) {
    return FALSE;
  }

  *pChangeTime = fbi.ChangeTime;
  return TRUE;
}

DWORD NTAPI EngDeviceIoControl(HANDLE hDevice, DWORD dwIoControlCode,
                               LPVOID lpInBuffer, DWORD nInBufferSize,
                               LPVOID lpOutBuffer, DWORD nOutBufferSize,
                               LPDWORD lpBytesReturned)
{
  if (lpBytesReturned) {
    *lpBytesReturned = 0u;
  }

  if (!hDevice) {
    return ERROR_INVALID_PARAMETER;
  }

  IO_STATUS_BLOCK iosb;
  memset(&iosb, 0, sizeof(iosb));
  NTSTATUS st;

  if ((ULONG_PTR)hDevice >= 0xFFFF800000000000ull &&
      MmIsAddressValid(hDevice) &&
      ((PDEVICE_OBJECT)hDevice)->Type == IO_TYPE_DEVICE) {
    KEVENT ev;
    KeInitializeEvent(&ev, NotificationEvent, FALSE);
    PIRP irp = IoBuildDeviceIoControlRequest(dwIoControlCode,
                                             (PDEVICE_OBJECT)hDevice,
                                             lpInBuffer, nInBufferSize,
                                             lpOutBuffer, nOutBufferSize,
                                             FALSE, &ev, &iosb);
    if (!irp) {
      return ERROR_NOT_ENOUGH_MEMORY;
    }

    st = IoCallDriver((PDEVICE_OBJECT)hDevice, irp);
    if (st == STATUS_PENDING) {
      KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, nullptr);
      st = iosb.Status;
    }
  }
  else {
    st = ZwDeviceIoControlFile(hDevice, nullptr, nullptr, nullptr, &iosb,
                               dwIoControlCode, lpInBuffer, nInBufferSize,
                               lpOutBuffer, nOutBufferSize);
  }

  if (lpBytesReturned) {
    *lpBytesReturned = (DWORD)iosb.Information;
  }

  if (NT_SUCCESS(st)) {
    return ERROR_SUCCESS;
  }

  return RtlNtStatusToDosError(st);
}

#define ENG_FONTFILE_SLOTS 256u
#define ENG_FONTFILE_MASK (ENG_FONTFILE_SLOTS - 1u)

typedef struct ENG_FONT_FILE {
  ULONG_PTR Id;
  PVOID Data;
  ULONG Size;
  ULONG MapCount;
  BOOLEAN OwnsData;
} ENG_FONT_FILE;

typedef struct ENG_FONTFILE_SLOT {
  ULONG_PTR Key;
  ENG_FONT_FILE *Entry;
  UCHAR State;
} ENG_FONTFILE_SLOT;

static ENG_FONTFILE_SLOT g_font_table[ENG_FONTFILE_SLOTS];
static ENG_FONTFILE_SLOT g_font_tmp[ENG_FONTFILE_SLOTS];
static ULONG g_font_count;
static ULONG g_font_tombs;

static void font_rehash_locked(void)
{
  ULONG n = 0u;
  for (ULONG i = 0u; i < ENG_FONTFILE_SLOTS; i++) {
    if (g_font_table[i].State == ENG_SLOT_OCCUPIED) {
      g_font_tmp[n++] = g_font_table[i];
    }
    memset(&g_font_table[i], 0, sizeof(g_font_table[i]));
  }

  g_font_count = 0u;
  g_font_tombs = 0u;

  for (ULONG i = 0u; i < n; i++) {
    ULONG idx = eng_hash_u64((ULONG64)g_font_tmp[i].Key) & ENG_FONTFILE_MASK;
    for (ULONG p = 0u; p < ENG_FONTFILE_SLOTS; p++) {
      if (g_font_table[idx].State == ENG_SLOT_EMPTY) {
        g_font_table[idx] = g_font_tmp[i];
        g_font_count++;
        break;
      }
      idx = (idx + 1u) & ENG_FONTFILE_MASK;
    }
  }
}

static ENG_FONT_FILE *font_find_locked(ULONG_PTR id)
{
  if (!id || !g_font_count) {
    return nullptr;
  }

  ULONG idx = eng_hash_u64((ULONG64)id) & ENG_FONTFILE_MASK;
  for (ULONG p = 0u; p < ENG_FONTFILE_SLOTS; p++) {
    ENG_FONTFILE_SLOT *s = &g_font_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      return nullptr;
    }
    if (s->State == ENG_SLOT_OCCUPIED && s->Key == id) {
      return s->Entry;
    }
    idx = (idx + 1u) & ENG_FONTFILE_MASK;
  }

  return nullptr;
}

static BOOL eng_map_font_file_internal(ULONG_PTR iFile, PULONG *ppjBuf,
                                       ULONG *pcjBuf)
{
  if (!iFile || !ppjBuf || !pcjBuf) {
    return FALSE;
  }

  *ppjBuf = nullptr;
  *pcjBuf = 0u;

  ExAcquireFastMutex(&g_font_mutex);
  ENG_FONT_FILE *ff = font_find_locked(iFile);
  if (ff) {
    ff->MapCount++;
    *ppjBuf = (PULONG)ff->Data;
    *pcjBuf = ff->Size;
    ExReleaseFastMutex(&g_font_mutex);
    return TRUE;
  }
  ExReleaseFastMutex(&g_font_mutex);

  PVOID data = nullptr;
  ULONG sz = 0u;
  BOOLEAN owns = FALSE;

  ExAcquireFastMutex(&g_io_mutex);
  ENG_MAPPED_FILE *mf = file_find_locked(iFile);
  if (mf && mf->Base && mf->Size) {
    data = mf->Base;
    sz = mf->Size;
    owns = FALSE;
  }
  ExReleaseFastMutex(&g_io_mutex);

  if (!data && iFile >= 0xFFFF800000000000ull &&
      MmIsAddressValid((PVOID)iFile)) {
    WCHAR nt_path[261];
    if (eng_build_nt_path((PCWSTR)iFile, FALSE, nt_path,
                          RTL_NUMBER_OF(nt_path))) {
      UNICODE_STRING us;
      us.Buffer = nt_path;
      us.Length = (USHORT)(wcslen(nt_path) * sizeof(WCHAR));
      us.MaximumLength = (USHORT)(us.Length + sizeof(WCHAR));
      OBJECT_ATTRIBUTES oa;
      InitializeObjectAttributes(&oa, &us,
                                 OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                                 nullptr, nullptr);
      IO_STATUS_BLOCK iosb;
      memset(&iosb, 0, sizeof(iosb));
      HANDLE hfile = nullptr;
      if (NT_SUCCESS(ZwCreateFile(&hfile, GENERIC_READ | SYNCHRONIZE, &oa,
                                  &iosb, nullptr, FILE_ATTRIBUTE_NORMAL,
                                  FILE_SHARE_READ, FILE_OPEN,
                                  FILE_SYNCHRONOUS_IO_NONALERT |
                                      FILE_NON_DIRECTORY_FILE,
                                  nullptr, 0u)) &&
          hfile) {
        if (eng_read_entire_file(hfile, &data, &sz)) {
          owns = TRUE;
        }
        ZwClose(hfile);
      }
    }
  }

  if (!data || !sz) {
    return FALSE;
  }

  ff = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(ENG_FONT_FILE),
                             W32_TAG('G', 'F', 'n', 'f'));
  if (!ff) {
    if (owns) {
      ExFreePool(data);
    }
    return FALSE;
  }

  ff->Id = iFile;
  ff->Data = data;
  ff->Size = sz;
  ff->MapCount = 1u;
  ff->OwnsData = owns;

  ExAcquireFastMutex(&g_font_mutex);
  if (g_font_tombs &&
      (g_font_count + g_font_tombs) >= ((ENG_FONTFILE_SLOTS * 3u) / 4u)) {
    font_rehash_locked();
  }

  ULONG idx = eng_hash_u64((ULONG64)iFile) & ENG_FONTFILE_MASK;
  ULONG tomb = ENG_FONTFILE_SLOTS;
  BOOLEAN stored = FALSE;
  for (ULONG p = 0u; p < ENG_FONTFILE_SLOTS; p++) {
    ENG_FONTFILE_SLOT *s = &g_font_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      if (tomb < ENG_FONTFILE_SLOTS) {
        s = &g_font_table[tomb];
        g_font_tombs--;
      }
      s->Key = iFile;
      s->Entry = ff;
      s->State = ENG_SLOT_OCCUPIED;
      g_font_count++;
      stored = TRUE;
      break;
    }
    if (s->State == ENG_SLOT_TOMBSTONE && tomb == ENG_FONTFILE_SLOTS) {
      tomb = idx;
    }
    idx = (idx + 1u) & ENG_FONTFILE_MASK;
  }
  ExReleaseFastMutex(&g_font_mutex);

  if (!stored) {
    if (owns) {
      ExFreePool(data);
    }
    ExFreePool(ff);
    return FALSE;
  }

  *ppjBuf = (PULONG)data;
  *pcjBuf = sz;
  return TRUE;
}

static VOID eng_unmap_font_file_internal(ULONG_PTR iFile)
{
  if (!iFile) {
    return;
  }

  ENG_FONT_FILE *to_free = nullptr;
  ExAcquireFastMutex(&g_font_mutex);
  if (g_font_count) {
    ULONG idx = eng_hash_u64((ULONG64)iFile) & ENG_FONTFILE_MASK;
    for (ULONG p = 0u; p < ENG_FONTFILE_SLOTS; p++) {
      ENG_FONTFILE_SLOT *s = &g_font_table[idx];
      if (s->State == ENG_SLOT_EMPTY) {
        break;
      }
      if (s->State == ENG_SLOT_OCCUPIED && s->Key == iFile) {
        if (s->Entry->MapCount > 1u) {
          s->Entry->MapCount--;
        }
        else {
          to_free = s->Entry;
          s->Key = 0u;
          s->Entry = nullptr;
          s->State = ENG_SLOT_TOMBSTONE;
          g_font_count--;
          g_font_tombs++;
          if (g_font_tombs >= (ENG_FONTFILE_SLOTS / 4u)) {
            font_rehash_locked();
          }
        }
        break;
      }
      idx = (idx + 1u) & ENG_FONTFILE_MASK;
    }
  }
  ExReleaseFastMutex(&g_font_mutex);

  if (to_free) {
    if (to_free->OwnsData && to_free->Data) {
      ExFreePool(to_free->Data);
    }
    ExFreePool(to_free);
  }
}

BOOL NTAPI EngMapFontFile(ULONG_PTR iFile, PULONG *ppjBuf, ULONG *pcjBuf)
{
  return eng_map_font_file_internal(iFile, ppjBuf, pcjBuf);
}

VOID NTAPI EngUnmapFontFile(ULONG_PTR iFile)
{
  eng_unmap_font_file_internal(iFile);
}

BOOL NTAPI EngMapFontFileFD(ULONG_PTR iFile, PULONG *ppjBuf, ULONG *pcjBuf)
{
  return eng_map_font_file_internal(iFile, ppjBuf, pcjBuf);
}

VOID NTAPI EngUnmapFontFileFD(ULONG_PTR iFile)
{
  eng_unmap_font_file_internal(iFile);
}

#define ENG_FNTCACHE_SLOTS 512u
#define ENG_FNTCACHE_MASK (ENG_FNTCACHE_SLOTS - 1u)

typedef struct ENG_FNTCACHE_ENTRY {
  ULONG CheckSum;
  PVOID Data;
  ULONG Size;
  ULONG FaultMode;
  BOOLEAN Faulted;
  UCHAR State;
} ENG_FNTCACHE_ENTRY;

static ENG_FNTCACHE_ENTRY g_fnt_cache[ENG_FNTCACHE_SLOTS];
static ENG_FNTCACHE_ENTRY g_fnt_cache_tmp[ENG_FNTCACHE_SLOTS];
static ULONG g_fnt_cache_count;
static ULONG g_fnt_cache_tombs;

static void fnt_cache_rehash_locked(void)
{
  ULONG n = 0u;
  for (ULONG i = 0u; i < ENG_FNTCACHE_SLOTS; i++) {
    if (g_fnt_cache[i].State == ENG_SLOT_OCCUPIED) {
      g_fnt_cache_tmp[n++] = g_fnt_cache[i];
    }
    memset(&g_fnt_cache[i], 0, sizeof(g_fnt_cache[i]));
  }

  g_fnt_cache_count = 0u;
  g_fnt_cache_tombs = 0u;

  for (ULONG i = 0u; i < n; i++) {
    ULONG idx = eng_hash_u64((ULONG64)g_fnt_cache_tmp[i].CheckSum) &
                ENG_FNTCACHE_MASK;
    for (ULONG p = 0u; p < ENG_FNTCACHE_SLOTS; p++) {
      if (g_fnt_cache[idx].State == ENG_SLOT_EMPTY) {
        g_fnt_cache[idx] = g_fnt_cache_tmp[i];
        g_fnt_cache_count++;
        break;
      }
      idx = (idx + 1u) & ENG_FNTCACHE_MASK;
    }
  }
}

PVOID NTAPI EngFntCacheAlloc(ULONG ulFastCheckSum, ULONG ulSize)
{
  if (!ulSize) {
    return nullptr;
  }

  PVOID buf = ExAllocatePoolWithTag(NonPagedPoolNx, ulSize,
                                    W32_TAG('G', 'F', 'n', 't'));
  if (!buf) {
    return nullptr;
  }

  memset(buf, 0, ulSize);
  PVOID old_buf = nullptr;
  BOOLEAN stored = FALSE;

  KIRQL irql;
  KeAcquireSpinLock(&g_fnt_cache_lock, &irql);
  if (g_fnt_cache_tombs &&
      (g_fnt_cache_count + g_fnt_cache_tombs) >=
          ((ENG_FNTCACHE_SLOTS * 3u) / 4u)) {
    fnt_cache_rehash_locked();
  }

  ULONG idx = eng_hash_u64((ULONG64)ulFastCheckSum) & ENG_FNTCACHE_MASK;
  ULONG tomb = ENG_FNTCACHE_SLOTS;
  for (ULONG p = 0u; p < ENG_FNTCACHE_SLOTS; p++) {
    ENG_FNTCACHE_ENTRY *e = &g_fnt_cache[idx];
    if (e->State == ENG_SLOT_EMPTY) {
      if (tomb < ENG_FNTCACHE_SLOTS) {
        e = &g_fnt_cache[tomb];
        g_fnt_cache_tombs--;
      }
      e->CheckSum = ulFastCheckSum;
      e->Data = buf;
      e->Size = ulSize;
      e->FaultMode = 0u;
      e->Faulted = FALSE;
      e->State = ENG_SLOT_OCCUPIED;
      g_fnt_cache_count++;
      stored = TRUE;
      break;
    }
    if (e->State == ENG_SLOT_OCCUPIED && e->CheckSum == ulFastCheckSum) {
      old_buf = e->Data;
      e->Data = buf;
      e->Size = ulSize;
      e->FaultMode = 0u;
      e->Faulted = FALSE;
      stored = TRUE;
      break;
    }
    if (e->State == ENG_SLOT_TOMBSTONE && tomb == ENG_FNTCACHE_SLOTS) {
      tomb = idx;
    }
    idx = (idx + 1u) & ENG_FNTCACHE_MASK;
  }
  KeReleaseSpinLock(&g_fnt_cache_lock, irql);

  if (old_buf) {
    ExFreePool(old_buf);
  }

  if (!stored) {
    ExFreePool(buf);
    return nullptr;
  }

  return buf;
}

VOID NTAPI EngFntCacheFault(ULONG ulFastCheckSum, ULONG iFaultMode)
{
  PVOID to_free = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_fnt_cache_lock, &irql);
  if (g_fnt_cache_count) {
    ULONG idx = eng_hash_u64((ULONG64)ulFastCheckSum) & ENG_FNTCACHE_MASK;
    for (ULONG p = 0u; p < ENG_FNTCACHE_SLOTS; p++) {
      ENG_FNTCACHE_ENTRY *e = &g_fnt_cache[idx];
      if (e->State == ENG_SLOT_EMPTY) {
        break;
      }
      if (e->State == ENG_SLOT_OCCUPIED && e->CheckSum == ulFastCheckSum) {
        to_free = e->Data;
        memset(e, 0, sizeof(*e));
        e->State = ENG_SLOT_TOMBSTONE;
        g_fnt_cache_count--;
        g_fnt_cache_tombs++;
        if (g_fnt_cache_tombs >= (ENG_FNTCACHE_SLOTS / 4u)) {
          fnt_cache_rehash_locked();
        }
        break;
      }
      idx = (idx + 1u) & ENG_FNTCACHE_MASK;
    }
  }
  KeReleaseSpinLock(&g_fnt_cache_lock, irql);
  (void)iFaultMode;

  if (to_free) {
    ExFreePool(to_free);
  }
}

PVOID NTAPI EngFntCacheLookUp(ULONG ulFastCheckSum, ULONG *pulSize)
{
  if (pulSize) {
    *pulSize = 0u;
  }

  PVOID found = nullptr;
  ULONG sz = 0u;
  KIRQL irql;
  KeAcquireSpinLock(&g_fnt_cache_lock, &irql);
  if (g_fnt_cache_count) {
    ULONG idx = eng_hash_u64((ULONG64)ulFastCheckSum) & ENG_FNTCACHE_MASK;
    for (ULONG p = 0u; p < ENG_FNTCACHE_SLOTS; p++) {
      ENG_FNTCACHE_ENTRY *e = &g_fnt_cache[idx];
      if (e->State == ENG_SLOT_EMPTY) {
        break;
      }
      if (e->State == ENG_SLOT_OCCUPIED && e->CheckSum == ulFastCheckSum) {
        if (!e->Faulted) {
          found = e->Data;
          sz = e->Size;
        }
        break;
      }
      idx = (idx + 1u) & ENG_FNTCACHE_MASK;
    }
  }
  KeReleaseSpinLock(&g_fnt_cache_lock, irql);

  if (pulSize) {
    *pulSize = sz;
  }

  return found;
}

typedef struct _ENG_TYPE1_FONT {
  HANDLE hPFM;
  HANDLE hPFB;
  ULONG ulIdentifier;
} ENG_TYPE1_FONT;

BOOL NTAPI EngGetType1FontList(HDEV hdev, ENG_TYPE1_FONT *pType1Buffer,
                               ULONG cjType1Buffer, PULONG pulLocalFonts,
                               PULONG pulRemoteFonts,
                               LARGE_INTEGER *pLastModified)
{
  (void)hdev;
  (void)pType1Buffer;
  (void)cjType1Buffer;

  if (pulLocalFonts) {
    *pulLocalFonts = 0u;
  }
  if (pulRemoteFonts) {
    *pulRemoteFonts = 0u;
  }
  if (pLastModified) {
    pLastModified->QuadPart = 0;
  }

  return TRUE;
}

typedef struct ENG_GLYPH_WCRUN {
  WCHAR wcLow;
  USHORT cGlyphs;
  ULONG *phg;
} ENG_GLYPH_WCRUN;

typedef struct ENG_GLYPH_FD_GLYPHSET {
  ULONG cjThis;
  FLONG flAccel;
  ULONG cGlyphsSupported;
  ULONG cRuns;
  ENG_GLYPH_WCRUN awcrun[1];
} ENG_GLYPH_FD_GLYPHSET;

static int __cdecl eng_cmp_wchar(const void *a, const void *b)
{
  WCHAR wa = *(const WCHAR *)a;
  WCHAR wb = *(const WCHAR *)b;
  if (wa < wb) {
    return -1;
  }
  if (wa > wb) {
    return 1;
  }
  return 0;
}

ENG_GLYPH_FD_GLYPHSET *NTAPI EngComputeGlyphSet(INT nCodePage, INT nFirstChar,
                                                INT cChars)
{
  if (nFirstChar < 0 || cChars <= 0 || cChars > 65536) {
    return nullptr;
  }

  if (nCodePage == 0 || nFirstChar >= 256 || nFirstChar + cChars > 256) {
    ULONG count = (ULONG)cChars;
    ULONG sz = (ULONG)sizeof(ENG_GLYPH_FD_GLYPHSET);
    ENG_GLYPH_FD_GLYPHSET *gs = EngAllocMem(FL_ZERO_MEMORY, sz,
                                            W32_TAG('G', 'G', 'l', 'y'));
    if (!gs) {
      return nullptr;
    }

    gs->cjThis = sz;
    gs->flAccel = 0x00000001u;
    gs->cGlyphsSupported = count;
    gs->cRuns = 1u;
    gs->awcrun[0].wcLow = (WCHAR)nFirstChar;
    gs->awcrun[0].cGlyphs = (USHORT)(count > 0xFFFFu ? 0xFFFFu : count);
    gs->awcrun[0].phg = nullptr;
    return gs;
  }

  CHAR mb[256];
  WCHAR wc[256];
  for (INT i = 0; i < cChars; i++) {
    mb[i] = (CHAR)(nFirstChar + i);
  }

  INT conv = EngMultiByteToWideChar((UINT)nCodePage, wc,
                                    (INT)(sizeof(wc)), mb, cChars);
  ULONG n = conv > 0 ? (ULONG)(conv / (INT)sizeof(WCHAR)) : 0u;
  if (n == 0u) {
    return nullptr;
  }

  EngSort((PBYTE)wc, n, sizeof(WCHAR), eng_cmp_wchar);

  ULONG unique = 1u;
  for (ULONG i = 1u; i < n; i++) {
    if (wc[i] != wc[unique - 1u]) {
      wc[unique++] = wc[i];
    }
  }

  ULONG runs = 1u;
  for (ULONG i = 1u; i < unique; i++) {
    if ((ULONG)wc[i] != (ULONG)wc[i - 1u] + 1u) {
      runs++;
    }
  }

  ULONG sz = (ULONG)(offsetof(ENG_GLYPH_FD_GLYPHSET, awcrun) +
                     (SIZE_T)runs * sizeof(ENG_GLYPH_WCRUN));
  ENG_GLYPH_FD_GLYPHSET *gs = EngAllocMem(FL_ZERO_MEMORY, sz,
                                          W32_TAG('G', 'G', 'l', 'y'));
  if (!gs) {
    return nullptr;
  }

  gs->cjThis = sz;
  gs->flAccel = 0x00000001u;
  gs->cGlyphsSupported = unique;
  gs->cRuns = runs;

  ULONG r = 0u;
  gs->awcrun[0].wcLow = wc[0];
  gs->awcrun[0].cGlyphs = 1u;
  gs->awcrun[0].phg = nullptr;
  for (ULONG i = 1u; i < unique; i++) {
    if ((ULONG)wc[i] == (ULONG)wc[i - 1u] + 1u) {
      gs->awcrun[r].cGlyphs++;
    }
    else {
      r++;
      gs->awcrun[r].wcLow = wc[i];
      gs->awcrun[r].cGlyphs = 1u;
      gs->awcrun[r].phg = nullptr;
    }
  }

  return gs;
}

#define ENG_PRINTER_SLOTS 64u
#define ENG_PRINTER_MASK (ENG_PRINTER_SLOTS - 1u)
#define ENG_PRINTER_PROP_SLOTS 64u
#define ENG_PRINTER_PROP_MASK (ENG_PRINTER_PROP_SLOTS - 1u)
#define ENG_SPOOL_RING_SIZE 4096u

typedef struct ENG_PRINTER_PROP {
  WCHAR Name[64];
  ULONG NameHash;
  DWORD Type;
  PBYTE Data;
  DWORD Size;
  UCHAR State;
} ENG_PRINTER_PROP;

typedef struct ENG_PRINTER_STATE {
  HANDLE Handle;
  WCHAR PrinterName[64];
  WCHAR DriverName[64];
  WCHAR DataFileName[64];
  WCHAR ConfigFileName[64];
  WCHAR PortName[32];
  ULONG64 TotalWritten;
  ULONG RingPos;
  BYTE SpoolRing[ENG_SPOOL_RING_SIZE];
  ENG_PRINTER_PROP Props[ENG_PRINTER_PROP_SLOTS];
} ENG_PRINTER_STATE;

typedef struct ENG_PRINTER_SLOT {
  HANDLE Key;
  ENG_PRINTER_STATE *Printer;
  UCHAR State;
} ENG_PRINTER_SLOT;

static ENG_PRINTER_SLOT g_printer_table[ENG_PRINTER_SLOTS];
static WCHAR g_default_drv_name[] = L"UNIDRV.DLL";
static WCHAR g_default_data_file[] = L"UNIDRV.GPD";

static ENG_PRINTER_STATE *printer_find_or_create_locked(HANDLE hPrinter,
                                                        BOOLEAN create)
{
  if (!hPrinter) {
    return nullptr;
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)hPrinter) & ENG_PRINTER_MASK;
  for (ULONG p = 0u; p < ENG_PRINTER_SLOTS; p++) {
    ENG_PRINTER_SLOT *s = &g_printer_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      if (!create) {
        return nullptr;
      }
      ENG_PRINTER_STATE *st = ExAllocatePoolWithTag(
          NonPagedPoolNx, sizeof(ENG_PRINTER_STATE),
          W32_TAG('G', 'P', 'r', 'n'));
      if (!st) {
        return nullptr;
      }
      memset(st, 0, sizeof(*st));
      st->Handle = hPrinter;
      memcpy(st->PrinterName, L"Microsoft Print to PDF",
             sizeof(L"Microsoft Print to PDF"));
      memcpy(st->DriverName, L"UNIDRV.DLL", sizeof(L"UNIDRV.DLL"));
      memcpy(st->DataFileName, L"UNIDRV.GPD", sizeof(L"UNIDRV.GPD"));
      memcpy(st->ConfigFileName, L"UNIDRVUI.DLL", sizeof(L"UNIDRVUI.DLL"));
      memcpy(st->PortName, L"PORTPROMPT:", sizeof(L"PORTPROMPT:"));
      s->Key = hPrinter;
      s->Printer = st;
      s->State = ENG_SLOT_OCCUPIED;
      return st;
    }
    if (s->State == ENG_SLOT_OCCUPIED && s->Key == hPrinter) {
      return s->Printer;
    }
    idx = (idx + 1u) & ENG_PRINTER_MASK;
  }

  return nullptr;
}

static LPWSTR eng_pack_wstr(PUCHAR *cursor, PCWSTR src)
{
  SIZE_T bytes = (wcslen(src) + 1u) * sizeof(WCHAR);
  LPWSTR out = (LPWSTR)*cursor;
  memcpy(out, src, bytes);
  *cursor += bytes;
  return out;
}

LPWSTR NTAPI EngGetDriverName(HDEV hdev)
{
  if (!hdev) {
    return nullptr;
  }

  LPWSTR result = g_default_drv_name;
  ExAcquireFastMutex(&g_printer_mutex);
  ENG_PRINTER_STATE *st = printer_find_or_create_locked(hdev, FALSE);
  if (st) {
    result = st->DriverName;
  }
  ExReleaseFastMutex(&g_printer_mutex);
  return result;
}

LPWSTR NTAPI EngGetPrinterDataFileName(HDEV hdev)
{
  if (!hdev) {
    return nullptr;
  }

  LPWSTR result = g_default_data_file;
  ExAcquireFastMutex(&g_printer_mutex);
  ENG_PRINTER_STATE *st = printer_find_or_create_locked(hdev, FALSE);
  if (st) {
    result = st->DataFileName;
  }
  ExReleaseFastMutex(&g_printer_mutex);
  return result;
}

typedef struct ENG_PRINTER_INFO_1W {
  DWORD Flags;
  LPWSTR pDescription;
  LPWSTR pName;
  LPWSTR pComment;
} ENG_PRINTER_INFO_1W;

typedef struct ENG_PRINTER_INFO_2W {
  LPWSTR pServerName;
  LPWSTR pPrinterName;
  LPWSTR pShareName;
  LPWSTR pPortName;
  LPWSTR pDriverName;
  LPWSTR pComment;
  LPWSTR pLocation;
  PVOID pDevMode;
  LPWSTR pSepFile;
  LPWSTR pPrintProcessor;
  LPWSTR pDatatype;
  LPWSTR pParameters;
  PVOID pSecurityDescriptor;
  DWORD Attributes;
  DWORD Priority;
  DWORD DefaultPriority;
  DWORD StartTime;
  DWORD UntilTime;
  DWORD Status;
  DWORD cJobs;
  DWORD AveragePPM;
} ENG_PRINTER_INFO_2W;

typedef struct ENG_PRINTER_INFO_4W {
  LPWSTR pPrinterName;
  LPWSTR pServerName;
  DWORD Attributes;
} ENG_PRINTER_INFO_4W;

typedef struct ENG_PRINTER_INFO_5W {
  LPWSTR pPrinterName;
  LPWSTR pPortName;
  DWORD Attributes;
  DWORD DeviceNotSelectedTimeout;
  DWORD TransmissionRetryTimeout;
} ENG_PRINTER_INFO_5W;

BOOL NTAPI EngGetPrinter(HANDLE hPrinter, DWORD dwLevel, LPBYTE pPrinter,
                         DWORD cbBuf, LPDWORD pcbNeeded)
{
  if (!hPrinter || !pcbNeeded) {
    EngSetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  ExAcquireFastMutex(&g_printer_mutex);
  ENG_PRINTER_STATE *st = printer_find_or_create_locked(hPrinter, TRUE);
  if (!st) {
    ExReleaseFastMutex(&g_printer_mutex);
    EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return FALSE;
  }

  WCHAR pname[64];
  WCHAR dname[64];
  WCHAR port[32];
  memcpy(pname, st->PrinterName, sizeof(pname));
  memcpy(dname, st->DriverName, sizeof(dname));
  memcpy(port, st->PortName, sizeof(port));
  ExReleaseFastMutex(&g_printer_mutex);

  SIZE_T pbytes = (wcslen(pname) + 1u) * sizeof(WCHAR);
  SIZE_T dbytes = (wcslen(dname) + 1u) * sizeof(WCHAR);
  SIZE_T portbytes = (wcslen(port) + 1u) * sizeof(WCHAR);
  PCWSTR empty = L"";
  PCWSTR proc = L"winprint";
  PCWSTR dtype = L"RAW";
  SIZE_T ebytes = sizeof(WCHAR);
  SIZE_T procbytes = sizeof(L"winprint");
  SIZE_T dtypebytes = sizeof(L"RAW");

  DWORD needed = 0u;
  if (dwLevel == 1u) {
    needed = (DWORD)(sizeof(ENG_PRINTER_INFO_1W) + pbytes * 2u + ebytes);
  }
  else if (dwLevel == 2u) {
    needed = (DWORD)(sizeof(ENG_PRINTER_INFO_2W) + pbytes + portbytes +
                     dbytes + procbytes + dtypebytes + ebytes * 5u);
  }
  else if (dwLevel == 4u) {
    needed = (DWORD)(sizeof(ENG_PRINTER_INFO_4W) + pbytes + ebytes);
  }
  else if (dwLevel == 5u) {
    needed = (DWORD)(sizeof(ENG_PRINTER_INFO_5W) + pbytes + portbytes);
  }
  else {
    EngSetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  *pcbNeeded = needed;
  if (!pPrinter || cbBuf < needed) {
    EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
    return FALSE;
  }

  memset(pPrinter, 0, needed);
  if (dwLevel == 1u) {
    ENG_PRINTER_INFO_1W *pi = (ENG_PRINTER_INFO_1W *)pPrinter;
    PUCHAR cur = pPrinter + sizeof(*pi);
    pi->Flags = 0x00000008u;
    pi->pDescription = eng_pack_wstr(&cur, pname);
    pi->pName = eng_pack_wstr(&cur, pname);
    pi->pComment = eng_pack_wstr(&cur, empty);
  }
  else if (dwLevel == 2u) {
    ENG_PRINTER_INFO_2W *pi = (ENG_PRINTER_INFO_2W *)pPrinter;
    PUCHAR cur = pPrinter + sizeof(*pi);
    pi->pServerName = eng_pack_wstr(&cur, empty);
    pi->pPrinterName = eng_pack_wstr(&cur, pname);
    pi->pShareName = eng_pack_wstr(&cur, empty);
    pi->pPortName = eng_pack_wstr(&cur, port);
    pi->pDriverName = eng_pack_wstr(&cur, dname);
    pi->pComment = eng_pack_wstr(&cur, empty);
    pi->pLocation = eng_pack_wstr(&cur, empty);
    pi->pSepFile = eng_pack_wstr(&cur, empty);
    pi->pPrintProcessor = eng_pack_wstr(&cur, proc);
    pi->pDatatype = eng_pack_wstr(&cur, dtype);
    pi->pParameters = pi->pSepFile;
    pi->Attributes = 0x00000040u;
    pi->Priority = 1u;
    pi->DefaultPriority = 1u;
  }
  else if (dwLevel == 4u) {
    ENG_PRINTER_INFO_4W *pi = (ENG_PRINTER_INFO_4W *)pPrinter;
    PUCHAR cur = pPrinter + sizeof(*pi);
    pi->pPrinterName = eng_pack_wstr(&cur, pname);
    pi->pServerName = eng_pack_wstr(&cur, empty);
    pi->Attributes = 0x00000040u;
  }
  else if (dwLevel == 5u) {
    ENG_PRINTER_INFO_5W *pi = (ENG_PRINTER_INFO_5W *)pPrinter;
    PUCHAR cur = pPrinter + sizeof(*pi);
    pi->pPrinterName = eng_pack_wstr(&cur, pname);
    pi->pPortName = eng_pack_wstr(&cur, port);
    pi->Attributes = 0x00000040u;
    pi->DeviceNotSelectedTimeout = 15000u;
    pi->TransmissionRetryTimeout = 45000u;
  }

  return TRUE;
}

DWORD NTAPI EngGetPrinterData(HANDLE hPrinter, LPWSTR pValueName,
                              LPDWORD pType, LPBYTE pData, DWORD nSize,
                              LPDWORD pcbNeeded)
{
  if (!hPrinter || !pValueName) {
    return ERROR_INVALID_PARAMETER;
  }

  ULONG nhash = eng_hash_wstr_ci(pValueName);
  DWORD ret = ERROR_FILE_NOT_FOUND;

  ExAcquireFastMutex(&g_printer_mutex);
  ENG_PRINTER_STATE *st = printer_find_or_create_locked(hPrinter, FALSE);
  if (st) {
    ULONG idx = nhash & ENG_PRINTER_PROP_MASK;
    for (ULONG p = 0u; p < ENG_PRINTER_PROP_SLOTS; p++) {
      ENG_PRINTER_PROP *pr = &st->Props[idx];
      if (pr->State == ENG_SLOT_EMPTY) {
        break;
      }
      if (pr->State == ENG_SLOT_OCCUPIED && pr->NameHash == nhash &&
          _wcsicmp(pr->Name, pValueName) == 0) {
        if (pType) {
          *pType = pr->Type;
        }
        if (pcbNeeded) {
          *pcbNeeded = pr->Size;
        }
        if (!pData || nSize < pr->Size) {
          ret = ERROR_MORE_DATA;
        }
        else {
          if (pr->Size && pr->Data) {
            memcpy(pData, pr->Data, pr->Size);
          }
          ret = ERROR_SUCCESS;
        }
        break;
      }
      idx = (idx + 1u) & ENG_PRINTER_PROP_MASK;
    }
  }
  ExReleaseFastMutex(&g_printer_mutex);

  if (ret == ERROR_FILE_NOT_FOUND && pcbNeeded) {
    *pcbNeeded = 0u;
  }

  return ret;
}

DWORD NTAPI EngSetPrinterData(HANDLE hPrinter, LPWSTR pType, DWORD dwType,
                              LPBYTE lpbPrinterData, DWORD cjPrinterData)
{
  if (!hPrinter || !pType || (!lpbPrinterData && cjPrinterData > 0u)) {
    return ERROR_INVALID_PARAMETER;
  }

  SIZE_T nlen = wcslen(pType);
  if (nlen >= 64u) {
    return ERROR_INVALID_PARAMETER;
  }

  PBYTE copy = nullptr;
  if (cjPrinterData > 0u) {
    copy = ExAllocatePoolWithTag(NonPagedPoolNx, cjPrinterData,
                                 W32_TAG('G', 'P', 'r', 'd'));
    if (!copy) {
      return ERROR_NOT_ENOUGH_MEMORY;
    }
    memcpy(copy, lpbPrinterData, cjPrinterData);
  }

  ULONG nhash = eng_hash_wstr_ci(pType);
  PBYTE old_data = nullptr;
  DWORD ret = ERROR_NOT_ENOUGH_MEMORY;

  ExAcquireFastMutex(&g_printer_mutex);
  ENG_PRINTER_STATE *st = printer_find_or_create_locked(hPrinter, TRUE);
  if (st) {
    ULONG idx = nhash & ENG_PRINTER_PROP_MASK;
    for (ULONG p = 0u; p < ENG_PRINTER_PROP_SLOTS; p++) {
      ENG_PRINTER_PROP *pr = &st->Props[idx];
      if (pr->State == ENG_SLOT_EMPTY ||
          (pr->State == ENG_SLOT_OCCUPIED && pr->NameHash == nhash &&
           _wcsicmp(pr->Name, pType) == 0)) {
        if (pr->State == ENG_SLOT_OCCUPIED) {
          old_data = pr->Data;
        }
        else {
          memcpy(pr->Name, pType, (nlen + 1u) * sizeof(WCHAR));
          pr->NameHash = nhash;
          pr->State = ENG_SLOT_OCCUPIED;
        }
        pr->Type = dwType;
        pr->Data = copy;
        pr->Size = cjPrinterData;
        copy = nullptr;
        ret = ERROR_SUCCESS;
        break;
      }
      idx = (idx + 1u) & ENG_PRINTER_PROP_MASK;
    }
  }
  ExReleaseFastMutex(&g_printer_mutex);

  if (old_data) {
    ExFreePool(old_data);
  }
  if (copy) {
    ExFreePool(copy);
  }

  return ret;
}

typedef struct ENG_DRIVER_INFO_1W {
  LPWSTR pName;
} ENG_DRIVER_INFO_1W;

typedef struct ENG_DRIVER_INFO_2W {
  DWORD cVersion;
  LPWSTR pName;
  LPWSTR pEnvironment;
  LPWSTR pDriverPath;
  LPWSTR pDataFile;
  LPWSTR pConfigFile;
} ENG_DRIVER_INFO_2W;

typedef struct ENG_DRIVER_INFO_3W {
  DWORD cVersion;
  LPWSTR pName;
  LPWSTR pEnvironment;
  LPWSTR pDriverPath;
  LPWSTR pDataFile;
  LPWSTR pConfigFile;
  LPWSTR pHelpFile;
  LPWSTR pDependentFiles;
  LPWSTR pMonitorName;
  LPWSTR pDefaultDataType;
} ENG_DRIVER_INFO_3W;

BOOL NTAPI EngGetPrinterDriver(HANDLE hPrinter, LPWSTR pEnvironment,
                               DWORD dwLevel, BYTE *lpbDrvInfo, DWORD cbBuf,
                               DWORD *pcbNeeded)
{
  (void)pEnvironment;
  if (!hPrinter || !pcbNeeded) {
    EngSetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  ExAcquireFastMutex(&g_printer_mutex);
  ENG_PRINTER_STATE *st = printer_find_or_create_locked(hPrinter, TRUE);
  if (!st) {
    ExReleaseFastMutex(&g_printer_mutex);
    EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return FALSE;
  }

  WCHAR drv[64];
  WCHAR dfile[64];
  WCHAR cfile[64];
  memcpy(drv, st->DriverName, sizeof(drv));
  memcpy(dfile, st->DataFileName, sizeof(dfile));
  memcpy(cfile, st->ConfigFileName, sizeof(cfile));
  ExReleaseFastMutex(&g_printer_mutex);

  PCWSTR env = L"Windows x64";
  PCWSTR empty = L"";
  PCWSTR raw = L"RAW";
  SIZE_T drv_b = (wcslen(drv) + 1u) * sizeof(WCHAR);
  SIZE_T df_b = (wcslen(dfile) + 1u) * sizeof(WCHAR);
  SIZE_T cf_b = (wcslen(cfile) + 1u) * sizeof(WCHAR);
  SIZE_T env_b = sizeof(L"Windows x64");
  SIZE_T emp_b = sizeof(WCHAR);
  SIZE_T raw_b = sizeof(L"RAW");

  DWORD needed = 0u;
  if (dwLevel == 1u) {
    needed = (DWORD)(sizeof(ENG_DRIVER_INFO_1W) + drv_b);
  }
  else if (dwLevel == 2u) {
    needed = (DWORD)(sizeof(ENG_DRIVER_INFO_2W) + drv_b * 2u + env_b + df_b +
                     cf_b);
  }
  else if (dwLevel == 3u) {
    needed = (DWORD)(sizeof(ENG_DRIVER_INFO_3W) + drv_b * 2u + env_b + df_b +
                     cf_b + emp_b * 3u + raw_b);
  }
  else {
    EngSetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  *pcbNeeded = needed;
  if (!lpbDrvInfo || cbBuf < needed) {
    EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
    return FALSE;
  }

  memset(lpbDrvInfo, 0, needed);
  if (dwLevel == 1u) {
    ENG_DRIVER_INFO_1W *di = (ENG_DRIVER_INFO_1W *)lpbDrvInfo;
    PUCHAR cur = lpbDrvInfo + sizeof(*di);
    di->pName = eng_pack_wstr(&cur, drv);
  }
  else if (dwLevel == 2u) {
    ENG_DRIVER_INFO_2W *di = (ENG_DRIVER_INFO_2W *)lpbDrvInfo;
    PUCHAR cur = lpbDrvInfo + sizeof(*di);
    di->cVersion = 3u;
    di->pName = eng_pack_wstr(&cur, drv);
    di->pEnvironment = eng_pack_wstr(&cur, env);
    di->pDriverPath = eng_pack_wstr(&cur, drv);
    di->pDataFile = eng_pack_wstr(&cur, dfile);
    di->pConfigFile = eng_pack_wstr(&cur, cfile);
  }
  else if (dwLevel == 3u) {
    ENG_DRIVER_INFO_3W *di = (ENG_DRIVER_INFO_3W *)lpbDrvInfo;
    PUCHAR cur = lpbDrvInfo + sizeof(*di);
    di->cVersion = 3u;
    di->pName = eng_pack_wstr(&cur, drv);
    di->pEnvironment = eng_pack_wstr(&cur, env);
    di->pDriverPath = eng_pack_wstr(&cur, drv);
    di->pDataFile = eng_pack_wstr(&cur, dfile);
    di->pConfigFile = eng_pack_wstr(&cur, cfile);
    di->pHelpFile = eng_pack_wstr(&cur, empty);
    di->pDependentFiles = eng_pack_wstr(&cur, empty);
    di->pMonitorName = eng_pack_wstr(&cur, empty);
    di->pDefaultDataType = eng_pack_wstr(&cur, raw);
  }

  return TRUE;
}

BOOL NTAPI EngWritePrinter(HANDLE hPrinter, LPVOID pvBuf, DWORD cbBuf,
                           LPDWORD pcWritten)
{
  if (pcWritten) {
    *pcWritten = 0u;
  }

  if (!hPrinter || (!pvBuf && cbBuf > 0u)) {
    EngSetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  ExAcquireFastMutex(&g_printer_mutex);
  ENG_PRINTER_STATE *st = printer_find_or_create_locked(hPrinter, TRUE);
  if (!st) {
    ExReleaseFastMutex(&g_printer_mutex);
    EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return FALSE;
  }

  const BYTE *src = (const BYTE *)pvBuf;
  DWORD left = cbBuf;
  while (left > 0u) {
    DWORD chunk = ENG_SPOOL_RING_SIZE - st->RingPos;
    if (chunk > left) {
      chunk = left;
    }
    memcpy(st->SpoolRing + st->RingPos, src, chunk);
    st->RingPos = (st->RingPos + chunk) & (ENG_SPOOL_RING_SIZE - 1u);
    src += chunk;
    left -= chunk;
  }
  st->TotalWritten += cbBuf;
  ExReleaseFastMutex(&g_printer_mutex);

  if (pcWritten) {
    *pcWritten = cbBuf;
  }

  return TRUE;
}

typedef struct ENG_STD_FORM {
  PCWSTR Name;
  LONG Width;
  LONG Height;
} ENG_STD_FORM;

static const ENG_STD_FORM g_std_forms[] = {
  { L"Letter", 215900, 279400 },
  { L"Legal", 215900, 355600 },
  { L"A4", 210000, 297000 },
  { L"A3", 297000, 420000 },
  { L"A5", 148000, 210000 },
  { L"Executive", 184150, 266700 },
  { L"B5", 182000, 257000 },
};

typedef struct ENG_FORM_INFO_1W {
  DWORD Flags;
  LPWSTR pName;
  SIZEL Size;
  RECTL ImageableArea;
} ENG_FORM_INFO_1W;

typedef struct ENG_FORM_INFO_2W {
  DWORD Flags;
  LPCWSTR pName;
  SIZEL Size;
  RECTL ImageableArea;
  PCSTR pKeyword;
  DWORD StringType;
  PCWSTR pMuiDll;
  DWORD dwResourceId;
  PCWSTR pDisplayName;
  USHORT wLangId;
} ENG_FORM_INFO_2W;

static void eng_fill_form_entry(DWORD level, PUCHAR struct_dst,
                                PUCHAR *str_cur, const ENG_STD_FORM *f)
{
  LPWSTR name_ptr = eng_pack_wstr(str_cur, f->Name);
  if (level == 1u) {
    ENG_FORM_INFO_1W *fi = (ENG_FORM_INFO_1W *)struct_dst;
    fi->Flags = 1u;
    fi->pName = name_ptr;
    fi->Size.cx = f->Width;
    fi->Size.cy = f->Height;
    fi->ImageableArea.left = 0;
    fi->ImageableArea.top = 0;
    fi->ImageableArea.right = f->Width;
    fi->ImageableArea.bottom = f->Height;
  }
  else {
    ENG_FORM_INFO_2W *fi = (ENG_FORM_INFO_2W *)struct_dst;
    fi->Flags = 1u;
    fi->pName = name_ptr;
    fi->Size.cx = f->Width;
    fi->Size.cy = f->Height;
    fi->ImageableArea.left = 0;
    fi->ImageableArea.top = 0;
    fi->ImageableArea.right = f->Width;
    fi->ImageableArea.bottom = f->Height;
    fi->pDisplayName = name_ptr;
    fi->wLangId = 0x0409u;
  }
}

BOOL NTAPI EngGetForm(HANDLE hPrinter, LPWSTR pFormName, DWORD Level,
                      LPBYTE pForm, DWORD cbBuf, LPDWORD pcbNeeded)
{
  (void)hPrinter;
  if (!pFormName || !pcbNeeded || (Level != 1u && Level != 2u)) {
    EngSetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  const ENG_STD_FORM *found = nullptr;
  for (ULONG i = 0u; i < RTL_NUMBER_OF(g_std_forms); i++) {
    if (_wcsicmp(g_std_forms[i].Name, pFormName) == 0) {
      found = &g_std_forms[i];
      break;
    }
  }

  if (!found) {
    EngSetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  DWORD hdr_sz = (DWORD)(Level == 1u ? sizeof(ENG_FORM_INFO_1W)
                                     : sizeof(ENG_FORM_INFO_2W));
  DWORD name_sz = (DWORD)((wcslen(found->Name) + 1u) * sizeof(WCHAR));
  DWORD needed = hdr_sz + name_sz;
  *pcbNeeded = needed;

  if (!pForm || cbBuf < needed) {
    EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
    return FALSE;
  }

  memset(pForm, 0, needed);
  PUCHAR str_cur = pForm + hdr_sz;
  eng_fill_form_entry(Level, pForm, &str_cur, found);
  return TRUE;
}

BOOL NTAPI EngEnumForms(HANDLE hPrinter, DWORD Level, LPBYTE pForm,
                        DWORD cbBuf, LPDWORD pcbNeeded, LPDWORD pcReturned)
{
  (void)hPrinter;
  if (pcReturned) {
    *pcReturned = 0u;
  }

  if (!pcbNeeded || (Level != 1u && Level != 2u)) {
    EngSetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  DWORD count = (DWORD)RTL_NUMBER_OF(g_std_forms);
  DWORD entry_sz = (DWORD)(Level == 1u ? sizeof(ENG_FORM_INFO_1W)
                                       : sizeof(ENG_FORM_INFO_2W));
  DWORD needed = count * entry_sz;
  for (DWORD i = 0u; i < count; i++) {
    needed += (DWORD)((wcslen(g_std_forms[i].Name) + 1u) * sizeof(WCHAR));
  }

  *pcbNeeded = needed;
  if (!pForm || cbBuf < needed) {
    EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
    return FALSE;
  }

  memset(pForm, 0, needed);
  PUCHAR str_cur = pForm + (SIZE_T)count * entry_sz;
  for (DWORD i = 0u; i < count; i++) {
    eng_fill_form_entry(Level, pForm + (SIZE_T)i * entry_sz, &str_cur,
                        &g_std_forms[i]);
  }

  if (pcReturned) {
    *pcReturned = count;
  }

  return TRUE;
}

typedef HANDLE HDRVOBJ;
struct _ENG_DRIVEROBJ;
typedef BOOL(NTAPI *ENG_FREEOBJPROC)(struct _ENG_DRIVEROBJ *pDriverObj);

typedef struct _ENG_DRIVEROBJ {
  PVOID pvObj;
  ENG_FREEOBJPROC pFreeProc;
  HDEV hdev;
  DHPDEV dhpdev;
} ENG_DRIVEROBJ, *PENG_DRIVEROBJ;

typedef struct ENG_DRVOBJ_NODE {
  ENG_DRIVEROBJ Obj;
  FAST_MUTEX Lock;
  HDRVOBJ Handle;
  LONG RefCount;
} ENG_DRVOBJ_NODE;

#define ENG_DRVOBJ_SLOTS 256u
#define ENG_DRVOBJ_MASK (ENG_DRVOBJ_SLOTS - 1u)

typedef struct ENG_DRVOBJ_SLOT {
  HDRVOBJ Key;
  ENG_DRVOBJ_NODE *Node;
  UCHAR State;
} ENG_DRVOBJ_SLOT;

static ENG_DRVOBJ_SLOT g_drvobj_table[ENG_DRVOBJ_SLOTS];
static ENG_DRVOBJ_SLOT g_drvobj_tmp[ENG_DRVOBJ_SLOTS];
static ULONG g_drvobj_count;
static ULONG g_drvobj_tombs;
static volatile ULONG64 g_next_drvobj_id;

static void drvobj_rehash_locked(void)
{
  ULONG n = 0u;
  for (ULONG i = 0u; i < ENG_DRVOBJ_SLOTS; i++) {
    if (g_drvobj_table[i].State == ENG_SLOT_OCCUPIED) {
      g_drvobj_tmp[n++] = g_drvobj_table[i];
    }
    memset(&g_drvobj_table[i], 0, sizeof(g_drvobj_table[i]));
  }

  g_drvobj_count = 0u;
  g_drvobj_tombs = 0u;

  for (ULONG i = 0u; i < n; i++) {
    ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)g_drvobj_tmp[i].Key) &
                ENG_DRVOBJ_MASK;
    for (ULONG p = 0u; p < ENG_DRVOBJ_SLOTS; p++) {
      if (g_drvobj_table[idx].State == ENG_SLOT_EMPTY) {
        g_drvobj_table[idx] = g_drvobj_tmp[i];
        g_drvobj_count++;
        break;
      }
      idx = (idx + 1u) & ENG_DRVOBJ_MASK;
    }
  }
}

static ENG_DRVOBJ_NODE *drvobj_find_locked(HDRVOBJ hdo)
{
  if (!hdo || !g_drvobj_count) {
    return nullptr;
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)hdo) & ENG_DRVOBJ_MASK;
  for (ULONG p = 0u; p < ENG_DRVOBJ_SLOTS; p++) {
    ENG_DRVOBJ_SLOT *s = &g_drvobj_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      return nullptr;
    }
    if (s->State == ENG_SLOT_OCCUPIED && s->Key == hdo) {
      return s->Node;
    }
    idx = (idx + 1u) & ENG_DRVOBJ_MASK;
  }

  return nullptr;
}

HDRVOBJ NTAPI EngCreateDriverObj(PVOID pvObj, ENG_FREEOBJPROC pFreeObjProc,
                                 HDEV hdev)
{
  ENG_DRVOBJ_NODE *node = ExAllocatePoolWithTag(
      NonPagedPoolNx, sizeof(ENG_DRVOBJ_NODE), W32_TAG('G', 'D', 'r', 'v'));
  if (!node) {
    return nullptr;
  }

  memset(node, 0, sizeof(*node));
  node->Obj.pvObj = pvObj;
  node->Obj.pFreeProc = pFreeObjProc;
  node->Obj.hdev = hdev;
  node->Obj.dhpdev = nullptr;
  ExInitializeFastMutex(&node->Lock);
  node->RefCount = 1;
  HDRVOBJ hdo = (HDRVOBJ)(ULONG_PTR)__atomic_add_fetch(&g_next_drvobj_id, 1ull,
                                                       __ATOMIC_RELAXED);
  node->Handle = hdo;

  BOOLEAN stored = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_drvobj_lock, &irql);
  if (g_drvobj_tombs &&
      (g_drvobj_count + g_drvobj_tombs) >= ((ENG_DRVOBJ_SLOTS * 3u) / 4u)) {
    drvobj_rehash_locked();
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)hdo) & ENG_DRVOBJ_MASK;
  ULONG tomb = ENG_DRVOBJ_SLOTS;
  for (ULONG p = 0u; p < ENG_DRVOBJ_SLOTS; p++) {
    ENG_DRVOBJ_SLOT *s = &g_drvobj_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      if (tomb < ENG_DRVOBJ_SLOTS) {
        s = &g_drvobj_table[tomb];
        g_drvobj_tombs--;
      }
      s->Key = hdo;
      s->Node = node;
      s->State = ENG_SLOT_OCCUPIED;
      g_drvobj_count++;
      stored = TRUE;
      break;
    }
    if (s->State == ENG_SLOT_TOMBSTONE && tomb == ENG_DRVOBJ_SLOTS) {
      tomb = idx;
    }
    idx = (idx + 1u) & ENG_DRVOBJ_MASK;
  }
  KeReleaseSpinLock(&g_drvobj_lock, irql);

  if (!stored) {
    ExFreePool(node);
    return nullptr;
  }

  return hdo;
}

BOOL NTAPI EngDeleteDriverObj(HDRVOBJ hdo, BOOL bCallBack, BOOL bLocked)
{
  if (!hdo) {
    return FALSE;
  }

  ENG_DRVOBJ_NODE *node = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_drvobj_lock, &irql);
  node = drvobj_find_locked(hdo);
  KeReleaseSpinLock(&g_drvobj_lock, irql);

  if (!node) {
    return FALSE;
  }

  if (bCallBack && node->Obj.pFreeProc) {
    if (!node->Obj.pFreeProc(&node->Obj)) {
      return FALSE;
    }
  }

  KeAcquireSpinLock(&g_drvobj_lock, &irql);
  if (g_drvobj_count) {
    ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)hdo) & ENG_DRVOBJ_MASK;
    for (ULONG p = 0u; p < ENG_DRVOBJ_SLOTS; p++) {
      ENG_DRVOBJ_SLOT *s = &g_drvobj_table[idx];
      if (s->State == ENG_SLOT_EMPTY) {
        break;
      }
      if (s->State == ENG_SLOT_OCCUPIED && s->Key == hdo) {
        s->Key = nullptr;
        s->Node = nullptr;
        s->State = ENG_SLOT_TOMBSTONE;
        g_drvobj_count--;
        g_drvobj_tombs++;
        if (g_drvobj_tombs >= (ENG_DRVOBJ_SLOTS / 4u)) {
          drvobj_rehash_locked();
        }
        break;
      }
      idx = (idx + 1u) & ENG_DRVOBJ_MASK;
    }
  }
  KeReleaseSpinLock(&g_drvobj_lock, irql);

  if (bLocked) {
    ExReleaseFastMutex(&node->Lock);
  }

  ExFreePool(node);
  return TRUE;
}

PENG_DRIVEROBJ NTAPI EngLockDriverObj(HDRVOBJ hdo)
{
  if (!hdo) {
    return nullptr;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_drvobj_lock, &irql);
  ENG_DRVOBJ_NODE *node = drvobj_find_locked(hdo);
  if (node) {
    node->RefCount++;
  }
  KeReleaseSpinLock(&g_drvobj_lock, irql);

  if (!node) {
    return nullptr;
  }

  ExAcquireFastMutex(&node->Lock);
  return &node->Obj;
}

BOOL NTAPI EngUnlockDriverObj(HDRVOBJ hdo)
{
  if (!hdo) {
    return FALSE;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_drvobj_lock, &irql);
  ENG_DRVOBJ_NODE *node = drvobj_find_locked(hdo);
  if (node && node->RefCount > 1) {
    node->RefCount--;
  }
  KeReleaseSpinLock(&g_drvobj_lock, irql);

  if (!node) {
    return FALSE;
  }

  ExReleaseFastMutex(&node->Lock);
  return TRUE;
}

typedef ULONG_PTR FLATPTR;

typedef struct ENG_DD_SURFACE_GLOBAL {
  PVOID lpVidMemHeap;
  ULONG_PTR fpVidMem;
  LONG lPitch;
  LONG yHint;
  LONG xHint;
  DWORD wWidth;
  DWORD wHeight;
  ULONG_PTR dwReserved1;
  ULONG ddpfSurface[8];
} ENG_DD_SURFACE_GLOBAL;

typedef struct ENG_DD_SURFACE_MORE {
  DWORD dwMipMapCount;
  PVOID lpVideoPort;
  DWORD dwOverlayFlags;
  ULONG ddsCapsEx[4];
  DWORD dwSurfaceHandle;
} ENG_DD_SURFACE_MORE;

typedef struct ENG_DD_SURFACE_LOCAL {
  ENG_DD_SURFACE_GLOBAL *lpGbl;
  DWORD dwFlags;
  ULONG ddsCaps;
  ULONG_PTR dwReserved1;
  ULONG ddckCKSrcOverlay[2];
  ULONG ddckCKDestOverlay[2];
  ENG_DD_SURFACE_MORE *lpSurfMore;
  PVOID lpAttachList;
  PVOID lpAttachListFrom;
  RECT rcOverlaySrc;
  ULONG_PTR hDDSurface;
} ENG_DD_SURFACE_LOCAL, *PENG_DD_SURFACE_LOCAL;

typedef struct ENG_DD_SURFACE_NODE {
  ENG_DD_SURFACE_LOCAL Local;
  ENG_DD_SURFACE_GLOBAL Global;
  ENG_DD_SURFACE_MORE More;
  LONG LockCount;
} ENG_DD_SURFACE_NODE;

#define ENG_DDSURF_SLOTS 256u
#define ENG_DDSURF_MASK (ENG_DDSURF_SLOTS - 1u)

typedef struct ENG_DDSURF_SLOT {
  HANDLE Key;
  ENG_DD_SURFACE_NODE *Node;
  UCHAR State;
} ENG_DDSURF_SLOT;

static ENG_DDSURF_SLOT g_ddsurf_table[ENG_DDSURF_SLOTS];
static ENG_DDSURF_SLOT g_ddsurf_tmp[ENG_DDSURF_SLOTS];
static ULONG g_ddsurf_count;
static ULONG g_ddsurf_tombs;

static void ddsurf_rehash_locked(void)
{
  ULONG n = 0u;
  for (ULONG i = 0u; i < ENG_DDSURF_SLOTS; i++) {
    if (g_ddsurf_table[i].State == ENG_SLOT_OCCUPIED) {
      g_ddsurf_tmp[n++] = g_ddsurf_table[i];
    }
    memset(&g_ddsurf_table[i], 0, sizeof(g_ddsurf_table[i]));
  }

  g_ddsurf_count = 0u;
  g_ddsurf_tombs = 0u;

  for (ULONG i = 0u; i < n; i++) {
    ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)g_ddsurf_tmp[i].Key) &
                ENG_DDSURF_MASK;
    for (ULONG p = 0u; p < ENG_DDSURF_SLOTS; p++) {
      if (g_ddsurf_table[idx].State == ENG_SLOT_EMPTY) {
        g_ddsurf_table[idx] = g_ddsurf_tmp[i];
        g_ddsurf_count++;
        break;
      }
      idx = (idx + 1u) & ENG_DDSURF_MASK;
    }
  }
}

PENG_DD_SURFACE_LOCAL NTAPI EngLockDirectDrawSurface(HANDLE hSurface)
{
  if (!hSurface) {
    return nullptr;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_ddsurf_lock, &irql);
  if (g_ddsurf_count) {
    ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)hSurface) & ENG_DDSURF_MASK;
    for (ULONG p = 0u; p < ENG_DDSURF_SLOTS; p++) {
      ENG_DDSURF_SLOT *s = &g_ddsurf_table[idx];
      if (s->State == ENG_SLOT_EMPTY) {
        break;
      }
      if (s->State == ENG_SLOT_OCCUPIED && s->Key == hSurface) {
        s->Node->LockCount++;
        PENG_DD_SURFACE_LOCAL loc = &s->Node->Local;
        KeReleaseSpinLock(&g_ddsurf_lock, irql);
        return loc;
      }
      idx = (idx + 1u) & ENG_DDSURF_MASK;
    }
  }
  KeReleaseSpinLock(&g_ddsurf_lock, irql);

  ENG_DD_SURFACE_NODE *node = ExAllocatePoolWithTag(
      NonPagedPoolNx, sizeof(ENG_DD_SURFACE_NODE), W32_TAG('G', 'D', 'd', 'S'));
  if (!node) {
    return nullptr;
  }

  memset(node, 0, sizeof(*node));
  node->Local.lpGbl = &node->Global;
  node->Local.lpSurfMore = &node->More;
  node->Local.hDDSurface = (ULONG_PTR)hSurface;
  node->LockCount = 1;

  ENG_SURFACE *es = EngSurfaceFromHandle((HSURF)hSurface);
  if (es) {
    node->Global.fpVidMem = (ULONG_PTR)es->Surf.pvBits;
    node->Global.lPitch = es->Surf.lDelta;
    node->Global.wWidth = (DWORD)es->Surf.sizlBitmap.cx;
    node->Global.wHeight = (DWORD)es->Surf.sizlBitmap.cy;
  }

  BOOLEAN stored = FALSE;
  KeAcquireSpinLock(&g_ddsurf_lock, &irql);
  if (g_ddsurf_tombs &&
      (g_ddsurf_count + g_ddsurf_tombs) >= ((ENG_DDSURF_SLOTS * 3u) / 4u)) {
    ddsurf_rehash_locked();
  }

  ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)hSurface) & ENG_DDSURF_MASK;
  ULONG tomb = ENG_DDSURF_SLOTS;
  for (ULONG p = 0u; p < ENG_DDSURF_SLOTS; p++) {
    ENG_DDSURF_SLOT *s = &g_ddsurf_table[idx];
    if (s->State == ENG_SLOT_EMPTY) {
      if (tomb < ENG_DDSURF_SLOTS) {
        s = &g_ddsurf_table[tomb];
        g_ddsurf_tombs--;
      }
      s->Key = hSurface;
      s->Node = node;
      s->State = ENG_SLOT_OCCUPIED;
      g_ddsurf_count++;
      stored = TRUE;
      break;
    }
    if (s->State == ENG_SLOT_OCCUPIED && s->Key == hSurface) {
      s->Node->LockCount++;
      PENG_DD_SURFACE_LOCAL loc = &s->Node->Local;
      KeReleaseSpinLock(&g_ddsurf_lock, irql);
      ExFreePool(node);
      return loc;
    }
    if (s->State == ENG_SLOT_TOMBSTONE && tomb == ENG_DDSURF_SLOTS) {
      tomb = idx;
    }
    idx = (idx + 1u) & ENG_DDSURF_MASK;
  }
  KeReleaseSpinLock(&g_ddsurf_lock, irql);

  if (!stored) {
    ExFreePool(node);
    return nullptr;
  }

  return &node->Local;
}

BOOL NTAPI EngUnlockDirectDrawSurface(PENG_DD_SURFACE_LOCAL pSurface)
{
  if (!pSurface) {
    return FALSE;
  }

  HANDLE key = (HANDLE)pSurface->hDDSurface;
  ENG_DD_SURFACE_NODE *to_free = nullptr;
  BOOL ok = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_ddsurf_lock, &irql);
  if (g_ddsurf_count) {
    ULONG idx = eng_hash_u64((ULONG64)(ULONG_PTR)key) & ENG_DDSURF_MASK;
    for (ULONG p = 0u; p < ENG_DDSURF_SLOTS; p++) {
      ENG_DDSURF_SLOT *s = &g_ddsurf_table[idx];
      if (s->State == ENG_SLOT_EMPTY) {
        break;
      }
      if (s->State == ENG_SLOT_OCCUPIED && s->Key == key &&
          &s->Node->Local == pSurface) {
        if (s->Node->LockCount > 0) {
          s->Node->LockCount--;
          ok = TRUE;
          if (s->Node->LockCount == 0) {
            to_free = s->Node;
            s->Key = nullptr;
            s->Node = nullptr;
            s->State = ENG_SLOT_TOMBSTONE;
            g_ddsurf_count--;
            g_ddsurf_tombs++;
            if (g_ddsurf_tombs >= (ENG_DDSURF_SLOTS / 4u)) {
              ddsurf_rehash_locked();
            }
          }
        }
        break;
      }
      idx = (idx + 1u) & ENG_DDSURF_MASK;
    }
  }
  KeReleaseSpinLock(&g_ddsurf_lock, irql);

  if (to_free) {
    ExFreePool(to_free);
  }

  return ok;
}

LONG NTAPI EngDxIoctl(ULONG ulIoctl, PVOID pBuffer, ULONG ulBufferSize)
{
  (void)ulIoctl;
  if (!pBuffer && ulBufferSize > 0u) {
    return (LONG)0x80070057u;
  }

  return (LONG)0x80004005u;
}

#define ENG_EHN_RESTORED 0u
#define ENG_EHN_ERROR 1u

typedef struct ENG_HANG_RECORD {
  HDEV Device;
  LARGE_INTEGER Timestamp;
  ULONG Count;
} ENG_HANG_RECORD;

static ENG_HANG_RECORD g_last_hang;

ULONG NTAPI EngHangNotification(HDEV hDev, PVOID Reserved)
{
  (void)Reserved;
  if (!hDev) {
    return ENG_EHN_ERROR;
  }

  LARGE_INTEGER now;
  KeQuerySystemTime(&now);

  KIRQL irql;
  KeAcquireSpinLock(&g_hang_lock, &irql);
  g_last_hang.Device = hDev;
  g_last_hang.Timestamp = now;
  g_last_hang.Count++;
  KeReleaseSpinLock(&g_hang_lock, irql);
  return ENG_EHN_RESTORED;
}

typedef struct ENG_SURFACEALIGNMENT_LINEAR {
  DWORD dwStartAlignment;
  DWORD dwPitchAlignment;
  DWORD dwFlags;
  DWORD dwReserved2;
} ENG_SURFACEALIGNMENT_LINEAR;

typedef struct ENG_SURFACEALIGNMENT {
  ENG_SURFACEALIGNMENT_LINEAR Linear;
} ENG_SURFACEALIGNMENT, *PENG_SURFACEALIGNMENT;

#define ENG_VIDMEM_SLOTS 512u
#define ENG_VIDMEM_MASK (ENG_VIDMEM_SLOTS - 1u)

typedef struct ENG_VIDMEM_ENTRY {
  FLATPTR Aligned;
  PVOID Raw;
  PVOID Heap;
  SIZE_T Size;
  DWORD Pitch;
  UCHAR State;
} ENG_VIDMEM_ENTRY;

static ENG_VIDMEM_ENTRY g_vidmem_table[ENG_VIDMEM_SLOTS];
static ENG_VIDMEM_ENTRY g_vidmem_tmp[ENG_VIDMEM_SLOTS];
static ULONG g_vidmem_count;
static ULONG g_vidmem_tombs;

static void vidmem_rehash_locked(void)
{
  ULONG n = 0u;
  for (ULONG i = 0u; i < ENG_VIDMEM_SLOTS; i++) {
    if (g_vidmem_table[i].State == ENG_SLOT_OCCUPIED) {
      g_vidmem_tmp[n++] = g_vidmem_table[i];
    }
    memset(&g_vidmem_table[i], 0, sizeof(g_vidmem_table[i]));
  }

  g_vidmem_count = 0u;
  g_vidmem_tombs = 0u;

  for (ULONG i = 0u; i < n; i++) {
    ULONG idx = eng_hash_u64((ULONG64)g_vidmem_tmp[i].Aligned) &
                ENG_VIDMEM_MASK;
    for (ULONG p = 0u; p < ENG_VIDMEM_SLOTS; p++) {
      if (g_vidmem_table[idx].State == ENG_SLOT_EMPTY) {
        g_vidmem_table[idx] = g_vidmem_tmp[i];
        g_vidmem_count++;
        break;
      }
      idx = (idx + 1u) & ENG_VIDMEM_MASK;
    }
  }
}

static DWORD eng_pow2_align(DWORD v, DWORD fallback)
{
  if (v == 0u) {
    return fallback;
  }
  if (v > 4096u) {
    return 4096u;
  }

  DWORD p = 1u;
  while (p < v && p < 4096u) {
    p <<= 1;
  }

  return p;
}

FLATPTR NTAPI HeapVidMemAllocAligned(PVOID lpVidMem, DWORD dwWidth,
                                     DWORD dwHeight,
                                     PENG_SURFACEALIGNMENT lpAlignment,
                                     LPLONG lpNewPitch)
{
  if (!dwWidth || !dwHeight) {
    return 0u;
  }

  DWORD start_align = 16u;
  DWORD pitch_align = 4u;
  if (lpAlignment) {
    start_align = eng_pow2_align(lpAlignment->Linear.dwStartAlignment, 16u);
    pitch_align = eng_pow2_align(lpAlignment->Linear.dwPitchAlignment, 4u);
  }

  SIZE_T pitch = ((SIZE_T)dwWidth + (SIZE_T)pitch_align - 1u) &
                 ~((SIZE_T)pitch_align - 1u);
  if (pitch == 0u || pitch > 0x10000000u ||
      (SIZE_T)dwHeight > (0x10000000u / pitch)) {
    return 0u;
  }

  SIZE_T total = pitch * (SIZE_T)dwHeight;
  PVOID raw = ExAllocatePoolWithTag(NonPagedPoolNx, total + start_align,
                                    W32_TAG('G', 'V', 'm', 'm'));
  if (!raw) {
    return 0u;
  }

  FLATPTR aligned = ((FLATPTR)raw + (FLATPTR)start_align - 1u) &
                    ~((FLATPTR)start_align - 1u);
  memset((PVOID)aligned, 0, total);

  BOOLEAN stored = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_vidmem_lock, &irql);
  if (g_vidmem_tombs &&
      (g_vidmem_count + g_vidmem_tombs) >= ((ENG_VIDMEM_SLOTS * 3u) / 4u)) {
    vidmem_rehash_locked();
  }

  ULONG idx = eng_hash_u64((ULONG64)aligned) & ENG_VIDMEM_MASK;
  ULONG tomb = ENG_VIDMEM_SLOTS;
  for (ULONG p = 0u; p < ENG_VIDMEM_SLOTS; p++) {
    ENG_VIDMEM_ENTRY *e = &g_vidmem_table[idx];
    if (e->State == ENG_SLOT_EMPTY) {
      if (tomb < ENG_VIDMEM_SLOTS) {
        e = &g_vidmem_table[tomb];
        g_vidmem_tombs--;
      }
      e->Aligned = aligned;
      e->Raw = raw;
      e->Heap = lpVidMem;
      e->Size = total;
      e->Pitch = (DWORD)pitch;
      e->State = ENG_SLOT_OCCUPIED;
      g_vidmem_count++;
      stored = TRUE;
      break;
    }
    if (e->State == ENG_SLOT_TOMBSTONE && tomb == ENG_VIDMEM_SLOTS) {
      tomb = idx;
    }
    idx = (idx + 1u) & ENG_VIDMEM_MASK;
  }
  KeReleaseSpinLock(&g_vidmem_lock, irql);

  if (!stored) {
    ExFreePool(raw);
    return 0u;
  }

  if (lpNewPitch) {
    *lpNewPitch = (LONG)pitch;
  }

  return aligned;
}

VOID NTAPI VidMemFree(PVOID pvmh, FLATPTR ptr)
{
  (void)pvmh;
  if (!ptr) {
    return;
  }

  PVOID raw = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_vidmem_lock, &irql);
  if (g_vidmem_count) {
    ULONG idx = eng_hash_u64((ULONG64)ptr) & ENG_VIDMEM_MASK;
    for (ULONG p = 0u; p < ENG_VIDMEM_SLOTS; p++) {
      ENG_VIDMEM_ENTRY *e = &g_vidmem_table[idx];
      if (e->State == ENG_SLOT_EMPTY) {
        break;
      }
      if (e->State == ENG_SLOT_OCCUPIED && e->Aligned == ptr) {
        raw = e->Raw;
        memset(e, 0, sizeof(*e));
        e->State = ENG_SLOT_TOMBSTONE;
        g_vidmem_count--;
        g_vidmem_tombs++;
        if (g_vidmem_tombs >= (ENG_VIDMEM_SLOTS / 4u)) {
          vidmem_rehash_locked();
        }
        break;
      }
      idx = (idx + 1u) & ENG_VIDMEM_MASK;
    }
  }
  KeReleaseSpinLock(&g_vidmem_lock, irql);

  if (raw) {
    ExFreePool(raw);
  }
}
