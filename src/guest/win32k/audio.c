/*
 * audio output streams. a stream is one physically contiguous block of memory
 * mapped in the process and handed to the host, which plays the frames the
 * process writes there, see mime/audio.h. nothing here runs per buffer: the
 * process and the host's output callback only move the header counters.
 * a closed stream's memory stays mapped for the process's next stream, since
 * views are only unmapped with the process.
 */
#include "win32k.h"

#include <mime/audio.h>

typedef struct AUDIO_TIMER {
  KTIMER Timer;
  KDPC Dpc;
  KSPIN_LOCK Lock;
  PKEVENT Event;
  ULONG PeriodHns;
  BOOLEAN Running;
  BOOLEAN Armed;
  volatile LONG Refs;
} AUDIO_TIMER;

typedef struct AUDIO_SLOT {
  PVOID Kernel;
  ULONG64 Pa;
  PVOID Section;
  PVOID User;
  ULONG Stream; /* the host stream, 0 while not open. */
  BOOLEAN InUse;
  BOOLEAN Loopback;
  AUDIO_TIMER *Timer;
} AUDIO_SLOT;

typedef struct W32AUDIO {
  AUDIO_SLOT Slots[MIME_AUDIO_MAX_STREAMS];
} W32AUDIO;

static void audio_timer_release(AUDIO_TIMER *t)
{
  if (__atomic_sub_fetch(&t->Refs, 1, __ATOMIC_ACQ_REL) == 0)
    W32Free(t);
}

static void NTAPI audio_event_dpc(PKDPC dpc, PVOID ctx, PVOID a1, PVOID a2)
{
  (void)dpc;
  (void)a1;
  (void)a2;
  AUDIO_TIMER *t = ctx;
  BOOLEAN release_ref = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&t->Lock, &irql);
  if (t->Running && t->Event) {
    KeSetEvent(t->Event, IO_NO_INCREMENT, FALSE);
    LARGE_INTEGER due;
    due.QuadPart = -(LONGLONG)t->PeriodHns;
    KeSetTimer(&t->Timer, due, &t->Dpc);
  }
  else {
    t->Armed = FALSE;
    release_ref = TRUE;
  }
  KeReleaseSpinLock(&t->Lock, irql);
  if (release_ref)
    audio_timer_release(t);
}

static void start_event_timer(AUDIO_SLOT *s)
{
  AUDIO_TIMER *t = s->Timer;
  if (!t)
    return;
  KIRQL irql;
  KeAcquireSpinLock(&t->Lock, &irql);
  if (t->Event) {
    t->Running = TRUE;
    if (!t->Armed) {
      t->Armed = TRUE;
      __atomic_add_fetch(&t->Refs, 1, __ATOMIC_RELAXED);
      LARGE_INTEGER due;
      due.QuadPart = -(LONGLONG)t->PeriodHns;
      KeSetTimer(&t->Timer, due, &t->Dpc);
    }
  }
  KeReleaseSpinLock(&t->Lock, irql);
}

static void stop_event_timer(AUDIO_SLOT *s, BOOLEAN drop_event)
{
  AUDIO_TIMER *t = s->Timer;
  if (!t)
    return;
  PKEVENT ev = nullptr;
  BOOLEAN canceled = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&t->Lock, &irql);
  t->Running = FALSE;
  if (drop_event) {
    ev = t->Event;
    t->Event = nullptr;
  }
  if (t->Armed && KeCancelTimer(&t->Timer)) {
    t->Armed = FALSE;
    canceled = TRUE;
  }
  KeReleaseSpinLock(&t->Lock, irql);
  if (ev)
    ObDereferenceObject(ev);
  if (canceled)
    audio_timer_release(t);
  if (drop_event) {
    s->Timer = nullptr;
    audio_timer_release(t);
  }
}

static NTSTATUS set_event_timer(AUDIO_SLOT *s)
{
  MimeAudioHeader *hdr = s->Kernel;
  HANDLE h = (HANDLE)(ULONG_PTR)hdr->event_handle;
  ULONG period_hns = hdr->period_hns ? hdr->period_hns : 100000u;
  if (period_hns < 10000u)
    period_hns = 10000u;
  if (period_hns > 10000000u)
    period_hns = 10000000u;

  PVOID obj = nullptr;
  NTSTATUS status = ObReferenceObjectByHandle(
    h, EVENT_MODIFY_STATE, ExEventObjectType, UserMode, &obj, nullptr
  );
  if (!NT_SUCCESS(status))
    return status;

  AUDIO_TIMER *t = s->Timer;
  if (!t) {
    t = W32Alloc(sizeof(*t));
    if (!t) {
      ObDereferenceObject(obj);
      return STATUS_NO_MEMORY;
    }
    memset(t, 0, sizeof(*t));
    KeInitializeTimerEx(&t->Timer, NotificationTimer);
    KeInitializeDpc(&t->Dpc, audio_event_dpc, t);
    KeInitializeSpinLock(&t->Lock);
    t->Refs = 1;
    s->Timer = t;
  }

  PKEVENT old = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&t->Lock, &irql);
  old = t->Event;
  t->Event = (PKEVENT)obj;
  t->PeriodHns = period_hns;
  KeReleaseSpinLock(&t->Lock, irql);
  if (old)
    ObDereferenceObject(old);
  return STATUS_SUCCESS;
}

static void free_slot(AUDIO_SLOT *s)
{
    stop_event_timer(s, TRUE);
    if (s->Section)
        ObDereferenceObject(s->Section);
    if (s->Kernel)
        MmFreeContiguousPages(s->Kernel, MIME_AUDIO_STREAM_SIZE);
    memset(s, 0, sizeof(*s));
}

static NTSTATUS alloc_slot(AUDIO_SLOT *s)
{
    s->Kernel = MmAllocateContiguousPages(MIME_AUDIO_STREAM_SIZE);
    if (!s->Kernel)
        return STATUS_NO_MEMORY;
    s->Pa = (ULONG64)MmGetPhysicalAddress(s->Kernel).QuadPart;
    NTSTATUS status = MmCreatePhysicalSection(s->Pa, MIME_AUDIO_STREAM_SIZE, &s->Section);
    if (NT_SUCCESS(status))
        status = MmMapSharedSectionUser(s->Section, PsGetCurrentProcess(), &s->User, TRUE);
    if (!NT_SUCCESS(status))
        free_slot(s);
    return status;
}

static void close_stream(AUDIO_SLOT *s)
{
    if (s->Stream)
        HalMimeHypercallUnlocked(MIME_HC_AUDIO_CLOSE, s->Stream, 0, 0, 0, 0, 0, nullptr);
    s->Stream = 0;
}

static NTSTATUS copy_user_ptr(PVOID *dst, PVOID value)
{
    if (PsGetProcessWow64Process(PsGetCurrentProcess())) {
        ULONG v32 = (ULONG)(ULONG_PTR)value;
        return MimeCopyToUser(dst, &v32, sizeof(v32));
    }
    return MimeCopyToUser(dst, &value, sizeof(value));
}

NTSTATUS NTAPI NtGdiMimeAudioCreate(PVOID *base, PULONG index)
{
    NTSTATUS status = STATUS_SUCCESS;
    UserEnter();
    W32PROCESS *p = W32GetProcess();
    if (p && !p->Audio) {
        p->Audio = W32Alloc(sizeof(W32AUDIO));
        if (p->Audio)
            memset(p->Audio, 0, sizeof(W32AUDIO));
    }
    W32AUDIO *a = p ? p->Audio : nullptr;
    ULONG i = 0;
    if (!a)
        status = STATUS_NO_MEMORY;
    else {
        while (i < MIME_AUDIO_MAX_STREAMS && a->Slots[i].InUse)
            i++;
        if (i == MIME_AUDIO_MAX_STREAMS)
            status = STATUS_INSUFFICIENT_RESOURCES;
        else if (!a->Slots[i].User)
            status = alloc_slot(&a->Slots[i]);
    }
    PVOID user = nullptr;
    if (NT_SUCCESS(status)) {
        AUDIO_SLOT *s = &a->Slots[i];
        memset(s->Kernel, 0, MIME_AUDIO_HEADER_SIZE);
        s->InUse = TRUE;
        user = s->User;
    }
    UserLeave();
    if (!NT_SUCCESS(status))
        return status;
    if (!NT_SUCCESS(copy_user_ptr(base, user)) || !NT_SUCCESS(MimeCopyToUser(index, &i, sizeof(i))))
        return STATUS_ACCESS_VIOLATION;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiMimeAudioControl(ULONG index, ULONG op)
{
    NTSTATUS status = STATUS_SUCCESS;
    UserEnter();
    W32PROCESS *p = W32GetProcess();
    W32AUDIO *a = p ? p->Audio : nullptr;
    AUDIO_SLOT *s = a && index < MIME_AUDIO_MAX_STREAMS && a->Slots[index].InUse ? &a->Slots[index] : nullptr;
    if (!s) {
        status = STATUS_INVALID_HANDLE;
    } else if (op == MIME_AUDIO_OPEN) {
        ULONG64 stream = 0;
        close_stream(s);
        s->Loopback = FALSE;
        /* the host plays the stream as the program's own, which it tells by its image. */
        ULONG chars = p->ImageChars;
        PWCHAR image = chars ? MmAllocateContiguousPages(sizeof(p->ImagePath)) : nullptr;
        if (image)
            memcpy(image, p->ImagePath, chars * sizeof(WCHAR));
        ULONG64 result = HalMimeHypercall(MIME_HC_AUDIO_OPEN, s->Pa, MIME_AUDIO_STREAM_SIZE, (ULONG_PTR)p->Pid,
                                          image ? (ULONG64)MmGetPhysicalAddress(image).QuadPart : 0, image ? chars : 0, 0,
                                          &stream);
        if (image)
            MmFreeContiguousPages(image, sizeof(p->ImagePath));
        if (result == MIME_HC_STATUS_OK)
            s->Stream = (ULONG)stream;
        else
            status = result == MIME_HC_STATUS_UNSUPPORTED ? STATUS_NOT_SUPPORTED
                     : result == MIME_HC_STATUS_NOT_FOUND ? STATUS_NO_SUCH_DEVICE
                                                          : STATUS_DEVICE_NOT_READY;
    } else if (op == MIME_AUDIO_OPEN_LOOPBACK) {
        close_stream(s);
        s->Loopback = TRUE;
    } else if (op == MIME_AUDIO_SET_EVENT) {
        status = set_event_timer(s);
    } else if (op == MIME_AUDIO_START) {
        if (!s->Loopback) {
            if (!s->Stream ||
                HalMimeHypercall(MIME_HC_AUDIO_START, s->Stream, 1, 0, 0, 0, 0, nullptr) != MIME_HC_STATUS_OK)
                status = STATUS_DEVICE_NOT_READY;
        }
        if (NT_SUCCESS(status))
            start_event_timer(s);
    } else if (op == MIME_AUDIO_STOP) {
        stop_event_timer(s, FALSE);
        if (!s->Loopback) {
            if (!s->Stream ||
                HalMimeHypercall(MIME_HC_AUDIO_START, s->Stream, 0, 0, 0, 0, 0, nullptr) != MIME_HC_STATUS_OK)
                status = STATUS_DEVICE_NOT_READY;
        }
    } else if (op == MIME_AUDIO_OUTPUTS || op == MIME_AUDIO_INPUTS) {
        if (s->Stream)
            status = STATUS_DEVICE_BUSY;
        else if (HalMimeHypercall(MIME_HC_AUDIO_DEVICES, s->Pa, MIME_AUDIO_STREAM_SIZE, op == MIME_AUDIO_INPUTS, 0, 0, 0,
                                  nullptr) != MIME_HC_STATUS_OK)
            status = STATUS_DEVICE_NOT_READY;
    } else if (op == MIME_AUDIO_CLOSE) {
        stop_event_timer(s, TRUE);
        close_stream(s);
        s->Loopback = FALSE;
        s->InUse = FALSE;
    } else {
        status = STATUS_INVALID_PARAMETER;
    }
    UserLeave();
    return status;
}

/* the host is done with the memory once each close returns. */
void AudioFreeProcess(W32PROCESS *p)
{
    W32AUDIO *a = p->Audio;
    if (!a)
        return;
    for (ULONG i = 0; i < MIME_AUDIO_MAX_STREAMS; i++) {
        close_stream(&a->Slots[i]);
        free_slot(&a->Slots[i]);
    }
    p->Audio = nullptr;
    W32Free(a);
}
