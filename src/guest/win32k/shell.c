/*
 * host integration for toasts, dialogs, window identity and launcher entries. combase, explorerframe and
 * OptionalFeatures.exe submit NtUserMimeShell
 * commands. the kernel assigns toast ids, forwards MIME_HC_SHELL commands, and queues MIME_INPUT_SHELL replies for
 * the creating process, whose notification thread waits here.
 */
#include "win32k.h"

#define OWNER_MAX 1024
#define EVENT_MAX 256

typedef struct SHELL_OWNER {
    ULONG Id;
    ULONG Pid;
} SHELL_OWNER;

typedef struct SHELL_QUEUED {
    BOOLEAN Used;
    ULONG Pid;
    MIME_SHELL_EVENT Event;
} SHELL_QUEUED;

typedef union SHELL_COMMAND {
    ULONG Op;
    MimeShellToast Toast;
    MimeShellWindow Window;
    MimeShellJumpList Jump;
    MimeShellDialog Dialog;
    MimeShellFolder Folder;
    MimeShellUrl Url;
    MimeShellProtocols Protocols;
} SHELL_COMMAND;

static KSPIN_LOCK g_lock;
static KEVENT g_event;
static BOOLEAN g_ready;
static SHELL_OWNER g_owners[OWNER_MAX];
static ULONG g_owner_next;
static SHELL_QUEUED g_queue[EVENT_MAX];
static ULONG g_next_id;
static SHELL_COMMAND *g_command;

void ShellInitialize(void)
{
    KeInitializeSpinLock(&g_lock);
    KeInitializeEvent(&g_event, NotificationEvent, FALSE);
    g_ready = TRUE;
}

static NTSTATUS from_host(ULONG64 status)
{
    switch (status) {
    case MIME_HC_STATUS_OK:
        return STATUS_SUCCESS;
    case MIME_HC_STATUS_INVALID:
        return STATUS_INVALID_PARAMETER;
    case MIME_HC_STATUS_NOT_FOUND:
        return STATUS_NOT_FOUND;
    case MIME_HC_STATUS_NO_MEMORY:
        return STATUS_INSUFFICIENT_RESOURCES;
    case MIME_HC_STATUS_UNSUPPORTED:
        return STATUS_NOT_SUPPORTED;
    default:
        return STATUS_IO_DEVICE_ERROR;
    }
}

static ULONG current_pid(void)
{
    W32PROCESS *p = W32GetProcess();
    return p ? (ULONG)(ULONG_PTR)p->Pid : 0;
}

static void owner_set(ULONG id, ULONG pid)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    /* the ring evicts the oldest toast when full. */
    g_owners[g_owner_next % OWNER_MAX].Id = id;
    g_owners[g_owner_next % OWNER_MAX].Pid = pid;
    g_owner_next++;
    KeReleaseSpinLock(&g_lock, irql);
}

static ULONG owner_of(ULONG id)
{
    ULONG pid = 0;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    for (ULONG i = 0; i < OWNER_MAX; i++)
        if (g_owners[i].Id == id) {
            pid = g_owners[i].Pid;
            break;
        }
    KeReleaseSpinLock(&g_lock, irql);
    return pid;
}

static void owner_forget(ULONG id)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    for (ULONG i = 0; i < OWNER_MAX; i++)
        if (g_owners[i].Id == id)
            g_owners[i].Id = 0;
    KeReleaseSpinLock(&g_lock, irql);
}

/* route toast events to the process that showed it. */
void ShellHostEvent(const MimeInputEvent *ev)
{
    if (!g_ready)
        return;
    ULONG pid = owner_of(ev->pad);
    if (!pid)
        return;
    MIME_SHELL_EVENT e = {};
    e.Kind = ev->flags;
    e.Id = ev->pad;
    e.Arg = ev->x;
    e.ReplyLength = (ULONG)ev->y;
    if (e.Kind == MIME_SHELL_EVENT_TOAST_REPLIED && e.ReplyLength) {
        /* the text waits on the host. */
        PHYSICAL_ADDRESS highest;
        highest.QuadPart = -1;
        MimeShellToast *c = MmAllocateContiguousMemory(sizeof(*c), highest);
        if (c) {
            memset(c, 0, sizeof(*c));
            c->op = MIME_SHELL_TOAST_REPLY;
            c->id = e.Id;
            ULONG64 got = 0;
            if (HalMimeHypercall(MIME_HC_SHELL, (ULONG64)MmGetPhysicalAddress(c).QuadPart, sizeof(*c), 0, 0, 0, 0,
                                 &got) == MIME_HC_STATUS_OK) {
                ULONG n = (ULONG)got < RTL_NUMBER_OF(e.Reply) - 1 ? (ULONG)got : RTL_NUMBER_OF(e.Reply) - 1;
                memcpy(e.Reply, c->body, n * sizeof(USHORT));
                e.ReplyLength = n;
            } else {
                e.ReplyLength = 0;
            }
            MmFreeContiguousMemory(c);
        } else {
            e.ReplyLength = 0;
        }
    }
    BOOLEAN done = e.Kind == MIME_SHELL_EVENT_TOAST_DISMISSED || e.Kind == MIME_SHELL_EVENT_TOAST_FAILED ||
                   e.Kind == MIME_SHELL_EVENT_DIALOG_ANSWERED;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    SHELL_QUEUED *slot = nullptr;
    for (ULONG i = 0; i < EVENT_MAX && !slot; i++)
        if (!g_queue[i].Used)
            slot = &g_queue[i];
    if (slot) {
        slot->Used = TRUE;
        slot->Pid = pid;
        slot->Event = e;
    }
    KeReleaseSpinLock(&g_lock, irql);
    if (done)
        owner_forget(ev->pad);
    KeSetEvent(&g_event, IO_NO_INCREMENT, FALSE);
}

/* discard toast events when their process exits. */
void ShellFreeProcess(W32PROCESS *p)
{
    if (!g_ready)
        return;
    ULONG pid = (ULONG)(ULONG_PTR)p->Pid;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    for (ULONG i = 0; i < OWNER_MAX; i++)
        if (g_owners[i].Pid == pid)
            g_owners[i].Id = 0;
    for (ULONG i = 0; i < EVENT_MAX; i++)
        if (g_queue[i].Used && g_queue[i].Pid == pid)
            g_queue[i].Used = FALSE;
    KeReleaseSpinLock(&g_lock, irql);
}

static LONG wait_event(ULONG timeout_ms, PUCHAR out)
{
    ULONG pid = current_pid();
    ULONGLONG deadline = KeQueryInterruptTime() + (ULONGLONG)timeout_ms * 10000;
    for (;;) {
        MIME_SHELL_EVENT e;
        BOOLEAN found = FALSE;
        KIRQL irql;
        KeClearEvent(&g_event);
        KeAcquireSpinLock(&g_lock, &irql);
        for (ULONG i = 0; i < EVENT_MAX && !found; i++)
            if (g_queue[i].Used && g_queue[i].Pid == pid) {
                e = g_queue[i].Event;
                g_queue[i].Used = FALSE;
                found = TRUE;
            }
        KeReleaseSpinLock(&g_lock, irql);
        if (found)
            return NT_SUCCESS(MimeCopyToUser(out, &e, sizeof(e))) ? 1 : (LONG)STATUS_ACCESS_VIOLATION;
        LARGE_INTEGER t;
        if (timeout_ms == 0xFFFFFFFF) {
            t.QuadPart = -100000000; /* ten seconds, looking again for a thread that was alerted. */
        } else {
            ULONGLONG now = KeQueryInterruptTime();
            if (now >= deadline)
                return 0;
            t.QuadPart = -(LONGLONG)(deadline - now);
        }
        NTSTATUS s = KeWaitForSingleObject(&g_event, UserRequest, UserMode, TRUE, &t);
        /* the wait must return APCs, alerts and thread termination to the caller. */
        if (s != STATUS_SUCCESS && s != STATUS_TIMEOUT)
            return (LONG)s;
    }
}

static void zero_end(USHORT *text, ULONG chars)
{
    text[chars - 1] = 0;
}

/* validate the command, add kernel-owned data and forward it to the host. */
static LONG run_command(PUCHAR request, ULONG size)
{
    ULONG op;
    if (size < sizeof(op) || !NT_SUCCESS(MimeCopyFromUser(&op, request, sizeof(op))))
        return STATUS_INVALID_PARAMETER;
    ULONG want;
    switch (op) {
    case MIME_SHELL_TOAST_SHOW:
    case MIME_SHELL_TOAST_HIDE:
    case MIME_SHELL_TOAST_REMOVE:
    case MIME_SHELL_TOAST_PROBE:
        want = sizeof(MimeShellToast);
        break;
    case MIME_SHELL_WINDOW:
    case MIME_SHELL_LAUNCHER:
    case MIME_SHELL_FLASH:
        want = sizeof(MimeShellWindow);
        break;
    case MIME_SHELL_JUMPLIST:
        want = sizeof(MimeShellJumpList);
        break;
    case MIME_SHELL_DIALOG:
        want = sizeof(MimeShellDialog);
        break;
    case MIME_SHELL_FOLDER:
        want = sizeof(MimeShellFolder);
        break;
    case MIME_SHELL_URL:
        want = sizeof(MimeShellUrl);
        break;
    case MIME_SHELL_PROTOCOLS:
        want = sizeof(MimeShellProtocols);
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }
    if (size != want)
        return STATUS_INVALID_PARAMETER;
    if (!g_command) {
        PHYSICAL_ADDRESS highest;
        highest.QuadPart = -1;
        g_command = MmAllocateContiguousMemory(sizeof(*g_command), highest);
        if (!g_command)
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    LONG result = STATUS_SUCCESS;
    UserEnter();
    memset(g_command, 0, sizeof(*g_command));
    if (!NT_SUCCESS(MimeCopyFromUser(g_command, request, size))) {
        UserLeave();
        return STATUS_ACCESS_VIOLATION;
    }
    ULONG pid = current_pid();
    ULONG id = 0;
    if (want == sizeof(MimeShellToast)) {
        MimeShellToast *t = &g_command->Toast;
        zero_end(t->aumid, RTL_NUMBER_OF(t->aumid));
        zero_end(t->app, RTL_NUMBER_OF(t->app));
        zero_end(t->tag, RTL_NUMBER_OF(t->tag));
        zero_end(t->group, RTL_NUMBER_OF(t->group));
        zero_end(t->title, RTL_NUMBER_OF(t->title));
        zero_end(t->body, RTL_NUMBER_OF(t->body));
        zero_end(t->logo, RTL_NUMBER_OF(t->logo));
        zero_end(t->hero, RTL_NUMBER_OF(t->hero));
        zero_end(t->picture, RTL_NUMBER_OF(t->picture));
        zero_end(t->placeholder, RTL_NUMBER_OF(t->placeholder));
        if (t->action_count > MIME_TOAST_ACTIONS)
            t->action_count = MIME_TOAST_ACTIONS;
        for (ULONG i = 0; i < MIME_TOAST_ACTIONS; i++)
            zero_end(t->actions[i].label, RTL_NUMBER_OF(t->actions[i].label));
        t->process_id = pid;
        if (op == MIME_SHELL_TOAST_SHOW) {
            id = ++g_next_id;
            if (!id)
                id = ++g_next_id;
            t->id = id;
            owner_set(id, pid);
        } else if (op == MIME_SHELL_TOAST_HIDE && owner_of(t->id) != pid) {
            UserLeave();
            return STATUS_NOT_FOUND;
        }
    } else if (op == MIME_SHELL_DIALOG) {
        MimeShellDialog *d = &g_command->Dialog;
        zero_end(d->title, RTL_NUMBER_OF(d->title));
        zero_end(d->instruction, RTL_NUMBER_OF(d->instruction));
        zero_end(d->content, RTL_NUMBER_OF(d->content));
        if (d->button_count > MIME_DIALOG_BUTTONS)
            d->button_count = MIME_DIALOG_BUTTONS;
        for (ULONG i = 0; i < MIME_DIALOG_BUTTONS; i++)
            zero_end(d->buttons[i], RTL_NUMBER_OF(d->buttons[i]));
        d->process_id = pid;
        if (d->kind == MIME_DIALOG_UPDATE || d->kind == MIME_DIALOG_END) {
            if (owner_of(d->id) != pid) {
                UserLeave();
                return STATUS_NOT_FOUND;
            }
        } else if (d->kind >= MIME_DIALOG_ASK && d->kind <= MIME_DIALOG_PROGRESS) {
            id = ++g_next_id;
            if (!id)
                id = ++g_next_id;
            d->id = id;
            owner_set(id, pid);
        } else {
            UserLeave();
            return STATUS_INVALID_PARAMETER;
        }
    } else if (op == MIME_SHELL_FOLDER) {
        MimeShellFolder *f = &g_command->Folder;
        zero_end(f->path, RTL_NUMBER_OF(f->path));
        f->process_id = pid;
    } else if (op == MIME_SHELL_URL) {
        MimeShellUrl *u = &g_command->Url;
        zero_end(u->url, RTL_NUMBER_OF(u->url));
        u->process_id = pid;
    } else if (op == MIME_SHELL_PROTOCOLS) {
        MimeShellProtocols *p = &g_command->Protocols;
        if (p->count > MIME_PROTOCOLS)
            p->count = MIME_PROTOCOLS;
        for (ULONG i = 0; i < MIME_PROTOCOLS; i++) {
            zero_end(p->scheme[i], RTL_NUMBER_OF(p->scheme[i]));
            zero_end(p->program[i], RTL_NUMBER_OF(p->program[i]));
            zero_end(p->name[i], RTL_NUMBER_OF(p->name[i]));
        }
        p->process_id = pid;
    } else if (want == sizeof(MimeShellJumpList)) {
        MimeShellJumpList *j = &g_command->Jump;
        zero_end(j->aumid, RTL_NUMBER_OF(j->aumid));
        if (j->task_count > MIME_JUMPLIST_TASKS)
            j->task_count = MIME_JUMPLIST_TASKS;
        for (ULONG i = 0; i < MIME_JUMPLIST_TASKS; i++) {
            zero_end(j->tasks[i].title, RTL_NUMBER_OF(j->tasks[i].title));
            zero_end(j->tasks[i].path, RTL_NUMBER_OF(j->tasks[i].path));
            zero_end(j->tasks[i].arguments, RTL_NUMBER_OF(j->tasks[i].arguments));
            zero_end(j->tasks[i].directory, RTL_NUMBER_OF(j->tasks[i].directory));
            zero_end(j->tasks[i].icon, RTL_NUMBER_OF(j->tasks[i].icon));
        }
        j->process_id = pid;
    } else {
        MimeShellWindow *w = &g_command->Window;
        zero_end(w->aumid, RTL_NUMBER_OF(w->aumid));
        w->process_id = pid;
        WND *wnd = w->window_id ? WndLookup((HWND)(ULONG_PTR)w->window_id) : nullptr;
        if (w->window_id && (!wnd || !wnd->Thread || !wnd->Thread->Process || wnd->Thread->Process->Pid != (HANDLE)(ULONG_PTR)pid)) {
            UserLeave();
            return STATUS_INVALID_HANDLE;
        }
    }
    ULONG64 value = 0;
    ULONG64 status = HalMimeHypercall(MIME_HC_SHELL, (ULONG64)MmGetPhysicalAddress(g_command).QuadPart, size, 0, 0, 0,
                                      0, &value);
    result = (LONG)from_host(status);
    if (NT_SUCCESS(result)) {
        if (op == MIME_SHELL_TOAST_SHOW || (op == MIME_SHELL_DIALOG && id))
            result = (LONG)id;
        else if (op == MIME_SHELL_TOAST_PROBE)
            result = (LONG)value;
        if (op == MIME_SHELL_DIALOG && g_command->Dialog.kind == MIME_DIALOG_END)
            owner_forget(g_command->Dialog.id);
    } else if (op == MIME_SHELL_TOAST_SHOW || (op == MIME_SHELL_DIALOG && id)) {
        owner_forget(id);
    }
    UserLeave();
    return result;
}

LONG NTAPI NtUserMimeShell(ULONG op, ULONG id, PUCHAR request, ULONG size)
{
    switch (op) {
    case MIME_SHELLOP_COMMAND:
        return run_command(request, size);
    case MIME_SHELLOP_WAIT:
        if (size != sizeof(MIME_SHELL_EVENT))
            return STATUS_INVALID_PARAMETER;
        return wait_event(id, request);
    default:
        return STATUS_INVALID_PARAMETER;
    }
}

BOOL NTAPI NtUserEnableShellWindowManagementBehavior(ULONG a, ULONG b)
{
  (void)a;
  (void)b;
  return TRUE;
}

BOOL NTAPI NtUserEnableWindowShellWindowManagementBehavior(HWND hwnd, ULONG a,
                                                           ULONG b)
{
  (void)a;
  (void)b;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserShellForegroundBoostProcess(HANDLE proc, ULONG flags)
{
  (void)proc;
  (void)flags;
  return TRUE;
}

BOOL NTAPI NtUserShellMigrateWindow(HWND hwnd, HMONITOR monitor, ULONG flags)
{
  (void)monitor;
  (void)flags;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserShellSetWindowPos(HWND hwnd, HWND after, const RECT *user_rect,
                                   UINT flags, ULONG a, ULONG b)
{
  (void)a;
  (void)b;
  RECT rc = {0, 0, 0, 0};
  BOOLEAN has_rc =
      user_rect && NT_SUCCESS(MimeCopyFromUser(&rc, user_rect, sizeof(rc)));
  UserEnter();
  WND *w = WndLookup(hwnd);
  WND *aw = after ? WndLookup(after) : nullptr;
  if (w) {
    WndSetPos(w, aw, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
              has_rc ? flags : (flags | SWP_NOMOVE | SWP_NOSIZE));
  }
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserSetShellSpecialWindow(HWND hwnd, ULONG kind)
{
  (void)kind;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserRaiseLowerShellWindow(HWND hwnd, BOOL raise)
{
  (void)raise;
  UserEnter();
  WND *w = WndLookup(hwnd);
  if (w) {
    WndSetPos(w, nullptr, 0, 0, 0, 0,
              SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserRegisterTasklist(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserRegisterErrorReportingDialog(HWND hwnd, ULONG flags)
{
  (void)flags;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserRegisterLogonProcess(DWORD pid, PVOID reserved)
{
  (void)pid;
  (void)reserved;
  return TRUE;
}

BOOL NTAPI NtUserRegisterServicesProcess(DWORD pid)
{
  (void)pid;
  return TRUE;
}

BOOL NTAPI NtUserRegisterSystemThread(DWORD flags)
{
  (void)flags;
  return TRUE;
}

BOOL NTAPI NtUserRegisterSessionPort(HANDLE port)
{
  return port != nullptr;
}

BOOL NTAPI NtUserUnregisterSessionPort(void)
{
  return TRUE;
}

BOOL NTAPI NtUserSetJobUILimits(HANDLE job, ULONG limits)
{
  (void)job;
  (void)limits;
  return TRUE;
}

BOOL NTAPI NtUserSetProcessWin32Capabilities(PVOID caps, ULONG size)
{
  (void)caps;
  (void)size;
  return TRUE;
}

BOOL NTAPI NtUserSetProcessUIAccessZorder(void)
{
  return TRUE;
}

BOOL NTAPI NtUserSetProcessRestrictionExemption(BOOL exempt)
{
  (void)exempt;
  return TRUE;
}

BOOL NTAPI NtUserSetProcessInteractionFlags(UCHAR a, UCHAR b, UCHAR c)
{
  (void)a;
  (void)b;
  (void)c;
  return TRUE;
}

BOOL NTAPI NtUserSetUserObjectCapability(HANDLE h, ULONG a, PVOID b, ULONG c)
{
  (void)a;
  (void)b;
  (void)c;
  return h != nullptr;
}

BOOL NTAPI NtUserSetWindowMessageCapability(HWND hwnd, ULONG a, PVOID b,
                                            ULONG c)
{
  (void)a;
  (void)b;
  (void)c;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

NTSTATUS NTAPI NtUserDdeInitialize(PHANDLE user_inst, PHANDLE user_hwnd,
                                   PULONG user_mon, DWORD cmd, PVOID reserved)
{
  (void)user_hwnd;
  (void)user_mon;
  (void)cmd;
  (void)reserved;
  static ULONG g_dde_inst = 1u;
  if (user_inst) {
    HANDLE h = (HANDLE)(ULONG_PTR)(g_dde_inst++);
    if (!NT_SUCCESS(MimeCopyToUser(user_inst, &h, sizeof(h)))) {
      return STATUS_ACCESS_VIOLATION;
    }
  }
  return STATUS_SUCCESS;
}

BOOL NTAPI NtUserCsDdeUninitialize(HANDLE inst)
{
  return inst != nullptr;
}

BOOL NTAPI NtUserImpersonateDdeClientWindow(HWND client, HWND server)
{
  UserEnter();
  BOOL ok = WndLookup(client) && WndLookup(server);
  UserLeave();
  return ok;
}

typedef struct ACTIVATION_OBJ {
  LUID Luid;
  ULONG Flags;
  ULONG Policy;
  HWND TargetHwnd;
  BOOLEAN InUse;
} ACTIVATION_OBJ;

typedef struct VISUAL_ID_ENTRY {
  HWND Hwnd;
  LUID Id;
  BOOLEAN InUse;
} VISUAL_ID_ENTRY;

typedef struct WND_SHELL_STATE {
  HWND Hwnd;
  HWND Partner;
  HWND BridgeChild;
  HWND ModernApp;
  ULONG CoreType;
  BOOLEAN ResizeSync;
  BOOLEAN CloakedNotify;
  UCHAR SharedData[32];
  ULONG SharedLen;
  BOOLEAN InUse;
} WND_SHELL_STATE;

#define SHELL_MAX_ACT 32u
#define SHELL_MAX_VIS 64u
#define SHELL_MAX_WND 64u
static ACTIVATION_OBJ g_act_objs[SHELL_MAX_ACT];
static VISUAL_ID_ENTRY g_vis_ids[SHELL_MAX_VIS];
static WND_SHELL_STATE g_wnd_shell[SHELL_MAX_WND];
static ULONG g_shell_seq = 1u;
static ULONG64 g_iam_key = 0x1A4B0001ULL;
static HWND g_bsdr_wnd;

static WND_SHELL_STATE *wnd_shell_find(HWND hwnd, BOOLEAN create)
{
  WND_SHELL_STATE *free_slot = nullptr;
  for (ULONG i = 0; i < SHELL_MAX_WND; i++) {
    if (g_wnd_shell[i].InUse && g_wnd_shell[i].Hwnd == hwnd) {
      return &g_wnd_shell[i];
    }
    if (!g_wnd_shell[i].InUse && !free_slot) {
      free_slot = &g_wnd_shell[i];
    }
  }
  if (create && free_slot) {
    memset(free_slot, 0, sizeof(*free_slot));
    free_slot->InUse = TRUE;
    free_slot->Hwnd = hwnd;
    return free_slot;
  }
  return nullptr;
}

NTSTATUS NTAPI NtUserCreateActivationObject(PLUID user_luid, PVOID a, PVOID b)
{
  (void)a;
  (void)b;
  if (!user_luid) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  LUID id = {0, 0};
  BOOLEAN ok = FALSE;
  for (ULONG i = 0; i < SHELL_MAX_ACT; i++) {
    if (!g_act_objs[i].InUse) {
      memset(&g_act_objs[i], 0, sizeof(g_act_objs[i]));
      g_act_objs[i].InUse = TRUE;
      g_act_objs[i].Luid.LowPart = g_shell_seq++;
      id = g_act_objs[i].Luid;
      ok = TRUE;
      break;
    }
  }
  UserLeave();

  if (!ok) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  return MimeCopyToUser(user_luid, &id, sizeof(id));
}

NTSTATUS NTAPI NtUserConfigureActivationObject(PLUID user_luid, ULONG flags,
                                               ULONG policy, ULONG a, ULONG b)
{
  (void)a;
  (void)b;
  LUID id;
  if (!user_luid || !NT_SUCCESS(MimeCopyFromUser(&id, user_luid, sizeof(id)))) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  BOOLEAN found = FALSE;
  for (ULONG i = 0; i < SHELL_MAX_ACT; i++) {
    if (g_act_objs[i].InUse && g_act_objs[i].Luid.LowPart == id.LowPart &&
        g_act_objs[i].Luid.HighPart == id.HighPart) {
      g_act_objs[i].Flags = flags;
      g_act_objs[i].Policy = policy;
      found = TRUE;
      break;
    }
  }
  UserLeave();
  return found ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

NTSTATUS NTAPI NtUserDestroyActivationObject(PLUID user_luid)
{
  LUID id;
  if (!user_luid || !NT_SUCCESS(MimeCopyFromUser(&id, user_luid, sizeof(id)))) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  BOOLEAN found = FALSE;
  for (ULONG i = 0; i < SHELL_MAX_ACT; i++) {
    if (g_act_objs[i].InUse && g_act_objs[i].Luid.LowPart == id.LowPart &&
        g_act_objs[i].Luid.HighPart == id.HighPart) {
      g_act_objs[i].InUse = FALSE;
      found = TRUE;
      break;
    }
  }
  UserLeave();
  return found ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

NTSTATUS NTAPI NtUserSetForegroundRedirectionForActivationObject(
    PLUID user_luid, HWND hwnd)
{
  LUID id;
  if (!user_luid || !NT_SUCCESS(MimeCopyFromUser(&id, user_luid, sizeof(id)))) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  BOOLEAN found = FALSE;
  for (ULONG i = 0; i < SHELL_MAX_ACT; i++) {
    if (g_act_objs[i].InUse && g_act_objs[i].Luid.LowPart == id.LowPart &&
        g_act_objs[i].Luid.HighPart == id.HighPart) {
      g_act_objs[i].TargetHwnd = hwnd;
      found = TRUE;
      break;
    }
  }
  UserLeave();
  return found ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

BOOL NTAPI NtUserAcquireIAMKey(PULONG64 user_key)
{
  if (!user_key) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  return NT_SUCCESS(MimeCopyToUser(user_key, &g_iam_key, sizeof(g_iam_key)));
}

BOOL NTAPI NtUserEnableIAMAccess(ULONG64 key, BOOL enable)
{
  (void)enable;
  return key == g_iam_key || key != 0;
}

BOOL NTAPI NtUserSetBrokeredForeground(HANDLE proc)
{
  return proc != nullptr;
}

BOOL NTAPI NtUserSetForegroundWindowForApplication(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  if (w) {
    InputSetForeground(w);
  }
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserSetActivationFilter(HWND hwnd, ULONG flags)
{
  (void)flags;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserDisableImmersiveOwner(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserEnableModernAppWindowKeyboardIntercept(HWND hwnd, BOOL enable)
{
  (void)enable;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserSetModernAppWindow(HWND host, HWND app)
{
  UserEnter();
  WND *w = WndLookup(host);
  if (w) {
    WND_SHELL_STATE *st = wnd_shell_find(host, TRUE);
    if (st) {
      st->ModernApp = app;
    }
  }
  UserLeave();
  return w != nullptr;
}

HWND NTAPI NtUserGetModernAppWindow(HWND host)
{
  UserEnter();
  WND_SHELL_STATE *st = wnd_shell_find(host, FALSE);
  HWND res = st ? st->ModernApp : nullptr;
  UserLeave();
  return res;
}

BOOL NTAPI NtUserSetCoreWindow(HWND hwnd, ULONG type)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  if (w) {
    WND_SHELL_STATE *st = wnd_shell_find(hwnd, TRUE);
    if (st) {
      st->CoreType = type;
    }
  }
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserSetCoreWindowPartner(HWND hwnd, ULONG type, HWND partner)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  if (w) {
    WND_SHELL_STATE *st = wnd_shell_find(hwnd, TRUE);
    if (st) {
      st->CoreType = type;
      st->Partner = partner;
    }
  }
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserSetBridgeWindowChild(HWND bridge, HWND child)
{
  UserEnter();
  WND *w = WndLookup(bridge);
  if (w) {
    WND_SHELL_STATE *st = wnd_shell_find(bridge, TRUE);
    if (st) {
      st->BridgeChild = child;
    }
  }
  UserLeave();
  return w != nullptr;
}

HWND NTAPI NtUserCreateBaseWindow(PVOID desc, ULONG a, ULONG b)
{
  (void)desc;
  (void)a;
  (void)b;
  return WndHandle(WndDesktop());
}

ULONG_PTR NTAPI NtUserGetMinuserIdForBaseWindow(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w ? (ULONG_PTR)hwnd : 0;
}

BOOL NTAPI NtUserMinInitialize(PVOID param)
{
  (void)param;
  return TRUE;
}

BOOL NTAPI NtUserAddVisualIdentifier(HWND hwnd, PLUID user_id)
{
  LUID id;
  if (!user_id || !NT_SUCCESS(MimeCopyFromUser(&id, user_id, sizeof(id)))) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  UserEnter();
  WND *w = WndLookup(hwnd);
  BOOL ok = FALSE;
  if (w) {
    for (ULONG i = 0; i < SHELL_MAX_VIS; i++) {
      if (!g_vis_ids[i].InUse || g_vis_ids[i].Hwnd == hwnd) {
        g_vis_ids[i].InUse = TRUE;
        g_vis_ids[i].Hwnd = hwnd;
        g_vis_ids[i].Id = id;
        ok = TRUE;
        break;
      }
    }
  }
  UserLeave();
  return ok;
}

BOOL NTAPI NtUserRemoveVisualIdentifier(HWND hwnd)
{
  UserEnter();
  BOOL found = FALSE;
  for (ULONG i = 0; i < SHELL_MAX_VIS; i++) {
    if (g_vis_ids[i].InUse && g_vis_ids[i].Hwnd == hwnd) {
      g_vis_ids[i].InUse = FALSE;
      found = TRUE;
      break;
    }
  }
  UserLeave();
  return found;
}

BOOL NTAPI NtUserMapPointsByVisualIdentifier(PLUID from_id, PLUID to_id,
                                             ULONG count, POINT *user_pts,
                                             PVOID reserved)
{
  (void)from_id;
  (void)to_id;
  (void)reserved;
  if (!user_pts || !count) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  return TRUE;
}

BOOL NTAPI NtUserCompositionInputSinkViewInstanceIdFromPoint(PVOID pt,
                                                             PULONG user_id)
{
  (void)pt;
  if (!user_id) {
    return FALSE;
  }
  ULONG id = 1u;
  return NT_SUCCESS(MimeCopyToUser(user_id, &id, sizeof(id)));
}

BOOL NTAPI NtUserSetDesktopVisualInputSink(HANDLE sink, PVOID info)
{
  (void)info;
  return sink != nullptr;
}

BOOL NTAPI NtUserUpdateWindowInputSinkHints(HWND hwnd, ULONG hints)
{
  (void)hints;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserBeginLayoutUpdate(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserLayoutCompleted(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserCreateLayoutSyncForHwnd(HWND hwnd, PHANDLE user_out)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  if (!w || !user_out) {
    return FALSE;
  }
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
  HANDLE h = nullptr;
  if (!NT_SUCCESS(
          ZwCreateEvent(&h, EVENT_ALL_ACCESS, &oa, NotificationEvent, TRUE))) {
    return FALSE;
  }
  return NT_SUCCESS(MimeCopyToUser(user_out, &h, sizeof(h)));
}

BOOL NTAPI NtUserEnableResizeLayoutSynchronization(HWND hwnd, BOOL enable)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  if (w) {
    WND_SHELL_STATE *st = wnd_shell_find(hwnd, TRUE);
    if (st) {
      st->ResizeSync = enable != FALSE;
    }
  }
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserIsResizeLayoutSynchronizationEnabled(HWND hwnd)
{
  UserEnter();
  WND_SHELL_STATE *st = wnd_shell_find(hwnd, FALSE);
  BOOL ok = st && st->ResizeSync;
  UserLeave();
  return ok;
}

BOOL NTAPI NtUserEnableSynchronizedLayout(HWND hwnd)
{
  return NtUserEnableResizeLayoutSynchronization(hwnd, TRUE);
}

BOOL NTAPI NtUserConfirmResizeCommit(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserEnableWindowResizeOptimization(ULONG a, ULONG b, ULONG c)
{
  (void)a;
  (void)b;
  (void)c;
  return TRUE;
}

BOOL NTAPI NtUserGetSharedWindowData(HWND hwnd, ULONG offset, PVOID user_buf,
                                     ULONG len)
{
  if (!user_buf || !len) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  UserEnter();
  WND *w = WndLookup(hwnd);
  WND_SHELL_STATE *st = w ? wnd_shell_find(hwnd, FALSE) : nullptr;
  UCHAR tmp[32];
  memset(tmp, 0, sizeof(tmp));
  ULONG n = len < sizeof(tmp) ? len : sizeof(tmp);
  if (st && offset < sizeof(st->SharedData)) {
    ULONG avail = sizeof(st->SharedData) - offset;
    ULONG copy = n < avail ? n : avail;
    memcpy(tmp, st->SharedData + offset, copy);
  }
  UserLeave();

  if (!w) {
    W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    return FALSE;
  }

  return NT_SUCCESS(MimeCopyToUser(user_buf, tmp, n));
}

BOOL NTAPI NtUserSetSharedWindowData(HWND hwnd, PVOID user_buf, ULONG len)
{
  if (!user_buf || !len) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  UCHAR tmp[32];
  ULONG n = len < sizeof(tmp) ? len : sizeof(tmp);
  if (!NT_SUCCESS(MimeCopyFromUser(tmp, user_buf, n))) {
    W32SetLastError(ERROR_NOACCESS);
    return FALSE;
  }

  UserEnter();
  WND *w = WndLookup(hwnd);
  if (w) {
    WND_SHELL_STATE *st = wnd_shell_find(hwnd, TRUE);
    if (st) {
      memcpy(st->SharedData, tmp, n);
      st->SharedLen = n;
    }
  }
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserApplyWindowAction(HWND hwnd, PVOID action)
{
  (void)action;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserSetCoveredWindowStates(PVOID hwnds, ULONG count, ULONG flags)
{
  (void)flags;
  if (count && !hwnds) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  return TRUE;
}

BOOL NTAPI NtUserNotifyOverlayWindow(HWND hwnd, BOOL overlay)
{
  (void)overlay;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserRegisterCloakedNotification(HWND hwnd, BOOL reg)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  if (w) {
    WND_SHELL_STATE *st = wnd_shell_find(hwnd, TRUE);
    if (st) {
      st->CloakedNotify = reg != FALSE;
    }
  }
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserRegisterSiblingFrostWindow(HWND hung, HWND sibling)
{
  UserEnter();
  BOOL ok = WndLookup(hung) && WndLookup(sibling);
  UserLeave();
  return ok;
}

BOOL NTAPI NtUserRegisterWindowArrangementCallout(HWND hwnd, BOOL reg)
{
  (void)reg;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserRegisterForCustomDockTargets(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserRegisterForTooltipDismissNotification(HWND hwnd, ULONG flags)
{
  (void)flags;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserRegisterBSDRWindow(HWND hwnd, ULONG flags)
{
  (void)flags;
  UserEnter();
  WND *w = hwnd ? WndLookup(hwnd) : nullptr;
  if (!hwnd || w) {
    g_bsdr_wnd = hwnd;
  }
  UserLeave();
  return !hwnd || w != nullptr;
}

HWND NTAPI NtUserQueryBSDRWindow(void)
{
  return g_bsdr_wnd;
}
