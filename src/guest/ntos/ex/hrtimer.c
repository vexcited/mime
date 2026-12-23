#include "../ntos.h"

void KiInsertTimer(PKTIMER timer, ULONG64 due);

typedef void(NTAPI *PEXT_CALLBACK)(PVOID timer, PVOID context);
typedef void(NTAPI *PEXT_DELETE_CALLBACK)(PVOID context);

/* the parameters of the wdk, their version 0. */
typedef struct _EXT_SET_PARAMETERS {
    ULONG Version;
    ULONG Reserved;
    LONGLONG NoWakeTolerance;
} EXT_SET_PARAMETERS, *PEXT_SET_PARAMETERS;

typedef struct _EXT_DELETE_PARAMETERS {
    ULONG Version;
    ULONG Reserved;
    PEXT_DELETE_CALLBACK DeleteCallback;
    PVOID DeleteContext;
} EXT_DELETE_PARAMETERS, *PEXT_DELETE_PARAMETERS;

#define EX_TIMER_HIGH_RESOLUTION 0x4
#define EX_TIMER_NOTIFICATION 0x80000000u
#define EX_TIMER_IR 0x2
#define EX_TIMER_VALID 0x8000000Eu

#define TIMER2_MINIMUM_PERIOD 5000 /* KeMinimumIncrement, the finest resolution there is. */

/*
 * the timers of KeInitializeTimer2, in the 0x88 bytes windows' KTIMER2 has: a KTIMER whose header is the timer's own,
 * of type 24 or 25 so it can be waited on, on the timer list of the clock. when it expires the clock hands it to
 * KiTimer2Expired, which sets the next period and queues its callback for a dpc.
 */
typedef struct _KI_TIMER2 {
    KTIMER Timer;
    PEXT_CALLBACK Callback;
    PVOID Context;
    ULONG64 Period; /* 100 ns, 0 for a one shot timer. */
    LIST_ENTRY PendingEntry; /* on g_pending while its callback waits for the dpc, Flink null otherwise. */
    PEXT_DELETE_CALLBACK DeleteCallback;
    PVOID DeleteContext;
    ULONG Attributes;
    BOOLEAN Disabled;     /* deleted: it is never set again. */
    BOOLEAN Finalize;     /* deleted while set or pending: its last expiry or callback frees it. */
    BOOLEAN InCallback;   /* the dpc runs its callback now. */
    BOOLEAN Ex;           /* allocated by ExAllocateTimer, a KI_EX_TIMER. */
} KI_TIMER2, *PKI_TIMER2;
MIME_STATIC_ASSERT(sizeof(KI_TIMER2) <= 0x88, "KTIMER2");

/* the timer of ExAllocateTimer, from the pool: windows marks it with a cookie that its deletion flips. */
typedef struct _KI_EX_TIMER {
    KI_TIMER2 Timer;
    PKEVENT Deleted; /* the event an ExDeleteTimer that waits sleeps on until the timer is gone. */
    UCHAR Cookie;
} KI_EX_TIMER, *PKI_EX_TIMER;

static LIST_ENTRY g_pending = {&g_pending, &g_pending};
static KDPC g_dpc;
static UCHAR g_cookie;

static BOOLEAN timer2_set(PKI_TIMER2 t)
{
    return t->Timer.TimerListEntry.Flink != nullptr;
}

static BOOLEAN timer2_pending(PKI_TIMER2 t)
{
    return t->PendingEntry.Flink != nullptr;
}

static void initialize_timer2(PKI_TIMER2 t, PEXT_CALLBACK callback, PVOID context, ULONG attributes)
{
    memset(t, 0, sizeof(*t));
    t->Timer.Header.Type = attributes & EX_TIMER_NOTIFICATION ? KI_TIMER2_NOTIFICATION_OBJECT
                                                              : KI_TIMER2_SYNCHRONIZATION_OBJECT;
    t->Timer.Header.Size = sizeof(KI_TIMER2) / sizeof(LONG);
    InitializeListHead(&t->Timer.Header.WaitListHead);
    t->Callback = callback;
    t->Context = context;
    t->Attributes = attributes;
}

/* dispatcher lock held: what is left to do once nothing holds the timer, at dispatch level. */
static void finalize_timer2(PKI_TIMER2 t)
{
    PEXT_DELETE_CALLBACK callback = t->DeleteCallback;
    PVOID context = t->DeleteContext;
    t->Finalize = FALSE;
    if (callback)
        callback(context);
    if (t->Ex) {
        PKI_EX_TIMER ex = CONTAINING_RECORD(t, KI_EX_TIMER, Timer);
        PKEVENT deleted = ex->Deleted;
        ex->Cookie = (UCHAR)~g_cookie;
        ExFreePool(ex);
        if (deleted)
            KeSetEvent(deleted, 0, FALSE);
    }
}

static void NTAPI timer2_dpc(PKDPC dpc, PVOID context, PVOID arg1, PVOID arg2)
{
    ULONG64 s = KiAcquireDispatcherLock();
    while (!IsListEmpty(&g_pending)) {
        PKI_TIMER2 t = CONTAINING_RECORD(RemoveHeadList(&g_pending), KI_TIMER2, PendingEntry);
        t->PendingEntry.Flink = nullptr;
        if (t->Callback) {
            t->InCallback = TRUE;
            KiReleaseDispatcherLock(s);
            KiInvokeCallback4((PVOID)t->Callback, FALSE, (ULONG_PTR)t,
                              (ULONG_PTR)t->Context, 0, 0);
            s = KiAcquireDispatcherLock();
            t->InCallback = FALSE;
        }
        if (t->Finalize && !timer2_set(t) && !timer2_pending(t))
            finalize_timer2(t);
    }
    KiReleaseDispatcherLock(s);
}

/* dispatcher lock held, from the clock: the timer left the list and its waiters are woken. */
void KiTimer2Expired(PKTIMER timer, ULONG64 now)
{
    PKI_TIMER2 t = CONTAINING_RECORD(timer, KI_TIMER2, Timer);
    if (t->Period && !t->Disabled) {
        ULONG64 next = (ULONG64)timer->DueTime.QuadPart + t->Period;
        KiInsertTimer(timer, next > now ? next : now + t->Period);
    }
    if ((t->Callback || t->Finalize) && !timer2_pending(t)) {
        InsertTailList(&g_pending, &t->PendingEntry);
        KeInsertQueueDpc(&g_dpc, nullptr, nullptr);
    }
}

/* dispatcher lock held: whether it was set or its callback was waiting, and neither is so any more. */
static BOOLEAN cancel_timer2(PKI_TIMER2 t)
{
    BOOLEAN cancelled = FALSE;
    if (timer2_set(t)) {
        KiRemoveTimer(&t->Timer);
        cancelled = TRUE;
    }
    if (timer2_pending(t)) {
        RemoveEntryList(&t->PendingEntry);
        t->PendingEntry.Flink = nullptr;
        cancelled = TRUE;
    }
    return cancelled;
}

static BOOLEAN set_timer2(PKI_TIMER2 t, LONGLONG due, ULONG64 period, PEXT_SET_PARAMETERS parameters)
{
    (void)parameters; /* the tolerance only lets windows coalesce, every timer here fires when due. */
    if (period && period < TIMER2_MINIMUM_PERIOD)
        period = TIMER2_MINIMUM_PERIOD;
    ULONG64 now = KiQueryInterruptTime();
    ULONG64 at;
    if (due < 0)
        at = now + (ULONG64)-due;
    else
        at = (ULONG64)due > KeBootFiletime ? (ULONG64)due - KeBootFiletime : now;
    ULONG64 s = KiAcquireDispatcherLock();
    if (t->Disabled) {
        KiReleaseDispatcherLock(s);
        return FALSE;
    }
    if (!g_dpc.DeferredRoutine)
        KeInitializeDpc(&g_dpc, timer2_dpc, nullptr);
    BOOLEAN was_set = timer2_set(t);
    t->Period = period;
    t->Timer.Header.SignalState = 0;
    KiInsertTimer(&t->Timer, at);
    KiReleaseDispatcherLock(s);
    return was_set;
}

void NTAPI KeInitializeTimer2(PVOID timer, PEXT_CALLBACK callback, PVOID context, ULONG attributes)
{
    initialize_timer2(timer, callback, context, attributes);
}

BOOLEAN NTAPI KeSetTimer2(PVOID timer, LONGLONG due, LONGLONG period, PEXT_SET_PARAMETERS parameters)
{
    return set_timer2(timer, due, (ULONG64)period, parameters);
}

BOOLEAN NTAPI KeCancelTimer2(PVOID timer)
{
    ULONG64 s = KiAcquireDispatcherLock();
    BOOLEAN cancelled = cancel_timer2(timer);
    KiReleaseDispatcherLock(s);
    return cancelled;
}

static void check_ex_timer(PKI_EX_TIMER ex)
{
    if (ex->Cookie != g_cookie)
        KeBugCheckEx(0xC6, (ULONG_PTR)ex, 1, KiCurrentThread()->PreviousMode, 0); /* DRIVER_CAUGHT_MODIFYING_FREED_POOL. */
}

static BOOLEAN valid_attributes(ULONG attributes)
{
    if ((attributes & EX_TIMER_VALID) != attributes)
        return FALSE;
    ULONG kind = attributes & 0xE;
    return kind == 0 || kind == 2 || kind == 4 || kind == 6 || kind == 8 || kind == 12;
}

PVOID NTAPI ExAllocateTimer(PEXT_CALLBACK callback, PVOID context, ULONG attributes)
{
    /* TIMER_EXPIRED_INVALID_ATTRIBUTES: the timers of interrupt resiliency are the kernel's own. */
    if (attributes & EX_TIMER_IR || !valid_attributes(attributes))
        KeBugCheckEx(0xC7, 9, 0, attributes, 0);
    PKI_EX_TIMER ex = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ex), KI_TAG('E', 'x', 'T', 'm'));
    if (!ex)
        return nullptr;
    initialize_timer2(&ex->Timer, callback, context, attributes);
    ex->Timer.Ex = TRUE;
    ex->Deleted = nullptr;
    if (!g_cookie)
        g_cookie = (UCHAR)(HalReadCounter() | 1);
    ex->Cookie = g_cookie;
    return &ex->Timer;
}

BOOLEAN NTAPI ExSetTimer(PVOID timer, LONGLONG due, LONGLONG period, PEXT_SET_PARAMETERS parameters)
{
    PKI_TIMER2 t = timer;
    if (due > 0 && t->Attributes & EX_TIMER_HIGH_RESOLUTION)
        KeBugCheckEx(0xC7, 9, 2, (ULONG_PTR)&due, 0);
    if (period < 0)
        KeBugCheckEx(0xC7, 9, 4, (ULONG_PTR)&period, 0);
    if (parameters && (parameters->Version || parameters->NoWakeTolerance < -1))
        KeBugCheckEx(0xC7, 9, 1, (ULONG_PTR)parameters, 0);
    check_ex_timer(CONTAINING_RECORD(t, KI_EX_TIMER, Timer));
    return set_timer2(t, due, (ULONG64)period, parameters);
}

BOOLEAN NTAPI ExCancelTimer(PVOID timer, PVOID parameters)
{
    (void)parameters;
    check_ex_timer(CONTAINING_RECORD((PKI_TIMER2)timer, KI_EX_TIMER, Timer));
    return KeCancelTimer2(timer);
}

/*
 * the timer is never set again. cancel takes it off the clock and drops a callback not yet run, otherwise a set timer
 * expires once more and is freed after. the delete callback runs and the memory goes once nothing holds it, and wait
 * stays until then.
 */
BOOLEAN NTAPI ExDeleteTimer(PVOID timer, BOOLEAN cancel, BOOLEAN wait, PEXT_DELETE_PARAMETERS parameters)
{
    PKI_TIMER2 t = timer;
    PKI_EX_TIMER ex = CONTAINING_RECORD(t, KI_EX_TIMER, Timer);
    check_ex_timer(ex);
    if (parameters && parameters->Version)
        KeBugCheckEx(0xC7, 9, 1, parameters->Version, 0);
    KEVENT deleted;
    KeInitializeEvent(&deleted, NotificationEvent, FALSE);
    ULONG64 s = KiAcquireDispatcherLock();
    if (parameters) {
        t->DeleteCallback = parameters->DeleteCallback;
        t->DeleteContext = parameters->DeleteContext;
    }
    t->Disabled = TRUE;
    t->Period = 0;
    BOOLEAN cancelled = cancel ? cancel_timer2(t) : FALSE;
    BOOLEAN later = timer2_set(t) || timer2_pending(t) || t->InCallback;
    /* a callback that deletes its own timer cannot wait for itself to end. */
    BOOLEAN sleep = later && wait && !t->InCallback && KiCurrentIrql() < DISPATCH_LEVEL;
    if (later) {
        t->Finalize = TRUE;
        if (sleep)
            ex->Deleted = &deleted;
    }
    KiReleaseDispatcherLock(s);
    if (!later) {
        KIRQL irql = KfRaiseIrql(DISPATCH_LEVEL);
        finalize_timer2(t);
        KeLowerIrql(irql);
    } else if (sleep) {
        KeWaitForSingleObject(&deleted, Executive, KernelMode, FALSE, nullptr);
    }
    return cancelled;
}

/*
 * a dpc timer that may be late by its tolerance, which lets windows fire it with others. here it fires when due, which
 * is within what the caller allowed.
 */
BOOLEAN NTAPI KeSetCoalescableTimer(PKTIMER timer, LARGE_INTEGER due, ULONG period, ULONG tolerable_delay, PKDPC dpc)
{
    (void)tolerable_delay;
    return KeSetTimerEx(timer, due, (LONG)period, dpc);
}
