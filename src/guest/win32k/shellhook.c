#include "win32k.h"

/*
 * RegisterShellHookWindow, measured on windows 11: a registered window is posted the message of the name SHELLHOOK
 * with what happened in wparam and the window in lparam. a window of the task bar kind is a top level one that is no
 * tool window and has no owner, or asks with WS_EX_APPWINDOW. it is told of when it shows and hides, when its title
 * changes and when it or a window it owns takes the foreground. a window with no owner is first told of with 16 as
 * it is made, shown or not.
 */
#define SHELL_CREATED 1
#define SHELL_DESTROYED 2
#define SHELL_ACTIVATED 4
#define SHELL_REDRAW 6
#define SHELL_MONITOR 16
#define SHELL_HOOKS 32

static HWND g_hooks[SHELL_HOOKS];
static ULONG g_hook_count;

/*
 * the WH_SHELL hooks of the thread that caused a notice hear of it as the shell hook windows do, with the window in
 * wparam. win32kfull calls them as the change ends, here the thread calls them as it next looks for a message.
 */
#define PENDING_MAX 64

typedef struct PENDING {
    W32THREAD *Thread;
    int Code;
    HWND Hwnd;
    LPARAM Lparam;
} PENDING;

static PENDING g_pending[PENDING_MAX];
static ULONG g_pending_count;

static void hook(int code, WND *about, LPARAM lparam)
{
    W32THREAD *t = W32GetThread();
    if (!t || g_pending_count == PENDING_MAX || !HookActive(WH_SHELL, t))
        return;
    g_pending[g_pending_count++] = (PENDING){t, code, about ? WndHandle(about) : nullptr, lparam};
}

static void flash_run(W32THREAD *t);

void ShellRunPending(W32THREAD *t)
{
    flash_run(t);
    for (;;) {
        ULONG i = 0;
        while (i < g_pending_count && g_pending[i].Thread != t)
            i++;
        if (i == g_pending_count)
            return;
        PENDING p = g_pending[i];
        memmove(g_pending + i, g_pending + i + 1, (g_pending_count - i - 1) * sizeof(PENDING));
        g_pending_count--;
        HookCall(WH_SHELL, t, p.Code, (WPARAM)p.Hwnd, p.Lparam, 0, nullptr);
    }
}

void ShellForgetThread(W32THREAD *t)
{
    ULONG kept = 0;
    for (ULONG i = 0; i < g_pending_count; i++)
        if (g_pending[i].Thread != t)
            g_pending[kept++] = g_pending[i];
    g_pending_count = kept;
}

static void post(ULONG code, WND *about)
{
    static const WCHAR name[] = L"SHELLHOOK";
    if (!g_hook_count)
        return;
    UINT msg = AtomAdd(name);
    ULONG kept = 0;
    for (ULONG i = 0; i < g_hook_count; i++) {
        WND *to = WndLookup(g_hooks[i]);
        if (!to || !to->Thread)
            continue;
        g_hooks[kept++] = g_hooks[i];
        if (msg)
            QueuePost(to->Thread, g_hooks[i], msg, code, (LPARAM)(ULONG_PTR)WndHandle(about));
    }
    g_hook_count = kept;
}

static BOOLEAN top_level(WND *w)
{
    return WndIsTopLevel(w) && !(w->ExStyle & 0x80000000u);
}

static BOOLEAN task_kind(WND *w)
{
    return top_level(w) && !(w->ExStyle & WS_EX_TOOLWINDOW) && (!w->Owner || (w->ExStyle & WS_EX_APPWINDOW));
}

/* the window the task bar shows for one: itself, or the first of its owners that is of the kind. */
static WND *task_window(WND *w)
{
    for (ULONG depth = 0; w && depth < 32; w = w->Owner, depth++)
        if (task_kind(w))
            return WndIsVisible(w) ? w : nullptr;
    return nullptr;
}

static void notify(ULONG code, WND *about)
{
    hook((int)code, about, 0);
    post(code, about);
}

void ShellWindowMade(WND *w)
{
    if (top_level(w) && !w->Owner && !(w->ExStyle & WS_EX_TOOLWINDOW))
        notify(SHELL_MONITOR, w);
}

void ShellWindowShown(WND *w, BOOLEAN shown)
{
    if (!task_kind(w))
        return;
    notify(shown ? SHELL_CREATED : SHELL_DESTROYED, w);
    if (shown && InputForeground && task_window(InputForeground) == w)
        notify(SHELL_ACTIVATED, w);
}

void ShellWindowRenamed(WND *w)
{
    if (task_kind(w) && WndIsVisible(w))
        notify(SHELL_REDRAW, w);
}

/* measured on windows 11: a top level window of no task, a tool window, is told to the hooks with no window. */
void ShellForeground(WND *w)
{
    WND *task = w ? task_window(w) : nullptr;
    if (task)
        notify(SHELL_ACTIVATED, task);
    else if (w && top_level(w))
        hook(SHELL_ACTIVATED, nullptr, 0);
}

BOOL NTAPI NtUserRegisterShellHookWindow(HWND hwnd)
{
    UserEnter();
    WND *w = WndLookup(hwnd);
    BOOL ok = FALSE;
    if (!w) {
        W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    } else {
        ok = g_hook_count < SHELL_HOOKS;
        for (ULONG i = 0; i < g_hook_count; i++)
            if (g_hooks[i] == WndHandle(w))
                ok = FALSE;
        if (ok)
            g_hooks[g_hook_count++] = WndHandle(w);
    }
    UserLeave();
    return ok;
}

BOOL NTAPI NtUserDeregisterShellHookWindow(HWND hwnd)
{
    UserEnter();
    ULONG kept = 0;
    for (ULONG i = 0; i < g_hook_count; i++)
        if (g_hooks[i] != hwnd)
            g_hooks[kept++] = g_hooks[i];
    g_hook_count = kept;
    UserLeave();
    return TRUE;
}

/*
 * FlashWindowEx, measured on windows 11. the caption and the task bar button change at once, then every timeout or
 * caret blink while count lasts, twice for each, or forever with FLASHW_TIMER. step k draws the caption active when
 * k is odd, and the button lit as the caption when both flash, lit when k is even when only the button does. at the
 * end the caption is drawn as the window really is and the button stays lit while the window is not foreground. the
 * answer is 0x8000 when the frame was active or the caption flashes on a window that has one. a lit button is told
 * as 0x8006 to the shell hook windows and as 6 with TRUE to the hooks.
 */
#define FLASH_TIMER 0xFFF8

UINT NTAPI NtUserGetCaretBlinkTime(void);
#define FLASH_MAX 16

typedef struct FLASH {
    HWND Hwnd;
    DWORD Flags;
    ULONG Steps; /* twice the count, the step of the end. */
    ULONG Step;
    BOOLEAN Due;
    BOOL Answer;
} FLASH;

static FLASH g_flash[FLASH_MAX];

static FLASH *flash_of(HWND hwnd)
{
    for (ULONG i = 0; i < FLASH_MAX; i++)
        if (g_flash[i].Hwnd && g_flash[i].Hwnd == hwnd)
            return &g_flash[i];
    return nullptr;
}

static void lit(WND *w, BOOLEAN on)
{
    if (!task_kind(w) || !WndIsVisible(w))
        return;
    hook(SHELL_REDRAW, w, on);
    post(on ? SHELL_REDRAW | 0x8000 : SHELL_REDRAW, w);
}

static BOOLEAN really_active(WND *w)
{
    return W32GetThread() && WndHandle(w) == W32GetThread()->Active && InputForeground == w;
}

/* FALSE when the window went away during the message. */
static BOOLEAN draw_caption(WND *w, BOOLEAN active)
{
    UserReference(&w->Header);
    MsgSend(w, WM_NCACTIVATE, active, 0);
    BOOLEAN gone = w->Header.Destroyed;
    UserDereference(&w->Header);
    return !gone;
}

static BOOLEAN flash_step(WND *w, DWORD flags, ULONG k)
{
    BOOLEAN odd = (k & 1) != 0;
    if ((flags & FLASHW_CAPTION) && !draw_caption(w, odd))
        return FALSE;
    if (flags & FLASHW_TRAY)
        lit(w, (flags & FLASHW_CAPTION) ? odd : !odd);
    return TRUE;
}

static void flash_end(WND *w)
{
    if (draw_caption(w, really_active(w)))
        lit(w, InputForeground != w);
}

/* the flash timer of a window of the thread went off: it is consumed here, and the step runs as the thread reads. */
BOOLEAN ShellFlashTimer(W32THREAD *t, HWND hwnd, UINT_PTR id)
{
    FLASH *f = id == FLASH_TIMER ? flash_of(hwnd) : nullptr;
    if (!f)
        return FALSE;
    f->Due = TRUE;
    QueueWake(t, 0);
    return TRUE;
}

static void flash_run(W32THREAD *t)
{
    for (ULONG i = 0; i < FLASH_MAX; i++) {
        FLASH *f = &g_flash[i];
        WND *w = f->Hwnd && f->Due ? WndLookup(f->Hwnd) : nullptr;
        if (f->Hwnd && f->Due && !w)
            f->Hwnd = nullptr;
        if (!w || w->Thread != t)
            continue;
        f->Due = FALSE;
        DWORD flags = f->Flags;
        ULONG k = ++f->Step;
        BOOLEAN forever = (flags & FLASHW_TIMER) != 0 && !((flags & FLASHW_TIMERNOFG) == FLASHW_TIMERNOFG && InputForeground == w);
        if (forever || k < f->Steps) {
            flash_step(w, flags, k);
            continue;
        }
        f->Hwnd = nullptr;
        TimerKill(t, WndHandle(w), FLASH_TIMER, TRUE);
        flash_end(w);
    }
}

BOOL NTAPI NtUserFlashWindowEx(const FLASHWINFO *user_info)
{
    FLASHWINFO info;
    if (!user_info || !NT_SUCCESS(MimeCopyFromUser(&info, (PVOID)user_info, sizeof(info))) || info.cbSize != sizeof(info) ||
        (info.dwFlags & ~0xFu)) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    UserEnter();
    WND *w = WndLookup(info.hwnd);
    BOOL answer = FALSE;
    if (!w) {
        W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        UserLeave();
        return FALSE;
    }
    FLASH *f = flash_of(WndHandle(w));
    if (f) {
        answer = f->Answer;
        f->Hwnd = nullptr;
        if (w->Thread)
            TimerKill(w->Thread, WndHandle(w), FLASH_TIMER, TRUE);
    } else {
        BOOLEAN caption = (info.dwFlags & FLASHW_CAPTION) && (w->Style & WS_CAPTION) == WS_CAPTION;
        answer = (w->Flags & WNDF_ACTIVE_FRAME) || caption ? 0x8000 : 0;
    }
    BOOLEAN stop = !(info.dwFlags & (FLASHW_CAPTION | FLASHW_TRAY));
    BOOLEAN alive = TRUE;
    if (stop && !info.uCount && ((w->Flags & WNDF_ACTIVE_FRAME) != 0) != really_active(w))
        alive = draw_caption(w, really_active(w));
    else if (!stop)
        alive = flash_step(w, info.dwFlags, 0);
    w = alive ? WndLookup(info.hwnd) : nullptr;
    if (w && w->Thread && (info.uCount || (info.dwFlags & FLASHW_TIMER))) {
        for (ULONG i = 0; i < FLASH_MAX; i++) {
            if (g_flash[i].Hwnd)
                continue;
            UINT every = info.dwTimeout ? info.dwTimeout : NtUserGetCaretBlinkTime();
            if (TimerSet(w->Thread, WndHandle(w), FLASH_TIMER, every, nullptr, TRUE))
                g_flash[i] = (FLASH){WndHandle(w), info.dwFlags, info.uCount * 2, 0, FALSE, answer};
            break;
        }
    }
    UserLeave();
    return answer;
}
