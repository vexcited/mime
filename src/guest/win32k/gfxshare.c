/*
 * the kernel objects behind the nt handles of shared direct3d resources and fences, see mime/gfxshare.h.
 *
 * an object holds the bytes its creator described the resource with, so a process that opens it can build its own
 * object, plus the id under which the host keeps the memory or semaphore for other processes. the host drops it
 * when the last reference goes.
 *
 * a keyed mutex starts free with key 0. acquiring waits until it is free with the requested key, releasing frees it
 * with the given key. a process that ends while holding it abandons it: the next acquire reports that and does not
 * take it.
 */
#include "win32k.h"

#include <mime/gfxshare.h>

typedef struct GFXSHARE {
    LIST_ENTRY Links;
    ULONG64 Id;
    ULONG Kind;
    ULONG Size;
    ULONG Flags;
    ULONG Legacy;
    UCHAR Data[MIME_GFXSHARE_MAX_DATA];
    /* the keyed mutex. */
    ULONG64 Key;
    BOOLEAN Held;
    BOOLEAN Abandoned;
    PEPROCESS Holder;
    KEVENT Changed;
} GFXSHARE;

static POBJECT_TYPE g_resource_type, g_sync_type;
static LIST_ENTRY g_all = {&g_all, &g_all};
static KSPIN_LOCK g_lock;
static LONG64 g_next_id = 1;
static ULONG g_next_legacy = 1;
/* objects with a legacy shared handle, indexed by it. */
#define MAX_LEGACY 4096
static GFXSHARE *g_legacy[MAX_LEGACY];

static void share_delete(PVOID object)
{
    GFXSHARE *s = object;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    RemoveEntryList(&s->Links);
    if (s->Legacy && g_legacy[(s->Legacy - 1) % MAX_LEGACY] == s)
        g_legacy[(s->Legacy - 1) % MAX_LEGACY] = nullptr;
    KeReleaseSpinLock(&g_lock, irql);
    HalMimeHypercallUnlocked(MIME_HC_GFX_SHARE_FREE, s->Id, 0, 0, 0, 0, 0, nullptr);
}

static void types(void)
{
    if (g_resource_type)
        return;
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = STANDARD_RIGHTS_REQUIRED | SYNCHRONIZE | 3;
    init.DeleteProcedure = share_delete;
    ObSetGenericMapping(&init, 0x20001, 0x20002, 0x20000, 0xF0003);
    g_resource_type = ObCreateObjectType(L"DxgkSharedResource", &init);
    g_sync_type = ObCreateObjectType(L"DxgkSharedSyncObject", &init);
}

static POBJECT_TYPE type_of(ULONG kind)
{
    types();
    return kind == MIME_GFXSHARE_RESOURCE ? g_resource_type : kind == MIME_GFXSHARE_SYNC ? g_sync_type : nullptr;
}

/* kind 0 accepts either kind. */
static NTSTATUS reference(HANDLE handle, ULONG kind, GFXSHARE **out)
{
    types();
    PVOID object;
    NTSTATUS status = ObReferenceHandle(handle, kind ? type_of(kind) : nullptr, UserMode, &object, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    POBJECT_TYPE type = ObGetObjectType(object);
    if (type != g_resource_type && type != g_sync_type) {
        ObDereferenceObject(object);
        return STATUS_OBJECT_TYPE_MISMATCH;
    }
    *out = object;
    return STATUS_SUCCESS;
}

/* the caller gives the whole object namespace path. */
static NTSTATUS capture_name(ULONG64 user, ULONG attributes, OBJECT_ATTRIBUTES *oa, UNICODE_STRING *name,
                             PWSTR *buffer)
{
    *buffer = nullptr;
    InitializeObjectAttributes(oa, nullptr, attributes | OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    if (!user)
        return STATUS_SUCCESS;
    WCHAR *copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, 512 * sizeof(WCHAR), W32_TAG('G', 'x', 'N', 'm'));
    if (!copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    ULONG chars = 0;
    for (; chars < 511; chars++) {
        NTSTATUS status = MimeCopyFromUser(&copy[chars], (const WCHAR *)(ULONG_PTR)user + chars, sizeof(WCHAR));
        if (!NT_SUCCESS(status)) {
            ExFreePool(copy);
            return status;
        }
        if (!copy[chars])
            break;
    }
    if (!chars || chars == 511) {
        ExFreePool(copy);
        return STATUS_OBJECT_NAME_INVALID;
    }
    name->Buffer = copy;
    name->Length = (USHORT)(chars * sizeof(WCHAR));
    name->MaximumLength = (USHORT)(512 * sizeof(WCHAR));
    oa->ObjectName = name;
    *buffer = copy;
    return STATUS_SUCCESS;
}

static NTSTATUS create(MimeGfxShare *a)
{
    POBJECT_TYPE type = type_of(a->Kind);
    if (!type || a->Size > MIME_GFXSHARE_MAX_DATA)
        return STATUS_INVALID_PARAMETER;
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    PWSTR buffer;
    NTSTATUS status = capture_name(a->Name, (a->Flags & MIME_GFXSHARE_INHERIT) ? OBJ_INHERIT : 0, &oa, &name, &buffer);
    if (!NT_SUCCESS(status))
        return status;
    GFXSHARE *s;
    status = ObCreateObject(type, &oa, UserMode, sizeof(*s), (PVOID *)&s);
    if (NT_SUCCESS(status)) {
        memset(s, 0, sizeof(*s));
        InitializeListHead(&s->Links);
        KeInitializeEvent(&s->Changed, NotificationEvent, FALSE);
        s->Kind = a->Kind;
        s->Size = a->Size;
        s->Flags = a->Flags & MIME_GFXSHARE_KEYED_MUTEX;
        s->Id = (ULONG64)__atomic_fetch_add(&g_next_id, 1, __ATOMIC_RELAXED);
        if (a->Size)
            status = MimeCopyFromUser(s->Data, (const void *)(ULONG_PTR)a->Data, a->Size);
        if (!NT_SUCCESS(status)) {
            s->Id = 0;
            ObDereferenceObject(s);
        } else {
            ULONG legacy = 0;
            KIRQL irql;
            KeAcquireSpinLock(&g_lock, &irql);
            InsertTailList(&g_all, &s->Links);
            if (a->Flags & MIME_GFXSHARE_LEGACY) {
                /* the first free slot from the next number on, wrapping around. */
                for (ULONG i = 0; i < MAX_LEGACY && !legacy; i++) {
                    ULONG n = g_next_legacy++;
                    if (!g_legacy[(n - 1) % MAX_LEGACY]) {
                        g_legacy[(n - 1) % MAX_LEGACY] = s;
                        legacy = n;
                    }
                }
                s->Legacy = legacy;
            }
            KeReleaseSpinLock(&g_lock, irql);
            ULONG64 id = s->Id;
            HANDLE h;
            status = ObInsertObjectNamed(s, &oa, 0xF0003, UserMode, &h);
            if (NT_SUCCESS(status) || status == STATUS_OBJECT_NAME_EXISTS) {
                a->Id = id;
                a->Legacy = legacy;
                a->Handle = (ULONG64)(ULONG_PTR)h;
            }
        }
    }
    if (buffer)
        ExFreePool(buffer);
    return status;
}

static NTSTATUS open_name(MimeGfxShare *a)
{
    POBJECT_TYPE type = type_of(a->Kind);
    if (!type)
        return STATUS_INVALID_PARAMETER;
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    PWSTR buffer;
    NTSTATUS status = capture_name(a->Name, (a->Flags & MIME_GFXSHARE_INHERIT) ? OBJ_INHERIT : 0, &oa, &name, &buffer);
    if (!NT_SUCCESS(status))
        return status;
    if (!buffer)
        return STATUS_OBJECT_NAME_INVALID;
    HANDLE h;
    status = ObOpenObjectByName(&oa, type, UserMode, nullptr, 0xF0003, nullptr, &h);
    if (NT_SUCCESS(status))
        a->Handle = (ULONG64)(ULONG_PTR)h;
    ExFreePool(buffer);
    return status;
}

static NTSTATUS describe(MimeGfxShare *a)
{
    GFXSHARE *s;
    NTSTATUS status = reference((HANDLE)(ULONG_PTR)a->Handle, a->Kind, &s);
    if (!NT_SUCCESS(status))
        return status;
    a->Kind = s->Kind;
    a->Id = s->Id;
    a->Flags = s->Flags;
    a->Legacy = s->Legacy;
    ULONG capacity = a->Size;
    a->Size = s->Size;
    if (s->Size > capacity) {
        status = STATUS_BUFFER_TOO_SMALL;
    } else if (s->Size) {
        status = MimeCopyToUser((void *)(ULONG_PTR)a->Data, s->Data, s->Size);
    }
    ObDereferenceObject(s);
    return status;
}

static NTSTATUS open_legacy(MimeGfxShare *a)
{
    ULONG n = a->Legacy;
    GFXSHARE *s = nullptr;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    if (n)
        s = g_legacy[(n - 1) % MAX_LEGACY];
    if (s && s->Legacy == n)
        ObReferenceObject(s);
    else
        s = nullptr;
    KeReleaseSpinLock(&g_lock, irql);
    if (!s)
        return STATUS_INVALID_HANDLE;
    HANDLE h;
    NTSTATUS status = ObOpenObjectByPointer(s, 0, nullptr, 0xF0003, ObGetObjectType(s), UserMode, &h);
    ObDereferenceObject(s);
    if (NT_SUCCESS(status))
        a->Handle = (ULONG64)(ULONG_PTR)h;
    return status;
}

static NTSTATUS retire(MimeGfxShare *a)
{
    ULONG n = a->Legacy;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    if (n && g_legacy[(n - 1) % MAX_LEGACY] && g_legacy[(n - 1) % MAX_LEGACY]->Legacy == n) {
        g_legacy[(n - 1) % MAX_LEGACY]->Legacy = 0;
        g_legacy[(n - 1) % MAX_LEGACY] = nullptr;
    }
    KeReleaseSpinLock(&g_lock, irql);
    return STATUS_SUCCESS;
}

/*
 * after an abandon, the next acquire only reports it and leaves the mutex free, since the runtime treats it as no
 * acquire at all.
 */
static NTSTATUS take(GFXSHARE *s)
{
    if (s->Abandoned) {
        s->Abandoned = FALSE;
        return STATUS_ABANDONED;
    }
    s->Held = TRUE;
    s->Holder = PsGetCurrentProcess();
    return STATUS_SUCCESS;
}

static NTSTATUS acquire(MimeGfxShare *a)
{
    GFXSHARE *s;
    NTSTATUS status = reference((HANDLE)(ULONG_PTR)a->Handle, MIME_GFXSHARE_RESOURCE, &s);
    if (!NT_SUCCESS(status))
        return status;
    if (!(s->Flags & MIME_GFXSHARE_KEYED_MUTEX)) {
        ObDereferenceObject(s);
        return STATUS_INVALID_PARAMETER;
    }
    LARGE_INTEGER end = {};
    if (a->Timeout != 0xFFFFFFFF) {
        KeQuerySystemTime(&end);
        end.QuadPart += (LONGLONG)a->Timeout * 10000;
    }
    for (;;) {
        KIRQL irql;
        KeAcquireSpinLock(&g_lock, &irql);
        if (!s->Held && s->Key == a->Key) {
            status = take(s);
            KeReleaseSpinLock(&g_lock, irql);
            break;
        }
        KeResetEvent(&s->Changed);
        KeReleaseSpinLock(&g_lock, irql);
        LARGE_INTEGER wait = {}, *timeout = nullptr;
        if (a->Timeout != 0xFFFFFFFF) {
            LARGE_INTEGER now;
            KeQuerySystemTime(&now);
            if (now.QuadPart >= end.QuadPart) {
                status = STATUS_TIMEOUT;
                break;
            }
            wait.QuadPart = -(end.QuadPart - now.QuadPart);
            timeout = &wait;
        }
        NTSTATUS w = KeWaitForSingleObject(&s->Changed, Executive, UserMode, FALSE, timeout);
        if (w == STATUS_TIMEOUT) {
            /* check once more, the lock may have been released at the last moment. */
            if (a->Timeout == 0xFFFFFFFF)
                continue;
            KeAcquireSpinLock(&g_lock, &irql);
            if (!s->Held && s->Key == a->Key) {
                status = take(s);
            } else {
                status = STATUS_TIMEOUT;
            }
            KeReleaseSpinLock(&g_lock, irql);
            break;
        }
    }
    ObDereferenceObject(s);
    return status;
}

static NTSTATUS release(MimeGfxShare *a)
{
    GFXSHARE *s;
    NTSTATUS status = reference((HANDLE)(ULONG_PTR)a->Handle, MIME_GFXSHARE_RESOURCE, &s);
    if (!NT_SUCCESS(status))
        return status;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    if (!(s->Flags & MIME_GFXSHARE_KEYED_MUTEX) || !s->Held) {
        status = (s->Flags & MIME_GFXSHARE_KEYED_MUTEX) ? STATUS_MUTANT_NOT_OWNED : STATUS_INVALID_PARAMETER;
    } else {
        s->Held = FALSE;
        s->Holder = nullptr;
        s->Key = a->Key;
        KeSetEvent(&s->Changed, 0, FALSE);
        status = STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&g_lock, irql);
    ObDereferenceObject(s);
    return status;
}

/* the holder went away without releasing: the mutex becomes free, keeps its key and reports the abandon. */
static NTSTATUS abandon(MimeGfxShare *a)
{
    GFXSHARE *s;
    NTSTATUS status = reference((HANDLE)(ULONG_PTR)a->Handle, MIME_GFXSHARE_RESOURCE, &s);
    if (!NT_SUCCESS(status))
        return status;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    if (s->Held && s->Holder == PsGetCurrentProcess()) {
        s->Held = FALSE;
        s->Holder = nullptr;
        s->Abandoned = TRUE;
        KeSetEvent(&s->Changed, 0, FALSE);
    }
    KeReleaseSpinLock(&g_lock, irql);
    ObDereferenceObject(s);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiMimeGfxShare(ULONG op, PVOID user)
{
    MimeGfxShare a;
    NTSTATUS status = MimeCopyFromUser(&a, user, sizeof(a));
    if (!NT_SUCCESS(status))
        return STATUS_ACCESS_VIOLATION;
    switch (op) {
    case MIME_GFXSHARE_CREATE:
        status = create(&a);
        break;
    case MIME_GFXSHARE_OPEN:
        status = describe(&a);
        break;
    case MIME_GFXSHARE_OPEN_NAME:
        status = open_name(&a);
        break;
    case MIME_GFXSHARE_OPEN_LEGACY:
        status = open_legacy(&a);
        break;
    case MIME_GFXSHARE_ACQUIRE:
        status = acquire(&a);
        break;
    case MIME_GFXSHARE_RELEASE:
        status = release(&a);
        break;
    case MIME_GFXSHARE_RETIRE:
        status = retire(&a);
        break;
    case MIME_GFXSHARE_ABANDON:
        status = abandon(&a);
        break;
    default:
        return STATUS_INVALID_PARAMETER;
    }
    /* copied back whatever the status: a timeout and an abandoned mutex are answers too. */
    if (!NT_SUCCESS(MimeCopyToUser(user, &a, sizeof(a))) && NT_SUCCESS(status))
        return STATUS_ACCESS_VIOLATION;
    return status;
}

/* a process that ends abandons the keyed mutexes it holds. */
void GfxShareFreeProcess(W32PROCESS *p)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    for (PLIST_ENTRY l = g_all.Flink; l != &g_all; l = l->Flink) {
        GFXSHARE *s = CONTAINING_RECORD(l, GFXSHARE, Links);
        if (s->Held && s->Holder == p->Process) {
            s->Held = FALSE;
            s->Holder = nullptr;
            s->Abandoned = TRUE;
            KeSetEvent(&s->Changed, 0, FALSE);
        }
    }
    KeReleaseSpinLock(&g_lock, irql);
}

typedef struct DCOMP_CHANNEL {
  HANDLE Handle;
  ULONG ConnectionId;
  ULONG BatchId;
  ULONG FrameId;
  HANDLE CommitEvent;
  PVOID SectionAddr;
  SIZE_T SectionSize;
  ULONG DebugCounter;
  BOOLEAN AnimationsSuspended;
  BOOLEAN InUse;
} DCOMP_CHANNEL;

typedef struct DCOMP_CONNECTION {
  HANDLE Handle;
  ULONG Id;
  ULONG CurrentFrameId;
  BOOLEAN InUse;
} DCOMP_CONNECTION;

#define DCOMP_MAX_CHANNELS 64u
#define DCOMP_MAX_CONNS 16u
static DCOMP_CHANNEL g_dcomp_ch[DCOMP_MAX_CHANNELS];
static DCOMP_CONNECTION g_dcomp_conn[DCOMP_MAX_CONNS];
static ULONG g_dcomp_seq = 1u;
static ULONG64 g_dcomp_frame = 1u;

static HANDLE dcomp_make_handle(ULONG tag, ULONG seq, ULONG slot, ULONG shift)
{
  return (HANDLE)(ULONG_PTR)(tag | ((seq & 0xFFFFu) << shift) | slot);
}

static DCOMP_CHANNEL *dcomp_ch_lookup(HANDLE h)
{
  ULONG_PTR v = (ULONG_PTR)h;
  if (!v) {
    return nullptr;
  }

  ULONG idx = (ULONG)(v & (DCOMP_MAX_CHANNELS - 1u));
  if (g_dcomp_ch[idx].InUse && g_dcomp_ch[idx].Handle == h) {
    return &g_dcomp_ch[idx];
  }

  return nullptr;
}

static DCOMP_CONNECTION *dcomp_conn_lookup(HANDLE h)
{
  ULONG_PTR v = (ULONG_PTR)h;
  if (!v) {
    return nullptr;
  }

  ULONG idx = (ULONG)(v & (DCOMP_MAX_CONNS - 1u));
  if (g_dcomp_conn[idx].InUse && g_dcomp_conn[idx].Handle == h) {
    return &g_dcomp_conn[idx];
  }

  return nullptr;
}

NTSTATUS NTAPI NtDCompositionCreateChannel(PHANDLE user_handle,
                                           PSIZE_T user_size,
                                           PVOID *user_addr)
{
  if (!user_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  SIZE_T size = 0x10000u;
  if (user_size) {
    SIZE_T req = 0;
    if (NT_SUCCESS(MimeCopyFromUser(&req, user_size, sizeof(req))) && req) {
      size = req;
    }
  }

  PVOID addr = nullptr;
  NTSTATUS st = ZwAllocateVirtualMemory(NtCurrentProcess(), &addr, 0, &size,
                                        MEM_COMMIT | MEM_RESERVE,
                                        PAGE_READWRITE);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  UserEnter();
  HANDLE h = nullptr;
  for (ULONG i = 0; i < DCOMP_MAX_CHANNELS; i++) {
    if (!g_dcomp_ch[i].InUse) {
      g_dcomp_ch[i].InUse = TRUE;
      g_dcomp_ch[i].Handle = dcomp_make_handle(0xDC000000u, g_dcomp_seq++, i,
                                               6u);
      g_dcomp_ch[i].ConnectionId = 1u;
      g_dcomp_ch[i].BatchId = 0u;
      g_dcomp_ch[i].FrameId = 0u;
      g_dcomp_ch[i].SectionAddr = addr;
      g_dcomp_ch[i].SectionSize = size;
      h = g_dcomp_ch[i].Handle;
      break;
    }
  }
  UserLeave();

  if (!h) {
    SIZE_T z = 0;
    ZwFreeVirtualMemory(NtCurrentProcess(), &addr, &z, MEM_RELEASE);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  if (!NT_SUCCESS(MimeCopyToUser(user_handle, &h, sizeof(h)))) {
    return STATUS_ACCESS_VIOLATION;
  }
  if (user_size) {
    MimeCopyToUser(user_size, &size, sizeof(size));
  }
  if (user_addr) {
    MimeCopyToUser(user_addr, &addr, sizeof(addr));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionDestroyChannel(HANDLE channel)
{
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  PVOID addr = ch ? ch->SectionAddr : nullptr;
  if (ch) {
    memset(ch, 0, sizeof(*ch));
  }
  UserLeave();

  if (!ch) {
    return STATUS_INVALID_HANDLE;
  }

  if (addr) {
    SIZE_T z = 0;
    ZwFreeVirtualMemory(NtCurrentProcess(), &addr, &z, MEM_RELEASE);
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionCreateConnection(HANDLE event,
                                              PHANDLE user_handle,
                                              PULONG user_id)
{
  (void)event;
  if (!user_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  HANDLE h = nullptr;
  ULONG id = 0u;
  for (ULONG i = 0; i < DCOMP_MAX_CONNS; i++) {
    if (!g_dcomp_conn[i].InUse) {
      g_dcomp_conn[i].InUse = TRUE;
      id = g_dcomp_seq++;
      g_dcomp_conn[i].Id = id;
      g_dcomp_conn[i].Handle = dcomp_make_handle(0xDD000000u, id, i, 4u);
      h = g_dcomp_conn[i].Handle;
      break;
    }
  }
  UserLeave();

  if (!h) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  if (!NT_SUCCESS(MimeCopyToUser(user_handle, &h, sizeof(h)))) {
    return STATUS_ACCESS_VIOLATION;
  }
  if (user_id) {
    MimeCopyToUser(user_id, &id, sizeof(id));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionDestroyConnection(HANDLE conn)
{
  UserEnter();
  DCOMP_CONNECTION *c = dcomp_conn_lookup(conn);
  if (c) {
    memset(c, 0, sizeof(*c));
  }
  UserLeave();
  return c ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionCommitChannel(HANDLE channel,
                                           PULONG user_batch_id,
                                           PBOOL user_ready, ULONG in_flags,
                                           HANDLE sync_obj, PVOID a, PVOID b,
                                           PVOID c)
{
  (void)in_flags;
  (void)sync_obj;
  (void)a;
  (void)b;
  (void)c;

  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  ULONG batch = 0u;
  HANDLE ev = nullptr;
  if (ch) {
    ch->BatchId++;
    ch->FrameId = (ULONG)g_dcomp_frame++;
    batch = ch->BatchId;
    ev = ch->CommitEvent;
  }
  UserLeave();

  if (!ch) {
    return STATUS_INVALID_HANDLE;
  }

  if (ev) {
    ZwSetEvent(ev, nullptr);
  }
  if (user_batch_id) {
    MimeCopyToUser(user_batch_id, &batch, sizeof(batch));
  }
  if (user_ready) {
    BOOL ready = TRUE;
    MimeCopyToUser(user_ready, &ready, sizeof(ready));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionProcessChannelBatchBuffer(HANDLE channel,
                                                       ULONG bytes,
                                                       PULONG user_out_a,
                                                       PULONG user_out_b)
{
  (void)bytes;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();

  if (!ch) {
    return STATUS_INVALID_HANDLE;
  }

  ULONG zero = 0u;
  if (user_out_a) {
    MimeCopyToUser(user_out_a, &zero, sizeof(zero));
  }
  if (user_out_b) {
    MimeCopyToUser(user_out_b, &zero, sizeof(zero));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionWaitForChannel(HANDLE channel, ULONG flags)
{
  (void)flags;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();
  return ch ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionGetBatchId(HANDLE channel, ULONG kind,
                                        PULONG user_id)
{
  (void)kind;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  ULONG id = ch ? ch->BatchId : 0u;
  UserLeave();

  if (!ch) {
    return STATUS_INVALID_HANDLE;
  }

  return user_id ? MimeCopyToUser(user_id, &id, sizeof(id)) : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionGetFrameId(ULONG kind, PULONG64 user_id)
{
  (void)kind;
  if (!user_id) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG64 id = g_dcomp_frame;
  return MimeCopyToUser(user_id, &id, sizeof(id));
}

NTSTATUS NTAPI NtDCompositionGetFrameIdFromBatchId(HANDLE channel,
                                                   ULONG batch_id,
                                                   PULONG64 user_frame)
{
  (void)batch_id;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  ULONG64 fid = ch ? ch->FrameId : g_dcomp_frame;
  UserLeave();

  if (!ch) {
    return STATUS_INVALID_HANDLE;
  }

  return user_frame ? MimeCopyToUser(user_frame, &fid, sizeof(fid))
                    : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionGetFrameStatistics(PVOID user_stats, PVOID a)
{
  (void)a;
  if (!user_stats) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG64 stats[8];
  memset(stats, 0, sizeof(stats));
  stats[0] = g_dcomp_frame;
  stats[1] = 60u;
  stats[2] = 1u;
  return MimeCopyToUser(user_stats, stats, sizeof(stats));
}

NTSTATUS NTAPI NtDCompositionGetStatistics(ULONG64 frame_id, PVOID user_stats,
                                           ULONG max_targets, PVOID targets,
                                           PULONG user_count)
{
  (void)frame_id;
  (void)max_targets;
  (void)targets;

  if (user_stats) {
    ULONG64 zero[8] = {0};
    MimeCopyToUser(user_stats, zero, sizeof(zero));
  }
  if (user_count) {
    ULONG zero = 0u;
    MimeCopyToUser(user_count, &zero, sizeof(zero));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionGetTargetStatistics(ULONG64 frame_id,
                                                 PVOID target_id,
                                                 PVOID user_stats)
{
  (void)frame_id;
  (void)target_id;
  if (!user_stats) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG64 zero[8] = {0};
  return MimeCopyToUser(user_stats, zero, sizeof(zero));
}

NTSTATUS NTAPI NtDCompositionBeginFrame(HANDLE conn, ULONG64 time,
                                        PVOID user_info)
{
  (void)time;
  UserEnter();
  DCOMP_CONNECTION *c = dcomp_conn_lookup(conn);
  if (c) {
    c->CurrentFrameId = (ULONG)g_dcomp_frame++;
  }
  UserLeave();

  if (!c) {
    return STATUS_INVALID_HANDLE;
  }

  if (user_info) {
    ULONG64 zero[4] = {c->CurrentFrameId, 0, 0, 0};
    MimeCopyToUser(user_info, zero, sizeof(zero));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionConfirmFrame(HANDLE conn, PVOID info)
{
  (void)info;
  UserEnter();
  DCOMP_CONNECTION *c = dcomp_conn_lookup(conn);
  UserLeave();
  return c ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionGetChannels(HANDLE conn, ULONG max,
                                         PVOID user_buf, PULONG user_count)
{
  UserEnter();
  DCOMP_CONNECTION *c = dcomp_conn_lookup(conn);
  ULONG count = 0u;
  ULONG ids[DCOMP_MAX_CHANNELS];
  if (c) {
    for (ULONG i = 0; i < DCOMP_MAX_CHANNELS; i++) {
      if (g_dcomp_ch[i].InUse && g_dcomp_ch[i].ConnectionId == c->Id) {
        ids[count++] = (ULONG)(ULONG_PTR)g_dcomp_ch[i].Handle;
      }
    }
  }
  UserLeave();

  if (!c) {
    return STATUS_INVALID_HANDLE;
  }

  if (user_count) {
    MimeCopyToUser(user_count, &count, sizeof(count));
  }
  if (user_buf && count && max) {
    ULONG n = count < max ? count : max;
    MimeCopyToUser(user_buf, ids, n * sizeof(ULONG));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionGetConnectionBatch(HANDLE conn, PVOID buf,
                                                ULONG size)
{
  (void)buf;
  (void)size;
  UserEnter();
  DCOMP_CONNECTION *c = dcomp_conn_lookup(conn);
  UserLeave();
  return c ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionGetDeletedResources(HANDLE channel, PVOID buf,
                                                 ULONG max, PULONG user_count)
{
  (void)buf;
  (void)max;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();

  if (!ch) {
    return STATUS_INVALID_HANDLE;
  }

  if (user_count) {
    ULONG zero = 0u;
    MimeCopyToUser(user_count, &zero, sizeof(zero));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionGetFrameLegacyTokens(HANDLE conn, PVOID buf,
                                                  PULONG user_count)
{
  (void)buf;
  UserEnter();
  DCOMP_CONNECTION *c = dcomp_conn_lookup(conn);
  UserLeave();

  if (!c) {
    return STATUS_INVALID_HANDLE;
  }

  if (user_count) {
    ULONG zero = 0u;
    MimeCopyToUser(user_count, &zero, sizeof(zero));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionGetFrameSurfaceUpdates(HANDLE conn, PVOID buf,
                                                    PULONG user_count)
{
  (void)buf;
  UserEnter();
  DCOMP_CONNECTION *c = dcomp_conn_lookup(conn);
  UserLeave();

  if (!c) {
    return STATUS_INVALID_HANDLE;
  }

  if (user_count) {
    ULONG zero = 0u;
    MimeCopyToUser(user_count, &zero, sizeof(zero));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionCreateSynchronizationObject(PHANDLE user_out)
{
  if (!user_out) {
    return STATUS_INVALID_PARAMETER;
  }

  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
  HANDLE h = nullptr;
  NTSTATUS st = ZwCreateEvent(&h, EVENT_ALL_ACCESS, &oa, NotificationEvent,
                              FALSE);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  return MimeCopyToUser(user_out, &h, sizeof(h));
}

NTSTATUS NTAPI NtDCompositionCommitSynchronizationObject(HANDLE sync)
{
  if (!sync) {
    return STATUS_INVALID_HANDLE;
  }
  return ZwSetEvent(sync, nullptr);
}

NTSTATUS NTAPI NtDCompositionSyncWait(HANDLE sync)
{
  if (!sync) {
    return STATUS_INVALID_HANDLE;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionSynchronize(HANDLE conn, ULONG64 batch_id)
{
  (void)batch_id;
  UserEnter();
  DCOMP_CONNECTION *c = dcomp_conn_lookup(conn);
  UserLeave();
  return c ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionSetChannelCommitCompletionEvent(HANDLE channel,
                                                             ULONG batch_id,
                                                             HANDLE event)
{
  (void)batch_id;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  if (ch) {
    ch->CommitEvent = event;
  }
  UserLeave();
  return ch ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionSetChannelConnectionId(HANDLE channel, ULONG a,
                                                    ULONG conn_id)
{
  (void)a;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  if (ch) {
    ch->ConnectionId = conn_id;
  }
  UserLeave();
  return ch ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionSetDebugCounter(HANDLE channel, ULONG counter)
{
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  if (ch) {
    ch->DebugCounter = counter;
  }
  UserLeave();
  return ch ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionSuspendAnimations(HANDLE channel, BOOL suspend)
{
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  if (ch) {
    ch->AnimationsSuspended = suspend != FALSE;
  }
  UserLeave();
  return ch ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionReleaseAllResources(HANDLE channel,
                                                PBOOL user_had_res)
{
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();

  if (!ch) {
    return STATUS_INVALID_HANDLE;
  }

  if (user_had_res) {
    BOOL had = FALSE;
    MimeCopyToUser(user_had_res, &had, sizeof(had));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionCreateAndBindSharedSection(HANDLE channel,
                                                        ULONG res_id,
                                                        SIZE_T size,
                                                        PHANDLE user_section)
{
  (void)res_id;
  (void)size;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();

  if (!ch || !user_section) {
    return ch ? STATUS_INVALID_PARAMETER : STATUS_INVALID_HANDLE;
  }

  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
  HANDLE h = nullptr;
  NTSTATUS st = ZwCreateEvent(&h, EVENT_ALL_ACCESS, &oa, NotificationEvent,
                              FALSE);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  return MimeCopyToUser(user_section, &h, sizeof(h));
}

NTSTATUS NTAPI NtDCompositionCreateSharedResourceHandle(HANDLE channel,
                                                        PHANDLE user_handle)
{
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();

  if (!ch || !user_handle) {
    return ch ? STATUS_INVALID_PARAMETER : STATUS_INVALID_HANDLE;
  }

  HANDLE h = (HANDLE)(ULONG_PTR)(0xDE000u + g_dcomp_seq++);
  return MimeCopyToUser(user_handle, &h, sizeof(h));
}

NTSTATUS NTAPI NtDCompositionCreateBufferCollection(HANDLE channel, ULONG a,
                                                    PVOID b, ULONG c,
                                                    PHANDLE user_handle)
{
  (void)a;
  (void)b;
  (void)c;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();

  if (!ch || !user_handle) {
    return ch ? STATUS_INVALID_PARAMETER : STATUS_INVALID_HANDLE;
  }

  HANDLE h = (HANDLE)(ULONG_PTR)(0xDF000u + g_dcomp_seq++);
  return MimeCopyToUser(user_handle, &h, sizeof(h));
}

NTSTATUS NTAPI NtDCompositionAddCrossDeviceVisualChild(HANDLE channel, ULONG a,
                                                       HANDLE b, ULONG c,
                                                       HANDLE d, ULONG e,
                                                       PVOID f)
{
  (void)a;
  (void)b;
  (void)c;
  (void)d;
  (void)e;
  (void)f;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();
  return ch ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionRemoveCrossDeviceVisualChild(HANDLE channel,
                                                          ULONG a, HANDLE b,
                                                          ULONG c)
{
  (void)a;
  (void)b;
  (void)c;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();
  return ch ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionBoostCompositorClock(BOOL enable)
{
  (void)enable;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionWaitForCompositorClock(ULONG count,
                                                    PHANDLE handles,
                                                    ULONG timeout_ms)
{
  (void)count;
  (void)handles;
  (void)timeout_ms;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionConnectPipe(PVOID a, PVOID b, PVOID c)
{
  (void)a;
  (void)b;
  (void)c;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionDuplicateHandleToProcess(HANDLE src, HANDLE proc,
                                                      PHANDLE user_dst)
{
  (void)proc;
  if (!src || !user_dst) {
    return STATUS_INVALID_PARAMETER;
  }
  return MimeCopyToUser(user_dst, &src, sizeof(src));
}

NTSTATUS NTAPI NtDCompositionDuplicateSwapchainHandleToDwm(HANDLE src,
                                                           PHANDLE user_dst)
{
  if (!src || !user_dst) {
    return STATUS_INVALID_PARAMETER;
  }
  return MimeCopyToUser(user_dst, &src, sizeof(src));
}

NTSTATUS NTAPI NtDCompositionEnableMMCSS(BOOL enable)
{
  (void)enable;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionNotifySuperWetInkWork(PVOID info)
{
  (void)info;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionRegisterThumbnailVisual(HANDLE channel, ULONG a,
                                                     ULONG b, ULONG c, ULONG d,
                                                     ULONG e, ULONG f, ULONG g,
                                                     ULONG h)
{
  (void)a;
  (void)b;
  (void)c;
  (void)d;
  (void)e;
  (void)f;
  (void)g;
  (void)h;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();
  return ch ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionRegisterVirtualDesktopVisual(HANDLE channel,
                                                          ULONG a, HANDLE b)
{
  (void)a;
  (void)b;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();
  return ch ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionSendDwmLpcMessage(PVOID msg, ULONG size)
{
  if (!msg || !size) {
    return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionSetBlurredWallpaperSurface(HANDLE h, PVOID rect)
{
  (void)h;
  (void)rect;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDCompositionSetChildRootVisual(HANDLE channel, ULONG vis)
{
  (void)vis;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();
  return ch ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionTelemetrySetApplicationId(HANDLE channel,
                                                       PCWSTR id, ULONG len)
{
  (void)id;
  (void)len;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();
  return ch ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtDCompositionUpdatePointerCapture(HANDLE channel, ULONG flags)
{
  (void)flags;
  UserEnter();
  DCOMP_CHANNEL *ch = dcomp_ch_lookup(channel);
  UserLeave();
  return ch ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

typedef struct FLIP_OBJECT {
  HANDLE Handle;
  BOOLEAN InUse;
  BOOLEAN Connected;
  ULONG StatsMask;
  HANDLE LostEvent;
  HANDLE AvailEvent;
  ULONG64 BufferIds[16];
  ULONG BufferCount;
  ULONG64 ContentIds[16];
  ULONG ContentCount;
  ULONG64 PresentId;
  UCHAR MsgData[64];
  ULONG MsgSize;
} FLIP_OBJECT;

#define FLIP_MAX_OBJECTS 32u
static FLIP_OBJECT g_flip_objs[FLIP_MAX_OBJECTS];
static ULONG g_flip_seq = 1u;

static FLIP_OBJECT *flip_lookup(HANDLE h)
{
  ULONG_PTR v = (ULONG_PTR)h;
  if (!v) {
    return nullptr;
  }

  ULONG idx = (ULONG)(v & (FLIP_MAX_OBJECTS - 1u));
  if (g_flip_objs[idx].InUse && g_flip_objs[idx].Handle == h) {
    return &g_flip_objs[idx];
  }

  return nullptr;
}

NTSTATUS NTAPI NtFlipObjectCreate(ACCESS_MASK access, POBJECT_ATTRIBUTES oa,
                                  HANDLE event, PHANDLE user_handle)
{
  (void)access;
  (void)oa;
  if (!user_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  HANDLE h = nullptr;
  for (ULONG i = 0; i < FLIP_MAX_OBJECTS; i++) {
    if (!g_flip_objs[i].InUse) {
      memset(&g_flip_objs[i], 0, sizeof(g_flip_objs[i]));
      g_flip_objs[i].InUse = TRUE;
      g_flip_objs[i].Connected = TRUE;
      g_flip_objs[i].LostEvent = event;
      g_flip_objs[i].Handle = dcomp_make_handle(0xF1000000u, g_flip_seq++, i,
                                                5u);
      h = g_flip_objs[i].Handle;
      break;
    }
  }
  UserLeave();

  if (!h) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  return MimeCopyToUser(user_handle, &h, sizeof(h));
}

NTSTATUS NTAPI NtFlipObjectOpen(ACCESS_MASK access, POBJECT_ATTRIBUTES oa,
                                HANDLE src, PHANDLE user_handle)
{
  (void)access;
  (void)oa;
  if (!user_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  FLIP_OBJECT *f = flip_lookup(src);
  UserLeave();

  if (!f) {
    return STATUS_INVALID_HANDLE;
  }

  return MimeCopyToUser(user_handle, &src, sizeof(src));
}

NTSTATUS NTAPI NtFlipObjectAddPoolBuffer(HANDLE flip, PVOID attr, PVOID nt_h,
                                         ULONG flags, PVOID reserved,
                                         PULONG64 user_id)
{
  (void)attr;
  (void)nt_h;
  (void)flags;
  (void)reserved;

  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  ULONG64 id = 0;
  if (f && f->BufferCount < 16u) {
    id = (ULONG64)(g_flip_seq++);
    f->BufferIds[f->BufferCount++] = id;
  }
  UserLeave();

  if (!f) {
    return STATUS_INVALID_HANDLE;
  }
  if (!id) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  return user_id ? MimeCopyToUser(user_id, &id, sizeof(id)) : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtFlipObjectRemovePoolBuffer(HANDLE flip, ULONG64 id)
{
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  if (f) {
    for (ULONG i = 0; i < f->BufferCount; i++) {
      if (f->BufferIds[i] == id) {
        f->BufferIds[i] = f->BufferIds[--f->BufferCount];
        break;
      }
    }
  }
  UserLeave();
  return f ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtFlipObjectAddContent(HANDLE flip, ULONG64 id, ULONG flags,
                                      PVOID data)
{
  (void)flags;
  (void)data;
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  if (f && f->ContentCount < 16u) {
    f->ContentIds[f->ContentCount++] = id;
  }
  UserLeave();
  return f ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtFlipObjectRemoveContent(HANDLE flip, ULONG64 id)
{
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  if (f) {
    for (ULONG i = 0; i < f->ContentCount; i++) {
      if (f->ContentIds[i] == id) {
        f->ContentIds[i] = f->ContentIds[--f->ContentCount];
        break;
      }
    }
  }
  UserLeave();
  return f ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtFlipObjectSetContent(HANDLE flip, ULONG64 id, PVOID data,
                                      ULONG size, ULONG flags)
{
  (void)id;
  (void)data;
  (void)size;
  (void)flags;
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  UserLeave();
  return f ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtFlipObjectConsumerAcquirePresent(HANDLE flip, PVOID a, PVOID b,
                                                  PVOID c, PULONG64 user_id)
{
  (void)a;
  (void)b;
  (void)c;
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  ULONG64 pid = 0;
  if (f) {
    pid = ++f->PresentId;
  }
  UserLeave();

  if (!f) {
    return STATUS_INVALID_HANDLE;
  }

  return user_id ? MimeCopyToUser(user_id, &pid, sizeof(pid)) : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtFlipObjectConsumerBeginProcessPresent(HANDLE flip,
                                                       ULONG64 present_id,
                                                       PVOID user_info)
{
  (void)present_id;
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  UserLeave();

  if (!f) {
    return STATUS_INVALID_HANDLE;
  }

  if (user_info) {
    ULONG64 zero[4] = {0};
    MimeCopyToUser(user_info, zero, sizeof(zero));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtFlipObjectConsumerEndProcessPresent(HANDLE flip,
                                                     ULONG64 present_id)
{
  (void)present_id;
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  UserLeave();
  return f ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtFlipObjectConsumerAdjustUsageReference(HANDLE flip,
                                                        ULONG64 id, ULONG delta)
{
  (void)id;
  (void)delta;
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  UserLeave();
  return f ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtFlipObjectConsumerPostMessage(HANDLE flip, ULONG size,
                                               PVOID user_data)
{
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  NTSTATUS st = f ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
  if (f && user_data && size) {
    ULONG n = size < sizeof(f->MsgData) ? size : sizeof(f->MsgData);
    if (NT_SUCCESS(MimeCopyFromUser(f->MsgData, user_data, n))) {
      f->MsgSize = n;
    }
    else {
      st = STATUS_ACCESS_VIOLATION;
    }
  }
  UserLeave();
  return st;
}

NTSTATUS NTAPI NtFlipObjectConsumerQueryBufferInfo(HANDLE flip, ULONG64 id,
                                                   PVOID user_info,
                                                   PULONG user_size)
{
  (void)id;
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  UserLeave();

  if (!f) {
    return STATUS_INVALID_HANDLE;
  }

  ULONG sz = 16u;
  if (user_size) {
    MimeCopyToUser(user_size, &sz, sizeof(sz));
  }
  if (user_info) {
    ULONG zero[4] = {0};
    MimeCopyToUser(user_info, zero, sizeof(zero));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtFlipObjectDisconnectEndpoint(HANDLE flip, ULONG endpoint)
{
  (void)endpoint;
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  if (f) {
    f->Connected = FALSE;
  }
  UserLeave();
  return f ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtFlipObjectEnablePresentStatisticsType(HANDLE flip, ULONG type,
                                                       BOOL enable)
{
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  if (f && type < 32u) {
    if (enable) {
      f->StatsMask |= (1u << type);
    }
    else {
      f->StatsMask &= ~(1u << type);
    }
  }
  UserLeave();
  return f ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtFlipObjectPresentCancel(HANDLE flip, ULONG64 present_id)
{
  (void)present_id;
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  UserLeave();
  return f ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtFlipObjectQueryBufferAvailableEvent(HANDLE flip, ULONG64 id,
                                                     PHANDLE user_event)
{
  (void)id;
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  HANDLE ev = f ? f->AvailEvent : nullptr;
  UserLeave();

  if (!f) {
    return STATUS_INVALID_HANDLE;
  }

  if (!ev) {
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
    NTSTATUS st =
        ZwCreateEvent(&ev, EVENT_ALL_ACCESS, &oa, NotificationEvent, TRUE);
    if (!NT_SUCCESS(st)) {
      return st;
    }
    UserEnter();
    f = flip_lookup(flip);
    if (f) {
      f->AvailEvent = ev;
    }
    UserLeave();
  }

  return user_event ? MimeCopyToUser(user_event, &ev, sizeof(ev))
                    : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtFlipObjectQueryEndpointConnected(HANDLE flip, PBOOL user_conn)
{
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  BOOL conn = f && f->Connected;
  UserLeave();

  if (!f) {
    return STATUS_INVALID_HANDLE;
  }

  return user_conn ? MimeCopyToUser(user_conn, &conn, sizeof(conn))
                   : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtFlipObjectQueryLostEvent(HANDLE flip, PHANDLE user_event)
{
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  HANDLE ev = f ? f->LostEvent : nullptr;
  UserLeave();

  if (!f) {
    return STATUS_INVALID_HANDLE;
  }

  if (!ev) {
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
    NTSTATUS st =
        ZwCreateEvent(&ev, EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE);
    if (!NT_SUCCESS(st)) {
      return st;
    }
    UserEnter();
    f = flip_lookup(flip);
    if (f) {
      f->LostEvent = ev;
    }
    UserLeave();
  }

  return user_event ? MimeCopyToUser(user_event, &ev, sizeof(ev))
                    : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtFlipObjectQueryNextMessageToProducer(HANDLE flip,
                                                      PULONG user_size)
{
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  ULONG sz = f ? f->MsgSize : 0u;
  UserLeave();

  if (!f) {
    return STATUS_INVALID_HANDLE;
  }

  return user_size ? MimeCopyToUser(user_size, &sz, sizeof(sz))
                   : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtFlipObjectReadNextMessageToProducer(HANDLE flip,
                                                     PVOID user_buf,
                                                     ULONG size)
{
  UserEnter();
  FLIP_OBJECT *f = flip_lookup(flip);
  UCHAR tmp[64];
  ULONG sz = 0u;
  if (f && f->MsgSize) {
    sz = f->MsgSize < size ? f->MsgSize : size;
    memcpy(tmp, f->MsgData, sz);
    f->MsgSize = 0u;
  }
  UserLeave();

  if (!f) {
    return STATUS_INVALID_HANDLE;
  }
  if (!sz) {
    return STATUS_NO_MORE_ENTRIES;
  }

  return user_buf ? MimeCopyToUser(user_buf, tmp, sz) : STATUS_SUCCESS;
}

typedef struct COMP_SURFACE {
  HANDLE Handle;
  ULONG64 Luid;
  ULONG64 BindingLuid;
  ULONG64 ConfirmedPresentId;
  ULONG64 LastPresentTime;
  ULONG64 Stats[4];
  HANDLE SectionHandle;
  ULONG SectionOffset;
  ULONG SectionSize;
  ULONG BufferUsage;
  ULONG BufferUsageFlags;
  ULONG PresentCount;
  ULONG FrameRateNum;
  ULONG FrameRateDen;
  ULONG RealizationId;
  ULONG Width;
  ULONG Height;
  ULONG HdrType;
  ULONG HdrSize;
  UCHAR HdrMetaData[64];
  ULONG IndependentFlipDuration;
  ULONG IndependentFlipFlags;
  RECT DirtyRect;
  BOOLEAN AnalogExclusive;
  BOOLEAN DirectFlip;
  BOOLEAN IndependentFlip;
  BOOLEAN InUse;
} COMP_SURFACE;

#define COMP_MAX_SURFACES 64u
static COMP_SURFACE g_comp_surfs[COMP_MAX_SURFACES];
static ULONG g_cs_seq = 1u;
static ULONG64 g_cs_luid_seq = 0x1000u;

static COMP_SURFACE *comp_surf_lookup(HANDLE h)
{
  ULONG_PTR v = (ULONG_PTR)h;
  if (!v) {
    return nullptr;
  }

  ULONG idx = (ULONG)(v & (COMP_MAX_SURFACES - 1u));
  if (g_comp_surfs[idx].InUse && g_comp_surfs[idx].Handle == h) {
    return &g_comp_surfs[idx];
  }

  return nullptr;
}

NTSTATUS NTAPI NtCreateCompositionSurfaceHandle(ACCESS_MASK access,
                                                PVOID sec_attr,
                                                PHANDLE user_handle)
{
  (void)access;
  (void)sec_attr;
  if (!user_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  HANDLE h = nullptr;
  for (ULONG i = 0; i < COMP_MAX_SURFACES; i++) {
    if (!g_comp_surfs[i].InUse) {
      COMP_SURFACE *s = &g_comp_surfs[i];
      memset(s, 0, sizeof(*s));
      s->InUse = TRUE;
      s->Handle = dcomp_make_handle(0xC5000000u, g_cs_seq++, i, 6u);
      s->Luid = g_cs_luid_seq++;
      s->BindingLuid = s->Luid;
      s->FrameRateNum = W32Display.RefreshHz ? W32Display.RefreshHz : 60u;
      s->FrameRateDen = 1u;
      s->Width = W32Display.Width > 0 ? (ULONG)W32Display.Width : 1920u;
      s->Height = W32Display.Height > 0 ? (ULONG)W32Display.Height : 1080u;
      s->RealizationId = g_cs_seq;
      s->DirtyRect.right = (LONG)s->Width;
      s->DirtyRect.bottom = (LONG)s->Height;
      h = s->Handle;
      break;
    }
  }
  UserLeave();

  if (!h) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  return MimeCopyToUser(user_handle, &h, sizeof(h));
}

NTSTATUS NTAPI NtValidateCompositionSurfaceHandle(HANDLE surface,
                                                  PULONG64 user_luid)
{
  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  ULONG64 luid = s ? s->Luid : 0u;
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  return user_luid ? MimeCopyToUser(user_luid, &luid, sizeof(luid))
                   : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtNotifyPresentToCompositionSurface(HANDLE surface,
                                                   PVOID present_info)
{
  (void)present_info;
  LARGE_INTEGER now = KeQueryPerformanceCounter(nullptr);

  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  if (s) {
    s->PresentCount++;
    s->LastPresentTime = (ULONG64)now.QuadPart;
    s->Stats[0] = s->LastPresentTime;
    s->Stats[1] = ((ULONG64)s->FrameRateDen << 32) | s->FrameRateNum;
    s->Stats[2] = s->PresentCount;
    s->Stats[3] = g_dcomp_frame++;
  }
  UserLeave();

  return s ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtOpenCompositionSurfaceDirtyRegion(HANDLE surface, PVOID luid,
                                                   HRGN region, PVOID reserved)
{
  (void)luid;
  (void)reserved;

  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  if (s && region) {
    GDI_REGION *gr = (GDI_REGION *)GdiLookup(region, GDI_TYPE_REGION);
    if (gr) {
      RgnSetRect(&gr->Region, &s->DirtyRect);
    }
  }
  UserLeave();

  return s ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtOpenCompositionSurfaceRealizationInfo(HANDLE surface,
                                                       PVOID luid,
                                                       PVOID user_info)
{
  (void)luid;

  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  ULONG info[4] = {0};
  if (s) {
    info[0] = 1u;
    info[1] = s->RealizationId;
    info[2] = s->Width;
    info[3] = s->Height;
  }
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  return user_info ? MimeCopyToUser(user_info, info, sizeof(info))
                   : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtOpenCompositionSurfaceSectionInfo(HANDLE surface, PVOID luid,
                                                   ULONG index,
                                                   PVOID user_info)
{
  (void)luid;

  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  HANDLE sec = s ? s->SectionHandle : nullptr;
  ULONG off = s ? s->SectionOffset : 0u;
  ULONG sz = s ? s->SectionSize : 0u;
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  if (!sec) {
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
    LARGE_INTEGER sec_size;
    sec_size.QuadPart = 4096;
    NTSTATUS st = ZwCreateSection(&sec, SECTION_ALL_ACCESS, &oa, &sec_size,
                                  PAGE_READWRITE, SEC_COMMIT, nullptr);
    if (!NT_SUCCESS(st)) {
      return st;
    }

    UserEnter();
    s = comp_surf_lookup(surface);
    if (s) {
      s->SectionHandle = sec;
      s->SectionOffset = 0u;
      s->SectionSize = 4096u;
      sz = s->SectionSize;
    }
    UserLeave();
  }

  if (user_info) {
    struct {
      ULONG64 Section;
      ULONG Offset;
      ULONG Size;
      ULONG Index;
      ULONG Reserved;
    } out = {
      (ULONG64)(ULONG_PTR)sec,
      off,
      sz,
      index,
      0u,
    };
    return MimeCopyToUser(user_info, &out, sizeof(out));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtQueryCompositionSurfaceBinding(HANDLE surface,
                                                PVOID user_bindings,
                                                PULONG user_size)
{
  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  ULONG64 binding = s ? s->BindingLuid : 0u;
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  ULONG need = sizeof(binding);
  if (user_size) {
    ULONG cap = 0u;
    if (NT_SUCCESS(MimeCopyFromUser(&cap, user_size, sizeof(cap)))) {
      MimeCopyToUser(user_size, &need, sizeof(need));
      if (user_bindings && cap < need) {
        return STATUS_BUFFER_TOO_SMALL;
      }
    }
  }

  if (user_bindings) {
    return MimeCopyToUser(user_bindings, &binding, sizeof(binding));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtQueryCompositionSurfaceFrameRate(HANDLE surface,
                                                  PVOID user_rate)
{
  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  ULONG rate[2] = {0u, 0u};
  if (s) {
    rate[0] = s->FrameRateNum;
    rate[1] = s->FrameRateDen;
  }
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  return user_rate ? MimeCopyToUser(user_rate, rate, sizeof(rate))
                   : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtQueryCompositionSurfaceHDRMetaData(HANDLE surface, PVOID luid,
                                                    ULONG max_size,
                                                    PULONG user_type,
                                                    PVOID user_meta)
{
  (void)luid;

  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  ULONG hdr_type = s ? s->HdrType : 0u;
  UCHAR meta[64];
  ULONG copy_sz = 0u;
  if (s) {
    copy_sz = max_size < sizeof(meta) ? max_size : sizeof(meta);
    memcpy(meta, s->HdrMetaData, copy_sz);
  }
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  if (user_type &&
      !NT_SUCCESS(MimeCopyToUser(user_type, &hdr_type, sizeof(hdr_type)))) {
    return STATUS_ACCESS_VIOLATION;
  }
  if (user_meta && copy_sz &&
      !NT_SUCCESS(MimeCopyToUser(user_meta, meta, copy_sz))) {
    return STATUS_ACCESS_VIOLATION;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtQueryCompositionSurfaceRenderingRealization(HANDLE surface,
                                                             PVOID user_info)
{
  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  ULONG info[4] = {0u, 0u, 0u, 0u};
  if (s) {
    info[0] = s->RealizationId;
    info[1] = s->Width;
    info[2] = s->Height;
    info[3] = s->BufferUsage;
  }
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  return user_info ? MimeCopyToUser(user_info, info, sizeof(info))
                   : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtQueryCompositionSurfaceStatistics(HANDLE surface, PVOID luid,
                                                   PVOID user_stats)
{
  (void)luid;

  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  ULONG64 stats[4] = {0};
  if (s) {
    memcpy(stats, s->Stats, sizeof(stats));
  }
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  return user_stats ? MimeCopyToUser(user_stats, stats, sizeof(stats))
                    : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtSetCompositionSurfaceAnalogExclusive(HANDLE surface,
                                                      BOOL exclusive)
{
  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  if (s) {
    s->AnalogExclusive = exclusive != FALSE;
  }
  UserLeave();

  return s ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtSetCompositionSurfaceBufferUsage(HANDLE surface, PVOID luid,
                                                  ULONG usage, ULONG flags,
                                                  PVOID reserved)
{
  (void)luid;
  (void)reserved;

  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  if (s) {
    s->BufferUsage = usage;
    s->BufferUsageFlags = flags;
  }
  UserLeave();

  return s ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtSetCompositionSurfaceDirectFlipState(HANDLE surface,
                                                      PVOID luid,
                                                      BOOL direct_flip)
{
  (void)luid;

  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  if (s) {
    s->DirectFlip = direct_flip != FALSE;
  }
  UserLeave();

  return s ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtSetCompositionSurfaceIndependentFlipInfo(
    HANDLE surface, PVOID luid, BOOL enabled, ULONG duration, ULONG flags,
    PVOID a, PVOID b, PVOID c)
{
  (void)luid;
  (void)a;
  (void)b;
  (void)c;

  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  if (s) {
    s->IndependentFlip = enabled != FALSE;
    s->IndependentFlipDuration = duration;
    s->IndependentFlipFlags = flags;
  }
  UserLeave();

  return s ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtSetCompositionSurfaceStatistics(HANDLE surface, PVOID luid,
                                                 PVOID user_stats)
{
  (void)luid;

  ULONG64 stats[4] = {0};
  if (user_stats &&
      !NT_SUCCESS(MimeCopyFromUser(stats, user_stats, sizeof(stats)))) {
    return STATUS_ACCESS_VIOLATION;
  }

  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  if (s && user_stats) {
    memcpy(s->Stats, stats, sizeof(stats));
  }
  UserLeave();

  return s ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtConfirmCompositionSurfaceIndependentFlipEntry(
    HANDLE surface, PVOID luid, ULONG64 present_id, ULONG flags, PVOID reserved)
{
  (void)luid;
  (void)reserved;

  UserEnter();
  COMP_SURFACE *s = comp_surf_lookup(surface);
  if (s) {
    s->ConfirmedPresentId = present_id;
    s->IndependentFlip = TRUE;
    s->IndependentFlipFlags = flags;
  }
  UserLeave();

  return s ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

typedef struct TM_TOKEN {
  HANDLE Handle;
  HANDLE Target;
  ULONG64 Id;
  ULONG Kind;
  ULONG Flags;
  BOOLEAN InUse;
} TM_TOKEN;

#define TM_MAX_TOKENS 64u
typedef struct TM_STATE {
  TM_TOKEN Tokens[TM_MAX_TOKENS];
  ULONG Seq;
  HANDLE Section;
  HANDLE AvailEvent;
  HANDLE DoneEvent;
  HANDLE AnalogEvent;
  ULONG AnalogPending;
  BOOLEAN ThreadActive;
} TM_STATE;

static TM_STATE g_tm = {.Seq = 1u};

static NTSTATUS tm_alloc_token(HANDLE target, ULONG64 id, ULONG kind,
                               ULONG flags, PHANDLE user_handle)
{
  if (!user_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  HANDLE h = nullptr;
  for (ULONG i = 0; i < TM_MAX_TOKENS; i++) {
    if (!g_tm.Tokens[i].InUse) {
      g_tm.Tokens[i].InUse = TRUE;
      g_tm.Tokens[i].Target = target;
      g_tm.Tokens[i].Id = id;
      g_tm.Tokens[i].Kind = kind;
      g_tm.Tokens[i].Flags = flags;
      g_tm.Tokens[i].Handle = (HANDLE)(ULONG_PTR)(0x70000u + g_tm.Seq++);
      h = g_tm.Tokens[i].Handle;
      break;
    }
  }
  UserLeave();

  if (!h) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  return MimeCopyToUser(user_handle, &h, sizeof(h));
}

NTSTATUS NTAPI NtTokenManagerConfirmOutstandingAnalogToken(void)
{
  UserEnter();
  g_tm.AnalogPending = 0u;
  HANDLE ev = g_tm.AnalogEvent;
  UserLeave();

  if (ev) {
    ZwSetEvent(ev, nullptr);
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtTokenManagerCreateCompositionTokenHandle(
    HANDLE surface, PVOID luid, ULONG64 bind_id, PVOID token_info, ULONG flags,
    PHANDLE user_handle)
{
  (void)luid;
  (void)token_info;
  return tm_alloc_token(surface, bind_id, 1u, flags, user_handle);
}

NTSTATUS NTAPI NtTokenManagerCreateFlipObjectReturnTokenHandle(
    HANDLE flip, ULONG64 present_id, ULONG flags, PHANDLE user_handle)
{
  return tm_alloc_token(flip, present_id, 2u, flags, user_handle);
}

NTSTATUS NTAPI NtTokenManagerCreateFlipObjectTokenHandle(
    HANDLE flip, ULONG64 present_id, ULONG64 a, PVOID b, ULONG c, PVOID d,
    ULONG e, ULONG flags, PHANDLE user_handle)
{
  (void)a;
  (void)b;
  (void)c;
  (void)d;
  (void)e;
  return tm_alloc_token(flip, present_id, 3u, flags, user_handle);
}

NTSTATUS NTAPI NtTokenManagerGetAnalogExclusiveSurfaceUpdates(
    ULONG64 frame_id, ULONG max_count, PVOID user_buf, PULONG user_count,
    PVOID reserved)
{
  (void)frame_id;
  (void)reserved;

  ULONG64 luids[COMP_MAX_SURFACES];
  ULONG count = 0u;

  UserEnter();
  for (ULONG i = 0; i < COMP_MAX_SURFACES; i++) {
    if (g_comp_surfs[i].InUse && g_comp_surfs[i].AnalogExclusive) {
      luids[count++] = g_comp_surfs[i].Luid;
    }
  }
  UserLeave();

  if (user_count &&
      !NT_SUCCESS(MimeCopyToUser(user_count, &count, sizeof(count)))) {
    return STATUS_ACCESS_VIOLATION;
  }

  if (user_buf && count && max_count) {
    ULONG n = count < max_count ? count : max_count;
    if (!NT_SUCCESS(MimeCopyToUser(user_buf, luids, n * sizeof(ULONG64)))) {
      return STATUS_ACCESS_VIOLATION;
    }
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtTokenManagerGetAnalogExclusiveTokenEvent(PHANDLE user_event)
{
  if (!user_event) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  HANDLE ev = g_tm.AnalogEvent;
  UserLeave();

  if (!ev) {
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
    NTSTATUS st =
        ZwCreateEvent(&ev, EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE);
    if (!NT_SUCCESS(st)) {
      return st;
    }

    UserEnter();
    g_tm.AnalogEvent = ev;
    UserLeave();
  }

  return MimeCopyToUser(user_event, &ev, sizeof(ev));
}

NTSTATUS NTAPI NtTokenManagerOpenSectionAndEvents(PHANDLE user_section,
                                                  PHANDLE user_avail_event,
                                                  PHANDLE user_done_event)
{
  UserEnter();
  HANDLE sec = g_tm.Section;
  HANDLE avail = g_tm.AvailEvent;
  HANDLE done = g_tm.DoneEvent;
  UserLeave();

  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);

  if (!sec) {
    LARGE_INTEGER sz;
    sz.QuadPart = 0x10000;
    NTSTATUS st = ZwCreateSection(&sec, SECTION_ALL_ACCESS, &oa, &sz,
                                  PAGE_READWRITE, SEC_COMMIT, nullptr);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }

  if (!avail) {
    NTSTATUS st =
        ZwCreateEvent(&avail, EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }

  if (!done) {
    NTSTATUS st =
        ZwCreateEvent(&done, EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }

  UserEnter();
  if (!g_tm.Section) {
    g_tm.Section = sec;
  }
  if (!g_tm.AvailEvent) {
    g_tm.AvailEvent = avail;
  }
  if (!g_tm.DoneEvent) {
    g_tm.DoneEvent = done;
  }
  sec = g_tm.Section;
  avail = g_tm.AvailEvent;
  done = g_tm.DoneEvent;
  UserLeave();

  if (user_section &&
      !NT_SUCCESS(MimeCopyToUser(user_section, &sec, sizeof(sec)))) {
    return STATUS_ACCESS_VIOLATION;
  }
  if (user_avail_event &&
      !NT_SUCCESS(MimeCopyToUser(user_avail_event, &avail, sizeof(avail)))) {
    return STATUS_ACCESS_VIOLATION;
  }
  if (user_done_event &&
      !NT_SUCCESS(MimeCopyToUser(user_done_event, &done, sizeof(done)))) {
    return STATUS_ACCESS_VIOLATION;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtTokenManagerThread(HANDLE event)
{
  UserEnter();
  g_tm.ThreadActive = TRUE;
  UserLeave();

  if (event) {
    ZwSetEvent(event, nullptr);
  }

  return STATUS_SUCCESS;
}

typedef struct COMP_INPUT_SINK {
  HANDLE Handle;
  LUID Luid;
  ULONG ViewId;
  ULONG RefCount;
  ULONG QueueFlags;
  FLOAT Transform[16];
  UCHAR Info[64];
  BOOLEAN Implicit;
  BOOLEAN InUse;
} COMP_INPUT_SINK;

#define COMP_MAX_SINKS 64u
typedef struct COMP_INPUT_STATE {
  COMP_INPUT_SINK Sinks[COMP_MAX_SINKS];
  ULONG Seq;
  HANDLE CursorSpace;
  HANDLE PointerSpace;
  ULONG SpaceFlags;
  BOOLEAN OneCoreTransformMode;
  ULONG ShellCursorState;
  ULONG ShellCursorFlags;
  BOOLEAN CompositorExiting;
  HANDLE DropTargetChannel;
  ULONG64 DropTargetVisual;
} COMP_INPUT_STATE;

static COMP_INPUT_STATE g_ci = {.Seq = 1u};

static void init_identity_matrix(FLOAT m[16])
{
  memset(m, 0, 16u * sizeof(FLOAT));
  m[0] = 1.0f;
  m[5] = 1.0f;
  m[10] = 1.0f;
  m[15] = 1.0f;
}

static COMP_INPUT_SINK *sink_lookup(HANDLE h)
{
  ULONG_PTR v = (ULONG_PTR)h;
  if (!v) {
    return nullptr;
  }

  ULONG idx = (ULONG)(v & (COMP_MAX_SINKS - 1u));
  if (g_ci.Sinks[idx].InUse && g_ci.Sinks[idx].Handle == h) {
    return &g_ci.Sinks[idx];
  }

  return nullptr;
}

static NTSTATUS create_input_sink(PVOID user_info, PHANDLE user_handle,
                                  BOOLEAN implicit)
{
  if (!user_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  UCHAR info[64];
  memset(info, 0, sizeof(info));
  if (user_info) {
    MimeCopyFromUser(info, user_info, sizeof(info));
  }

  UserEnter();
  HANDLE h = nullptr;
  for (ULONG i = 0; i < COMP_MAX_SINKS; i++) {
    if (!g_ci.Sinks[i].InUse) {
      COMP_INPUT_SINK *s = &g_ci.Sinks[i];
      memset(s, 0, sizeof(*s));
      ULONG id = g_ci.Seq++;
      s->InUse = TRUE;
      s->Implicit = implicit;
      s->RefCount = 1u;
      s->ViewId = id;
      s->Luid.LowPart = id;
      s->Luid.HighPart = 0;
      s->Handle = dcomp_make_handle(0xC6000000u, id, i, 6u);
      init_identity_matrix(s->Transform);
      memcpy(s->Info, info, sizeof(info));
      h = s->Handle;
      break;
    }
  }
  UserLeave();

  if (!h) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  return MimeCopyToUser(user_handle, &h, sizeof(h));
}

NTSTATUS NTAPI NtCreateCompositionInputSink(PVOID user_info,
                                            PHANDLE user_handle)
{
  return create_input_sink(user_info, user_handle, FALSE);
}

NTSTATUS NTAPI NtCreateImplicitCompositionInputSink(PVOID user_info,
                                                    PHANDLE user_handle)
{
  return create_input_sink(user_info, user_handle, TRUE);
}

NTSTATUS NTAPI NtDuplicateCompositionInputSink(HANDLE src, PHANDLE user_dst)
{
  if (!user_dst) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  COMP_INPUT_SINK *s = sink_lookup(src);
  HANDLE dup = nullptr;
  if (s) {
    for (ULONG i = 0; i < COMP_MAX_SINKS; i++) {
      if (!g_ci.Sinks[i].InUse) {
        g_ci.Sinks[i] = *s;
        g_ci.Sinks[i].RefCount = 1u;
        g_ci.Sinks[i].Handle = dcomp_make_handle(0xC6000000u, g_ci.Seq++, i,
                                                 6u);
        dup = g_ci.Sinks[i].Handle;
        break;
      }
    }
  }
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }
  if (!dup) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  return MimeCopyToUser(user_dst, &dup, sizeof(dup));
}

NTSTATUS NTAPI NtCloseCompositionInputSink(HANDLE sink)
{
  UserEnter();
  COMP_INPUT_SINK *s = sink_lookup(sink);
  if (s) {
    if (s->RefCount > 1u) {
      s->RefCount--;
    }
    else {
      memset(s, 0, sizeof(*s));
    }
  }
  UserLeave();

  return s ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtQueryCompositionInputSink(HANDLE sink, PVOID user_info)
{
  if (!user_info) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  COMP_INPUT_SINK *s = sink_lookup(sink);
  UCHAR info[64];
  if (s) {
    memcpy(info, s->Info, sizeof(info));
  }
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  return MimeCopyToUser(user_info, info, sizeof(info));
}

NTSTATUS NTAPI NtQueryCompositionInputSinkLuid(HANDLE sink, PLUID user_luid)
{
  if (!user_luid) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  COMP_INPUT_SINK *s = sink_lookup(sink);
  LUID luid = s ? s->Luid : (LUID){0, 0};
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  return MimeCopyToUser(user_luid, &luid, sizeof(luid));
}

NTSTATUS NTAPI NtQueryCompositionInputSinkViewId(HANDLE sink,
                                                 PULONG user_view_id)
{
  if (!user_view_id) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  COMP_INPUT_SINK *s = sink_lookup(sink);
  ULONG view_id = s ? s->ViewId : 0u;
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  return MimeCopyToUser(user_view_id, &view_id, sizeof(view_id));
}

NTSTATUS NTAPI NtQueryCompositionInputIsImplicit(HANDLE sink,
                                                 PBOOL user_implicit)
{
  if (!user_implicit) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  COMP_INPUT_SINK *s = sink_lookup(sink);
  BOOL imp = s && s->Implicit;
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  return MimeCopyToUser(user_implicit, &imp, sizeof(imp));
}

NTSTATUS NTAPI NtQueryCompositionInputQueueAndTransform(HANDLE sink,
                                                        ULONG flags,
                                                        PVOID user_queue,
                                                        PVOID user_xform)
{
  (void)flags;

  UserEnter();
  COMP_INPUT_SINK *s = sink_lookup(sink);
  ULONG qflags = s ? s->QueueFlags : 0u;
  FLOAT xform[16];
  if (s) {
    memcpy(xform, s->Transform, sizeof(xform));
  }
  UserLeave();

  if (!s) {
    return STATUS_INVALID_HANDLE;
  }

  if (user_queue &&
      !NT_SUCCESS(MimeCopyToUser(user_queue, &qflags, sizeof(qflags)))) {
    return STATUS_ACCESS_VIOLATION;
  }
  if (user_xform &&
      !NT_SUCCESS(MimeCopyToUser(user_xform, xform, sizeof(xform)))) {
    return STATUS_ACCESS_VIOLATION;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUpdateInputSinkTransforms(PVOID user_updates, ULONG count)
{
  if (!count) {
    return STATUS_SUCCESS;
  }
  if (!user_updates || count > COMP_MAX_SINKS) {
    return STATUS_INVALID_PARAMETER;
  }

  struct {
    HANDLE Sink;
    FLOAT Transform[16];
  } entry;

  for (ULONG i = 0; i < count; i++) {
    const UCHAR *src = (const UCHAR *)user_updates + (SIZE_T)i * sizeof(entry);
    if (!NT_SUCCESS(MimeCopyFromUser(&entry, src, sizeof(entry)))) {
      return STATUS_ACCESS_VIOLATION;
    }

    UserEnter();
    COMP_INPUT_SINK *s = sink_lookup(entry.Sink);
    if (s) {
      memcpy(s->Transform, entry.Transform, sizeof(s->Transform));
    }
    UserLeave();
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtCompositionSetDropTarget(HANDLE channel, ULONG64 visual_id,
                                          PVOID target_info)
{
  (void)target_info;

  UserEnter();
  g_ci.DropTargetChannel = channel;
  g_ci.DropTargetVisual = visual_id;
  UserLeave();

  return STATUS_SUCCESS;
}

BOOL NTAPI NtCompositorNotifyExitWindows(void)
{
  UserEnter();
  g_ci.CompositorExiting = TRUE;
  UserLeave();
  return TRUE;
}

BOOL NTAPI NtConfigureInputSpace(HANDLE space, PVOID config, ULONG flags)
{
  (void)config;

  UserEnter();
  g_ci.CursorSpace = space;
  g_ci.SpaceFlags = flags;
  UserLeave();

  return TRUE;
}

BOOL NTAPI NtInputSpaceRegionFromPoint(HANDLE space, PVOID user_pt,
                                       PVOID user_region, PVOID a, PVOID b)
{
  (void)space;
  (void)a;
  (void)b;

  POINT pt = {0, 0};
  if (user_pt && !NT_SUCCESS(MimeCopyFromUser(&pt, user_pt, sizeof(pt)))) {
    return FALSE;
  }

  UserEnter();
  RECT r = MonitorVirtualScreen();
  UserLeave();

  if (user_region && !NT_SUCCESS(MimeCopyToUser(user_region, &r, sizeof(r)))) {
    return FALSE;
  }

  return TRUE;
}

BOOL NTAPI NtSetCursorInputSpace(HANDLE space)
{
  UserEnter();
  g_ci.CursorSpace = space;
  UserLeave();
  return TRUE;
}

BOOL NTAPI NtSetPointerDeviceInputSpace(HANDLE dev, HANDLE space,
                                        PVOID reserved)
{
  (void)dev;
  (void)reserved;

  UserEnter();
  g_ci.PointerSpace = space;
  UserLeave();

  return TRUE;
}

BOOL NTAPI NtEnableOneCoreTransformMode(void)
{
  UserEnter();
  g_ci.OneCoreTransformMode = TRUE;
  UserLeave();
  return TRUE;
}

BOOL NTAPI NtIsOneCoreTransformMode(void)
{
  UserEnter();
  BOOL enabled = g_ci.OneCoreTransformMode;
  UserLeave();
  return enabled;
}

BOOL NTAPI NtHWCursorUpdatePointer(PVOID user_pt, PVOID user_info)
{
  (void)user_info;

  POINT pt;
  if (user_pt && NT_SUCCESS(MimeCopyFromUser(&pt, user_pt, sizeof(pt)))) {
    UserEnter();
    InputCursorPos = InputClampCursor(pt);
    UserLeave();
  }

  return TRUE;
}

BOOL NTAPI NtSetShellCursorState(ULONG state, PVOID info, ULONG flags)
{
  (void)info;

  UserEnter();
  g_ci.ShellCursorState = state;
  g_ci.ShellCursorFlags = flags;
  UserLeave();

  return TRUE;
}

BOOL NTAPI NtMapVisualRelativePoints(HANDLE from_sink, HANDLE to_sink,
                                     ULONG count, PVOID user_in, PVOID user_out,
                                     PVOID a, PVOID b)
{
  (void)a;
  (void)b;

  if (!count) {
    return TRUE;
  }
  if (!user_in || !user_out || count > 256u) {
    return FALSE;
  }

  FLOAT tx = 0.0f;
  FLOAT ty = 0.0f;
  UserEnter();
  COMP_INPUT_SINK *src = sink_lookup(from_sink);
  COMP_INPUT_SINK *dst = sink_lookup(to_sink);
  if (src && dst && src != dst) {
    tx = src->Transform[12] - dst->Transform[12];
    ty = src->Transform[13] - dst->Transform[13];
  }
  UserLeave();

  POINT pts[256];
  SIZE_T bytes = (SIZE_T)count * sizeof(POINT);
  if (!NT_SUCCESS(MimeCopyFromUser(pts, user_in, bytes))) {
    return FALSE;
  }

  for (ULONG i = 0; i < count; i++) {
    pts[i].x += (LONG)tx;
    pts[i].y += (LONG)ty;
  }

  return NT_SUCCESS(MimeCopyToUser(user_out, pts, bytes));
}

typedef struct KST_MINQ_STATE {
  BOOLEAN KstInitialized;
  HANDLE KstEvent;
  BOOLEAN MinInteropEnabled;
  BOOLEAN MinqSuspended;
  ULONG MinqWakeMask;
} KST_MINQ_STATE;

static KST_MINQ_STATE g_kst;

NTSTATUS NTAPI NtKSTInitialize(HANDLE thread_event, PVOID config)
{
  (void)config;

  UserEnter();
  g_kst.KstInitialized = TRUE;
  g_kst.KstEvent = thread_event;
  UserLeave();

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtKSTWait(void)
{
  return STATUS_SUCCESS;
}

BOOL NTAPI NtMinGetInputTransform(HWND hwnd, PVOID user_xform, PVOID reserved)
{
  (void)reserved;
  if (!user_xform) {
    return FALSE;
  }

  if (hwnd) {
    UserEnter();
    WND *w = WndLookup(hwnd);
    UserLeave();
    if (!w) {
      return FALSE;
    }
  }

  FLOAT xform[16];
  init_identity_matrix(xform);
  return NT_SUCCESS(MimeCopyToUser(user_xform, xform, sizeof(xform)));
}

BOOL NTAPI NtMinInteropCoreMessagingWithInput(PVOID info)
{
  (void)info;

  UserEnter();
  g_kst.MinInteropEnabled = TRUE;
  UserLeave();

  return TRUE;
}

BOOL NTAPI NtMinQPeekForInput(PVOID user_msg, HWND hwnd, UINT min_msg,
                              UINT max_msg, UINT flags, PVOID a, PVOID b,
                              PVOID c, PVOID d)
{
  (void)a;
  (void)b;
  (void)c;
  (void)d;

  UserEnter();
  if (g_kst.MinqSuspended) {
    UserLeave();
    return FALSE;
  }
  W32THREAD *t = W32GetThread();
  MSG msg;
  memset(&msg, 0, sizeof(msg));
  BOOLEAN got = t && MsgPeek(t, &msg, hwnd, min_msg, max_msg, flags, FALSE);
  UserLeave();

  if (!got) {
    return FALSE;
  }

  return user_msg ? NT_SUCCESS(MimeCopyToUser(user_msg, &msg, sizeof(msg)))
                  : TRUE;
}

BOOL NTAPI NtMinQSuspendInputProcessing(BOOL suspend)
{
  UserEnter();
  g_kst.MinqSuspended = suspend != FALSE;
  UserLeave();
  return TRUE;
}

BOOL NTAPI NtMinQUpdateWakeMask(ULONG wake_mask)
{
  UserEnter();
  g_kst.MinqWakeMask = wake_mask;
  UserLeave();
  return TRUE;
}

typedef struct MODERNCORE_WND {
  HWND Hwnd;
  HANDLE DcompTarget;
  HANDLE GdiTarget;
  HANDLE NavVisual;
  HANDLE ContentVisual;
  HANDLE ResizeSyncObj;
  ULONG NavFlags;
  BOOLEAN LayoutActive;
  BOOLEAN ResizeSyncEnabled;
  BOOLEAN NavRegistered;
  BOOLEAN NavEnhanced;
  BOOLEAN InUse;
} MODERNCORE_WND;

#define MC_MAX_WNDS 64u
typedef struct MODERNCORE_STATE {
  MODERNCORE_WND Wnds[MC_MAX_WNDS];
  ULONG Seq;
  UCHAR NavSid[68];
  ULONG NavSidLen;
  ULONG ConnectedProcs;
} MODERNCORE_STATE;

static MODERNCORE_STATE g_mc = {.Seq = 1u};

static MODERNCORE_WND *mc_find_or_add(HWND hwnd, BOOLEAN create)
{
  if (!hwnd) {
    return nullptr;
  }

  ULONG_PTR hv = (ULONG_PTR)hwnd;
  ULONG start = (ULONG)(((hv >> 2) ^ (hv >> 8) ^ (hv >> 14)) &
                        (MC_MAX_WNDS - 1u));
  ULONG free_slot = MC_MAX_WNDS;

  for (ULONG probe = 0; probe < MC_MAX_WNDS; probe++) {
    ULONG idx = (start + probe) & (MC_MAX_WNDS - 1u);
    if (g_mc.Wnds[idx].InUse) {
      if (g_mc.Wnds[idx].Hwnd == hwnd) {
        return &g_mc.Wnds[idx];
      }
    }
    else if (free_slot == MC_MAX_WNDS) {
      free_slot = idx;
    }
  }

  if (!create || free_slot == MC_MAX_WNDS) {
    return nullptr;
  }

  memset(&g_mc.Wnds[free_slot], 0, sizeof(g_mc.Wnds[free_slot]));
  g_mc.Wnds[free_slot].InUse = TRUE;
  g_mc.Wnds[free_slot].Hwnd = hwnd;
  return &g_mc.Wnds[free_slot];
}

BOOL NTAPI NtModerncoreBeginLayoutUpdate(HWND hwnd, ULONG flags)
{
  (void)flags;

  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, TRUE);
  if (m) {
    m->LayoutActive = TRUE;
  }
  UserLeave();

  return m != nullptr;
}

BOOL NTAPI NtModerncoreCreateDCompositionHwndTarget(HWND hwnd, BOOL topmost,
                                                    ULONG flags,
                                                    PHANDLE user_target)
{
  (void)topmost;
  (void)flags;

  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, TRUE);
  HANDLE h = nullptr;
  if (m) {
    if (!m->DcompTarget) {
      m->DcompTarget = (HANDLE)(ULONG_PTR)(0x4D000u + g_mc.Seq++);
    }
    h = m->DcompTarget;
  }
  UserLeave();

  if (!h) {
    return FALSE;
  }

  return user_target ? NT_SUCCESS(MimeCopyToUser(user_target, &h, sizeof(h)))
                     : TRUE;
}

BOOL NTAPI NtModerncoreCreateGDIHwndTarget(HWND hwnd, ULONG flags,
                                           PHANDLE user_target)
{
  (void)flags;

  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, TRUE);
  HANDLE h = nullptr;
  if (m) {
    if (!m->GdiTarget) {
      m->GdiTarget = (HANDLE)(ULONG_PTR)(0x4E000u + g_mc.Seq++);
    }
    h = m->GdiTarget;
  }
  UserLeave();

  if (!h) {
    return FALSE;
  }

  return user_target ? NT_SUCCESS(MimeCopyToUser(user_target, &h, sizeof(h)))
                     : TRUE;
}

BOOL NTAPI NtModerncoreDestroyDCompositionHwndTarget(HWND hwnd, BOOL topmost,
                                                     ULONG flags)
{
  (void)topmost;
  (void)flags;

  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, FALSE);
  if (m) {
    m->DcompTarget = nullptr;
  }
  UserLeave();

  return m != nullptr;
}

BOOL NTAPI NtModerncoreDestroyGDIHwndTarget(HWND hwnd, ULONG flags)
{
  (void)flags;

  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, FALSE);
  if (m) {
    m->GdiTarget = nullptr;
  }
  UserLeave();

  return m != nullptr;
}

BOOL NTAPI NtModerncoreEnableResizeLayoutSynchronization(HWND hwnd, BOOL enable,
                                                         ULONG flags)
{
  (void)flags;

  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, TRUE);
  if (m) {
    m->ResizeSyncEnabled = enable != FALSE;
  }
  UserLeave();

  return m != nullptr;
}

BOOL NTAPI NtModerncoreGetNavigationWindowVisual(HWND hwnd, ULONG flags,
                                                 PHANDLE user_visual)
{
  (void)flags;

  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, TRUE);
  HANDLE h = nullptr;
  if (m) {
    if (!m->NavVisual) {
      m->NavVisual = (HANDLE)(ULONG_PTR)(0x4F000u + g_mc.Seq++);
    }
    h = m->NavVisual;
  }
  UserLeave();

  if (!h) {
    return FALSE;
  }

  return user_visual ? NT_SUCCESS(MimeCopyToUser(user_visual, &h, sizeof(h)))
                     : TRUE;
}

BOOL NTAPI NtModerncoreGetResizeDCompositionSynchronizationObject(
    HWND hwnd, ULONG flags, PHANDLE user_sync)
{
  (void)flags;
  if (!hwnd || !user_sync) {
    return FALSE;
  }

  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, TRUE);
  HANDLE ev = m ? m->ResizeSyncObj : nullptr;
  UserLeave();

  if (!m) {
    return FALSE;
  }

  if (!ev) {
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
    NTSTATUS st =
        ZwCreateEvent(&ev, EVENT_ALL_ACCESS, &oa, NotificationEvent, TRUE);
    if (!NT_SUCCESS(st)) {
      return FALSE;
    }

    UserEnter();
    m = mc_find_or_add(hwnd, FALSE);
    if (m) {
      m->ResizeSyncObj = ev;
    }
    UserLeave();
  }

  return NT_SUCCESS(MimeCopyToUser(user_sync, &ev, sizeof(ev)));
}

BOOL NTAPI NtModerncoreGetWindowContentVisual(HWND hwnd, ULONG a, ULONG b,
                                              PHANDLE user_visual)
{
  (void)a;
  (void)b;

  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, TRUE);
  HANDLE h = nullptr;
  if (m) {
    if (!m->ContentVisual) {
      m->ContentVisual = (HANDLE)(ULONG_PTR)(0x4F800u + g_mc.Seq++);
    }
    h = m->ContentVisual;
  }
  UserLeave();

  if (!h) {
    return FALSE;
  }

  return user_visual ? NT_SUCCESS(MimeCopyToUser(user_visual, &h, sizeof(h)))
                     : TRUE;
}

BOOL NTAPI NtModerncoreIdleTimerThread(void)
{
  return TRUE;
}

BOOL NTAPI NtModerncoreIsResizeLayoutSynchronizationEnabled(HWND hwnd,
                                                            ULONG flags)
{
  (void)flags;

  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, FALSE);
  BOOL enabled = m && m->ResizeSyncEnabled;
  UserLeave();

  return enabled;
}

NTSTATUS NTAPI NtModerncoreProcessConnect(HANDLE proc, PVOID user_info)
{
  (void)proc;

  UserEnter();
  ULONG id = ++g_mc.ConnectedProcs;
  UserLeave();

  if (user_info) {
    ULONG info[2] = {id, 1u};
    MimeCopyToUser(user_info, info, sizeof(info));
  }

  return STATUS_SUCCESS;
}

BOOL NTAPI NtModerncoreRegisterEnhancedNavigationWindowHandle(HWND hwnd,
                                                              ULONG flags)
{
  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, TRUE);
  if (m) {
    m->NavRegistered = TRUE;
    m->NavEnhanced = TRUE;
    m->NavFlags = flags;
  }
  UserLeave();

  return m != nullptr;
}

BOOL NTAPI NtModerncoreRegisterNavigationWindowHandle(HWND hwnd, ULONG flags)
{
  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, TRUE);
  if (m) {
    m->NavRegistered = TRUE;
    m->NavFlags = flags;
  }
  UserLeave();

  return m != nullptr;
}

BOOL NTAPI NtModerncoreSetNavigationServiceSid(PVOID user_sid)
{
  UCHAR sid[68];
  memset(sid, 0, sizeof(sid));
  if (user_sid && !NT_SUCCESS(MimeCopyFromUser(sid, user_sid, 8u))) {
    return FALSE;
  }

  UserEnter();
  if (user_sid) {
    ULONG sub_cnt = sid[1];
    ULONG len = 8u + sub_cnt * 4u;
    if (len > sizeof(g_mc.NavSid)) {
      len = sizeof(g_mc.NavSid);
    }
    MimeCopyFromUser(g_mc.NavSid, user_sid, len);
    g_mc.NavSidLen = len;
  }
  else {
    memset(g_mc.NavSid, 0, sizeof(g_mc.NavSid));
    g_mc.NavSidLen = 0u;
  }
  UserLeave();

  return TRUE;
}

BOOL NTAPI NtModerncoreUnregisterNavigationWindowHandle(HWND hwnd, ULONG flags)
{
  (void)flags;

  UserEnter();
  MODERNCORE_WND *m = mc_find_or_add(hwnd, FALSE);
  if (m) {
    m->NavRegistered = FALSE;
    m->NavEnhanced = FALSE;
    m->NavFlags = 0u;
  }
  UserLeave();

  return m != nullptr;
}

static void capture_fill_black(ULONG *dst, ULONG count)
{
  ULONG c = 0;
  ULONG64 blk = 0xFF000000FF000000ULL;
  if (((ULONG_PTR)dst & 7u) && count > 0) {
    dst[c++] = 0xFF000000u;
  }
  for (; c + 1u < count; c += 2u) {
    *(ULONG64 *)(dst + c) = blk;
  }
  if (c < count) {
    dst[c] = 0xFF000000u;
  }
}

static void capture_copy_opaque(ULONG *dst, const ULONG *src, ULONG count)
{
  ULONG c = 0;
  ULONG64 mask = 0xFF000000FF000000ULL;
  for (; c + 1u < count; c += 2u) {
    ULONG64 v;
    memcpy(&v, src + c, sizeof(v));
    v |= mask;
    memcpy(dst + c, &v, sizeof(v));
  }
  if (c < count) {
    dst[c] = src[c] | 0xFF000000u;
  }
}

static NTSTATUS capture_screen_bits(LONG x, LONG y, ULONG width, ULONG height,
                                    PVOID user_bits)
{
  if (!user_bits || !width || !height || width > 8192u || height > 8192u) {
    return STATUS_INVALID_PARAMETER;
  }

  SIZE_T row_bytes = (SIZE_T)width * 4u;
  ULONG batch_rows = height < 16u ? height : 16u;
  while (batch_rows > 1u && (SIZE_T)batch_rows * row_bytes > 65536u) {
    batch_rows >>= 1;
  }

  PUCHAR buf = W32Alloc((SIZE_T)batch_rows * row_bytes);
  if (!buf) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  NTSTATUS st = STATUS_SUCCESS;
  UserEnter();
  SURFACE *s = ScreenSurface();
  POINT org = ScreenOrigin();
  RECT area = {
    x - org.x,
    y - org.y,
    x - org.x + (LONG)width,
    y - org.y + (LONG)height,
  };
  if (s && s->Bits && s->Bpp == 32u) {
    RECT bounds = {0, 0, s->Width, s->Height};
    RECT clipped;
    if (RectIntersect(&clipped, &area, &bounds)) {
      ScreenCompose(&clipped);
    }
  }
  else {
    st = STATUS_UNSUCCESSFUL;
  }
  UserLeave();

  if (!NT_SUCCESS(st)) {
    W32Free(buf);
    return st;
  }

  for (ULONG r0 = 0; r0 < height && NT_SUCCESS(st); r0 += batch_rows) {
    ULONG n = height - r0;
    if (n > batch_rows) {
      n = batch_rows;
    }

    UserEnter();
    s = ScreenSurface();
    if (!s || !s->Bits || s->Bpp != 32u) {
      UserLeave();
      st = STATUS_UNSUCCESSFUL;
      break;
    }

    LONG left_pad = area.left < 0 ? -area.left : 0;
    if ((ULONG)left_pad > width) {
      left_pad = (LONG)width;
    }
    LONG valid_start = area.left + left_pad;
    LONG valid_count = s->Width - valid_start;
    if (valid_count < 0) {
      valid_count = 0;
    }
    if ((ULONG)(left_pad + valid_count) > width) {
      valid_count = (LONG)width - left_pad;
    }
    ULONG right_pad = width - (ULONG)left_pad - (ULONG)valid_count;

    for (ULONG k = 0; k < n; k++) {
      LONG sy = area.top + (LONG)(r0 + k);
      ULONG *dst = (ULONG *)(buf + (SIZE_T)k * row_bytes);
      if (sy >= 0 && sy < s->Height) {
        if (left_pad > 0) {
          capture_fill_black(dst, (ULONG)left_pad);
        }
        if (valid_count > 0) {
          const ULONG *src =
              (const ULONG *)(s->Bits + (LONG_PTR)sy * s->Stride) + valid_start;
          capture_copy_opaque(dst + left_pad, src, (ULONG)valid_count);
        }
        if (right_pad > 0) {
          capture_fill_black(dst + left_pad + valid_count, right_pad);
        }
      }
      else {
        capture_fill_black(dst, width);
      }
    }
    UserLeave();

    PUCHAR urow = (PUCHAR)user_bits + (SIZE_T)r0 * row_bytes;
    if (!NT_SUCCESS(MimeCopyToUser(urow, buf, (SIZE_T)n * row_bytes))) {
      st = STATUS_ACCESS_VIOLATION;
      break;
    }
  }

  W32Free(buf);
  return st;
}

NTSTATUS NTAPI NtDesktopCaptureBits(ULONG64 luid, LONG x, LONG y, ULONG width,
                                    ULONG height, ULONG flags, PVOID user_bits,
                                    PVOID reserved)
{
  (void)luid;
  (void)flags;
  (void)reserved;
  return capture_screen_bits(x, y, width, height, user_bits);
}

NTSTATUS NTAPI NtVisualCaptureBits(ULONG visual_id, LONG x, LONG y, ULONG width,
                                   ULONG height, ULONG format, ULONG flags,
                                   PVOID user_bits, PVOID reserved)
{
  (void)visual_id;
  (void)format;
  (void)flags;
  (void)reserved;
  return capture_screen_bits(x, y, width, height, user_bits);
}
