/*
 * window hooks. thread and process hooks run in the hooked thread, low level hooks in the thread that installed
 * them: like windows, the input thread sends it each event as a message, waits for the verdict and skips a hook
 * that does not answer in time.
 */
#include "win32k.h"

#define HOOK_CHAINS (WH_MAX - WH_MIN + 1)
#define LOW_LEVEL_TIMEOUT_MS 1000

static LIST_ENTRY g_chains[HOOK_CHAINS];
static BOOLEAN g_chains_ready;

static PLIST_ENTRY chain(int id)
{
    if (!g_chains_ready) {
        for (int i = 0; i < HOOK_CHAINS; i++)
            InitializeListHead(&g_chains[i]);
        g_chains_ready = TRUE;
    }
    return &g_chains[id - WH_MIN];
}

static BOOLEAN low_level(int id)
{
    return id == WH_KEYBOARD_LL || id == WH_MOUSE_LL;
}

/* other hooks only run in their own process, the only address space that holds their code. */
static BOOLEAN applies(const HOOK *h, const W32THREAD *t)
{
    if (h->Header.Destroyed || !h->Owner || h->Owner->Destroying)
        return FALSE;
    if (low_level(h->Id))
        return TRUE;
    if (!t || t->Process != h->Process)
        return FALSE;
    return !h->Target || h->Target == t;
}

static HOOK *next_hook(int id, PLIST_ENTRY from, const W32THREAD *t)
{
    PLIST_ENTRY head = chain(id);
    for (PLIST_ENTRY e = from; e != head; e = e->Flink) {
        HOOK *h = CONTAINING_RECORD(e, HOOK, Links);
        if (applies(h, t))
            return h;
    }
    return nullptr;
}

HOOK *HookLookup(HHOOK handle)
{
    return (HOOK *)UserLookup(handle, USER_TYPE_HOOK);
}

BOOLEAN HookActive(int id, W32THREAD *t)
{
    return id >= WH_MIN && id <= WH_MAX && next_hook(id, chain(id)->Flink, t);
}

static ULONG64 now_ms(void)
{
    return KeQueryInterruptTime() / 10000;
}

/*
 * a hook procedure is called through user32 as win32kfull does: the GENERICHOOKHEADER, the code with the kind of
 * the hook in its high word, wparam, the procedure as the extra parameter and DispatchHook of ntdll's table of
 * client procedures as the one to call, then what the kind carries. __fnHkINDWORD takes a value after a word of
 * flags, __fnHkINLPMSG a MSG and gives it back. the low level hooks, the mouse hook and the cbt hook of an activation
 * or of a move carry their structure too, the mouse one after a word of flags, and a rectangle comes back. the cbt hook of a window being made goes through ClientCallCbtCreate.
 */
LRESULT HookInvoke(HOOK *h, int code, WPARAM wparam, LPARAM lparam, ULONG size)
{
    W32THREAD *t = W32GetThread();
    if (!t || t->Destroying || h->Header.Destroyed)
        return 0;
    enum {
        FI_HKINDWORD = 40,
        FI_HKINLPCBTACTIVATESTRUCT = 41,
        FI_HKINLPMOUSEHOOKSTRUCTEX = 44,
        FI_HKINLPKBDLLHOOKSTRUCT = 45,
        FI_HKINLPMSLLHOOKSTRUCT = 46,
        FI_HKINLPMSG = 47,
        FI_HKINLPRECT = 48,
        PFN_DISPATCH_HOOK = 19
    };
    if (h->Id == WH_CBT && code == HCBT_CREATEWND && size) {
        HOOK *before = t->CurrentHook;
        t->CurrentHook = h;
        UserReference(&h->Header);
        LRESULT refused = ClientCallCbtCreate(h->Proc, h->Ansi, (HWND)wparam, (PUCHAR)lparam, size);
        UserDereference(&h->Header);
        t->CurrentHook = before;
        return refused;
    }
    BOOLEAN msg = size == sizeof(MSG) && (h->Id == WH_GETMESSAGE || h->Id == WH_MSGFILTER || h->Id == WH_SYSMSGFILTER);
    ULONG fi = msg ? FI_HKINLPMSG : FI_HKINDWORD, at = 0, bytes = 0, back = 0, proc_at = 16;
    if (size && !msg) {
        switch (h->Id) {
        case WH_KEYBOARD_LL:
            fi = FI_HKINLPKBDLLHOOKSTRUCT, at = 32, bytes = sizeof(KBDLLHOOKSTRUCT);
            break;
        case WH_MOUSE_LL:
            fi = FI_HKINLPMSLLHOOKSTRUCT, at = 32, bytes = sizeof(MSLLHOOKSTRUCT);
            break;
        case WH_MOUSE:
            fi = FI_HKINLPMOUSEHOOKSTRUCTEX, at = 40, bytes = 40;
            break;
        case WH_CBT:
            /* these two carry their structure before the procedure. */
            if (code == HCBT_ACTIVATE)
                fi = FI_HKINLPCBTACTIVATESTRUCT, at = 16, bytes = 16, proc_at = 32;
            else if (code == HCBT_MOVESIZE)
                fi = FI_HKINLPRECT, at = 16, bytes = back = sizeof(RECT), proc_at = 32;
            break;
        }
    }
    if (size && !msg && !at)
        return 0;
    UCHAR m[32 + 56] = {};
    *(PULONG)(m + 0) = (ULONG)(code & 0xFFFF) | (ULONG)(h->Id & 0xFFFF) << 16;
    *(PULONG64)(m + 8) = wparam;
    *(PULONG64)(m + proc_at) = (ULONG64)(ULONG_PTR)h->Proc;
    *(PULONG64)(m + proc_at + 8) = ClientPfn((h->Ansi ? 0 : 24) + PFN_DISPATCH_HOOK);
    ULONG length;
    if (msg) {
        memcpy(m + 32, (PVOID)lparam, sizeof(MSG));
        length = 32 + 56;
    } else if (at) {
        memcpy(m + at, (PVOID)lparam, size < bytes ? size : bytes);
        length = at < proc_at ? proc_at + 16 : at + bytes;
    } else {
        *(PULONG64)(m + 40) = lparam;
        length = 48;
    }

    HOOK *prev = t->CurrentHook;
    t->CurrentHook = h;
    t->CallbackDepth++;
    UserReference(&h->Header);
    ULONG depth = UserLeaveAll();
    PVOID out = nullptr;
    ULONG out_len = 0;
    NTSTATUS status = KeUserModeCallback(fi, m, length, &out, &out_len);
    UserReenter(depth);
    t->CallbackDepth--;
    t->CurrentHook = prev;

    LRESULT result = 0;
    struct {
        LONG64 Result;
        ULONG OutputSize, Pad;
        ULONG64 Output;
    } r;
    if (NT_SUCCESS(status) && out_len == sizeof(r) && NT_SUCCESS(MimeCopyFromUser(&r, out, sizeof(r)))) {
        result = (LRESULT)r.Result;
        if (msg && r.Output)
            MimeCopyFromUser((PVOID)lparam, (PVOID)(ULONG_PTR)r.Output, sizeof(MSG));
        if (back && back <= size && r.Output)
            MimeCopyFromUser((PVOID)lparam, (PVOID)(ULONG_PTR)r.Output, back);
    } else if (!NT_SUCCESS(status)) {
        DbgPrint("win32k: hook %d callback failed: %08x\n", h->Id, status);
    }
    UserDereference(&h->Header);
    return result;
}

/* MsgProcessSent serves it in the owner thread. */
static LRESULT send_hook(HOOK *h, int code, WPARAM wparam, LPARAM lparam, ULONG size)
{
    W32THREAD *owner = h->Owner;
    W32THREAD *self = PsGetCurrentThreadWin32Thread();
    SENT_MESSAGE *sm = W32Alloc(sizeof(SENT_MESSAGE));
    PVOID copy = size ? W32Alloc(size) : nullptr;
    if (!sm || (size && !copy)) {
        W32Free(sm);
        W32Free(copy);
        return 0;
    }
    if (size)
        memcpy(copy, (PVOID)lparam, size);
    sm->Sender = self;
    sm->Hook = h->Header.Handle;
    sm->Msg = (UINT)code;
    sm->Wparam = wparam;
    sm->Lparam = size ? (LPARAM)copy : lparam;
    sm->LparamKind = size ? MIME_LPARAM_INOUT : MIME_LPARAM_VALUE;
    sm->LparamSize = size;
    sm->Owned = size != 0;
    KeInitializeEvent(&sm->Done, NotificationEvent, FALSE);
    InsertTailList(&owner->Sent, &sm->Links);
    QueueWake(owner, QS_SENDMESSAGE);

    ULONG64 deadline = now_ms() + LOW_LEVEL_TIMEOUT_MS;
    while (!sm->Completed) {
        if (self && !IsListEmpty(&self->Sent)) {
            MsgProcessSent(self);
            continue;
        }
        LONG64 left = (LONG64)(deadline - now_ms());
        if (left <= 0)
            break;
        LARGE_INTEGER timeout = {.QuadPart = -left * 10000};
        PVOID objects[2] = {&sm->Done, self ? (PVOID)&self->Event : (PVOID)&sm->Done};
        ULONG depth = UserLeaveAll();
        NTSTATUS status = KeWaitForMultipleObjects(self ? 2 : 1, objects, WaitAny, UserRequest,
                                                   self ? UserMode : KernelMode, FALSE, &timeout, nullptr);
        UserReenter(depth);
        if (status == STATUS_THREAD_IS_TERMINATING)
            break;
    }
    if (!sm->Completed) {
        /* the owner will answer late into a call nobody waits for, and free it. */
        sm->Sender = nullptr;
        sm->Notify = TRUE;
        return 0;
    }
    LRESULT r = sm->Result;
    if (size) {
        memcpy((PVOID)lparam, copy, size);
        W32Free(copy);
    }
    W32Free(sm);
    return r;
}

static LRESULT call_hook(HOOK *h, int code, WPARAM wparam, LPARAM lparam, ULONG size)
{
    if (low_level(h->Id) && h->Owner != PsGetCurrentThreadWin32Thread())
        return send_hook(h, code, wparam, lparam, size);
    return HookInvoke(h, code, wparam, lparam, size);
}

LRESULT HookCall(int id, W32THREAD *t, int code, WPARAM wparam, LPARAM lparam, ULONG size, BOOLEAN *called)
{
    HOOK *h = id >= WH_MIN && id <= WH_MAX ? next_hook(id, chain(id)->Flink, t) : nullptr;
    if (called)
        *called = h != nullptr;
    return h ? call_hook(h, code, wparam, lparam, size) : 0;
}

/*
 * WH_CALLWNDPROC and WH_CALLWNDPROCRET: the hooks of the thread that runs the procedure see the message, each calling
 * the next through CallNextHookEx, which finds what it was given in the thread.
 */
static LRESULT invoke_wnd_hook(HOOK *h, W32THREAD *t, WND_HOOK_CALL *c)
{
    if (t->Destroying || h->Header.Destroyed || c->Window->Header.Destroyed)
        return 0;
    HOOK *prev = t->CurrentHook;
    WND_HOOK_CALL *prev_call = t->WndHookCall;
    t->CurrentHook = h;
    t->WndHookCall = c;
    UserReference(&h->Header);
    LRESULT r = ClientCallWndHook(c->Window, h->Proc, h->Ansi, h->Id == WH_CALLWNDPROCRET, c->Result, c->OtherThread, c->Msg,
                                  c->Wparam, c->Lparam, c->Kind, c->Size);
    UserDereference(&h->Header);
    t->CurrentHook = prev;
    t->WndHookCall = prev_call;
    return r;
}

void HookCallWndProc(int id, WND *w, BOOLEAN other_thread, LRESULT result, UINT msg, WPARAM wparam, LPARAM lparam,
                     ULONG kind, ULONG size)
{
    W32THREAD *t = W32GetThread();
    HOOK *h = t && w->Thread == t ? next_hook(id, chain(id)->Flink, t) : nullptr;
    if (!h)
        return;
    WND_HOOK_CALL c = {w, msg, wparam, lparam, kind, size, result, other_thread};
    UserReference(&w->Header);
    invoke_wnd_hook(h, t, &c);
    UserDereference(&w->Header);
}

/* WH_CBT runs in the thread acting on its own window, a nonzero answer prevents the action. */
BOOLEAN HookCbt(WND *w, int code, WPARAM wparam, LPARAM lparam, ULONG size)
{
    W32THREAD *t = W32GetThread();
    if (!t || (w && w->Thread != t) || !HookActive(WH_CBT, t))
        return FALSE;
    return HookCall(WH_CBT, t, code, wparam, lparam, size, nullptr) != 0;
}

/*
 * user32 calls some hooks itself and looks for them in two masks first, a bit 1 << (id + 1) for each kind: fsHooks of
 * the client information of a thread, for the hooks on that thread, and fsHooks of the desktop information for the
 * hooks on every thread. the first is written as the thread next leaves win32k, see DeskSync.
 */
static ULONG g_hook_generation = 1;

ULONG HookGeneration(void)
{
    return g_hook_generation;
}

ULONG HookMask(const W32THREAD *target)
{
    ULONG mask = 0;
    for (int id = WH_MIN; id <= WH_MAX; id++) {
        PLIST_ENTRY head = chain(id);
        for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink)
            if (CONTAINING_RECORD(e, HOOK, Links)->Target == target)
                mask |= 1u << (id + 1);
    }
    return mask;
}

static void hooks_changed(void)
{
    g_hook_generation++;
    DeskSetHookMask(HookMask(nullptr));
}

static void destroy_hook(HOOK *h)
{
    h->Header.Destroyed = TRUE;
    RemoveEntryList(&h->Links);
    InitializeListHead(&h->Links);
    hooks_changed();
    UserDereference(&h->Header);
}

static void win_event_remove_thread(W32THREAD *t);

void HookRemoveThread(W32THREAD *t)
{
    ShellForgetThread(t);
    win_event_remove_thread(t);
    for (int id = WH_MIN; id <= WH_MAX; id++) {
        PLIST_ENTRY head = chain(id);
        for (PLIST_ENTRY e = head->Flink; e != head;) {
            HOOK *h = CONTAINING_RECORD(e, HOOK, Links);
            e = e->Flink;
            if (h->Owner == t || h->Target == t)
                destroy_hook(h);
        }
    }
}

/* ------------------------------------------------------------------ services */

HHOOK NTAPI NtUserSetWindowsHookEx(HINSTANCE module, PUNICODE_STRING module_name, DWORD thread, int id,
                                   HOOKPROC proc, BOOL ansi)
{
    (void)module_name;
    if (id < WH_MIN || id > WH_MAX || id == WH_HARDWARE) {
        W32SetLastError(ERROR_INVALID_HOOK_FILTER);
        return nullptr;
    }
    if (!proc) {
        W32SetLastError(ERROR_INVALID_FILTER_PROC);
        return nullptr;
    }
    if (id == WH_JOURNALRECORD || id == WH_JOURNALPLAYBACK) {
        W32SetLastError(ERROR_ACCESS_DENIED);
        return nullptr;
    }
    HHOOK result = nullptr;
    UserEnter();
    W32THREAD *self = W32GetThread();
    W32THREAD *target = nullptr;
    if (!self)
        goto out;
    if (thread) {
        target = W32LookupThread((HANDLE)(ULONG_PTR)thread);
        if (!target) {
            W32SetLastError(ERROR_INVALID_PARAMETER);
            goto out;
        }
        if (low_level(id)) {
            W32SetLastError(ERROR_GLOBAL_ONLY_HOOK);
            goto out;
        }
    } else if (!low_level(id) && !module) {
        W32SetLastError(ERROR_HOOK_NEEDS_HMOD);
        goto out;
    }
    HOOK *h = W32Alloc(sizeof(HOOK));
    if (!h || !UserCreateHandle(&h->Header, USER_TYPE_HOOK)) {
        W32Free(h);
        W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto out;
    }
    h->Id = id;
    h->Proc = proc;
    h->Ansi = ansi != FALSE;
    h->Owner = self;
    h->Target = target;
    h->Process = self->Process;
    /* the newest hook is called first. */
    InsertHeadList(chain(id), &h->Links);
    hooks_changed();
    result = (HHOOK)h->Header.Handle;
out:
    UserLeave();
    return result;
}

BOOL NTAPI NtUserUnhookWindowsHookEx(HHOOK hook)
{
    UserEnter();
    HOOK *h = HookLookup(hook);
    if (h)
        destroy_hook(h);
    else
        W32SetLastError(ERROR_INVALID_HOOK_HANDLE);
    UserLeave();
    return h != nullptr;
}

/* low level hook structures cross threads and processes by copy, other lparams are pointers in this process. */
static ULONG hook_data_size(int id)
{
    switch (id) {
    case WH_KEYBOARD_LL: return sizeof(KBDLLHOOKSTRUCT);
    case WH_MOUSE_LL: return sizeof(MSLLHOOKSTRUCT);
    }
    return 0;
}

LRESULT NTAPI NtUserCallNextHookEx(int code, WPARAM wparam, LPARAM lparam, BOOL ansi)
{
    (void)ansi;
    LRESULT r = 0;
    UserEnter();
    W32THREAD *t = W32GetThread();
    HOOK *cur = t ? t->CurrentHook : nullptr;
    HOOK *next = cur && !cur->Header.Destroyed ? next_hook(cur->Id, cur->Links.Flink, t) : nullptr;
    if (next && (cur->Id == WH_CALLWNDPROC || cur->Id == WH_CALLWNDPROCRET)) {
        if (t->WndHookCall)
            r = invoke_wnd_hook(next, t, t->WndHookCall);
    } else if (next) {
        ULONG size = hook_data_size(cur->Id);
        UCHAR data[32];
        if (size && !NT_SUCCESS(MimeCopyFromUser(data, (PVOID)lparam, size))) {
            W32SetLastError(ERROR_NOACCESS);
        } else {
            r = call_hook(next, code, wparam, size ? (LPARAM)data : lparam, size);
            if (size)
                MimeCopyToUser((PVOID)lparam, data, size);
        }
    }
    UserLeave();
    return r;
}

/* ------------------------------------------------------------------ win events */

#define WINEVENT_SKIPOWNTHREAD 0x0001u
#define WINEVENT_SKIPOWNPROCESS 0x0002u
#define WINEVENT_INCONTEXT 0x0004u
#define WINEVENT_ALL_FLAGS 0x000Fu
#define WINEVENT_PENDING_MAX 256
#define FI_CLIENTCALLWINEVENTPROC 88

typedef struct EVENTHOOK {
    USER_OBJECT Header;
    LIST_ENTRY Links;
    W32THREAD *Owner;
    W32PROCESS *Process;
    DWORD EventMin;
    DWORD EventMax;
    DWORD TargetPid;
    DWORD TargetTid;
    DWORD Flags;
    PVOID Proc;
} EVENTHOOK;

typedef struct PENDING_WINEVENT {
    W32THREAD *Thread;
    HANDLE Hook;
    DWORD Event;
    HWND Hwnd;
    LONG Object;
    LONG Child;
    DWORD ThreadId;
    DWORD Time;
} PENDING_WINEVENT;

static LIST_ENTRY g_event_hooks = {&g_event_hooks, &g_event_hooks};
static PENDING_WINEVENT g_event_pending[WINEVENT_PENDING_MAX];
static ULONG g_event_pending_count;

/* matches CategoryMaskFromEventRange of win32kfull, read by user32!IsWinEventHookInstalled at gpsi+0x764. */
static ULONG win_event_range_mask(DWORD lo, DWORD hi)
{
    static const struct {
        DWORD First, Last;
        ULONG Bit;
    } cats[] = {
        {0x0004u, 0x0007u, 0x0001u},
        {0x4001u, 0x4007u, 0x0002u},
        {0x8005u, 0x8005u, 0x0004u},
        {0x800Au, 0x800Au, 0x0020u},
        {0x800Bu, 0x800Bu, 0x0040u},
        {0x800Cu, 0x800Cu, 0x0008u},
        {0x800Eu, 0x800Eu, 0x0010u},
        {0x7FFFFF10u, 0x7FFFFF12u, 0x0100u},
        {0x7FFFFF20u, 0x7FFFFF20u, 0x0100u},
        {0x7FFFFF30u, 0x7FFFFF30u, 0x0100u},
        {0x80000000u, 0x80000003u, 0x0100u},
        {0x80000004u, 0x80000005u, 0x0200u},
        {0x80000006u, 0x80000007u, 0x0100u},
    };
    ULONG mask = 0;
    BOOLEAN covered = FALSE;
    for (ULONG i = 0; i < RTL_NUMBER_OF(cats); i++) {
        if (hi >= cats[i].First && lo <= cats[i].Last)
            mask |= cats[i].Bit;
        if (lo >= cats[i].First && hi <= cats[i].Last)
            covered = TRUE;
    }
    if (!covered)
        mask |= 0x8000u;
    return mask;
}

static void win_event_update_shared(void)
{
    ULONG mask = 0;
    for (PLIST_ENTRY e = g_event_hooks.Flink; e != &g_event_hooks; e = e->Flink) {
        EVENTHOOK *h = CONTAINING_RECORD(e, EVENTHOOK, Links);
        if (!h->Header.Destroyed)
            mask |= win_event_range_mask(h->EventMin, h->EventMax);
    }
    UserSharedEventHooks(mask);
}

static void destroy_event_hook(EVENTHOOK *h)
{
    h->Header.Destroyed = TRUE;
    RemoveEntryList(&h->Links);
    InitializeListHead(&h->Links);
    win_event_update_shared();
    UserDereference(&h->Header);
}

static void win_event_remove_thread(W32THREAD *t)
{
    ULONG kept = 0;
    for (ULONG i = 0; i < g_event_pending_count; i++)
        if (g_event_pending[i].Thread != t)
            g_event_pending[kept++] = g_event_pending[i];
    g_event_pending_count = kept;
    for (PLIST_ENTRY e = g_event_hooks.Flink; e != &g_event_hooks;) {
        EVENTHOOK *h = CONTAINING_RECORD(e, EVENTHOOK, Links);
        e = e->Flink;
        if (h->Owner == t)
            destroy_event_hook(h);
    }
}

void WinEventNotify(DWORD event, HWND hwnd, LONG object, LONG child, DWORD tid)
{
    if (IsListEmpty(&g_event_hooks))
        return;
    WND *target_wnd = hwnd ? WndLookup(hwnd) : nullptr;
    W32THREAD *src_thread = tid ? W32LookupThread((HANDLE)(ULONG_PTR)tid) : (target_wnd ? target_wnd->Thread : nullptr);
    W32PROCESS *src_proc = src_thread ? src_thread->Process : nullptr;
    DWORD src_pid = src_proc ? (DWORD)(ULONG_PTR)src_proc->Pid : 0;
    DWORD src_tid = tid ? tid : (src_thread ? (DWORD)(ULONG_PTR)src_thread->Tid : 0);
    DWORD time = W32TickCount();
    for (PLIST_ENTRY e = g_event_hooks.Flink; e != &g_event_hooks; e = e->Flink) {
        EVENTHOOK *h = CONTAINING_RECORD(e, EVENTHOOK, Links);
        if (h->Header.Destroyed || !h->Owner || h->Owner->Destroying)
            continue;
        if (event < h->EventMin || event > h->EventMax)
            continue;
        if (h->TargetPid && h->TargetPid != src_pid)
            continue;
        if (h->TargetTid && h->TargetTid != src_tid)
            continue;
        if ((h->Flags & WINEVENT_SKIPOWNTHREAD) && src_thread && h->Owner == src_thread)
            continue;
        if ((h->Flags & WINEVENT_SKIPOWNPROCESS) && src_proc && h->Process == src_proc)
            continue;
        if (g_event_pending_count == WINEVENT_PENDING_MAX)
            break;
        g_event_pending[g_event_pending_count++] = (PENDING_WINEVENT){
            h->Owner, h->Header.Handle, event, hwnd, object, child, src_tid, time,
        };
        QueueWake(h->Owner, QS_SENDMESSAGE);
    }
}

void WinEventRunPending(W32THREAD *t)
{
    if (!t || t->Destroying || !g_event_pending_count)
        return;
    for (;;) {
        ULONG i = 0;
        while (i < g_event_pending_count && g_event_pending[i].Thread != t)
            i++;
        if (i == g_event_pending_count)
            return;
        PENDING_WINEVENT p = g_event_pending[i];
        memmove(g_event_pending + i, g_event_pending + i + 1,
                (g_event_pending_count - i - 1) * sizeof(PENDING_WINEVENT));
        g_event_pending_count--;
        EVENTHOOK *h = (EVENTHOOK *)UserLookup(p.Hook, USER_TYPE_EVENTHOOK);
        if (!h || h->Header.Destroyed || h->Owner != t || !h->Proc)
            continue;
        struct {
            ULONG64 Proc;
            ULONG64 Hook;
            ULONG Event;
            ULONG Pad;
            ULONG64 Hwnd;
            LONG Object;
            LONG Child;
            ULONG ThreadId;
            ULONG Time;
        } m = {
            (ULONG64)(ULONG_PTR)h->Proc,
            (ULONG64)(ULONG_PTR)h->Header.Handle,
            p.Event,
            0,
            (ULONG64)(ULONG_PTR)p.Hwnd,
            p.Object,
            p.Child,
            p.ThreadId,
            p.Time,
        };
        MIME_STATIC_ASSERT(sizeof(m) == 48, "win event callback");
        t->CallbackDepth++;
        UserReference(&h->Header);
        ULONG depth = UserLeaveAll();
        PVOID out = nullptr;
        ULONG out_len = 0;
        KeUserModeCallback(FI_CLIENTCALLWINEVENTPROC, &m, sizeof(m), &out, &out_len);
        UserReenter(depth);
        t->CallbackDepth--;
        UserDereference(&h->Header);
    }
}

HANDLE NTAPI NtUserSetWinEventHook(DWORD event_min, DWORD event_max, HMODULE module, PUNICODE_STRING module_name,
                                   PVOID proc, DWORD pid, DWORD tid, DWORD flags)
{
    (void)module_name;
    if (flags & ~WINEVENT_ALL_FLAGS) {
        W32SetLastError(1004);
        return nullptr;
    }
    if (!proc) {
        W32SetLastError(ERROR_INVALID_FILTER_PROC);
        return nullptr;
    }
    if (event_min > event_max) {
        W32SetLastError(ERROR_INVALID_HOOK_FILTER);
        return nullptr;
    }
    if ((flags & WINEVENT_INCONTEXT) && !module) {
        W32SetLastError(ERROR_HOOK_NEEDS_HMOD);
        return nullptr;
    }
    HANDLE result = nullptr;
    UserEnter();
    W32THREAD *self = W32GetThread();
    if (!self || self->Destroying)
        goto out;
    if (tid && !W32LookupThread((HANDLE)(ULONG_PTR)tid)) {
        W32SetLastError(ERROR_INVALID_THREAD_ID);
        goto out;
    }
    EVENTHOOK *h = W32Alloc(sizeof(EVENTHOOK));
    if (!h || !UserCreateHandle(&h->Header, USER_TYPE_EVENTHOOK)) {
        W32Free(h);
        W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto out;
    }
    h->Owner = self;
    h->Process = self->Process;
    h->EventMin = event_min;
    h->EventMax = event_max;
    h->TargetPid = pid;
    h->TargetTid = tid;
    h->Flags = flags;
    h->Proc = proc;
    InsertHeadList(&g_event_hooks, &h->Links);
    win_event_update_shared();
    result = h->Header.Handle;
out:
    UserLeave();
    return result;
}

BOOL NTAPI NtUserUnhookWinEvent(HANDLE hook)
{
    BOOL ok = FALSE;
    UserEnter();
    W32THREAD *self = W32GetThread();
    EVENTHOOK *h = (EVENTHOOK *)UserLookup(hook, USER_TYPE_EVENTHOOK);
    if (h && h->Owner == self) {
        destroy_event_hook(h);
        ok = TRUE;
    } else {
        W32SetLastError(ERROR_INVALID_HANDLE);
    }
    UserLeave();
    return ok;
}

void NTAPI NtUserNotifyWinEvent(DWORD event, HWND hwnd, LONG object, LONG child)
{
    UserEnter();
    W32THREAD *self = W32GetThread();
    WinEventNotify(event, hwnd, object, child, self ? (DWORD)(ULONG_PTR)self->Tid : 0);
    UserLeave();
}

HHOOK NTAPI NtUserSetWindowsHookAW(int id, HOOKPROC proc, BOOL ansi)
{
  DWORD tid = (DWORD)(ULONG_PTR)PsGetCurrentThreadId();
  return NtUserSetWindowsHookEx(nullptr, nullptr, tid, id, proc, ansi);
}

BOOL NTAPI NtUserUnhookWindowsHook(int id, HOOKPROC proc)
{
  if (id < WH_MIN || id > WH_MAX || !proc) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  BOOL ok = FALSE;
  UserEnter();
  W32THREAD *self = W32GetThread();
  PLIST_ENTRY head = chain(id);

  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    HOOK *h = CONTAINING_RECORD(e, HOOK, Links);
    if (!h->Header.Destroyed && h->Proc == proc &&
        (!self || h->Process == self->Process)) {
      destroy_hook(h);
      ok = TRUE;
      break;
    }
  }

  UserLeave();
  if (!ok) {
    W32SetLastError(ERROR_INVALID_HOOK_HANDLE);
  }
  return ok;
}

static BOOLEAN g_user_api_hook_active;
static LONG g_msg_pump_hook_count;

BOOL NTAPI NtUserRegisterUserApiHook(PUNICODE_STRING dll1, PUNICODE_STRING fn1,
                                     PUNICODE_STRING dll2, PUNICODE_STRING fn2)
{
  (void)dll2;
  (void)fn2;

  if (!dll1 || !fn1) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  UserEnter();
  if (g_user_api_hook_active) {
    UserLeave();
    W32SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
  }

  g_user_api_hook_active = TRUE;
  UserLeave();
  return TRUE;
}

BOOL NTAPI NtUserUnregisterUserApiHook(void)
{
  UserEnter();
  BOOL ok = g_user_api_hook_active;
  g_user_api_hook_active = FALSE;
  UserLeave();
  return ok;
}

BOOL NTAPI NtUserDoInitMessagePumpHook(void)
{
  UserEnter();
  g_msg_pump_hook_count++;
  UserLeave();
  return TRUE;
}

BOOL NTAPI NtUserDoUninitMessagePumpHook(void)
{
  UserEnter();
  BOOL ok = g_msg_pump_hook_count > 0;
  if (ok) {
    g_msg_pump_hook_count--;
  }
  UserLeave();
  return ok;
}
