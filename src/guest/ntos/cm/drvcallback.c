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
    USHORT AltitudeLength;
    WCHAR Altitude[64];
} CM_CALLBACK;

static CM_CALLBACK *g_callbacks;
static KSPIN_LOCK g_lock;
static LONG64 g_next_cookie = 0x1000;
static LONG g_callback_count;

typedef struct OBJECT_CONTEXT {
  struct OBJECT_CONTEXT *Next;
  PVOID Object;
  LONGLONG Cookie;
  PVOID Context;
  BOOLEAN HasRef;
} OBJECT_CONTEXT;

static OBJECT_CONTEXT *g_object_contexts;

static PVOID lookup_object_context(PVOID object, LONG64 cookie);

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

NTSTATUS NTAPI CmUnRegisterCallback(LARGE_INTEGER cookie)
{
  CM_CALLBACK *found = nullptr;
  OBJECT_CONTEXT *gone = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_lock, &irql);
  for (CM_CALLBACK **at = &g_callbacks; *at; at = &(*at)->Next) {
    if ((*at)->Cookie.QuadPart == cookie.QuadPart) {
      found = *at;
      *at = found->Next;
      __atomic_sub_fetch(&g_callback_count, 1, __ATOMIC_RELEASE);
      break;
    }
  }
  if (found) {
    for (OBJECT_CONTEXT **at = &g_object_contexts; *at;) {
      OBJECT_CONTEXT *e = *at;
      if (e->Cookie == cookie.QuadPart) {
        *at = e->Next;
        e->HasRef = e->Object && ObReferenceObjectSafe(e->Object);
        e->Next = gone;
        gone = e;
      }
      else {
        at = &e->Next;
      }
    }
  }
  KeReleaseSpinLock(&g_lock, irql);
  if (!found)
    return STATUS_INVALID_PARAMETER;
  ExWaitForRundownProtectionRelease(&found->Rundown);
  while (gone) {
    OBJECT_CONTEXT *next = gone->Next;
    REG_CALLBACK_CONTEXT_CLEANUP_INFORMATION cleanup = {
      .Object = gone->Object,
      .ObjectContext = gone->Context,
      .Reserved = nullptr,
    };
    found->Function(
      found->Context,
      (PVOID)(ULONG_PTR)REG_NT_CALLBACK_OBJECT_CONTEXT_CLEANUP, &cleanup);
    if (gone->HasRef)
      ObDereferenceObject(gone->Object);
    ExFreePool(gone);
    gone = next;
  }
  ExFreePool(found);
  return STATUS_SUCCESS;
}

BOOLEAN CmpCallbacksPresent(void)
{
    return __atomic_load_n(&g_callback_count, __ATOMIC_ACQUIRE) > 0;
}

static ULONG snapshot_callbacks(CM_CALLBACK **out, ULONG cap)
{
    ULONG n = 0;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    for (CM_CALLBACK *c = g_callbacks; c && n < cap; c = c->Next) {
        if (ExAcquireRundownProtection(&c->Rundown))
            out[n++] = c;
    }
    KeReleaseSpinLock(&g_lock, irql);
    return n;
}

typedef struct CM_ACTIVE_CALL {
    PETHREAD Thread;
    CM_CALLBACK *Callback;
} CM_ACTIVE_CALL;

#define CM_MAX_ACTIVE_CALLS 64

static CM_ACTIVE_CALL g_active_calls[CM_MAX_ACTIVE_CALLS];

static LONG cm_enter_callback(PETHREAD thread, CM_CALLBACK *c)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    for (ULONG i = 0; i < CM_MAX_ACTIVE_CALLS; i++) {
        if (g_active_calls[i].Thread == thread && g_active_calls[i].Callback == c) {
            KeReleaseSpinLock(&g_lock, irql);
            return -1;
        }
    }
    LONG slot = -1;
    for (ULONG i = 0; i < CM_MAX_ACTIVE_CALLS; i++) {
        if (!g_active_calls[i].Thread) {
            g_active_calls[i].Thread = thread;
            g_active_calls[i].Callback = c;
            slot = (LONG)i;
            break;
        }
    }
    KeReleaseSpinLock(&g_lock, irql);
    return slot;
}

static void cm_leave_callback(LONG slot)
{
    if (slot < 0 || slot >= CM_MAX_ACTIVE_CALLS)
        return;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    g_active_calls[slot].Thread = nullptr;
    g_active_calls[slot].Callback = nullptr;
    KeReleaseSpinLock(&g_lock, irql);
}

NTSTATUS CmpCallPreCallback(ULONG notify_class, PVOID info, PVOID *call_ctx_slot, PVOID object, PVOID *obj_ctx_slot,
                            CM_CALL_STATE *state)
{
    if (state)
        state->Count = 0;
    if (!CmpCallbacksPresent())
        return STATUS_SUCCESS;
    PETHREAD cur = PsCurrentThread();
    CM_CALLBACK *list[32];
    ULONG count = snapshot_callbacks(list, RTL_NUMBER_OF(list));
    NTSTATUS result = STATUS_SUCCESS;
    for (ULONG i = 0; i < count; i++) {
        CM_CALLBACK *c = list[i];
        LONG slot = cm_enter_callback(cur, c);
        if (slot < 0)
            continue;
        if (call_ctx_slot)
            *call_ctx_slot = nullptr;
        if (obj_ctx_slot)
            *obj_ctx_slot = object ? lookup_object_context(object, c->Cookie.QuadPart) : nullptr;
        NTSTATUS s = c->Function(c->Context, (PVOID)(ULONG_PTR)notify_class, info);
        cm_leave_callback(slot);
        if (s != STATUS_SUCCESS) {
            result = s;
            break;
        }
        if (state && state->Count < CM_MAX_CALL_CONTEXTS) {
            state->Cookies[state->Count] = c->Cookie.QuadPart;
            state->Contexts[state->Count] = call_ctx_slot ? *call_ctx_slot : nullptr;
            state->Count++;
        }
    }
    for (ULONG i = 0; i < count; i++)
        ExReleaseRundownProtection(&list[i]->Rundown);
    return result;
}

NTSTATUS CmpCallPostCallback(ULONG notify_class, PVOID object, NTSTATUS op_status, PVOID pre_info,
                             const CM_CALL_STATE *state)
{
    if (!CmpCallbacksPresent())
        return op_status;
    PETHREAD cur = PsCurrentThread();
    NTSTATUS final_status = op_status;
    if (state) {
        if (!state->Count)
            return op_status;
        for (ULONG i = state->Count; i > 0; i--) {
            LONG64 cookie = state->Cookies[i - 1];
            CM_CALLBACK *c = nullptr;
            KIRQL irql;
            KeAcquireSpinLock(&g_lock, &irql);
            for (CM_CALLBACK *cur_cb = g_callbacks; cur_cb; cur_cb = cur_cb->Next) {
                if (cur_cb->Cookie.QuadPart == cookie) {
                    if (ExAcquireRundownProtection(&cur_cb->Rundown))
                        c = cur_cb;
                    break;
                }
            }
            KeReleaseSpinLock(&g_lock, irql);
            if (!c)
                continue;
            LONG slot = cm_enter_callback(cur, c);
            if (slot < 0) {
                ExReleaseRundownProtection(&c->Rundown);
                continue;
            }
            REG_POST_OPERATION_INFO post = {
                .Object = object,
                .Status = final_status,
                .PreInformation = pre_info,
                .ReturnStatus = final_status,
                .CallContext = state->Contexts[i - 1],
                .ObjectContext = object ? lookup_object_context(object, c->Cookie.QuadPart) : nullptr,
            };
            NTSTATUS s = c->Function(c->Context, (PVOID)(ULONG_PTR)notify_class, &post);
            cm_leave_callback(slot);
            if (s == STATUS_CALLBACK_BYPASS_)
                final_status = post.ReturnStatus;
            ExReleaseRundownProtection(&c->Rundown);
        }
        return final_status;
    }
    CM_CALLBACK *list[32];
    ULONG count = snapshot_callbacks(list, RTL_NUMBER_OF(list));
    for (ULONG i = count; i > 0; i--) {
        CM_CALLBACK *c = list[i - 1];
        LONG slot = cm_enter_callback(cur, c);
        if (slot < 0)
            continue;
        REG_POST_OPERATION_INFO post = {
            .Object = object,
            .Status = final_status,
            .PreInformation = pre_info,
            .ReturnStatus = final_status,
            .CallContext = nullptr,
            .ObjectContext = object ? lookup_object_context(object, c->Cookie.QuadPart) : nullptr,
        };
        NTSTATUS s = c->Function(c->Context, (PVOID)(ULONG_PTR)notify_class, &post);
        cm_leave_callback(slot);
        if (s == STATUS_CALLBACK_BYPASS_)
            final_status = post.ReturnStatus;
    }
    for (ULONG i = 0; i < count; i++)
        ExReleaseRundownProtection(&list[i]->Rundown);
    return final_status;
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

static PVOID lookup_object_context(PVOID object, LONG64 cookie)
{
    if (!__atomic_load_n(&g_object_contexts, __ATOMIC_ACQUIRE))
        return nullptr;
    PVOID found = nullptr;
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    for (OBJECT_CONTEXT *e = g_object_contexts; e; e = e->Next) {
        if (e->Object == object && e->Cookie == cookie) {
            found = e->Context;
            break;
        }
    }
    KeReleaseSpinLock(&g_lock, irql);
    return found;
}

NTSTATUS NTAPI CmSetCallbackObjectContext(PVOID object, PLARGE_INTEGER cookie, PVOID context, PVOID *old)
{
    if (!object || ObGetObjectType(object) != CmKeyType)
        return STATUS_INVALID_PARAMETER_1;
    if (old)
        *old = nullptr;
    OBJECT_CONTEXT *fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*fresh), KI_TAG('C', 'M', 'c', 'c'));
    KIRQL irql;
    KeAcquireSpinLock(&g_lock, &irql);
    OBJECT_CONTEXT *e = g_object_contexts;
    while (e && !(e->Object == object && e->Cookie == cookie->QuadPart))
        e = e->Next;
    NTSTATUS status = STATUS_SUCCESS;
    if (e) {
        if (old)
            *old = e->Context;
        e->Context = context;
    } else {
        CM_CALLBACK *c = g_callbacks;
        while (c && c->Cookie.QuadPart != cookie->QuadPart)
            c = c->Next;
        if (!c) {
            status = STATUS_INVALID_PARAMETER_2;
        } else if (!fresh) {
            status = STATUS_INSUFFICIENT_RESOURCES;
        } else {
            *fresh = (OBJECT_CONTEXT){g_object_contexts, object, cookie->QuadPart, context, FALSE};
            g_object_contexts = fresh;
            fresh = nullptr;
        }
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
    CM_CALLBACK *owner = nullptr;
    KeAcquireSpinLock(&g_lock, &irql);
    for (CM_CALLBACK *c = g_callbacks; c; c = c->Next) {
      if (c->Cookie.QuadPart == gone->Cookie) {
        if (ExAcquireRundownProtection(&c->Rundown))
          owner = c;
        break;
      }
    }
    KeReleaseSpinLock(&g_lock, irql);
    if (owner) {
      REG_CALLBACK_CONTEXT_CLEANUP_INFORMATION cleanup = {
          .Object = gone->Object,
          .ObjectContext = gone->Context,
          .Reserved = nullptr,
      };
      owner->Function(owner->Context,
                      (PVOID)(ULONG_PTR)REG_NT_CALLBACK_OBJECT_CONTEXT_CLEANUP,
                      &cleanup);
      ExReleaseRundownProtection(&owner->Rundown);
    }
    ExFreePool(gone);
    gone = next;
  }
}
