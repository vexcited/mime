#include "win32k.h"

#define WM_COREMESSAGING 0x0060u
#define COREMSG_SLOTS 2u
#define COREMSG_TEB_OFFSET \
  (FIELD_OFFSET(TEB, Win32ClientInfo) + 61u * sizeof(ULONG_PTR))
#define COREMSG_IOCP_ALL_ACCESS (STANDARD_RIGHTS_REQUIRED | SYNCHRONIZE | 0x3u)
#define COREMSG_APC_WAKE ((PVOID)(ULONG_PTR)0xFFFFFFFF80000000ull)
#define COREMSG_APC_SENTINEL ((PVOID)(ULONG_PTR)0xFFFFFFFF80000001ull)

typedef struct COREMSG_COMPLETION_INFO {
  PVOID KeyContext;
  PVOID ApcContext;
  IO_STATUS_BLOCK IoStatusBlock;
} COREMSG_COMPLETION_INFO;

NTKERNELAPI NTSTATUS NTAPI ObCloseHandle(HANDLE handle, KPROCESSOR_MODE mode);

#ifdef __x86_64__
NTKERNELAPI NTSTATUS NTAPI ZwCreateIoCompletion(
  PHANDLE handle,
  ACCESS_MASK access,
  POBJECT_ATTRIBUTES attributes,
  ULONG concurrency);

NTKERNELAPI NTSTATUS NTAPI IoSetIoCompletion(
  PVOID port,
  PVOID key,
  PVOID apc_context,
  NTSTATUS status,
  ULONG_PTR information,
  BOOLEAN quota);

NTKERNELAPI NTSTATUS NTAPI IoRemoveIoCompletion(
  PVOID port,
  COREMSG_COMPLETION_INFO *info,
  PVOID entries,
  ULONG count,
  PULONG removed,
  KPROCESSOR_MODE mode,
  PLARGE_INTEGER timeout,
  BOOLEAN alertable);
#endif

static void prune_slots(W32THREAD *t)
{
  for (ULONG i = 0; i < COREMSG_SLOTS; i++) {
    if (!t->CoreMsgHwnd[i])
      continue;
    WND *w = WndLookup(t->CoreMsgHwnd[i]);
    if (!w || (w->Flags & WNDF_DESTROYING) || w->Thread != t)
      t->CoreMsgHwnd[i] = nullptr;
  }
}

static BOOLEAN ensure_thread_iocp(W32THREAD *t)
{
#ifdef __x86_64__
  if (t->CoreMsgUserIocp)
    return TRUE;

  OBJECT_ATTRIBUTES oa = {};
  oa.Length = sizeof(oa);
  oa.Attributes = OBJ_KERNEL_HANDLE;

  HANDLE khandle = nullptr;
  NTSTATUS st = ZwCreateIoCompletion(&khandle, COREMSG_IOCP_ALL_ACCESS, &oa, 0);
  if (!NT_SUCCESS(st)) {
    W32SetLastError(ERROR_OUTOFMEMORY);
    return FALSE;
  }

  PVOID obj = nullptr;
  st = ObReferenceObjectByHandle(khandle, COREMSG_IOCP_ALL_ACCESS, nullptr,
                                 KernelMode, &obj, nullptr);
  if (!NT_SUCCESS(st)) {
    ZwClose(khandle);
    W32SetLastError(ERROR_OUTOFMEMORY);
    return FALSE;
  }

  HANDLE uhandle = nullptr;
  st = ObOpenObjectByPointer(obj, 0, nullptr, COREMSG_IOCP_ALL_ACCESS, nullptr,
                             UserMode, &uhandle);
  if (!NT_SUCCESS(st)) {
    ObDereferenceObject(obj);
    ZwClose(khandle);
    W32SetLastError(ERROR_OUTOFMEMORY);
    return FALSE;
  }

  t->CoreMsgIocp = khandle;
  t->CoreMsgIocpObj = obj;
  t->CoreMsgUserIocp = uhandle;
  return TRUE;
#else
  (void)t;
  W32SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
  return FALSE;
#endif
}

#ifdef __x86_64__
static void deliver_completion(W32THREAD *t, WND *w, PVOID key, ULONG slot,
                               ULONG caller_slot)
{
  PUCHAR teb = PsGetCurrentThreadTeb();
  if (!teb)
    return;

  PVOID tls_block = nullptr;
  if (!NT_SUCCESS(MimeCopyFromUser(&tls_block, teb + COREMSG_TEB_OFFSET,
                                   sizeof(tls_block))) || !tls_block) {
    UserReference(&w->Header);
    MsgSend(w, WM_COREMESSAGING, 3, 0);
    UserDereference(&w->Header);
    return;
  }

  /* CoreMessaging stores its per-slot singly-linked list heads at tls + 8. */
  PUCHAR head_addr = (PUCHAR)tls_block + sizeof(PVOID) + slot * sizeof(PVOID);
  PVOID old_head = nullptr;
  if (!NT_SUCCESS(MimeCopyFromUser(&old_head, head_addr, sizeof(old_head)))) {
    UserReference(&w->Header);
    MsgSend(w, WM_COREMESSAGING, 3, 0);
    UserDereference(&w->Header);
    return;
  }

  if (((caller_slot & COREMSG_CALLER_ANY) || caller_slot != slot) &&
      !old_head) {
    if (!QueuePost(t, WndHandle(w), WM_COREMESSAGING, 1, 0)) {
      UserReference(&w->Header);
      MsgSend(w, WM_COREMESSAGING, 2, 0);
      UserDereference(&w->Header);
    }
  }

  if (!key || (!t->Process->Wow && ((ULONG_PTR)key & 3u))) {
    UserReference(&w->Header);
    MsgSend(w, WM_COREMESSAGING, 4, 0);
    UserDereference(&w->Header);
    return;
  }

  if (!NT_SUCCESS(MimeCopyToUser(key, &old_head, sizeof(old_head))) ||
      !NT_SUCCESS(MimeCopyToUser(head_addr, &key, sizeof(key)))) {
    UserReference(&w->Header);
    MsgSend(w, WM_COREMESSAGING, 4, 0);
    UserDereference(&w->Header);
  }
}

static void notify_invalid_completion(W32THREAD *t, PVOID apc_context)
{
  HWND hwnds[COREMSG_SLOTS] = {t->CoreMsgHwnd[0], t->CoreMsgHwnd[1]};

  for (ULONG i = 0; i < COREMSG_SLOTS; i++) {
    if (!hwnds[i])
      continue;
    WND *w = WndLookup(hwnds[i]);
    if (!w || (w->Flags & WNDF_DESTROYING) || w->Thread != t)
      continue;
    UserReference(&w->Header);
    MsgSend(w, WM_COREMESSAGING, 8, (LPARAM)apc_context);
    UserDereference(&w->Header);
  }
}

static BOOLEAN process_packet(W32THREAD *t, const COREMSG_COMPLETION_INFO *info,
                              ULONG caller_slot)
{
  ULONG_PTR apc = (ULONG_PTR)info->ApcContext;

  if (apc & COREMSG_CALLER_ANY) {
    if ((ULONG)apc == COREMSG_CALLER_ANY) {
      __atomic_store_n(&t->CoreMsgWakePosted, 0, __ATOMIC_RELEASE);
      return TRUE;
    }
    return FALSE;
  }

  if (apc < COREMSG_SLOTS && t->CoreMsgHwnd[apc]) {
    WND *w = WndLookup(t->CoreMsgHwnd[apc]);
    if (w && !(w->Flags & WNDF_DESTROYING) && w->Thread == t) {
      deliver_completion(t, w, info->KeyContext, (ULONG)apc, caller_slot);
      return TRUE;
    }
    t->CoreMsgHwnd[apc] = nullptr;
  }

  notify_invalid_completion(t, info->ApcContext);
  return TRUE;
}
#endif

void CoreMsgWakeThread(W32THREAD *t)
{
#ifdef __x86_64__
  if (!t || !t->CoreMsgIocpObj || !t->InWait)
    return;
  if (__atomic_exchange_n(&t->CoreMsgWakePosted, 1, __ATOMIC_ACQ_REL) == 0) {
    IoSetIoCompletion(t->CoreMsgIocpObj, nullptr, COREMSG_APC_WAKE,
                      STATUS_SUCCESS, 0, FALSE);
  }
#else
  (void)t;
#endif
}

void CoreMsgDrain(W32THREAD *t, ULONG caller_slot)
{
#ifdef __x86_64__
  if (!t || !t->CoreMsgIocpObj)
    return;

  COREMSG_COMPLETION_INFO first = {};
  ULONG removed = 0;
  LARGE_INTEGER zero = {};
  NTSTATUS st = IoRemoveIoCompletion(t->CoreMsgIocpObj, &first, nullptr, 1,
                                     &removed, KernelMode, &zero, FALSE);
  if (st != STATUS_SUCCESS || removed == 0)
    return;

  /* A sentinel packet bounds the drain against concurrent producers. */
  NTSTATUS sentinel_st = IoSetIoCompletion(
    t->CoreMsgIocpObj, nullptr, COREMSG_APC_SENTINEL, STATUS_SUCCESS, 0, FALSE);

  if (!process_packet(t, &first, caller_slot))
    return;

  if (!NT_SUCCESS(sentinel_st))
    return;

  for (;;) {
    COREMSG_COMPLETION_INFO info = {};
    removed = 0;
    zero.QuadPart = 0;
    st = IoRemoveIoCompletion(t->CoreMsgIocpObj, &info, nullptr, 1, &removed,
                              KernelMode, &zero, FALSE);
    if (st != STATUS_SUCCESS || removed == 0)
      break;
    if (!process_packet(t, &info, caller_slot))
      break;
  }
#else
  (void)t;
  (void)caller_slot;
#endif
}

void CoreMsgDestroyThread(W32THREAD *t)
{
  if (!t)
    return;

  for (ULONG i = 0; i < COREMSG_SLOTS; i++)
    t->CoreMsgHwnd[i] = nullptr;

  if (t->CoreMsgUserIocp) {
    HANDLE uhandle = t->CoreMsgUserIocp;
    t->CoreMsgUserIocp = nullptr;
    if (t->Process && t->Process->Process) {
      if (PsGetCurrentProcess() == t->Process->Process) {
        ObCloseHandle(uhandle, UserMode);
      }
      else {
        PKPROCESS state;
        KeStackAttachProcess((PRKPROCESS)t->Process->Process, &state);
        ObCloseHandle(uhandle, UserMode);
        KeUnstackDetachProcess(&state);
      }
    }
  }

  if (t->CoreMsgIocp) {
    HANDLE khandle = t->CoreMsgIocp;
    t->CoreMsgIocp = nullptr;
    ZwClose(khandle);
  }

  if (t->CoreMsgIocpObj) {
    PVOID obj = t->CoreMsgIocpObj;
    t->CoreMsgIocpObj = nullptr;
    ObDereferenceObject(obj);
  }

  __atomic_store_n(&t->CoreMsgWakePosted, 0, __ATOMIC_RELEASE);
}

static HANDLE init_thread_iocp(W32THREAD *t, HWND hwnd, ULONG *slot_out)
{
  WND *w = WndLookup(hwnd);
  if (!w || (w->Flags & WNDF_DESTROYING)) {
    W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    return nullptr;
  }

  if (!t || w->Thread != t) {
    W32SetLastError(ERROR_ACCESS_DENIED);
    return nullptr;
  }

  prune_slots(t);

  for (ULONG i = 0; i < COREMSG_SLOTS; i++) {
    if (t->CoreMsgHwnd[i] == hwnd) {
      W32SetLastError(ERROR_INVALID_PARAMETER);
      return nullptr;
    }
  }

  ULONG slot = COREMSG_SLOTS;
  for (ULONG i = 0; i < COREMSG_SLOTS; i++) {
    if (!t->CoreMsgHwnd[i]) {
      slot = i;
      break;
    }
  }

  if (slot >= COREMSG_SLOTS) {
    W32SetLastError(ERROR_ALREADY_INITIALIZED);
    return nullptr;
  }

  if (!ensure_thread_iocp(t))
    return nullptr;

  t->CoreMsgHwnd[slot] = hwnd;
  *slot_out = slot;
  return t->CoreMsgUserIocp;
}

HANDLE NTAPI NtUserInitThreadCoreMessagingIocp2(HWND hwnd, PULONG index_out)
{
  UserEnter();
  W32THREAD *t = W32GetThread();
  HANDLE result = nullptr;

  if (!index_out) {
    WND *w = WndLookup(hwnd);
    if (!w || (w->Flags & WNDF_DESTROYING))
      W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    else
      W32SetLastError(ERROR_INVALID_PARAMETER);
    UserLeave();
    return nullptr;
  }

  ULONG slot = 0;
  result = init_thread_iocp(t, hwnd, &slot);
  if (result) {
    if (!NT_SUCCESS(MimeCopyToUser(index_out, &slot, sizeof(slot)))) {
      t->CoreMsgHwnd[slot] = nullptr;
      W32SetLastError(ERROR_INVALID_PARAMETER);
      result = nullptr;
    }
  }

  UserLeave();
  return result;
}

HANDLE NTAPI NtUserInitThreadCoreMessagingIocp(HWND hwnd)
{
  UserEnter();
  W32THREAD *t = W32GetThread();
  ULONG slot = 0;
  HANDLE result = init_thread_iocp(t, hwnd, &slot);

  if (result && slot != 0) {
    t->CoreMsgHwnd[slot] = nullptr;
    W32SetLastError(ERROR_ALREADY_INITIALIZED);
    result = nullptr;
  }

  UserLeave();
  return result;
}

BOOL NTAPI NtUserDrainThreadCoreMessagingCompletions2(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  if (!w || (w->Flags & WNDF_DESTROYING)) {
    UserLeave();
    W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    return FALSE;
  }

  W32THREAD *t = W32GetThread();
  if (!t) {
    UserLeave();
    W32SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
  }

  prune_slots(t);

  BOOLEAN any = FALSE;
  ULONG slot = COREMSG_SLOTS;
  for (ULONG i = 0; i < COREMSG_SLOTS; i++) {
    if (t->CoreMsgHwnd[i]) {
      any = TRUE;
      if (t->CoreMsgHwnd[i] == hwnd)
        slot = i;
    }
  }

  if (!any) {
    UserLeave();
    W32SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
  }

  if (slot >= COREMSG_SLOTS) {
    UserLeave();
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  CoreMsgDrain(t, slot);
  UserLeave();
  return TRUE;
}

BOOL NTAPI NtUserDrainThreadCoreMessagingCompletions(void)
{
  UserEnter();
  W32THREAD *t = W32GetThread();
  if (!t) {
    UserLeave();
    W32SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
  }

  prune_slots(t);

  if (!t->CoreMsgHwnd[0] && !t->CoreMsgHwnd[1]) {
    UserLeave();
    W32SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
  }

  CoreMsgDrain(t, COREMSG_CALLER_ANY);
  UserLeave();
  return TRUE;
}

ULONG NTAPI NtUserScheduleDispatchNotification(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  if (!w || (w->Flags & WNDF_DESTROYING)) {
    UserLeave();
    W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    return 0;
  }

  W32THREAD *target = w->Thread;
  W32PROCESS *self_proc = W32GetProcess();
  if (!target || target->Destroying) {
    UserLeave();
    return 0;
  }

  if (target->Process != self_proc) {
    UserLeave();
    W32SetLastError(ERROR_ACCESS_DENIED);
    return 0;
  }

  SENT_MESSAGE *sm = W32Alloc(sizeof(SENT_MESSAGE));
  if (!sm) {
    UserLeave();
    return 0;
  }

  sm->Hwnd = hwnd;
  sm->Msg = WM_COREMESSAGING;
  sm->LparamKind = MIME_LPARAM_VALUE;
  sm->Notify = TRUE;
  KeInitializeEvent(&sm->Done, NotificationEvent, FALSE);
  InsertTailList(&target->Sent, &sm->Links);
  QueueWake(target, QS_SENDMESSAGE);
  UserLeave();
  /* Windows returns 2 on scheduled dispatch, 1 on UIPI block, 0 on failure. */
  return 2;
}

BOOL NTAPI NtUserRegisterCoreMessagingEndPoint(ULONG flags, PVOID info)
{
  (void)flags;
  (void)info;
  return TRUE;
}

BOOL NTAPI NtUserCancelQueueEventCompletionPacket(void)
{
  return TRUE;
}

BOOL NTAPI NtUserReassociateQueueEventCompletionPacket(void)
{
  return TRUE;
}

HANDLE NTAPI NtUserGetQueueIocp(void)
{
  UserEnter();
  W32THREAD *t = W32GetThread();
  HANDLE h = t ? t->CoreMsgUserIocp : nullptr;
  UserLeave();
  return h;
}

BOOL NTAPI NtUserRemoveQueueCompletion(void)
{
  return TRUE;
}
