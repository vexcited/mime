#include "cm.h"

typedef struct _EX_RUNDOWN_REF {
    ULONG_PTR Count;
} EX_RUNDOWN_REF, *PEX_RUNDOWN_REF;
void NTAPI ExInitializeRundownProtection(PEX_RUNDOWN_REF ref);
BOOLEAN FASTCALL ExAcquireRundownProtection(PEX_RUNDOWN_REF ref);
void FASTCALL ExReleaseRundownProtection(PEX_RUNDOWN_REF ref);
void FASTCALL ExWaitForRundownProtectionRelease(PEX_RUNDOWN_REF ref);

#define STATUS_FLT_INSTANCE_ALTITUDE_COLLISION_ ((NTSTATUS)0xC01C0011L)
#define STATUS_INVALID_PARAMETER_3_ ((NTSTATUS)0xC00000F1L)
#define STATUS_INVALID_PARAMETER_6_ ((NTSTATUS)0xC00000F4L)
#define REG_NT_CALLBACK_OBJECT_CONTEXT_CLEANUP 0x28

typedef struct _REG_CALLBACK_CONTEXT_CLEANUP_INFORMATION {
  PVOID Object;
  PVOID ObjectContext;
  PVOID Reserved;
} REG_CALLBACK_CONTEXT_CLEANUP_INFORMATION;

LONG NTAPI RtlCompareAltitudes(PCUNICODE_STRING first, PCUNICODE_STRING second);

typedef NTSTATUS(NTAPI *EX_CALLBACK_FUNCTION)(PVOID context, PVOID argument1, PVOID argument2);

typedef struct CM_CALLBACK {
  struct CM_CALLBACK *Next;
  EX_CALLBACK_FUNCTION Function;
  PVOID Context;
  LARGE_INTEGER Cookie;
  EX_RUNDOWN_REF Rundown;
  /* held by every object context until its cleanup call is over. */
  EX_RUNDOWN_REF Contexts;
  BOOLEAN Removing;
  USHORT AltitudeLength;
  WCHAR Altitude[64];
} CM_CALLBACK;

static CM_CALLBACK *g_callbacks;
static KSPIN_LOCK g_lock;
static LONG64 g_next_cookie = 0x1000;
static LONG g_callback_count;

/* the calls in progress of every thread, newest first. */
static CM_CALL_FRAME *g_frames;

typedef struct OBJECT_CONTEXT {
  struct OBJECT_CONTEXT *Next;
  PVOID Object;
  CM_CALLBACK *Owner;
  PVOID Context;
} OBJECT_CONTEXT;

static OBJECT_CONTEXT *g_object_contexts;

static NTSTATUS register_callback(EX_CALLBACK_FUNCTION function,
                                  PCUNICODE_STRING altitude, PVOID context,
                                  PLARGE_INTEGER cookie,
                                  BOOLEAN allow_collision)
{
  if (!function || !cookie)
    return STATUS_INVALID_PARAMETER;
  if (altitude && altitude->Length > 63 * sizeof(WCHAR))
    return STATUS_INVALID_PARAMETER;
  CM_CALLBACK *c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c),
                                   KI_TAG('C', 'm', 'C', 'b'));
  if (!c)
    return STATUS_INSUFFICIENT_RESOURCES;
  memset(c, 0, sizeof(*c));
  c->Function = function;
  c->Context = context;
  c->Cookie.QuadPart = __atomic_add_fetch(&g_next_cookie, 1, __ATOMIC_RELAXED);
  ExInitializeRundownProtection(&c->Rundown);
  ExInitializeRundownProtection(&c->Contexts);
  if (altitude && altitude->Length && altitude->Buffer) {
    memcpy(c->Altitude, altitude->Buffer, altitude->Length);
    c->AltitudeLength = altitude->Length;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  CM_CALLBACK **at = &g_callbacks;
  if (c->AltitudeLength) {
    UNICODE_STRING mine = {c->AltitudeLength, c->AltitudeLength, c->Altitude};
    for (; *at; at = &(*at)->Next) {
      if (!(*at)->AltitudeLength)
        break;
      UNICODE_STRING theirs = {(*at)->AltitudeLength, (*at)->AltitudeLength,
                               (*at)->Altitude};
      LONG order = RtlCompareAltitudes(&mine, &theirs);
      if (!order && !allow_collision) {
        KeReleaseSpinLock(&g_lock, irql);
        ExFreePool(c);
        return STATUS_FLT_INSTANCE_ALTITUDE_COLLISION_;
      }
      if (order > 0)
        break;
    }
  }
  c->Next = *at;
  *at = c;
  __atomic_add_fetch(&g_callback_count, 1, __ATOMIC_RELEASE);
  KeReleaseSpinLock(&g_lock, irql);
  *cookie = c->Cookie;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI CmRegisterCallbackEx(EX_CALLBACK_FUNCTION function,
                                    PCUNICODE_STRING altitude, PVOID driver,
                                    PVOID context, PLARGE_INTEGER cookie,
                                    PVOID reserved)
{
  if (!driver)
    return STATUS_INVALID_PARAMETER_3_;
  if (reserved)
    return STATUS_INVALID_PARAMETER_6_;
  if (!altitude || !altitude->Length || !altitude->Buffer)
    return STATUS_INVALID_PARAMETER;
  return register_callback(function, altitude, context, cookie, FALSE);
}

NTSTATUS NTAPI CmRegisterCallback(EX_CALLBACK_FUNCTION function, PVOID context,
                                  PLARGE_INTEGER cookie)
{
  static const UNICODE_STRING legacy = RTL_CONSTANT_STRING(L"320000");
  return register_callback(function, &legacy, context, cookie, TRUE);
}

static PVOID lookup_object_context(PVOID object, const CM_CALLBACK *owner)
{
  if (!object || !__atomic_load_n(&g_object_contexts, __ATOMIC_ACQUIRE))
    return nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  OBJECT_CONTEXT *e = g_object_contexts;
  while (e && (e->Object != object || e->Owner != owner))
    e = e->Next;
  PVOID found = e ? e->Context : nullptr;
  KeReleaseSpinLock(&g_lock, irql);
  return found;
}

static void call_context_cleanup(OBJECT_CONTEXT *e)
{
  REG_CALLBACK_CONTEXT_CLEANUP_INFORMATION cleanup = {
    .Object = e->Object,
    .ObjectContext = e->Context,
  };
  KiInvokeCallback4((PVOID)e->Owner->Function, FALSE,
                    (ULONG_PTR)e->Owner->Context,
                    REG_NT_CALLBACK_OBJECT_CONTEXT_CLEANUP,
                    (ULONG_PTR)&cleanup, 0);
  ExReleaseRundownProtection(&e->Owner->Contexts);
}

NTSTATUS NTAPI CmUnRegisterCallback(LARGE_INTEGER cookie)
{
  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  CM_CALLBACK *found = g_callbacks;
  while (found &&
         (found->Removing || found->Cookie.QuadPart != cookie.QuadPart))
    found = found->Next;
  if (found)
    found->Removing = TRUE;
  KeReleaseSpinLock(&g_lock, irql);
  if (!found)
    return STATUS_INVALID_PARAMETER;

  /* a call in progress finds its next callback through this one. */
  ExWaitForRundownProtectionRelease(&found->Rundown);

  OBJECT_CONTEXT *gone = nullptr;
  KeAcquireSpinLock(&g_lock, &irql);
  CM_CALLBACK **link = &g_callbacks;
  while (*link != found)
    link = &(*link)->Next;
  *link = found->Next;
  __atomic_sub_fetch(&g_callback_count, 1, __ATOMIC_RELEASE);

  for (OBJECT_CONTEXT **at = &g_object_contexts; *at;) {
    OBJECT_CONTEXT *e = *at;
    /* a key being deleted cleans up its own contexts. */
    if (e->Owner == found && ObReferenceObjectSafe(e->Object)) {
      *at = e->Next;
      e->Next = gone;
      gone = e;
    }
    else {
      at = &e->Next;
    }
  }
  KeReleaseSpinLock(&g_lock, irql);

  while (gone) {
    OBJECT_CONTEXT *next = gone->Next;
    call_context_cleanup(gone);
    ObDereferenceObject(gone->Object);
    ExFreePool(gone);
    gone = next;
  }

  ExWaitForRundownProtectionRelease(&found->Contexts);
  ExFreePool(found);
  return STATUS_SUCCESS;
}

BOOLEAN CmpCallbacksPresent(void)
{
  return __atomic_load_n(&g_callback_count, __ATOMIC_ACQUIRE) > 0;
}

/*
 * a call made from inside a callback starts after that callback. the callback
 * found stays referenced until its post call.
 */
static CM_CALLBACK *next_callback(void)
{
  PETHREAD thread = PsCurrentThread();
  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  CM_CALL_FRAME *top = g_frames;
  while (top && top->Thread != thread)
    top = top->NextActive;

  CM_CALLBACK *c = top ? top->Callback->Next : g_callbacks;
  while (c && !ExAcquireRundownProtection(&c->Rundown))
    c = c->Next;
  KeReleaseSpinLock(&g_lock, irql);
  return c;
}

static CM_CALL_FRAME *push_frame(CM_CALL_STATE *state, CM_CALLBACK *callback)
{
  CM_CALL_FRAME *frame;
  if (state->Count < RTL_NUMBER_OF(state->Inline)) {
    frame = &state->Inline[state->Count];
  }
  else {
    frame = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*frame),
                            KI_TAG('C', 'M', 'c', 'i'));
    if (!frame)
      return nullptr;
  }
  frame->Previous = state->Last;
  frame->Thread = PsCurrentThread();
  frame->Callback = callback;
  frame->CallContext = nullptr;
  state->Last = frame;
  state->Count++;

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  frame->NextActive = g_frames;
  g_frames = frame;
  KeReleaseSpinLock(&g_lock, irql);
  return frame;
}

static void pop_frame(CM_CALL_STATE *state)
{
  CM_CALL_FRAME *frame = state->Last;
  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  CM_CALL_FRAME **link = &g_frames;
  while (*link != frame)
    link = &(*link)->NextActive;
  *link = frame->NextActive;
  KeReleaseSpinLock(&g_lock, irql);

  ExReleaseRundownProtection(&frame->Callback->Rundown);
  state->Last = frame->Previous;
  if (--state->Count >= RTL_NUMBER_OF(state->Inline))
    ExFreePool(frame);
}

/* the caller makes the post call whatever this returns. */
NTSTATUS CmpCallPreCallback(ULONG notify_class, PVOID info,
                            PVOID *call_ctx_slot, PVOID object,
                            PVOID *obj_ctx_slot, CM_CALL_STATE *state)
{
  CM_CALLBACK *c;
  while (CmpCallbacksPresent() && (c = next_callback())) {
    CM_CALL_FRAME *frame = push_frame(state, c);
    if (!frame) {
      ExReleaseRundownProtection(&c->Rundown);
      return STATUS_INSUFFICIENT_RESOURCES;
    }

    *obj_ctx_slot = lookup_object_context(object, c);
    NTSTATUS status = (NTSTATUS)KiInvokeCallback4(
        (PVOID)c->Function, FALSE, (ULONG_PTR)c->Context, notify_class,
        (ULONG_PTR)info, 0);
    if (!NT_SUCCESS(status) && notify_class != REG_NT_KEY_HANDLE_CLOSE) {
      pop_frame(state);
      return status;
    }
    frame->CallContext = *call_ctx_slot;
    *call_ctx_slot = nullptr;
  }
  return STATUS_SUCCESS;
}

NTSTATUS CmpCallPostCallback(ULONG notify_class, PVOID object,
                             NTSTATUS op_status, PVOID pre_info,
                             CM_CALL_STATE *state)
{
  REG_POST_OPERATION_INFO post = {
    .Object = object,
    .Status = op_status,
    .PreInformation = pre_info,
    .ReturnStatus = op_status,
  };
  while (state->Last) {
    CM_CALLBACK *c = state->Last->Callback;
    post.CallContext = state->Last->CallContext;
    post.ObjectContext = lookup_object_context(object, c);
    NTSTATUS status = (NTSTATUS)KiInvokeCallback4(
        (PVOID)c->Function, FALSE, (ULONG_PTR)c->Context, notify_class,
        (ULONG_PTR)&post, 0);
    pop_frame(state);
    if (status == STATUS_CALLBACK_BYPASS_)
      post.Status = post.ReturnStatus;
  }
  return post.Status;
}

void NTAPI CmGetCallbackVersion(PULONG major, PULONG minor)
{
    if (major)
        *major = 1;
    if (minor)
        *minor = 1;
}

ULONG CmQueryKeyObjectName(PVOID key, PWCHAR out, ULONG capacity);

/* the full name of a key as a counted string in pool, the buffer after the string itself. */
static PUNICODE_STRING key_name(PVOID key)
{
    ExAcquireFastMutex(&CmpLock);
    ULONG chars = CmQueryKeyObjectName(key, nullptr, 0);
    PUNICODE_STRING name = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(UNICODE_STRING) + (chars + 1) * sizeof(WCHAR),
                                           KI_TAG('C', 'm', 'N', 'm'));
    if (name) {
        name->Buffer = (PWCHAR)(name + 1);
        CmQueryKeyObjectName(key, name->Buffer, chars);
        name->Buffer[chars] = 0;
        name->Length = (USHORT)(chars * sizeof(WCHAR));
        name->MaximumLength = (USHORT)((chars + 1) * sizeof(WCHAR));
    }
    ExReleaseFastMutex(&CmpLock);
    return name;
}

/* the id of a key is the node behind it, the same for every handle to the key. */
NTSTATUS NTAPI CmCallbackGetKeyObjectIDEx(PLARGE_INTEGER cookie, PVOID object, PULONG_PTR id,
                                          PCUNICODE_STRING *name, ULONG flags)
{
    if (!object || flags || ObGetObjectType(object) != CmKeyType)
        return STATUS_INVALID_PARAMETER;
    CM_KEY_BODY *body = object;
    if (id)
        *id = (ULONG_PTR)body->Node;
    if (name) {
        *name = key_name(object);
        if (!*name)
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

void NTAPI CmCallbackReleaseKeyObjectIDEx(PCUNICODE_STRING name)
{
    if (name)
        ExFreePool((PVOID)name);
}

/* the older form: the name stays with the key object until it goes. */
NTSTATUS NTAPI CmCallbackGetKeyObjectID(PLARGE_INTEGER cookie, PVOID object, PULONG_PTR id, PCUNICODE_STRING *name)
{
    if (!object || ObGetObjectType(object) != CmKeyType)
        return STATUS_INVALID_PARAMETER;
    CM_KEY_BODY *body = object;
    if (id)
        *id = (ULONG_PTR)body->Node;
    if (!name)
        return STATUS_SUCCESS;
    PUNICODE_STRING kept = __atomic_load_n(&body->CallbackName, __ATOMIC_ACQUIRE);
    if (!kept) {
        PUNICODE_STRING fresh = key_name(object);
        if (!fresh)
            return STATUS_INSUFFICIENT_RESOURCES;
        if (__atomic_compare_exchange_n(&body->CallbackName, &kept, fresh, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            kept = fresh;
        else
            ExFreePool(fresh);
    }
    *name = kept;
    return STATUS_SUCCESS;
}

/* the hives a callback may wait for, by their mount points. */
static const PCWSTR machine_hives[] = {
    L"\\REGISTRY\\MACHINE\\HARDWARE", L"\\REGISTRY\\MACHINE\\SECURITY", L"\\REGISTRY\\MACHINE\\SOFTWARE",
    L"\\REGISTRY\\MACHINE\\SYSTEM",   L"\\REGISTRY\\USER\\.DEFAULT",    L"\\REGISTRY\\MACHINE\\SAM",
    L"\\REGISTRY\\MACHINE\\OSDATA",
};

typedef struct _WORK_QUEUE_ITEM {
    LIST_ENTRY List;
    void(NTAPI *WorkerRoutine)(PVOID parameter);
    PVOID Parameter;
} WORK_QUEUE_ITEM;
NTKERNELAPI void NTAPI ExQueueWorkItem(WORK_QUEUE_ITEM *item, ULONG type);

typedef struct {
    WORK_QUEUE_ITEM Item;
    NTSTATUS(NTAPI *Callback)(PVOID context, PVOID registration);
    PVOID Context;
    KEVENT Done;
} HIVE_LOADED;

static void NTAPI hive_loaded(PVOID parameter)
{
    HIVE_LOADED *h = parameter;
    h->Callback(h->Context, h);
    KeSetEvent(&h->Done, IO_NO_INCREMENT, FALSE);
}

/* mime loads every machine hive before any driver, so the callback is told at once, from a worker. */
NTSTATUS NTAPI CmRegisterMachineHiveLoadedNotification(PVOID callback, PVOID context, PCUNICODE_STRING mount_point,
                                                       PVOID *handle)
{
    if (!callback)
        return STATUS_INVALID_PARAMETER_1;
    if (!mount_point)
        return STATUS_INVALID_PARAMETER_3;
    if (!handle)
        return STATUS_INVALID_PARAMETER_4;
    ULONG i = 0;
    for (; i < RTL_NUMBER_OF(machine_hives); i++) {
        UNICODE_STRING name;
        RtlInitUnicodeString(&name, machine_hives[i]);
        if (RtlEqualUnicodeString(&name, mount_point, TRUE))
            break;
    }
    if (i == RTL_NUMBER_OF(machine_hives))
        return STATUS_OBJECT_PATH_NOT_FOUND;
    HIVE_LOADED *h = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*h), KI_TAG('C', 'M', '9', '2'));
    if (!h)
        return STATUS_INSUFFICIENT_RESOURCES;
    h->Callback = callback;
    h->Context = context;
    KeInitializeEvent(&h->Done, NotificationEvent, FALSE);
    h->Item.WorkerRoutine = hive_loaded;
    h->Item.Parameter = h;
    *handle = h;
    ExQueueWorkItem(&h->Item, 1 /* DelayedWorkQueue */);
    return STATUS_SUCCESS;
}

/* the registration goes once its callback has run. */
void NTAPI CmUnregisterMachineHiveLoadedNotification(PVOID handle)
{
    HIVE_LOADED *h = handle;
    if (!h)
        return;
    KeWaitForSingleObject(&h->Done, Executive, KernelMode, FALSE, nullptr);
    ExFreePool(h);
}

PVOID NTAPI CmGetBoundTransaction(PLARGE_INTEGER cookie, PVOID object)
{
  (void)cookie;
  if (!object)
    return nullptr;
  CM_KEY_BODY *body = (CM_KEY_BODY *)object;
  return body->Tx;
}

NTSTATUS NTAPI CmSetCallbackObjectContext(PVOID object, PLARGE_INTEGER cookie,
                                          PVOID context, PVOID *old)
{
  if (!object || ObGetObjectType(object) != CmKeyType)
    return STATUS_INVALID_PARAMETER_1;
  if (old)
    *old = nullptr;
  OBJECT_CONTEXT *fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fresh),
                                          KI_TAG('C', 'M', 'c', 'c'));

  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  CM_CALLBACK *owner = g_callbacks;
  while (owner && owner->Cookie.QuadPart != cookie->QuadPart)
    owner = owner->Next;
  OBJECT_CONTEXT *e = g_object_contexts;
  while (e && (e->Object != object || e->Owner != owner))
    e = e->Next;

  NTSTATUS status = STATUS_SUCCESS;
  if (!owner) {
    status = STATUS_INVALID_PARAMETER_2;
  }
  else if (e) {
    if (old)
      *old = e->Context;
    e->Context = context;
  }
  else if (!fresh) {
    status = STATUS_INSUFFICIENT_RESOURCES;
  }
  else {
    ExAcquireRundownProtection(&owner->Contexts);
    *fresh = (OBJECT_CONTEXT){g_object_contexts, object, owner, context};
    g_object_contexts = fresh;
    fresh = nullptr;
  }
  KeReleaseSpinLock(&g_lock, irql);
  if (fresh)
    ExFreePool(fresh);
  return status;
}

void CmpDropObjectContexts(PVOID object)
{
  if (!__atomic_load_n(&g_object_contexts, __ATOMIC_ACQUIRE))
    return;
  OBJECT_CONTEXT *gone = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  for (OBJECT_CONTEXT **at = &g_object_contexts; *at;) {
    OBJECT_CONTEXT *e = *at;
    if (e->Object == object) {
      *at = e->Next;
      e->Next = gone;
      gone = e;
    }
    else {
      at = &e->Next;
    }
  }
  KeReleaseSpinLock(&g_lock, irql);

  while (gone) {
    OBJECT_CONTEXT *next = gone->Next;
    call_context_cleanup(gone);
    ExFreePool(gone);
    gone = next;
  }
}
