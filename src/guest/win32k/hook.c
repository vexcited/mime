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

void HookRemoveThread(W32THREAD *t)
{
    ShellForgetThread(t);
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
