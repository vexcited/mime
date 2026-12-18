#include "fsrtl.h"

#define OPLOCK_TAG KI_TAG('F', 's', 'O', 'p')

#define STATUS_OPLOCK_NOT_GRANTED_ ((NTSTATUS)0xC00000E2L)
#define STATUS_INVALID_OPLOCK_PROTOCOL_ ((NTSTATUS)0xC00000E3L)
#define STATUS_INVALID_DEVICE_REQUEST_ ((NTSTATUS)0xC0000010L)
#define STATUS_CANCELLED_ ((NTSTATUS)0xC0000120L)
#define STATUS_OPLOCK_BREAK_IN_PROGRESS_ ((NTSTATUS)0x00000108L)
#define STATUS_OPLOCK_HANDLE_CLOSED_ ((NTSTATUS)0x00000216L)
#define STATUS_CANNOT_BREAK_OPLOCK_ ((NTSTATUS)0xC0000909L)

#define FSCTL_REQUEST_OPLOCK_LEVEL_1 0x90000
#define FSCTL_REQUEST_OPLOCK_LEVEL_2 0x90004
#define FSCTL_REQUEST_BATCH_OPLOCK 0x90008
#define FSCTL_OPLOCK_BREAK_ACKNOWLEDGE 0x9000C
#define FSCTL_OPBATCH_ACK_CLOSE_PENDING 0x90010
#define FSCTL_OPLOCK_BREAK_NOTIFY 0x90014
#define FSCTL_OPLOCK_BREAK_ACK_NO_2 0x90050
#define FSCTL_REQUEST_FILTER_OPLOCK 0x9005C
#define FSCTL_REQUEST_OPLOCK 0x90240

#define OPLOCK_LEVEL_CACHE_READ 0x00000001u
#define OPLOCK_LEVEL_CACHE_HANDLE 0x00000002u
#define OPLOCK_LEVEL_CACHE_WRITE 0x00000004u

#define REQUEST_OPLOCK_INPUT_FLAG_REQUEST 0x00000001u
#define REQUEST_OPLOCK_INPUT_FLAG_ACK 0x00000002u
#define REQUEST_OPLOCK_INPUT_FLAG_COMPLETE_ACK_ON_CLOSE 0x00000004u

#define REQUEST_OPLOCK_OUTPUT_FLAG_ACK_REQUIRED 0x00000001u
#define REQUEST_OPLOCK_OUTPUT_FLAG_MODES_PROVIDED 0x00000002u

#define FILE_OPLOCK_BROKEN_TO_LEVEL_2_ 0x07u
#define FILE_OPLOCK_BROKEN_TO_NONE_ 0x08u
#define FILE_OPBATCH_BREAK_UNDERWAY_ 0x09u

#define OPLOCK_FLAG_COMPLETE_IF_OPLOCKED 0x00000001u
#define OPLOCK_FLAG_OPLOCK_KEY_CHECK_ONLY 0x00000002u
#define OPLOCK_FLAG_BACK_OUT_ATOMIC_OPLOCK 0x00000004u
#define OPLOCK_FLAG_IGNORE_OPLOCK_KEYS 0x00000008u
#define OPLOCK_FLAG_PARENT_OBJECT 0x00000010u

#define FILE_COMPLETE_IF_OPLOCKED_ 0x00000100u

#define OPLOCK_STATE_NONE 0x00000000u
#define OPLOCK_STATE_LEVEL_1 0x00000002u
#define OPLOCK_STATE_BATCH 0x00000004u
#define OPLOCK_STATE_FILTER 0x00000008u
#define OPLOCK_STATE_LEVEL_2 0x00000010u
#define OPLOCK_STATE_R 0x00001000u
#define OPLOCK_STATE_H 0x00002000u
#define OPLOCK_STATE_W 0x00004000u
#define OPLOCK_STATE_ANY_GRANTED 0x0000701Eu
#define OPLOCK_STATE_EXCLUSIVE \
  (OPLOCK_STATE_LEVEL_1 | OPLOCK_STATE_BATCH | OPLOCK_STATE_FILTER | \
   OPLOCK_STATE_W)
#define OPLOCK_STATE_HANDLE_CACHING \
  (OPLOCK_STATE_BATCH | OPLOCK_STATE_FILTER | OPLOCK_STATE_H)
#define OPLOCK_STATE_SHARED \
  (OPLOCK_STATE_LEVEL_2 | OPLOCK_STATE_R)
#define OPLOCK_STATE_BREAK_ACK_PENDING 0x00010000u
#define OPLOCK_STATE_BREAK_CLOSE_PENDING 0x00020000u

typedef PVOID OPLOCK, *POPLOCK;

typedef void(NTAPI *POPLOCK_WAIT_COMPLETE_ROUTINE)(PVOID context, PIRP irp);
typedef void(NTAPI *POPLOCK_FS_PREPOST_IRP)(PVOID context, PIRP irp);
typedef void(NTAPI *POPLOCK_NOTIFY_ROUTINE)(PVOID context, NTSTATUS status);
typedef void(NTAPI *POPLOCK_GRANT_ROUTINE)(PVOID context, NTSTATUS status);

typedef struct _REQUEST_OPLOCK_INPUT_BUFFER_ {
  USHORT StructureVersion;
  USHORT StructureLength;
  ULONG RequestedOplockLevel;
  ULONG Flags;
  ULONG AccessMode;
  USHORT ShareMode;
} REQUEST_OPLOCK_INPUT_BUFFER_;

typedef struct _REQUEST_OPLOCK_OUTPUT_BUFFER_ {
  USHORT StructureVersion;
  USHORT StructureLength;
  ULONG OriginalOplockLevel;
  ULONG NewOplockLevel;
  ULONG Flags;
  ULONG AccessMode;
  USHORT ShareMode;
} REQUEST_OPLOCK_OUTPUT_BUFFER_;

typedef struct _OPLOCK_SHARED_ENTRY {
  LIST_ENTRY Links;
  PIRP Irp;
  PFILE_OBJECT FileObject;
  PEPROCESS Process;
  ULONG State;
  BOOLEAN NewStyle;
} OPLOCK_SHARED_ENTRY;

typedef struct _OPLOCK_WAITER {
  LIST_ENTRY Links;
  PIRP Irp;
  PVOID Context;
  POPLOCK_WAIT_COMPLETE_ROUTINE WaitRoutine;
  PKEVENT Event;
  BOOLEAN Owned;
} OPLOCK_WAITER;

typedef struct _NONOPAQUE_OPLOCK {
  FAST_MUTEX Lock;
  ULONG State;
  ULONG TargetState;
  PIRP ExclusiveIrp;
  PFILE_OBJECT ExclusiveFileObject;
  PEPROCESS ExclusiveProcess;
  BOOLEAN ExclusiveNewStyle;
  LIST_ENTRY SharedList;
  LIST_ENTRY WaitingIrps;
  LIST_ENTRY NotifyIrps;
} NONOPAQUE_OPLOCK;

static ULONG fsctl_code(PIRP irp)
{
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  return FsRtlpParameters(stack)->FileSystemControl.FsControlCode;
}

static NTSTATUS finish_irp(PIRP irp, NTSTATUS status, ULONG_PTR info)
{
  irp->IoStatus.Status = status;
  irp->IoStatus.Information = info;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return status;
}

static ULONG state_to_win7_level(ULONG state)
{
  ULONG level = 0;

  if (state & (OPLOCK_STATE_R | OPLOCK_STATE_LEVEL_2 | OPLOCK_STATE_LEVEL_1 |
               OPLOCK_STATE_BATCH | OPLOCK_STATE_FILTER)) {
    level |= OPLOCK_LEVEL_CACHE_READ;
  }

  if (state & (OPLOCK_STATE_H | OPLOCK_STATE_BATCH | OPLOCK_STATE_FILTER))
    level |= OPLOCK_LEVEL_CACHE_HANDLE;

  if (state & (OPLOCK_STATE_W | OPLOCK_STATE_LEVEL_1 | OPLOCK_STATE_BATCH))
    level |= OPLOCK_LEVEL_CACHE_WRITE;

  return level;
}

static ULONG win7_level_to_state(ULONG level)
{
  ULONG state = OPLOCK_STATE_NONE;

  if (level & OPLOCK_LEVEL_CACHE_READ)
    state |= OPLOCK_STATE_R;

  if (level & OPLOCK_LEVEL_CACHE_HANDLE)
    state |= OPLOCK_STATE_H;

  if (level & OPLOCK_LEVEL_CACHE_WRITE)
    state |= OPLOCK_STATE_W;

  return state;
}

static void fill_break_output(PIRP irp, ULONG old_state, ULONG new_state,
                              BOOLEAN ack_required, BOOLEAN new_style)
{
  if (!irp)
    return;

  if (new_style && irp->AssociatedIrp.SystemBuffer) {
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    ULONG out_len =
      FsRtlpParameters(stack)->FileSystemControl.OutputBufferLength;

    if (out_len >= sizeof(REQUEST_OPLOCK_OUTPUT_BUFFER_)) {
      REQUEST_OPLOCK_OUTPUT_BUFFER_ *out = irp->AssociatedIrp.SystemBuffer;
      memset(out, 0, sizeof(*out));
      out->StructureVersion = 1;
      out->StructureLength = sizeof(*out);
      out->OriginalOplockLevel = state_to_win7_level(old_state);
      out->NewOplockLevel = state_to_win7_level(new_state);
      out->Flags = ack_required ? REQUEST_OPLOCK_OUTPUT_FLAG_ACK_REQUIRED : 0;
      irp->IoStatus.Information = sizeof(*out);
      return;
    }
  }

  if (new_state & (OPLOCK_STATE_LEVEL_2 | OPLOCK_STATE_R))
    irp->IoStatus.Information = FILE_OPLOCK_BROKEN_TO_LEVEL_2_;
  else
    irp->IoStatus.Information = FILE_OPLOCK_BROKEN_TO_NONE_;
}

static NONOPAQUE_OPLOCK *get_or_create_oplock(POPLOCK oplock)
{
  NONOPAQUE_OPLOCK *op = __atomic_load_n((NONOPAQUE_OPLOCK **)oplock,
                                         __ATOMIC_ACQUIRE);
  if (op)
    return op;

  NONOPAQUE_OPLOCK *fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                            sizeof(*fresh), OPLOCK_TAG);
  if (!fresh)
    return nullptr;

  ExInitializeFastMutex(&fresh->Lock);
  InitializeListHead(&fresh->SharedList);
  InitializeListHead(&fresh->WaitingIrps);
  InitializeListHead(&fresh->NotifyIrps);

  NONOPAQUE_OPLOCK *expected = nullptr;
  if (__atomic_compare_exchange_n((NONOPAQUE_OPLOCK **)oplock, &expected,
                                  fresh, FALSE, __ATOMIC_ACQ_REL,
                                  __ATOMIC_ACQUIRE)) {
    return fresh;
  }

  ExFreePoolWithTag(fresh, OPLOCK_TAG);
  return expected;
}

static void complete_detached_waiters(PLIST_ENTRY waiters, PLIST_ENTRY notifies)
{
  while (!IsListEmpty(waiters)) {
    PLIST_ENTRY link = RemoveHeadList(waiters);
    OPLOCK_WAITER *w = CONTAINING_RECORD(link, OPLOCK_WAITER, Links);
    POPLOCK_WAIT_COMPLETE_ROUTINE routine = w->WaitRoutine;
    PVOID ctx = w->Context;
    PIRP irp = w->Irp;
    PKEVENT event = w->Event;
    BOOLEAN owned = w->Owned;

    if (owned)
      ExFreePoolWithTag(w, OPLOCK_TAG);

    if (routine)
      routine(ctx, irp);
    else if (event)
      KeSetEvent(event, IO_NO_INCREMENT, FALSE);
  }

  while (!IsListEmpty(notifies)) {
    PLIST_ENTRY link = RemoveHeadList(notifies);
    PIRP irp = CONTAINING_RECORD(link, IRP, Tail.Overlay.ListEntry);
    InitializeListHead(&irp->Tail.Overlay.ListEntry);
    finish_irp(irp, STATUS_SUCCESS, 0);
  }
}

static void move_list(PLIST_ENTRY src, PLIST_ENTRY dst)
{
  while (!IsListEmpty(src)) {
    PLIST_ENTRY link = RemoveHeadList(src);
    InsertTailList(dst, link);
  }
}

static void detach_notify_irps_locked(NONOPAQUE_OPLOCK *op, PLIST_ENTRY dst)
{
  for (PLIST_ENTRY l = op->NotifyIrps.Flink; l != &op->NotifyIrps;) {
    PLIST_ENTRY next = l->Flink;
    PIRP irp = CONTAINING_RECORD(l, IRP, Tail.Overlay.ListEntry);

    if (IoSetCancelRoutine(irp, nullptr)) {
      RemoveEntryList(l);
      InsertTailList(dst, l);
    }

    l = next;
  }
}

static void recompute_shared_state_locked(NONOPAQUE_OPLOCK *op)
{
  if (op->ExclusiveIrp || (op->State & OPLOCK_STATE_BREAK_ACK_PENDING))
    return;

  ULONG state = OPLOCK_STATE_NONE;
  for (PLIST_ENTRY l = op->SharedList.Flink; l != &op->SharedList;
       l = l->Flink) {
    OPLOCK_SHARED_ENTRY *e = CONTAINING_RECORD(l, OPLOCK_SHARED_ENTRY, Links);
    state |= e->State;
  }

  op->State = state;
}

static void NTAPI cancel_oplock_irp(PDEVICE_OBJECT device, PIRP irp)
{
  (void)device;
  IoReleaseCancelSpinLock(irp->CancelIrql);

  NONOPAQUE_OPLOCK *op = irp->Tail.Overlay.DriverContext[0];
  LIST_ENTRY waiters, notifies;
  InitializeListHead(&waiters);
  InitializeListHead(&notifies);

  if (op) {
    ExAcquireFastMutex(&op->Lock);

    if (op->ExclusiveIrp == irp) {
      op->ExclusiveIrp = nullptr;
      op->ExclusiveFileObject = nullptr;
      op->ExclusiveProcess = nullptr;
      op->ExclusiveNewStyle = FALSE;
      op->State = OPLOCK_STATE_NONE;
      op->TargetState = OPLOCK_STATE_NONE;
      move_list(&op->WaitingIrps, &waiters);
      detach_notify_irps_locked(op, &notifies);
    }
    else {
      BOOLEAN removed = FALSE;
      for (PLIST_ENTRY l = op->SharedList.Flink; l != &op->SharedList;
           l = l->Flink) {
        OPLOCK_SHARED_ENTRY *e =
          CONTAINING_RECORD(l, OPLOCK_SHARED_ENTRY, Links);
        if (e->Irp == irp) {
          RemoveEntryList(&e->Links);
          ExFreePoolWithTag(e, OPLOCK_TAG);
          removed = TRUE;
          break;
        }
      }

      if (removed) {
        recompute_shared_state_locked(op);
      }
      else if (!IsListEmpty(&irp->Tail.Overlay.ListEntry)) {
        RemoveEntryList(&irp->Tail.Overlay.ListEntry);
        InitializeListHead(&irp->Tail.Overlay.ListEntry);
      }
    }

    ExReleaseFastMutex(&op->Lock);
  }

  finish_irp(irp, STATUS_CANCELLED_, 0);
  complete_detached_waiters(&waiters, &notifies);
}

BOOLEAN NTAPI FsRtlOplockKeysEqual(PFILE_OBJECT a, PFILE_OBJECT b);

static BOOLEAN keys_match(PFILE_OBJECT a, PFILE_OBJECT b, ULONG flags)
{
  if (flags & OPLOCK_FLAG_IGNORE_OPLOCK_KEYS)
    return FALSE;

  if (!a || !b)
    return FALSE;

  return FsRtlOplockKeysEqual(a, b);
}

static NTSTATUS break_oplock_internal(NONOPAQUE_OPLOCK *op, PFILE_OBJECT caller,
                                      PIRP irp, ULONG desired_target,
                                      ULONG flags, PVOID context,
                                      POPLOCK_WAIT_COMPLETE_ROUTINE wait_fn,
                                      POPLOCK_FS_PREPOST_IRP prepost_fn,
                                      ULONG64 timeout, PVOID notify_ctx,
                                      POPLOCK_NOTIFY_ROUTINE notify_fn)
{
  LIST_ENTRY break_shared;
  InitializeListHead(&break_shared);

  PIRP break_excl_irp = nullptr;
  ULONG old_state = OPLOCK_STATE_NONE;
  ULONG new_state = desired_target;
  BOOLEAN excl_new_style = FALSE;
  BOOLEAN need_ack = FALSE;
  BOOLEAN wait_needed = FALSE;
  BOOLEAN conflict = FALSE;

  OPLOCK_WAITER stack_waiter = {};
  KEVENT stack_event;
  OPLOCK_WAITER *alloc_waiter = nullptr;

  if (wait_fn) {
    alloc_waiter = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*alloc_waiter),
                                   OPLOCK_TAG);
  }

  ExAcquireFastMutex(&op->Lock);

  old_state = op->State;

  if (!(old_state & (OPLOCK_STATE_ANY_GRANTED |
                     OPLOCK_STATE_BREAK_ACK_PENDING))) {
    ExReleaseFastMutex(&op->Lock);
    if (alloc_waiter)
      ExFreePoolWithTag(alloc_waiter, OPLOCK_TAG);
    return STATUS_SUCCESS;
  }

  if (old_state & OPLOCK_STATE_BREAK_ACK_PENDING) {
    if (!keys_match(caller, op->ExclusiveFileObject, flags)) {
      conflict = TRUE;
      if (desired_target == OPLOCK_STATE_NONE)
        op->TargetState = OPLOCK_STATE_NONE;
      wait_needed = TRUE;
    }
  }
  else if (op->ExclusiveIrp) {
    if (!keys_match(caller, op->ExclusiveFileObject, flags)) {
      BOOLEAN matches_level = TRUE;

      if (desired_target == OPLOCK_STATE_R &&
          !(old_state & (OPLOCK_STATE_EXCLUSIVE | OPLOCK_STATE_H))) {
        matches_level = FALSE;
      }

      if (matches_level) {
        conflict = TRUE;
        if (flags & OPLOCK_FLAG_OPLOCK_KEY_CHECK_ONLY) {
          ExReleaseFastMutex(&op->Lock);
          if (alloc_waiter)
            ExFreePoolWithTag(alloc_waiter, OPLOCK_TAG);
          return STATUS_CANNOT_BREAK_OPLOCK_;
        }

        if (IoSetCancelRoutine(op->ExclusiveIrp, nullptr)) {
          break_excl_irp = op->ExclusiveIrp;
          excl_new_style = op->ExclusiveNewStyle;
          op->ExclusiveIrp = nullptr;
          need_ack = TRUE;
          op->TargetState = new_state;
          op->State = (old_state & OPLOCK_STATE_ANY_GRANTED) |
                      OPLOCK_STATE_BREAK_ACK_PENDING;
          wait_needed = TRUE;
        }
      }
    }
  }
  else if (!IsListEmpty(&op->SharedList)) {
    for (PLIST_ENTRY l = op->SharedList.Flink; l != &op->SharedList;) {
      PLIST_ENTRY next = l->Flink;
      OPLOCK_SHARED_ENTRY *e =
        CONTAINING_RECORD(l, OPLOCK_SHARED_ENTRY, Links);

      BOOLEAN entry_conflicts = FALSE;
      if (desired_target == OPLOCK_STATE_NONE) {
        entry_conflicts = !keys_match(caller, e->FileObject, flags);
      }
      else if (desired_target == OPLOCK_STATE_R) {
        if ((e->State & OPLOCK_STATE_H) &&
            !keys_match(caller, e->FileObject, flags)) {
          entry_conflicts = TRUE;
        }
      }

      if (entry_conflicts) {
        conflict = TRUE;
        if (flags & OPLOCK_FLAG_OPLOCK_KEY_CHECK_ONLY) {
          ExReleaseFastMutex(&op->Lock);
          if (alloc_waiter)
            ExFreePoolWithTag(alloc_waiter, OPLOCK_TAG);
          return STATUS_CANNOT_BREAK_OPLOCK_;
        }

        if (IoSetCancelRoutine(e->Irp, nullptr)) {
          RemoveEntryList(&e->Links);
          InsertTailList(&break_shared, &e->Links);
        }
      }

      l = next;
    }

    recompute_shared_state_locked(op);
  }

  if (!conflict) {
    ExReleaseFastMutex(&op->Lock);
    if (alloc_waiter)
      ExFreePoolWithTag(alloc_waiter, OPLOCK_TAG);
    return STATUS_SUCCESS;
  }

  if (flags & OPLOCK_FLAG_COMPLETE_IF_OPLOCKED) {
    ExReleaseFastMutex(&op->Lock);
    if (alloc_waiter)
      ExFreePoolWithTag(alloc_waiter, OPLOCK_TAG);

    if (break_excl_irp) {
      fill_break_output(break_excl_irp, old_state, new_state, need_ack,
                        excl_new_style);
      finish_irp(break_excl_irp, STATUS_SUCCESS,
                 break_excl_irp->IoStatus.Information);
    }

    while (!IsListEmpty(&break_shared)) {
      PLIST_ENTRY link = RemoveHeadList(&break_shared);
      OPLOCK_SHARED_ENTRY *e =
        CONTAINING_RECORD(link, OPLOCK_SHARED_ENTRY, Links);
      fill_break_output(e->Irp, e->State, new_state, FALSE, e->NewStyle);
      finish_irp(e->Irp, STATUS_SUCCESS, e->Irp->IoStatus.Information);
      ExFreePoolWithTag(e, OPLOCK_TAG);
    }

    if (notify_fn)
      notify_fn(notify_ctx, STATUS_OPLOCK_BREAK_IN_PROGRESS_);

    return STATUS_OPLOCK_BREAK_IN_PROGRESS_;
  }

  if (wait_needed) {
    if (wait_fn && alloc_waiter) {
      alloc_waiter->Irp = irp;
      alloc_waiter->Context = context;
      alloc_waiter->WaitRoutine = wait_fn;
      alloc_waiter->Event = nullptr;
      alloc_waiter->Owned = TRUE;
      InsertTailList(&op->WaitingIrps, &alloc_waiter->Links);
      if (irp)
        IoMarkIrpPending(irp);
      alloc_waiter = nullptr;
    }
    else {
      KeInitializeEvent(&stack_event, NotificationEvent, FALSE);
      stack_waiter.Irp = irp;
      stack_waiter.Context = context;
      stack_waiter.WaitRoutine = nullptr;
      stack_waiter.Event = &stack_event;
      stack_waiter.Owned = FALSE;
      InsertTailList(&op->WaitingIrps, &stack_waiter.Links);
    }
  }

  ExReleaseFastMutex(&op->Lock);

  if (alloc_waiter)
    ExFreePoolWithTag(alloc_waiter, OPLOCK_TAG);

  if (wait_needed && wait_fn && prepost_fn)
    prepost_fn(context, irp);

  if (break_excl_irp) {
    fill_break_output(break_excl_irp, old_state, new_state, need_ack,
                      excl_new_style);
    finish_irp(break_excl_irp, STATUS_SUCCESS,
               break_excl_irp->IoStatus.Information);
  }

  while (!IsListEmpty(&break_shared)) {
    PLIST_ENTRY link = RemoveHeadList(&break_shared);
    OPLOCK_SHARED_ENTRY *e =
      CONTAINING_RECORD(link, OPLOCK_SHARED_ENTRY, Links);
    fill_break_output(e->Irp, e->State, new_state, FALSE, e->NewStyle);
    finish_irp(e->Irp, STATUS_SUCCESS, e->Irp->IoStatus.Information);
    ExFreePoolWithTag(e, OPLOCK_TAG);
  }

  if (notify_fn)
    notify_fn(notify_ctx, STATUS_SUCCESS);

  if (!wait_needed)
    return STATUS_SUCCESS;

  if (wait_fn)
    return STATUS_PENDING;

  LARGE_INTEGER wait_time;
  PLARGE_INTEGER wait_ptr = nullptr;
  if (timeout) {
    wait_time.QuadPart = -(LONGLONG)timeout;
    wait_ptr = &wait_time;
  }

  NTSTATUS status = KeWaitForSingleObject(&stack_event, Executive, KernelMode,
                                          FALSE, wait_ptr);
  if (status == STATUS_TIMEOUT) {
    ExAcquireFastMutex(&op->Lock);
    if (!IsListEmpty(&stack_waiter.Links)) {
      RemoveEntryList(&stack_waiter.Links);
      InitializeListHead(&stack_waiter.Links);
    }
    ExReleaseFastMutex(&op->Lock);
    return STATUS_TIMEOUT;
  }

  return STATUS_SUCCESS;
}

void NTAPI FsRtlInitializeOplock(POPLOCK oplock)
{
  if (oplock)
    *oplock = nullptr;
}

void NTAPI FsRtlUninitializeOplock(POPLOCK oplock)
{
  if (!oplock)
    return;

  NONOPAQUE_OPLOCK *op =
    __atomic_exchange_n((NONOPAQUE_OPLOCK **)oplock, nullptr, __ATOMIC_ACQ_REL);
  if (!op)
    return;

  PIRP excl_irp = nullptr;
  LIST_ENTRY shared, waiters, notifies;
  InitializeListHead(&shared);
  InitializeListHead(&waiters);
  InitializeListHead(&notifies);

  ExAcquireFastMutex(&op->Lock);

  if (op->ExclusiveIrp && IoSetCancelRoutine(op->ExclusiveIrp, nullptr)) {
    excl_irp = op->ExclusiveIrp;
    op->ExclusiveIrp = nullptr;
  }

  for (PLIST_ENTRY l = op->SharedList.Flink; l != &op->SharedList;) {
    PLIST_ENTRY next = l->Flink;
    OPLOCK_SHARED_ENTRY *e = CONTAINING_RECORD(l, OPLOCK_SHARED_ENTRY, Links);
    RemoveEntryList(&e->Links);
    if (IoSetCancelRoutine(e->Irp, nullptr))
      InsertTailList(&shared, &e->Links);
    else
      ExFreePoolWithTag(e, OPLOCK_TAG);
    l = next;
  }

  move_list(&op->WaitingIrps, &waiters);
  detach_notify_irps_locked(op, &notifies);
  op->State = OPLOCK_STATE_NONE;
  op->TargetState = OPLOCK_STATE_NONE;
  op->ExclusiveFileObject = nullptr;
  op->ExclusiveProcess = nullptr;

  ExReleaseFastMutex(&op->Lock);

  if (excl_irp)
    finish_irp(excl_irp, STATUS_OPLOCK_HANDLE_CLOSED_, 0);

  while (!IsListEmpty(&shared)) {
    PLIST_ENTRY link = RemoveHeadList(&shared);
    OPLOCK_SHARED_ENTRY *e =
      CONTAINING_RECORD(link, OPLOCK_SHARED_ENTRY, Links);
    finish_irp(e->Irp, STATUS_OPLOCK_HANDLE_CLOSED_, 0);
    ExFreePoolWithTag(e, OPLOCK_TAG);
  }

  complete_detached_waiters(&waiters, &notifies);
  ExFreePoolWithTag(op, OPLOCK_TAG);
}

static NTSTATUS handle_break_ack(NONOPAQUE_OPLOCK *op, PIRP irp,
                                 ULONG requested_state, BOOLEAN close_pending,
                                 BOOLEAN new_style)
{
  LIST_ENTRY waiters, notifies;
  InitializeListHead(&waiters);
  InitializeListHead(&notifies);

  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  PFILE_OBJECT fo = stack->FileObject;

  ExAcquireFastMutex(&op->Lock);

  if (!(op->State & OPLOCK_STATE_BREAK_ACK_PENDING)) {
    ExReleaseFastMutex(&op->Lock);
    return finish_irp(irp, STATUS_INVALID_OPLOCK_PROTOCOL_, 0);
  }

  if (op->ExclusiveFileObject && fo && op->ExclusiveFileObject != fo) {
    ExReleaseFastMutex(&op->Lock);
    return finish_irp(irp, STATUS_INVALID_OPLOCK_PROTOCOL_, 0);
  }

  ULONG new_state = op->TargetState & requested_state;
  op->State &= ~OPLOCK_STATE_BREAK_ACK_PENDING;
  op->TargetState = OPLOCK_STATE_NONE;

  if (close_pending) {
    op->State = OPLOCK_STATE_BREAK_CLOSE_PENDING;
    op->ExclusiveFileObject = nullptr;
    op->ExclusiveProcess = nullptr;
  }
  else if (new_state & (OPLOCK_STATE_LEVEL_2 | OPLOCK_STATE_R)) {
    OPLOCK_SHARED_ENTRY *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e),
                                             OPLOCK_TAG);
    if (e) {
      e->Irp = irp;
      e->FileObject = fo;
      e->Process = IoGetRequestorProcess(irp);
      e->State = new_state;
      e->NewStyle = new_style;
      InsertTailList(&op->SharedList, &e->Links);
      op->State = new_state;
      op->ExclusiveFileObject = nullptr;
      op->ExclusiveProcess = nullptr;
      irp->Tail.Overlay.DriverContext[0] = op;
      IoMarkIrpPending(irp);
      IoSetCancelRoutine(irp, cancel_oplock_irp);

      if (irp->Cancel && IoSetCancelRoutine(irp, nullptr)) {
        RemoveEntryList(&e->Links);
        ExFreePoolWithTag(e, OPLOCK_TAG);
        recompute_shared_state_locked(op);
        move_list(&op->WaitingIrps, &waiters);
        detach_notify_irps_locked(op, &notifies);
        ExReleaseFastMutex(&op->Lock);
        complete_detached_waiters(&waiters, &notifies);
        return finish_irp(irp, STATUS_CANCELLED_, 0);
      }

      move_list(&op->WaitingIrps, &waiters);
      detach_notify_irps_locked(op, &notifies);
      ExReleaseFastMutex(&op->Lock);
      complete_detached_waiters(&waiters, &notifies);
      return STATUS_PENDING;
    }

    op->State = OPLOCK_STATE_NONE;
    op->ExclusiveFileObject = nullptr;
    op->ExclusiveProcess = nullptr;
  }
  else {
    op->State = OPLOCK_STATE_NONE;
    op->ExclusiveFileObject = nullptr;
    op->ExclusiveProcess = nullptr;
  }

  move_list(&op->WaitingIrps, &waiters);
  detach_notify_irps_locked(op, &notifies);
  ExReleaseFastMutex(&op->Lock);

  complete_detached_waiters(&waiters, &notifies);
  return finish_irp(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS grant_exclusive(NONOPAQUE_OPLOCK *op, PIRP irp,
                                ULONG open_count, ULONG state,
                                BOOLEAN new_style)
{
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);

  ExAcquireFastMutex(&op->Lock);

  if (open_count > 1 || op->ExclusiveIrp ||
      (op->State & (OPLOCK_STATE_ANY_GRANTED |
                    OPLOCK_STATE_BREAK_ACK_PENDING)) ||
      !IsListEmpty(&op->SharedList)) {
    ExReleaseFastMutex(&op->Lock);
    return finish_irp(irp, STATUS_OPLOCK_NOT_GRANTED_, 0);
  }

  op->State = state;
  op->TargetState = OPLOCK_STATE_NONE;
  op->ExclusiveIrp = irp;
  op->ExclusiveFileObject = stack->FileObject;
  op->ExclusiveProcess = IoGetRequestorProcess(irp);
  op->ExclusiveNewStyle = new_style;
  irp->Tail.Overlay.DriverContext[0] = op;
  IoMarkIrpPending(irp);
  IoSetCancelRoutine(irp, cancel_oplock_irp);

  if (irp->Cancel && IoSetCancelRoutine(irp, nullptr)) {
    op->ExclusiveIrp = nullptr;
    op->ExclusiveFileObject = nullptr;
    op->ExclusiveProcess = nullptr;
    op->ExclusiveNewStyle = FALSE;
    op->State = OPLOCK_STATE_NONE;
    ExReleaseFastMutex(&op->Lock);
    return finish_irp(irp, STATUS_CANCELLED_, 0);
  }

  ExReleaseFastMutex(&op->Lock);
  return STATUS_PENDING;
}

static NTSTATUS grant_shared(NONOPAQUE_OPLOCK *op, PIRP irp, ULONG state,
                             BOOLEAN new_style)
{
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  OPLOCK_SHARED_ENTRY *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e),
                                           OPLOCK_TAG);
  if (!e)
    return finish_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);

  ExAcquireFastMutex(&op->Lock);

  if (op->ExclusiveIrp ||
      (op->State & (OPLOCK_STATE_EXCLUSIVE | OPLOCK_STATE_BREAK_ACK_PENDING))) {
    ExReleaseFastMutex(&op->Lock);
    ExFreePoolWithTag(e, OPLOCK_TAG);
    return finish_irp(irp, STATUS_OPLOCK_NOT_GRANTED_, 0);
  }

  e->Irp = irp;
  e->FileObject = stack->FileObject;
  e->Process = IoGetRequestorProcess(irp);
  e->State = state;
  e->NewStyle = new_style;
  InsertTailList(&op->SharedList, &e->Links);
  op->State |= state;
  irp->Tail.Overlay.DriverContext[0] = op;
  IoMarkIrpPending(irp);
  IoSetCancelRoutine(irp, cancel_oplock_irp);

  if (irp->Cancel && IoSetCancelRoutine(irp, nullptr)) {
    RemoveEntryList(&e->Links);
    recompute_shared_state_locked(op);
    ExReleaseFastMutex(&op->Lock);
    ExFreePoolWithTag(e, OPLOCK_TAG);
    return finish_irp(irp, STATUS_CANCELLED_, 0);
  }

  ExReleaseFastMutex(&op->Lock);
  return STATUS_PENDING;
}

NTSTATUS NTAPI FsRtlOplockFsctrlEx(POPLOCK oplock, PIRP irp, ULONG open_count,
                                   ULONG flags)
{
  (void)flags;
  if (!oplock || !irp)
    return STATUS_INVALID_PARAMETER;

  ULONG code = fsctl_code(irp);
  NONOPAQUE_OPLOCK *op = get_or_create_oplock(oplock);
  if (!op)
    return finish_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);

  switch (code) {
    case FSCTL_REQUEST_OPLOCK_LEVEL_1:
      return grant_exclusive(op, irp, open_count, OPLOCK_STATE_LEVEL_1, FALSE);

    case FSCTL_REQUEST_BATCH_OPLOCK:
      return grant_exclusive(op, irp, open_count, OPLOCK_STATE_BATCH, FALSE);

    case FSCTL_REQUEST_FILTER_OPLOCK:
      return grant_exclusive(op, irp, open_count, OPLOCK_STATE_FILTER, FALSE);

    case FSCTL_REQUEST_OPLOCK_LEVEL_2:
      return grant_shared(op, irp, OPLOCK_STATE_LEVEL_2, FALSE);

    case FSCTL_REQUEST_OPLOCK: {
      PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
      ULONG in_len =
        FsRtlpParameters(stack)->FileSystemControl.InputBufferLength;
      const REQUEST_OPLOCK_INPUT_BUFFER_ *input =
        irp->AssociatedIrp.SystemBuffer;

      if (!input || in_len < sizeof(*input))
        return finish_irp(irp, STATUS_INVALID_PARAMETER, 0);

      if (input->Flags & REQUEST_OPLOCK_INPUT_FLAG_ACK) {
        BOOLEAN close_pending =
          (input->Flags & REQUEST_OPLOCK_INPUT_FLAG_COMPLETE_ACK_ON_CLOSE) != 0;
        ULONG ack_state = win7_level_to_state(input->RequestedOplockLevel);
        return handle_break_ack(op, irp, ack_state, close_pending, TRUE);
      }

      ULONG req_level = input->RequestedOplockLevel;
      ULONG req_state = win7_level_to_state(req_level);
      if (!req_state)
        return finish_irp(irp, STATUS_OPLOCK_NOT_GRANTED_, 0);

      if (req_level & OPLOCK_LEVEL_CACHE_WRITE)
        return grant_exclusive(op, irp, open_count, req_state, TRUE);

      return grant_shared(op, irp, req_state, TRUE);
    }

    case FSCTL_OPLOCK_BREAK_ACKNOWLEDGE:
      return handle_break_ack(op, irp, OPLOCK_STATE_LEVEL_2 | OPLOCK_STATE_R,
                              FALSE, FALSE);

    case FSCTL_OPBATCH_ACK_CLOSE_PENDING:
      return handle_break_ack(op, irp, OPLOCK_STATE_NONE, TRUE, FALSE);

    case FSCTL_OPLOCK_BREAK_ACK_NO_2:
      return handle_break_ack(op, irp, OPLOCK_STATE_NONE, FALSE, FALSE);

    case FSCTL_OPLOCK_BREAK_NOTIFY: {
      ExAcquireFastMutex(&op->Lock);

      if (!(op->State & OPLOCK_STATE_BREAK_ACK_PENDING)) {
        ExReleaseFastMutex(&op->Lock);
        return finish_irp(irp, STATUS_SUCCESS, 0);
      }

      irp->Tail.Overlay.DriverContext[0] = op;
      InsertTailList(&op->NotifyIrps, &irp->Tail.Overlay.ListEntry);
      IoMarkIrpPending(irp);
      IoSetCancelRoutine(irp, cancel_oplock_irp);

      if (irp->Cancel && IoSetCancelRoutine(irp, nullptr)) {
        RemoveEntryList(&irp->Tail.Overlay.ListEntry);
        InitializeListHead(&irp->Tail.Overlay.ListEntry);
        ExReleaseFastMutex(&op->Lock);
        return finish_irp(irp, STATUS_CANCELLED_, 0);
      }

      ExReleaseFastMutex(&op->Lock);
      return STATUS_PENDING;
    }

    default:
      return finish_irp(irp, STATUS_INVALID_DEVICE_REQUEST_, 0);
  }
}

NTSTATUS NTAPI FsRtlOplockFsctrl(POPLOCK oplock, PIRP irp, ULONG open_count)
{
  return FsRtlOplockFsctrlEx(oplock, irp, open_count, 0);
}

NTSTATUS NTAPI FsRtlCheckOplockEx2(POPLOCK oplock, PIRP irp, ULONG flags,
                                   ULONG flags2, PVOID context,
                                   PVOID wait_routine, PVOID prepost_routine,
                                   ULONG64 timeout, PVOID notify_context,
                                   PVOID notify_routine)
{
  (void)flags2;
  if (!oplock)
    return STATUS_SUCCESS;

  NONOPAQUE_OPLOCK *op = __atomic_load_n((NONOPAQUE_OPLOCK **)oplock,
                                         __ATOMIC_ACQUIRE);
  if (!op)
    return STATUS_SUCCESS;

  PFILE_OBJECT caller = nullptr;
  UCHAR major = IRP_MJ_CREATE;
  ULONG target = OPLOCK_STATE_NONE;

  if (irp) {
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    caller = stack->FileObject;
    major = stack->MajorFunction;
  }

  if (major == IRP_MJ_CLEANUP) {
    PIRP excl_irp = nullptr;
    LIST_ENTRY shared, waiters, notifies;
    InitializeListHead(&shared);
    InitializeListHead(&waiters);
    InitializeListHead(&notifies);

    ExAcquireFastMutex(&op->Lock);

    if (caller && op->ExclusiveFileObject == caller) {
      if (op->ExclusiveIrp && IoSetCancelRoutine(op->ExclusiveIrp, nullptr)) {
        excl_irp = op->ExclusiveIrp;
        op->ExclusiveIrp = nullptr;
      }

      op->ExclusiveFileObject = nullptr;
      op->ExclusiveProcess = nullptr;
      op->ExclusiveNewStyle = FALSE;
      op->State = OPLOCK_STATE_NONE;
      op->TargetState = OPLOCK_STATE_NONE;
      move_list(&op->WaitingIrps, &waiters);
      detach_notify_irps_locked(op, &notifies);
    }
    else if (caller) {
      for (PLIST_ENTRY l = op->SharedList.Flink; l != &op->SharedList;) {
        PLIST_ENTRY next = l->Flink;
        OPLOCK_SHARED_ENTRY *e =
          CONTAINING_RECORD(l, OPLOCK_SHARED_ENTRY, Links);
        if (e->FileObject == caller && IoSetCancelRoutine(e->Irp, nullptr)) {
          RemoveEntryList(&e->Links);
          InsertTailList(&shared, &e->Links);
        }
        l = next;
      }
      recompute_shared_state_locked(op);
    }

    ExReleaseFastMutex(&op->Lock);

    if (excl_irp)
      finish_irp(excl_irp, STATUS_OPLOCK_HANDLE_CLOSED_, 0);

    while (!IsListEmpty(&shared)) {
      PLIST_ENTRY link = RemoveHeadList(&shared);
      OPLOCK_SHARED_ENTRY *e =
        CONTAINING_RECORD(link, OPLOCK_SHARED_ENTRY, Links);
      finish_irp(e->Irp, STATUS_OPLOCK_HANDLE_CLOSED_, 0);
      ExFreePoolWithTag(e, OPLOCK_TAG);
    }

    complete_detached_waiters(&waiters, &notifies);
    return STATUS_SUCCESS;
  }

  if (major == IRP_MJ_READ || major == IRP_MJ_FLUSH_BUFFERS) {
    if (!(op->State & (OPLOCK_STATE_EXCLUSIVE |
                       OPLOCK_STATE_BREAK_ACK_PENDING))) {
      return STATUS_SUCCESS;
    }
    target = OPLOCK_STATE_LEVEL_2 | OPLOCK_STATE_R;
  }
  else if (major == IRP_MJ_CREATE) {
    if (irp) {
      PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
      ULONG options = FsRtlpParameters(stack)->Create.Options;
      if (options & FILE_COMPLETE_IF_OPLOCKED_)
        flags |= OPLOCK_FLAG_COMPLETE_IF_OPLOCKED;
    }
    target = OPLOCK_STATE_LEVEL_2 | OPLOCK_STATE_R;
  }
  else {
    target = OPLOCK_STATE_NONE;
  }

  return break_oplock_internal(op, caller, irp, target, flags, context,
                               (POPLOCK_WAIT_COMPLETE_ROUTINE)wait_routine,
                               (POPLOCK_FS_PREPOST_IRP)prepost_routine,
                               timeout, notify_context,
                               (POPLOCK_NOTIFY_ROUTINE)notify_routine);
}

NTSTATUS NTAPI FsRtlCheckOplockEx(POPLOCK oplock, PIRP irp, ULONG flags,
                                  PVOID context, PVOID wait_routine,
                                  PVOID prepost_routine)
{
  return FsRtlCheckOplockEx2(oplock, irp, flags, 0, context, wait_routine,
                             prepost_routine, 0, nullptr, nullptr);
}

NTSTATUS NTAPI FsRtlCheckOplock(POPLOCK oplock, PIRP irp, PVOID context,
                                PVOID wait_routine, PVOID prepost_routine)
{
  if (!oplock || !*oplock)
    return STATUS_SUCCESS;

  return FsRtlCheckOplockEx2(oplock, irp, 0, 0, context, wait_routine,
                             prepost_routine, 0, nullptr, nullptr);
}

NTSTATUS NTAPI FsRtlCheckOplockForFsFilterCallback(POPLOCK oplock,
                                                   PVOID callback_data,
                                                   ULONG flags,
                                                   PVOID notify_routine)
{
  if (flags & ~OPLOCK_FLAG_IGNORE_OPLOCK_KEYS)
    return STATUS_INVALID_PARAMETER;

  if (!oplock || !callback_data)
    return STATUS_SUCCESS;

  NONOPAQUE_OPLOCK *op = __atomic_load_n((NONOPAQUE_OPLOCK **)oplock,
                                         __ATOMIC_ACQUIRE);
  if (!op)
    return STATUS_SUCCESS;

  PFS_FILTER_CALLBACK_DATA data = callback_data;
  ULONG target = OPLOCK_STATE_R;

  if (data->Operation == FS_FILTER_ACQUIRE_FOR_SECTION_SYNCHRONIZATION) {
    ULONG prot =
      data->Parameters.AcquireForSectionSynchronization.PageProtection;
    if (prot & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE |
                PAGE_EXECUTE_WRITECOPY)) {
      target = OPLOCK_STATE_NONE;
    }
  }
  else if (data->Operation == FS_FILTER_ACQUIRE_FOR_CC_FLUSH ||
           data->Operation == FS_FILTER_ACQUIRE_FOR_MOD_WRITE) {
    return STATUS_SUCCESS;
  }

  return break_oplock_internal(op, data->FileObject, nullptr, target, flags,
                               nullptr, nullptr, nullptr, 0, nullptr,
                               (POPLOCK_NOTIFY_ROUTINE)notify_routine);
}

NTSTATUS NTAPI FsRtlOplockBreakH2(POPLOCK oplock, PIRP irp, ULONG flags,
                                  ULONG flags2, PVOID context,
                                  PVOID wait_routine, PVOID prepost_routine,
                                  PVOID grant_routine, PVOID grant_context)
{
  (void)flags2;
  if (!oplock)
    return STATUS_SUCCESS;

  NONOPAQUE_OPLOCK *op = __atomic_load_n((NONOPAQUE_OPLOCK **)oplock,
                                         __ATOMIC_ACQUIRE);
  if (!op) {
    if (grant_routine)
      ((POPLOCK_GRANT_ROUTINE)grant_routine)(grant_context, STATUS_SUCCESS);
    return STATUS_SUCCESS;
  }

  ULONG state = __atomic_load_n(&op->State, __ATOMIC_ACQUIRE);
  if (!(state & (OPLOCK_STATE_HANDLE_CACHING |
                 OPLOCK_STATE_BREAK_ACK_PENDING))) {
    if (grant_routine)
      ((POPLOCK_GRANT_ROUTINE)grant_routine)(grant_context, STATUS_SUCCESS);
    return STATUS_SUCCESS;
  }

  PFILE_OBJECT caller = irp ? IoGetCurrentIrpStackLocation(irp)->FileObject
                            : nullptr;
  NTSTATUS status = break_oplock_internal(
    op, caller, irp, OPLOCK_STATE_R, flags, context,
    (POPLOCK_WAIT_COMPLETE_ROUTINE)wait_routine,
    (POPLOCK_FS_PREPOST_IRP)prepost_routine, 0, nullptr, nullptr
  );

  if (status == STATUS_SUCCESS && grant_routine)
    ((POPLOCK_GRANT_ROUTINE)grant_routine)(grant_context, status);

  return status;
}

NTSTATUS NTAPI FsRtlOplockBreakH(POPLOCK oplock, PIRP irp, ULONG flags,
                                 PVOID context, PVOID wait_routine,
                                 PVOID prepost_routine)
{
  return FsRtlOplockBreakH2(oplock, irp, flags, 0, context, wait_routine,
                            prepost_routine, nullptr, nullptr);
}

NTSTATUS NTAPI FsRtlOplockBreakToNoneEx(POPLOCK oplock, PIRP irp, ULONG flags,
                                        PVOID context, PVOID wait_routine,
                                        PVOID prepost_routine)
{
  if (flags & OPLOCK_FLAG_PARENT_OBJECT)
    return STATUS_INVALID_PARAMETER;

  if (!oplock)
    return STATUS_SUCCESS;

  NONOPAQUE_OPLOCK *op = __atomic_load_n((NONOPAQUE_OPLOCK **)oplock,
                                         __ATOMIC_ACQUIRE);
  if (!op)
    return STATUS_SUCCESS;

  PFILE_OBJECT caller = irp ? IoGetCurrentIrpStackLocation(irp)->FileObject
                            : nullptr;
  return break_oplock_internal(op, caller, irp, OPLOCK_STATE_NONE,
                               flags | OPLOCK_FLAG_IGNORE_OPLOCK_KEYS, context,
                               (POPLOCK_WAIT_COMPLETE_ROUTINE)wait_routine,
                               (POPLOCK_FS_PREPOST_IRP)prepost_routine, 0,
                               nullptr, nullptr);
}

NTSTATUS NTAPI FsRtlOplockBreakToNone(POPLOCK oplock, PIO_STACK_LOCATION stack,
                                      PIRP irp, PVOID context,
                                      PVOID wait_routine, PVOID prepost_routine)
{
  if (!oplock || !*oplock)
    return STATUS_SUCCESS;

  ULONG flags = 0;
  PIO_STACK_LOCATION loc = stack ? stack
                                 : (irp ? IoGetCurrentIrpStackLocation(irp)
                                        : nullptr);
  if (loc && loc->MajorFunction == IRP_MJ_CREATE) {
    ULONG options = FsRtlpParameters(loc)->Create.Options;
    if (options & FILE_COMPLETE_IF_OPLOCKED_)
      flags |= OPLOCK_FLAG_COMPLETE_IF_OPLOCKED;
  }

  return FsRtlOplockBreakToNoneEx(oplock, irp, flags, context, wait_routine,
                                  prepost_routine);
}

BOOLEAN NTAPI FsRtlOplockIsFastIoPossible(POPLOCK oplock)
{
  if (!oplock)
    return TRUE;

  NONOPAQUE_OPLOCK *op = __atomic_load_n((NONOPAQUE_OPLOCK **)oplock,
                                         __ATOMIC_ACQUIRE);
  if (!op)
    return TRUE;

  ULONG state = __atomic_load_n(&op->State, __ATOMIC_ACQUIRE);
  return (state & (OPLOCK_STATE_LEVEL_2 | OPLOCK_STATE_R |
                   OPLOCK_STATE_BREAK_ACK_PENDING)) == 0;
}

BOOLEAN NTAPI FsRtlCurrentBatchOplock(POPLOCK oplock)
{
  if (!oplock)
    return FALSE;

  NONOPAQUE_OPLOCK *op = __atomic_load_n((NONOPAQUE_OPLOCK **)oplock,
                                         __ATOMIC_ACQUIRE);
  if (!op)
    return FALSE;

  ULONG state = __atomic_load_n(&op->State, __ATOMIC_ACQUIRE);
  return (state & OPLOCK_STATE_HANDLE_CACHING) != 0;
}

BOOLEAN NTAPI FsRtlCurrentOplock(POPLOCK oplock)
{
  if (!oplock)
    return FALSE;

  NONOPAQUE_OPLOCK *op = __atomic_load_n((NONOPAQUE_OPLOCK **)oplock,
                                         __ATOMIC_ACQUIRE);
  if (!op)
    return FALSE;

  ULONG state = __atomic_load_n(&op->State, __ATOMIC_ACQUIRE);
  return (state & OPLOCK_STATE_ANY_GRANTED) != 0;
}

BOOLEAN NTAPI FsRtlCurrentOplockH(POPLOCK oplock)
{
  if (!oplock)
    return FALSE;

  NONOPAQUE_OPLOCK *op = __atomic_load_n((NONOPAQUE_OPLOCK **)oplock,
                                         __ATOMIC_ACQUIRE);
  if (!op)
    return FALSE;

  ULONG state = __atomic_load_n(&op->State, __ATOMIC_ACQUIRE);
  return (state & OPLOCK_STATE_H) != 0;
}

BOOLEAN NTAPI FsRtlOplockIsSharedRequest(PIRP irp)
{
  ULONG code = fsctl_code(irp);
  if (code == FSCTL_REQUEST_OPLOCK) {
    const ULONG *buf = irp->AssociatedIrp.SystemBuffer;
    return buf && !(buf[1] & OPLOCK_LEVEL_CACHE_WRITE);
  }

  return code == FSCTL_REQUEST_OPLOCK_LEVEL_2;
}

BOOLEAN NTAPI FsRtlOplockKeysEqual(PFILE_OBJECT a, PFILE_OBJECT b)
{
  return a == b;
}

PEPROCESS NTAPI FsRtlOplockGetAnyBreakOwnerProcess(POPLOCK oplock)
{
  if (!oplock)
    return nullptr;

  NONOPAQUE_OPLOCK *op = __atomic_load_n((NONOPAQUE_OPLOCK **)oplock,
                                         __ATOMIC_ACQUIRE);
  if (!op)
    return nullptr;

  PEPROCESS owner = nullptr;
  ExAcquireFastMutex(&op->Lock);

  if (op->ExclusiveProcess) {
    owner = op->ExclusiveProcess;
  }
  else if (!IsListEmpty(&op->SharedList)) {
    OPLOCK_SHARED_ENTRY *e =
      CONTAINING_RECORD(op->SharedList.Flink, OPLOCK_SHARED_ENTRY, Links);
    owner = e->Process;
  }

  if (owner)
    ObReferenceObject(owner);

  ExReleaseFastMutex(&op->Lock);
  return owner;
}
