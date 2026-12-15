#include "../ntos.h"
#include "../se/se.h"

#define PCW_TAG KI_TAG('P', 'c', 'w', 'K')

#define PCW_OBJ_QUERY 0u
#define PCW_OBJ_USER_REG 1u
#define PCW_OBJ_NOTIFIER 2u

#define PCW_ACCESS_QUERY 0x00000001u
#define PCW_ACCESS_MODIFY 0x00000002u
#define PCW_ACCESS_ALL 0x000F0003u

#define PCW_IOCTL_MASK 0x00003FFCu
#define PCW_IOCTL_EXPECTED 0x00227FFFu
#define PCW_FUNC_COUNT 16u

#define PCW_VERSION_1 0x100u
#define PCW_VERSION_2 0x200u

#define PCW_CB_ADD_COUNTER 0u
#define PCW_CB_REMOVE_COUNTER 1u
#define PCW_CB_ENUMERATE_INSTANCES 2u
#define PCW_CB_COLLECT_DATA 3u

#define PCW_STATUS_INVALID_BUFFER_SIZE ((NTSTATUS)0xC0000206L)
#define PCW_STATUS_NOT_FOUND ((NTSTATUS)0xC0000225L)
#define PCW_STATUS_INVALID_DEVICE_STATE ((NTSTATUS)0xC0000184L)
#define PCW_STATUS_INVALID_PARAM_2 ((NTSTATUS)0xC00000F0L)
#define PCW_STATUS_INVALID_PARAM_4 ((NTSTATUS)0xC00000F2L)
#define PCW_STATUS_OBJECT_TYPE_MISMATCH ((NTSTATUS)0xC0000024L)

extern NTSTATUS NTAPI IoSetIoCompletionEx(
  PVOID port, PVOID key, PVOID apc_context, NTSTATUS status,
  ULONG_PTR information, BOOLEAN quota, PVOID mini);

typedef struct PCW_COMPLETION_CTX {
  PVOID Port;
  PVOID Key;
} PCW_COMPLETION_CTX;

typedef struct PCW_COUNTER_DESC {
  USHORT Id;
  USHORT StructIndex;
  USHORT Offset;
  USHORT Size;
} PCW_COUNTER_DESC;

typedef struct PCW_DATA_BLOCK {
  const void *Data;
  ULONG Size;
} PCW_DATA_BLOCK;

typedef struct PCW_MASK_INFO {
  ULONG64 CounterMask;
  PCUNICODE_STRING InstanceMask;
  ULONG InstanceId;
  BOOLEAN CollectMultiple;
  PVOID Buffer;
  PKEVENT CancelEvent;
} PCW_MASK_INFO;

typedef NTSTATUS (NTAPI *PCW_CALLBACK_FN)(
  ULONG type, PCW_MASK_INFO *info, PVOID context);

typedef struct PCW_REG_INFO {
  ULONG Version;
  PCUNICODE_STRING Name;
  ULONG CounterCount;
  PCW_COUNTER_DESC *Counters;
  PCW_CALLBACK_FN Callback;
  PVOID CallbackContext;
  ULONG Flags;
} PCW_REG_INFO;

typedef struct PCW_COUNTERSET PCW_COUNTERSET;
typedef struct PCW_KERNEL_REG PCW_KERNEL_REG;
typedef struct PCW_INSTANCE PCW_INSTANCE;
typedef struct PCW_NOTIFICATION PCW_NOTIFICATION;

struct PCW_COUNTERSET {
  LIST_ENTRY Link;
  UNICODE_STRING Name;
  LIST_ENTRY KernelRegs;
  LIST_ENTRY UserRegs;
  LIST_ENTRY Notifiers;
  SD_BLOB *Security;
};

struct PCW_KERNEL_REG {
  LIST_ENTRY CsLink;
  PCW_COUNTERSET *CounterSet;
  ULONG CounterCount;
  ULONG DataBlockCount;
  PCW_COUNTER_DESC *Counters;
  ULONG64 ValidMask;
  PCW_CALLBACK_FN Callback;
  PVOID CallbackContext;
  LIST_ENTRY Instances;
};

struct PCW_INSTANCE {
  LIST_ENTRY Link;
  PCW_KERNEL_REG *Reg;
  UNICODE_STRING Name;
  ULONG Id;
  ULONG DataCount;
  PCW_DATA_BLOCK Data[];
};

typedef struct PCW_QUERY_ITEM {
  LIST_ENTRY Link;
  PCW_COUNTERSET *CounterSet;
  UNICODE_STRING InstanceMask;
  ULONG ItemId;
  ULONG InstanceId;
  ULONG64 CounterMask;
  ULONG64 UserData;
  BOOLEAN Wildcard;
} PCW_QUERY_ITEM;

typedef struct PCW_QUERY_OBJ {
  ULONG Kind;
  PKEVENT CancelEvent;
  ULONG NextItemId;
  LIST_ENTRY Items;
} PCW_QUERY_OBJ;

typedef struct PCW_NOTIF_NODE {
  LIST_ENTRY Link;
  PCW_NOTIFICATION *Notif;
} PCW_NOTIF_NODE;

typedef struct PCW_USER_REG_OBJ {
  ULONG Kind;
  LIST_ENTRY CsLink;
  PCW_COUNTERSET *CounterSet;
  PVOID Port;
  PVOID Key;
  BOOLEAN Linked;
  BOOLEAN Disconnected;
  BOOLEAN InFlight;
  PCW_NOTIFICATION *Active;
  LIST_ENTRY Queue;
} PCW_USER_REG_OBJ;

typedef struct PCW_NOTIFIER_OBJ {
  ULONG Kind;
  LIST_ENTRY CsLink;
  PCW_COUNTERSET *CounterSet;
  BOOLEAN Linked;
  LUID Id;
} PCW_NOTIFIER_OBJ;

struct PCW_NOTIFICATION {
  volatile LONG RefCount;
  volatile LONG Pending;
  LUID NotifierId;
  ULONG Code;
  PUCHAR Input;
  ULONG InputLen;
  PUCHAR Reply;
  ULONG ReplyLen;
  ULONG ReplyCap;
  ULONG ReplyCount;
  BOOLEAN Cancelled;
  KEVENT Done;
};

typedef struct PCW_BUF {
  PUCHAR Data;
  ULONG Capacity;
  ULONG Required;
  ULONG Mode;
  ULONG InstanceCount;
  ULONG ValueCount;
  PCW_KERNEL_REG *Reg;
  PCUNICODE_STRING Mask;
  ULONG InstanceId;
  ULONG64 CounterMask;
  BOOLEAN Wildcard;
} PCW_BUF;

typedef struct PCW_IN_CREATE_QUERY {
  ULONG64 CancelEvent;
} PCW_IN_CREATE_QUERY;

typedef struct PCW_IN_ADD_ITEM {
  BOOLEAN Wildcard;
  UCHAR Pad0;
  USHORT CounterSetLen;
  USHORT InstanceMaskLen;
  USHORT Pad1;
  ULONG InstanceId;
  ULONG Pad2;
  ULONG64 QueryHandle;
  ULONG64 CounterSetBuf;
  ULONG64 InstanceMaskBuf;
  ULONG64 UserData;
  ULONG64 CounterMask;
} PCW_IN_ADD_ITEM;

typedef struct PCW_IN_REMOVE_ITEM {
  ULONG ItemId;
  ULONG Pad;
  ULONG64 QueryHandle;
} PCW_IN_REMOVE_ITEM;

typedef struct PCW_IN_SET_USER_DATA {
  ULONG ItemId;
  ULONG Pad;
  ULONG64 QueryHandle;
  ULONG64 UserData;
} PCW_IN_SET_USER_DATA;

typedef struct PCW_IN_COLLECT {
  ULONG64 QueryHandle;
} PCW_IN_COLLECT;

typedef struct PCW_IN_ENUM {
  USHORT CounterSetLen;
  USHORT InstanceMaskLen;
  ULONG Pad;
  ULONG64 CounterSetBuf;
  ULONG64 InstanceMaskBuf;
  ULONG64 CancelEvent;
} PCW_IN_ENUM;

typedef struct PCW_IN_SET_SEC {
  USHORT CounterSetLen;
  BOOLEAN Clear;
  UCHAR Pad;
  ULONG SecurityInfo;
  ULONG64 SecurityDescriptor;
  ULONG64 CounterSetBuf;
} PCW_IN_SET_SEC;

typedef struct PCW_IN_QUERY_SEC {
  ULONG SecurityInfo;
  USHORT CounterSetLen;
  USHORT Pad;
  ULONG64 CounterSetBuf;
} PCW_IN_QUERY_SEC;

typedef struct PCW_IN_REG_CS {
  USHORT CounterSetLen;
  USHORT Pad0[3];
  ULONG64 CounterSetBuf;
  ULONG64 FileHandle;
} PCW_IN_REG_CS;

typedef struct PCW_IN_HANDLE {
  ULONG64 Handle;
} PCW_IN_HANDLE;

typedef struct PCW_IN_COMPLETE {
  ULONG64 RegHandle;
  ULONG64 ReplyBuf;
  ULONG ReplyLen;
  NTSTATUS ReplyStatus;
} PCW_IN_COMPLETE;

typedef struct PCW_IN_CREATE_NOTIFIER {
  USHORT CounterSetLen;
  USHORT Pad0[3];
  ULONG64 CounterSetBuf;
} PCW_IN_CREATE_NOTIFIER;

typedef struct PCW_IN_SEND_NOTIF {
  LARGE_INTEGER Timeout;
  ULONG64 NotifierHandle;
  ULONG64 InputBuf;
  ULONG InputLen;
  ULONG Code;
  BOOLEAN HasTimeout;
  UCHAR Pad[7];
} PCW_IN_SEND_NOTIF;

typedef struct PCW_IN_SEND_STATELESS {
  LARGE_INTEGER Timeout;
  ULONG64 InputBuf;
  ULONG InputLen;
  ULONG Code;
  BOOLEAN HasTimeout;
  UCHAR Pad0;
  USHORT CounterSetLen;
  ULONG Pad1;
  ULONG64 CounterSetBuf;
} PCW_IN_SEND_STATELESS;

typedef struct PCW_IN_IS_ALIVE {
  LUID NotifierId;
  ULONG64 RegHandle;
} PCW_IN_IS_ALIVE;

static FAST_MUTEX g_pcw_lock;
static LIST_ENTRY g_countersets;
static POBJECT_TYPE g_pcw_type;
static SD_BLOB *g_pcw_default_sd;
static volatile LONG g_pcw_luid_low;
static BOOLEAN g_pcw_ready;

static const ULONG g_pcw_sd_mapping[4] = {
  0x00020001u, 0x00020002u, 0x00020000u, 0x000F0003u
};

static void pcw_ensure_init(void)
{
  if (!g_pcw_ready) {
    ExInitializeFastMutex(&g_pcw_lock);
    InitializeListHead(&g_countersets);
    g_pcw_ready = TRUE;
  }
}

static WCHAR pcw_fold(WCHAR c)
{
  return c >= L'a' && c <= L'z' ? (WCHAR)(c - 32) : c;
}

static BOOLEAN pcw_str_equal(PCUNICODE_STRING a, PCUNICODE_STRING b)
{
  if (a->Length != b->Length)
    return FALSE;
  ULONG n = a->Length / sizeof(WCHAR);
  for (ULONG i = 0; i < n; i++) {
    if (pcw_fold(a->Buffer[i]) != pcw_fold(b->Buffer[i]))
      return FALSE;
  }
  return TRUE;
}

static BOOLEAN pcw_match_wild(const WCHAR *pat, ULONG plen,
                              const WCHAR *str, ULONG slen)
{
  ULONG pi = 0;
  ULONG si = 0;
  ULONG star_p = ~0u;
  ULONG star_s = 0;
  while (si < slen) {
    if (pi < plen && pat[pi] == L'*') {
      star_p = pi++;
      star_s = si;
    }
    else if (pi < plen &&
             (pat[pi] == L'?' || pcw_fold(pat[pi]) == pcw_fold(str[si]))) {
      pi++;
      si++;
    }
    else if (star_p != ~0u) {
      pi = star_p + 1;
      si = ++star_s;
    }
    else {
      return FALSE;
    }
  }
  while (pi < plen && pat[pi] == L'*')
    pi++;
  return pi == plen;
}

static BOOLEAN pcw_matches(PCUNICODE_STRING mask, PCUNICODE_STRING name)
{
  if (!mask || !mask->Length)
    return TRUE;
  return pcw_match_wild(mask->Buffer, mask->Length / sizeof(WCHAR),
                        name->Buffer, name->Length / sizeof(WCHAR));
}

static NTSTATUS pcw_copy_in(void *dst, ULONG64 src, ULONG len,
                            KPROCESSOR_MODE mode)
{
  if (!len)
    return STATUS_SUCCESS;
  if (!src)
    return STATUS_ACCESS_VIOLATION;
  if (mode == UserMode)
    return KiCopyFromUser(dst, (const void *)(ULONG_PTR)src, len);
  memcpy(dst, (const void *)(ULONG_PTR)src, len);
  return STATUS_SUCCESS;
}

static NTSTATUS pcw_copy_out(PVOID dst, const void *src, ULONG len,
                             KPROCESSOR_MODE mode)
{
  if (!len)
    return STATUS_SUCCESS;
  if (!dst)
    return STATUS_ACCESS_VIOLATION;
  if (mode == UserMode)
    return KiCopyToUser(dst, src, len);
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static NTSTATUS pcw_capture_ustr(UNICODE_STRING *out, ULONG64 buf,
                                 USHORT len, KPROCESSOR_MODE mode)
{
  out->Length = 0;
  out->MaximumLength = 0;
  out->Buffer = nullptr;
  if (len & 1)
    return STATUS_INVALID_PARAMETER;
  if (!len)
    return STATUS_SUCCESS;
  PWSTR copy = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, (SIZE_T)len + sizeof(WCHAR), PCW_TAG);
  if (!copy)
    return STATUS_INSUFFICIENT_RESOURCES;
  NTSTATUS status = pcw_copy_in(copy, buf, len, mode);
  if (!NT_SUCCESS(status)) {
    ExFreePool(copy);
    return status;
  }
  copy[len / sizeof(WCHAR)] = 0;
  out->Buffer = copy;
  out->Length = len;
  out->MaximumLength = (USHORT)(len + sizeof(WCHAR));
  return STATUS_SUCCESS;
}

static void pcw_free_ustr(UNICODE_STRING *s)
{
  if (s->Buffer) {
    ExFreePool(s->Buffer);
    s->Buffer = nullptr;
  }
  s->Length = 0;
  s->MaximumLength = 0;
}

static SD_BLOB *pcw_default_sd(void)
{
  if (!g_pcw_default_sd) {
    const SD_ACE aces[3] = {
      {0, 0x000F0003u, SeSidSystem},
      {0, 0x000F0003u, SeSidAdministrators},
      {0, 0x00020001u, SeSidEveryone},
    };
    SeSdBuild(SeSidSystem, SeSidSystem, 0, aces, 3, &g_pcw_default_sd);
  }
  return g_pcw_default_sd;
}

static PCW_COUNTERSET *pcw_find_cs_locked(PCUNICODE_STRING name,
                                          BOOLEAN create)
{
  for (LIST_ENTRY *e = g_countersets.Flink; e != &g_countersets;
       e = e->Flink) {
    PCW_COUNTERSET *cs = CONTAINING_RECORD(e, PCW_COUNTERSET, Link);
    if (pcw_str_equal(&cs->Name, name))
      return cs;
  }
  if (!create)
    return nullptr;
  PCW_COUNTERSET *cs = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*cs), PCW_TAG);
  if (!cs)
    return nullptr;
  memset(cs, 0, sizeof(*cs));
  if (name->Length) {
    cs->Name.Buffer = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, (SIZE_T)name->Length + sizeof(WCHAR), PCW_TAG);
    if (!cs->Name.Buffer) {
      ExFreePool(cs);
      return nullptr;
    }
    memcpy(cs->Name.Buffer, name->Buffer, name->Length);
    cs->Name.Buffer[name->Length / sizeof(WCHAR)] = 0;
    cs->Name.Length = name->Length;
    cs->Name.MaximumLength = (USHORT)(name->Length + sizeof(WCHAR));
  }
  InitializeListHead(&cs->KernelRegs);
  InitializeListHead(&cs->UserRegs);
  InitializeListHead(&cs->Notifiers);
  InsertTailList(&g_countersets, &cs->Link);
  return cs;
}

static void pcw_notif_release(PCW_NOTIFICATION *n)
{
  if (!n)
    return;
  if (__atomic_sub_fetch(&n->RefCount, 1, __ATOMIC_ACQ_REL) == 0) {
    if (n->Input)
      ExFreePool(n->Input);
    if (n->Reply)
      ExFreePool(n->Reply);
    ExFreePool(n);
  }
}

static BOOLEAN pcw_buf_reserve(PCW_BUF *b, ULONG bytes, PUCHAR *out)
{
  if (out)
    *out = nullptr;
  ULONG pos = b->Required;
  if (pos + bytes < pos)
    return FALSE;
  b->Required = pos + bytes;
  if (b->Data && b->Required <= b->Capacity) {
    if (out)
      *out = b->Data + pos;
  }
  return TRUE;
}

static NTSTATUS pcw_buf_add_enum(PCW_BUF *b, PCUNICODE_STRING name, ULONG id)
{
  if (!pcw_matches(b->Mask, name))
    return STATUS_SUCCESS;
  ULONG name_bytes = name ? name->Length : 0;
  ULONG total = (8u + name_bytes + 2u + 7u) & ~7u;
  PUCHAR dst = nullptr;
  if (!pcw_buf_reserve(b, total, &dst))
    return STATUS_INTEGER_OVERFLOW;
  if (dst) {
    memset(dst, 0, total);
    memcpy(dst, &total, sizeof(ULONG));
    memcpy(dst + 4, &id, sizeof(ULONG));
    if (name_bytes)
      memcpy(dst + 8, name->Buffer, name_bytes);
    b->InstanceCount++;
  }
  return STATUS_SUCCESS;
}

static NTSTATUS pcw_buf_add_data(PCW_BUF *b, PCW_KERNEL_REG *reg,
                                 PCUNICODE_STRING name, ULONG id,
                                 ULONG count, const PCW_DATA_BLOCK *data)
{
  if (b->InstanceId != ~0u && b->InstanceId != id)
    return STATUS_SUCCESS;
  if (!pcw_matches(b->Mask, name))
    return STATUS_SUCCESS;
  if (!b->Wildcard && b->InstanceCount > 0)
    return STATUS_SUCCESS;

  ULONG name_bytes = name ? name->Length : 0;
  ULONG hdr_size = (16u + name_bytes + 2u + 7u) & ~7u;
  ULONG start = b->Required;
  PUCHAR inst_ptr = nullptr;
  if (!pcw_buf_reserve(b, hdr_size, &inst_ptr))
    return STATUS_INTEGER_OVERFLOW;

  ULONG64 mask = b->CounterMask & reg->ValidMask;
  b->ValueCount = 0;

  for (ULONG i = 0; i < reg->CounterCount; i++) {
    const PCW_COUNTER_DESC *d = &reg->Counters[i];
    if (d->Id < 64 && !(mask & (1ULL << d->Id)))
      continue;
    if (d->StructIndex >= count)
      return PCW_STATUS_INVALID_BUFFER_SIZE;
    const PCW_DATA_BLOCK *blk = &data[d->StructIndex];
    if ((ULONG)d->Offset + (ULONG)d->Size > blk->Size)
      return PCW_STATUS_INVALID_BUFFER_SIZE;
    ULONG vtotal = (8u + (ULONG)d->Size + 7u) & ~7u;
    PUCHAR vdst = nullptr;
    if (!pcw_buf_reserve(b, vtotal, &vdst))
      return STATUS_INTEGER_OVERFLOW;
    if (vdst) {
      memset(vdst, 0, vtotal);
      memcpy(vdst, &vtotal, sizeof(ULONG));
      memcpy(vdst + 4, &d->Id, sizeof(USHORT));
      memcpy(vdst + 6, &d->Size, sizeof(USHORT));
      if (d->Size && blk->Data)
        memcpy(vdst + 8, (const UCHAR *)blk->Data + d->Offset, d->Size);
      b->ValueCount++;
    }
  }

  if (inst_ptr) {
    ULONG inst_total = b->Required - start;
    memset(inst_ptr, 0, hdr_size);
    memcpy(inst_ptr, &inst_total, sizeof(ULONG));
    memcpy(inst_ptr + 4, &id, sizeof(ULONG));
    memcpy(inst_ptr + 8, &hdr_size, sizeof(ULONG));
    memcpy(inst_ptr + 12, &b->ValueCount, sizeof(ULONG));
    if (name_bytes)
      memcpy(inst_ptr + 16, name->Buffer, name_bytes);
    b->InstanceCount++;
  }
  return STATUS_SUCCESS;
}

static void pcw_post_notif_locked(PCW_USER_REG_OBJ *reg,
                                  PCW_NOTIFICATION *n)
{
  reg->InFlight = TRUE;
  reg->Active = n;
  PVOID port = reg->Port;
  PVOID key = reg->Key;
  if (port) {
    IoSetIoCompletionEx(port, key, (PVOID)(LONG_PTR)n->NotifierId.HighPart,
                        (NTSTATUS)n->NotifierId.LowPart,
                        (ULONG_PTR)n->Code, FALSE, nullptr);
  }
}

static void pcw_post_disconnect_locked(PCW_USER_REG_OBJ *reg)
{
  reg->InFlight = TRUE;
  reg->Active = nullptr;
  PVOID port = reg->Port;
  PVOID key = reg->Key;
  if (port) {
    IoSetIoCompletionEx(port, key, nullptr, STATUS_SUCCESS,
                        (ULONG_PTR)0xFFFFFFFFu, FALSE, nullptr);
  }
}

static void pcw_finish_notif_one_locked(PCW_NOTIFICATION *n)
{
  if (__atomic_sub_fetch(&n->Pending, 1, __ATOMIC_ACQ_REL) == 0)
    KeSetEvent(&n->Done, 0, FALSE);
}

static BOOLEAN pcw_disconnect_reg_locked(PCW_USER_REG_OBJ *reg)
{
  reg->Disconnected = TRUE;
  if (reg->Linked) {
    RemoveEntryList(&reg->CsLink);
    reg->Linked = FALSE;
  }
  while (!IsListEmpty(&reg->Queue)) {
    PCW_NOTIF_NODE *node = CONTAINING_RECORD(
      RemoveHeadList(&reg->Queue), PCW_NOTIF_NODE, Link);
    PCW_NOTIFICATION *n = node->Notif;
    ExFreePool(node);
    pcw_finish_notif_one_locked(n);
    pcw_notif_release(n);
  }
  return reg->InFlight;
}

static void pcw_object_close(PEPROCESS process, PVOID object,
                             ULONG handle_count)
{
  (void)process;
  if (handle_count > 1)
    return;
  ULONG kind = *(ULONG *)object;
  PVOID drop_port = nullptr;
  PCW_NOTIFICATION *drop_active = nullptr;

  ExAcquireFastMutex(&g_pcw_lock);
  if (kind == PCW_OBJ_USER_REG) {
    PCW_USER_REG_OBJ *reg = object;
    pcw_disconnect_reg_locked(reg);
    if (reg->Active) {
      drop_active = reg->Active;
      reg->Active = nullptr;
      pcw_finish_notif_one_locked(drop_active);
    }
    reg->InFlight = FALSE;
    drop_port = reg->Port;
    reg->Port = nullptr;
  }
  else if (kind == PCW_OBJ_NOTIFIER) {
    PCW_NOTIFIER_OBJ *not = object;
    if (not->Linked) {
      RemoveEntryList(&not->CsLink);
      not->Linked = FALSE;
    }
  }
  ExReleaseFastMutex(&g_pcw_lock);

  if (drop_active)
    pcw_notif_release(drop_active);
  if (drop_port)
    ObDereferenceObject(drop_port);
}

static void pcw_object_delete(PVOID object)
{
  ULONG kind = *(ULONG *)object;
  if (kind == PCW_OBJ_QUERY) {
    PCW_QUERY_OBJ *q = object;
    while (!IsListEmpty(&q->Items)) {
      PCW_QUERY_ITEM *it = CONTAINING_RECORD(
        RemoveHeadList(&q->Items), PCW_QUERY_ITEM, Link);
      pcw_free_ustr(&it->InstanceMask);
      ExFreePool(it);
    }
    if (q->CancelEvent)
      ObDereferenceObject(q->CancelEvent);
  }
  else if (kind == PCW_OBJ_USER_REG) {
    PCW_USER_REG_OBJ *reg = object;
    PVOID drop_port = nullptr;
    PCW_NOTIFICATION *drop_active = nullptr;
    ExAcquireFastMutex(&g_pcw_lock);
    pcw_disconnect_reg_locked(reg);
    if (reg->Active) {
      drop_active = reg->Active;
      reg->Active = nullptr;
      pcw_finish_notif_one_locked(drop_active);
    }
    drop_port = reg->Port;
    reg->Port = nullptr;
    ExReleaseFastMutex(&g_pcw_lock);
    if (drop_active)
      pcw_notif_release(drop_active);
    if (drop_port)
      ObDereferenceObject(drop_port);
  }
  else if (kind == PCW_OBJ_NOTIFIER) {
    PCW_NOTIFIER_OBJ *not = object;
    ExAcquireFastMutex(&g_pcw_lock);
    if (not->Linked) {
      RemoveEntryList(&not->CsLink);
      not->Linked = FALSE;
    }
    ExReleaseFastMutex(&g_pcw_lock);
  }
}

static NTSTATUS pcw_ref_obj(ULONG64 raw_handle, ULONG expected_kind,
                            ACCESS_MASK access, KPROCESSOR_MODE mode,
                            PVOID *out)
{
  *out = nullptr;
  PVOID obj = nullptr;
  NTSTATUS status = ObReferenceObjectByHandle(
    (HANDLE)(ULONG_PTR)raw_handle, access, g_pcw_type, mode, &obj, nullptr);
  if (!NT_SUCCESS(status))
    return status;
  if (*(ULONG *)obj != expected_kind) {
    ObDereferenceObject(obj);
    return PCW_STATUS_OBJECT_TYPE_MISMATCH;
  }
  *out = obj;
  return STATUS_SUCCESS;
}

static NTSTATUS pcw_op_create_query(const void *in_raw, PVOID out_user,
                                    ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_CREATE_QUERY *in = in_raw;
  PKEVENT cancel = nullptr;
  if (in->CancelEvent) {
    NTSTATUS status = ObReferenceObjectByHandle(
      (HANDLE)(ULONG_PTR)in->CancelEvent, SYNCHRONIZE, ExEventType, mode,
      (PVOID *)&cancel, nullptr);
    if (!NT_SUCCESS(status))
      return status;
  }
  PVOID obj = nullptr;
  NTSTATUS status = ObCreateObject(
    g_pcw_type, nullptr, mode, sizeof(PCW_QUERY_OBJ), &obj);
  if (!NT_SUCCESS(status)) {
    if (cancel)
      ObDereferenceObject(cancel);
    return status;
  }
  PCW_QUERY_OBJ *q = obj;
  memset(q, 0, sizeof(*q));
  q->Kind = PCW_OBJ_QUERY;
  q->CancelEvent = cancel;
  q->NextItemId = 1;
  InitializeListHead(&q->Items);

  HANDLE handle = nullptr;
  status = ObInsertObjectNamed(obj, nullptr, PCW_ACCESS_ALL, mode, &handle);
  if (!NT_SUCCESS(status))
    return status;
  ULONG64 hval = (ULONG64)(ULONG_PTR)handle;
  status = pcw_copy_out(out_user, &hval, sizeof(hval), mode);
  if (!NT_SUCCESS(status)) {
    NtClose(handle);
    return status;
  }
  *out_len = sizeof(hval);
  return STATUS_SUCCESS;
}

static NTSTATUS pcw_op_add_item(const void *in_raw, PVOID out_user,
                                ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_ADD_ITEM *in = in_raw;
  UNICODE_STRING cs_name = {};
  UNICODE_STRING mask = {};
  NTSTATUS status = pcw_capture_ustr(
    &cs_name, in->CounterSetBuf, in->CounterSetLen, mode);
  if (!NT_SUCCESS(status))
    return status;
  status = pcw_capture_ustr(
    &mask, in->InstanceMaskBuf, in->InstanceMaskLen, mode);
  if (!NT_SUCCESS(status)) {
    pcw_free_ustr(&cs_name);
    return status;
  }
  PCW_QUERY_OBJ *q = nullptr;
  status = pcw_ref_obj(
    in->QueryHandle, PCW_OBJ_QUERY, PCW_ACCESS_MODIFY, mode, (PVOID *)&q);
  if (!NT_SUCCESS(status)) {
    pcw_free_ustr(&mask);
    pcw_free_ustr(&cs_name);
    return status;
  }

  PCW_QUERY_ITEM *item = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*item), PCW_TAG);
  if (!item) {
    ObDereferenceObject(q);
    pcw_free_ustr(&mask);
    pcw_free_ustr(&cs_name);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(item, 0, sizeof(*item));

  ExAcquireFastMutex(&g_pcw_lock);
  PCW_COUNTERSET *cs = pcw_find_cs_locked(&cs_name, TRUE);
  if (!cs) {
    ExReleaseFastMutex(&g_pcw_lock);
    ExFreePool(item);
    ObDereferenceObject(q);
    pcw_free_ustr(&mask);
    pcw_free_ustr(&cs_name);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  item->CounterSet = cs;
  item->InstanceMask = mask;
  item->ItemId = q->NextItemId++;
  item->InstanceId = in->InstanceId;
  item->CounterMask = in->CounterMask;
  item->UserData = in->UserData;
  item->Wildcard = in->Wildcard != 0;
  InsertTailList(&q->Items, &item->Link);
  ULONG item_id = item->ItemId;
  ExReleaseFastMutex(&g_pcw_lock);

  pcw_free_ustr(&cs_name);
  ObDereferenceObject(q);

  status = pcw_copy_out(out_user, &item_id, sizeof(item_id), mode);
  if (NT_SUCCESS(status))
    *out_len = sizeof(item_id);
  return status;
}

static NTSTATUS pcw_op_remove_item(const void *in_raw, KPROCESSOR_MODE mode)
{
  const PCW_IN_REMOVE_ITEM *in = in_raw;
  PCW_QUERY_OBJ *q = nullptr;
  NTSTATUS status = pcw_ref_obj(
    in->QueryHandle, PCW_OBJ_QUERY, PCW_ACCESS_MODIFY, mode, (PVOID *)&q);
  if (!NT_SUCCESS(status))
    return status;

  PCW_QUERY_ITEM *found = nullptr;
  ExAcquireFastMutex(&g_pcw_lock);
  for (LIST_ENTRY *e = q->Items.Flink; e != &q->Items; e = e->Flink) {
    PCW_QUERY_ITEM *it = CONTAINING_RECORD(e, PCW_QUERY_ITEM, Link);
    if (it->ItemId == in->ItemId) {
      RemoveEntryList(&it->Link);
      found = it;
      break;
    }
  }
  ExReleaseFastMutex(&g_pcw_lock);
  ObDereferenceObject(q);

  if (!found)
    return PCW_STATUS_NOT_FOUND;
  pcw_free_ustr(&found->InstanceMask);
  ExFreePool(found);
  return STATUS_SUCCESS;
}

static NTSTATUS pcw_op_set_user_data(const void *in_raw, KPROCESSOR_MODE mode)
{
  const PCW_IN_SET_USER_DATA *in = in_raw;
  PCW_QUERY_OBJ *q = nullptr;
  NTSTATUS status = pcw_ref_obj(
    in->QueryHandle, PCW_OBJ_QUERY, PCW_ACCESS_MODIFY, mode, (PVOID *)&q);
  if (!NT_SUCCESS(status))
    return status;

  status = PCW_STATUS_NOT_FOUND;
  ExAcquireFastMutex(&g_pcw_lock);
  for (LIST_ENTRY *e = q->Items.Flink; e != &q->Items; e = e->Flink) {
    PCW_QUERY_ITEM *it = CONTAINING_RECORD(e, PCW_QUERY_ITEM, Link);
    if (it->ItemId == in->ItemId) {
      it->UserData = in->UserData;
      status = STATUS_SUCCESS;
      break;
    }
  }
  ExReleaseFastMutex(&g_pcw_lock);
  ObDereferenceObject(q);
  return status;
}

static NTSTATUS pcw_op_collect(const void *in_raw, PVOID out_user,
                               ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_COLLECT *in = in_raw;
  PCW_QUERY_OBJ *q = nullptr;
  NTSTATUS status = pcw_ref_obj(
    in->QueryHandle, PCW_OBJ_QUERY, PCW_ACCESS_QUERY, mode, (PVOID *)&q);
  if (!NT_SUCCESS(status))
    return status;

  ULONG cap = *out_len;
  PUCHAR kbuf = cap ? ExAllocatePool2(POOL_FLAG_NON_PAGED, cap, PCW_TAG)
                    : nullptr;
  if (cap && !kbuf) {
    ObDereferenceObject(q);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  PCW_BUF b = {};
  b.Data = kbuf;
  b.Capacity = cap;
  b.Mode = 0;

  PUCHAR top_hdr = nullptr;
  pcw_buf_reserve(&b, 16u, &top_hdr);
  ULONG item_count = 0;

  ExAcquireFastMutex(&g_pcw_lock);
  for (LIST_ENTRY *e = q->Items.Flink; e != &q->Items; e = e->Flink) {
    PCW_QUERY_ITEM *it = CONTAINING_RECORD(e, PCW_QUERY_ITEM, Link);
    if (q->CancelEvent && KeReadStateEvent(q->CancelEvent)) {
      status = STATUS_CANCELLED;
      break;
    }
    ULONG item_start = b.Required;
    PUCHAR item_hdr = nullptr;
    pcw_buf_reserve(&b, 32u, &item_hdr);

    b.InstanceCount = 0;
    b.Mask = &it->InstanceMask;
    b.InstanceId = it->InstanceId;
    b.CounterMask = it->CounterMask;
    b.Wildcard = it->Wildcard;

    NTSTATUS item_status = STATUS_SUCCESS;
    for (LIST_ENTRY *re = it->CounterSet->KernelRegs.Flink;
         re != &it->CounterSet->KernelRegs; re = re->Flink) {
      PCW_KERNEL_REG *kreg = CONTAINING_RECORD(re, PCW_KERNEL_REG, CsLink);
      b.Reg = kreg;
      for (LIST_ENTRY *ie = kreg->Instances.Flink; ie != &kreg->Instances;
           ie = ie->Flink) {
        PCW_INSTANCE *inst = CONTAINING_RECORD(ie, PCW_INSTANCE, Link);
        item_status = pcw_buf_add_data(
          &b, kreg, &inst->Name, inst->Id, inst->DataCount, inst->Data);
        if (!NT_SUCCESS(item_status))
          break;
      }
      if (!NT_SUCCESS(item_status))
        break;
      if (kreg->Callback && (it->Wildcard || b.InstanceCount == 0)) {
        PCW_MASK_INFO mi = {};
        mi.CounterMask = it->CounterMask;
        mi.InstanceMask = &it->InstanceMask;
        mi.InstanceId = it->InstanceId;
        mi.CollectMultiple = it->Wildcard;
        mi.Buffer = &b;
        mi.CancelEvent = q->CancelEvent;
        item_status = kreg->Callback(
          PCW_CB_COLLECT_DATA, &mi, kreg->CallbackContext);
        if (!NT_SUCCESS(item_status))
          break;
      }
    }

    if (item_hdr) {
      ULONG item_total = b.Required - item_start;
      ULONG hdr_sz = 32u;
      memset(item_hdr, 0, 32u);
      memcpy(item_hdr, &item_total, sizeof(ULONG));
      memcpy(item_hdr + 4, &hdr_sz, sizeof(ULONG));
      memcpy(item_hdr + 8, &b.InstanceCount, sizeof(ULONG));
      memcpy(item_hdr + 12, &item_status, sizeof(NTSTATUS));
      memcpy(item_hdr + 16, &it->CounterMask, sizeof(ULONG64));
      memcpy(item_hdr + 24, &it->UserData, sizeof(ULONG64));
      item_count++;
    }
  }
  ExReleaseFastMutex(&g_pcw_lock);

  if (NT_SUCCESS(status)) {
    if (top_hdr) {
      ULONG hdr_sz = 16u;
      ULONG zero = 0;
      memcpy(top_hdr, &b.Required, sizeof(ULONG));
      memcpy(top_hdr + 4, &hdr_sz, sizeof(ULONG));
      memcpy(top_hdr + 8, &item_count, sizeof(ULONG));
      memcpy(top_hdr + 12, &zero, sizeof(ULONG));
    }
    *out_len = b.Required;
    if (b.Required > cap) {
      status = STATUS_BUFFER_OVERFLOW;
    }
    else if (kbuf && b.Required) {
      status = pcw_copy_out(out_user, kbuf, b.Required, mode);
    }
  }
  if (kbuf)
    ExFreePool(kbuf);
  ObDereferenceObject(q);
  return status;
}

static NTSTATUS pcw_op_enumerate(const void *in_raw, PVOID out_user,
                                 ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_ENUM *in = in_raw;
  UNICODE_STRING cs_name = {};
  UNICODE_STRING mask = {};
  NTSTATUS status = pcw_capture_ustr(
    &cs_name, in->CounterSetBuf, in->CounterSetLen, mode);
  if (!NT_SUCCESS(status))
    return status;
  status = pcw_capture_ustr(
    &mask, in->InstanceMaskBuf, in->InstanceMaskLen, mode);
  if (!NT_SUCCESS(status)) {
    pcw_free_ustr(&cs_name);
    return status;
  }

  PKEVENT cancel = nullptr;
  if (in->CancelEvent) {
    status = ObReferenceObjectByHandle(
      (HANDLE)(ULONG_PTR)in->CancelEvent, SYNCHRONIZE, ExEventType, mode,
      (PVOID *)&cancel, nullptr);
    if (!NT_SUCCESS(status)) {
      pcw_free_ustr(&mask);
      pcw_free_ustr(&cs_name);
      return status;
    }
  }

  ULONG cap = *out_len;
  PUCHAR kbuf = cap ? ExAllocatePool2(POOL_FLAG_NON_PAGED, cap, PCW_TAG)
                    : nullptr;
  if (cap && !kbuf) {
    if (cancel)
      ObDereferenceObject(cancel);
    pcw_free_ustr(&mask);
    pcw_free_ustr(&cs_name);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  PCW_BUF b = {};
  b.Data = kbuf;
  b.Capacity = cap;
  b.Mode = 1;
  b.Mask = &mask;
  b.InstanceId = ~0u;
  b.Wildcard = TRUE;

  PUCHAR hdr = nullptr;
  pcw_buf_reserve(&b, 8u, &hdr);

  ExAcquireFastMutex(&g_pcw_lock);
  PCW_COUNTERSET *cs = pcw_find_cs_locked(&cs_name, FALSE);
  if (cs) {
    for (LIST_ENTRY *re = cs->KernelRegs.Flink; re != &cs->KernelRegs;
         re = re->Flink) {
      if (cancel && KeReadStateEvent(cancel)) {
        status = STATUS_CANCELLED;
        break;
      }
      PCW_KERNEL_REG *kreg = CONTAINING_RECORD(re, PCW_KERNEL_REG, CsLink);
      b.Reg = kreg;
      for (LIST_ENTRY *ie = kreg->Instances.Flink; ie != &kreg->Instances;
           ie = ie->Flink) {
        PCW_INSTANCE *inst = CONTAINING_RECORD(ie, PCW_INSTANCE, Link);
        status = pcw_buf_add_enum(&b, &inst->Name, inst->Id);
        if (!NT_SUCCESS(status))
          break;
      }
      if (!NT_SUCCESS(status))
        break;
      if (kreg->Callback) {
        PCW_MASK_INFO mi = {};
        mi.InstanceMask = &mask;
        mi.InstanceId = ~0u;
        mi.CollectMultiple = TRUE;
        mi.Buffer = &b;
        mi.CancelEvent = cancel;
        status = kreg->Callback(
          PCW_CB_ENUMERATE_INSTANCES, &mi, kreg->CallbackContext);
        if (!NT_SUCCESS(status))
          break;
      }
    }
  }
  ExReleaseFastMutex(&g_pcw_lock);

  if (NT_SUCCESS(status)) {
    if (hdr) {
      ULONG hdr_sz = 8u;
      memcpy(hdr, &b.InstanceCount, sizeof(ULONG));
      memcpy(hdr + 4, &hdr_sz, sizeof(ULONG));
    }
    *out_len = b.Required;
    if (b.Required > cap) {
      status = STATUS_BUFFER_OVERFLOW;
    }
    else if (kbuf && b.Required) {
      status = pcw_copy_out(out_user, kbuf, b.Required, mode);
    }
  }

  if (kbuf)
    ExFreePool(kbuf);
  if (cancel)
    ObDereferenceObject(cancel);
  pcw_free_ustr(&mask);
  pcw_free_ustr(&cs_name);
  return status;
}

static NTSTATUS pcw_op_set_security(const void *in_raw, KPROCESSOR_MODE mode)
{
  const PCW_IN_SET_SEC *in = in_raw;
  UNICODE_STRING cs_name = {};
  NTSTATUS status = pcw_capture_ustr(
    &cs_name, in->CounterSetBuf, in->CounterSetLen, mode);
  if (!NT_SUCCESS(status))
    return status;

  SD_BLOB *captured = nullptr;
  if (!in->Clear) {
    status = SeSdCapture(
      (const void *)(ULONG_PTR)in->SecurityDescriptor, mode, &captured);
    if (!NT_SUCCESS(status)) {
      pcw_free_ustr(&cs_name);
      return status;
    }
  }

  SD_BLOB *old_sd = nullptr;
  ExAcquireFastMutex(&g_pcw_lock);
  PCW_COUNTERSET *cs = pcw_find_cs_locked(&cs_name, !in->Clear);
  if (cs) {
    if (in->Clear) {
      old_sd = cs->Security;
      cs->Security = nullptr;
    }
    else {
      SD_BLOB *base = cs->Security ? cs->Security : pcw_default_sd();
      SD_BLOB *merged = nullptr;
      status = SeSdSet(
        in->SecurityInfo, captured, base, g_pcw_sd_mapping, mode, &merged);
      if (NT_SUCCESS(status)) {
        old_sd = cs->Security;
        cs->Security = merged;
      }
    }
  }
  ExReleaseFastMutex(&g_pcw_lock);

  if (old_sd)
    SeSdDereference(old_sd);
  if (captured)
    SeSdDereference(captured);
  pcw_free_ustr(&cs_name);
  return status;
}

static NTSTATUS pcw_op_query_security(const void *in_raw, PVOID out_user,
                                      ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_QUERY_SEC *in = in_raw;
  UNICODE_STRING cs_name = {};
  NTSTATUS status = pcw_capture_ustr(
    &cs_name, in->CounterSetBuf, in->CounterSetLen, mode);
  if (!NT_SUCCESS(status))
    return status;

  ExAcquireFastMutex(&g_pcw_lock);
  PCW_COUNTERSET *cs = pcw_find_cs_locked(&cs_name, FALSE);
  SD_BLOB *sd = (cs && cs->Security) ? cs->Security : pcw_default_sd();
  if (sd)
    SeSdReference(sd);
  ExReleaseFastMutex(&g_pcw_lock);

  pcw_free_ustr(&cs_name);
  if (!sd)
    return STATUS_INSUFFICIENT_RESOURCES;

  ULONG cap = *out_len;
  ULONG need = cap;
  PUCHAR kbuf = cap ? ExAllocatePool2(POOL_FLAG_NON_PAGED, cap, PCW_TAG)
                    : nullptr;
  if (cap && !kbuf) {
    SeSdDereference(sd);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  status = SeSdQuery(in->SecurityInfo, sd, kbuf, &need);
  SeSdDereference(sd);
  *out_len = need;
  if (status == STATUS_BUFFER_TOO_SMALL) {
    status = STATUS_BUFFER_OVERFLOW;
  }
  else if (NT_SUCCESS(status) && kbuf && need) {
    status = pcw_copy_out(out_user, kbuf, need, mode);
  }
  if (kbuf)
    ExFreePool(kbuf);
  return status;
}

static NTSTATUS pcw_op_register_cs(const void *in_raw, PVOID out_user,
                                   ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_REG_CS *in = in_raw;
  PFILE_OBJECT file = nullptr;
  NTSTATUS status = ObReferenceObjectByHandle(
    (HANDLE)(ULONG_PTR)in->FileHandle, 0, IoFileObjectTypeObject, mode,
    (PVOID *)&file, nullptr);
  if (!NT_SUCCESS(status))
    return status;

  PCW_COMPLETION_CTX *ctx = (PCW_COMPLETION_CTX *)file->CompletionContext;
  if (!ctx || !ctx->Port) {
    ObDereferenceObject(file);
    return STATUS_INVALID_HANDLE;
  }
  PVOID port = ctx->Port;
  PVOID key = ctx->Key;
  ObReferenceObject(port);
  ObDereferenceObject(file);

  UNICODE_STRING cs_name = {};
  status = pcw_capture_ustr(
    &cs_name, in->CounterSetBuf, in->CounterSetLen, mode);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(port);
    return status;
  }

  PVOID obj = nullptr;
  status = ObCreateObject(
    g_pcw_type, nullptr, mode, sizeof(PCW_USER_REG_OBJ), &obj);
  if (!NT_SUCCESS(status)) {
    pcw_free_ustr(&cs_name);
    ObDereferenceObject(port);
    return status;
  }
  PCW_USER_REG_OBJ *reg = obj;
  memset(reg, 0, sizeof(*reg));
  reg->Kind = PCW_OBJ_USER_REG;
  reg->Port = port;
  reg->Key = key;
  InitializeListHead(&reg->Queue);

  ExAcquireFastMutex(&g_pcw_lock);
  PCW_COUNTERSET *cs = pcw_find_cs_locked(&cs_name, TRUE);
  if (!cs) {
    ExReleaseFastMutex(&g_pcw_lock);
    pcw_free_ustr(&cs_name);
    ObDereferenceObject(obj);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  reg->CounterSet = cs;
  reg->Linked = TRUE;
  InsertTailList(&cs->UserRegs, &reg->CsLink);
  ExReleaseFastMutex(&g_pcw_lock);
  pcw_free_ustr(&cs_name);

  HANDLE handle = nullptr;
  status = ObInsertObjectNamed(obj, nullptr, PCW_ACCESS_ALL, mode, &handle);
  if (!NT_SUCCESS(status))
    return status;

  ULONG64 hval = (ULONG64)(ULONG_PTR)handle;
  status = pcw_copy_out(out_user, &hval, sizeof(hval), mode);
  if (!NT_SUCCESS(status)) {
    NtClose(handle);
    return status;
  }
  *out_len = sizeof(hval);
  return STATUS_SUCCESS;
}

static NTSTATUS pcw_op_read_notif(const void *in_raw, PVOID out_user,
                                  ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_HANDLE *in = in_raw;
  PCW_USER_REG_OBJ *reg = nullptr;
  NTSTATUS status = pcw_ref_obj(
    in->Handle, PCW_OBJ_USER_REG, PCW_ACCESS_QUERY, mode, (PVOID *)&reg);
  if (!NT_SUCCESS(status))
    return status;

  PCW_NOTIFICATION *n = nullptr;
  ExAcquireFastMutex(&g_pcw_lock);
  if (reg->Active && !reg->Disconnected) {
    n = reg->Active;
    __atomic_add_fetch(&n->RefCount, 1, __ATOMIC_RELAXED);
  }
  ExReleaseFastMutex(&g_pcw_lock);

  if (!n) {
    ObDereferenceObject(reg);
    return PCW_STATUS_INVALID_DEVICE_STATE;
  }

  ULONG cap = *out_len;
  ExAcquireFastMutex(&g_pcw_lock);
  if (n->Cancelled) {
    status = STATUS_CANCELLED;
  }
  else if (n->InputLen > cap) {
    *out_len = n->InputLen;
    status = STATUS_BUFFER_OVERFLOW;
  }
  else {
    *out_len = n->InputLen;
    status = STATUS_SUCCESS;
  }
  ExReleaseFastMutex(&g_pcw_lock);

  if (status == STATUS_SUCCESS && n->InputLen && n->Input)
    status = pcw_copy_out(out_user, n->Input, n->InputLen, mode);

  pcw_notif_release(n);
  ObDereferenceObject(reg);
  return status;
}

static NTSTATUS pcw_append_reply_locked(PCW_NOTIFICATION *n,
                                        const UCHAR *reply, ULONG len,
                                        NTSTATUS reply_status, ULONG pid)
{
  if (n->Cancelled)
    return STATUS_SUCCESS;
  ULONG aligned = (len + 7u) & ~7u;
  ULONG entry_size = 16u + aligned;
  if (entry_size < 16u || n->ReplyLen + entry_size < n->ReplyLen)
    return STATUS_INTEGER_OVERFLOW;

  ULONG new_len = n->ReplyLen + entry_size;
  if (new_len > n->ReplyCap) {
    ULONG new_cap = new_len < 256u ? 256u : new_len * 2u;
    PUCHAR grown = ExAllocatePool2(POOL_FLAG_NON_PAGED, new_cap, PCW_TAG);
    if (!grown)
      return STATUS_INSUFFICIENT_RESOURCES;
    if (n->Reply) {
      memcpy(grown, n->Reply, n->ReplyLen);
      ExFreePool(n->Reply);
    }
    n->Reply = grown;
    n->ReplyCap = new_cap;
  }

  PUCHAR dst = n->Reply + n->ReplyLen;
  memset(dst, 0, entry_size);
  memcpy(dst, &entry_size, sizeof(ULONG));
  memcpy(dst + 4, &len, sizeof(ULONG));
  memcpy(dst + 8, &pid, sizeof(ULONG));
  memcpy(dst + 12, &reply_status, sizeof(NTSTATUS));
  if (len && reply)
    memcpy(dst + 16, reply, len);

  n->ReplyLen = new_len;
  n->ReplyCount++;
  return STATUS_SUCCESS;
}

static NTSTATUS pcw_op_complete_notif(const void *in_raw, PVOID out_user,
                                      ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_COMPLETE *in = in_raw;
  PUCHAR kreply = nullptr;
  if (in->ReplyLen) {
    kreply = ExAllocatePool2(POOL_FLAG_NON_PAGED, in->ReplyLen, PCW_TAG);
    if (!kreply)
      return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = pcw_copy_in(kreply, in->ReplyBuf, in->ReplyLen, mode);
    if (!NT_SUCCESS(status)) {
      ExFreePool(kreply);
      return status;
    }
  }

  PCW_USER_REG_OBJ *reg = nullptr;
  NTSTATUS status = pcw_ref_obj(
    in->RegHandle, PCW_OBJ_USER_REG, PCW_ACCESS_QUERY, mode, (PVOID *)&reg);
  if (!NT_SUCCESS(status)) {
    if (kreply)
      ExFreePool(kreply);
    return status;
  }

  ULONG pid = (ULONG)(ULONG_PTR)PsGetCurrentProcessId();
  BOOLEAN disconnected = FALSE;
  PCW_NOTIFICATION *done = nullptr;

  ExAcquireFastMutex(&g_pcw_lock);
  if (!reg->InFlight) {
    ExReleaseFastMutex(&g_pcw_lock);
    ObDereferenceObject(reg);
    if (kreply)
      ExFreePool(kreply);
    return PCW_STATUS_INVALID_DEVICE_STATE;
  }
  done = reg->Active;
  reg->Active = nullptr;
  reg->InFlight = FALSE;

  if (done) {
    status = pcw_append_reply_locked(
      done, kreply, in->ReplyLen, in->ReplyStatus, pid);
    pcw_finish_notif_one_locked(done);
  }
  disconnected = reg->Disconnected;

  if (!disconnected) {
    while (!IsListEmpty(&reg->Queue)) {
      PCW_NOTIF_NODE *node = CONTAINING_RECORD(
        RemoveHeadList(&reg->Queue), PCW_NOTIF_NODE, Link);
      PCW_NOTIFICATION *next = node->Notif;
      ExFreePool(node);
      if (next->Cancelled) {
        pcw_finish_notif_one_locked(next);
        pcw_notif_release(next);
        continue;
      }
      pcw_post_notif_locked(reg, next);
      break;
    }
  }
  else if (reg->Port) {
    pcw_post_disconnect_locked(reg);
  }
  ExReleaseFastMutex(&g_pcw_lock);

  if (done)
    pcw_notif_release(done);
  if (kreply)
    ExFreePool(kreply);
  ObDereferenceObject(reg);

  if (NT_SUCCESS(status)) {
    status = pcw_copy_out(out_user, &disconnected, sizeof(disconnected), mode);
    if (NT_SUCCESS(status))
      *out_len = sizeof(disconnected);
  }
  return status;
}

static NTSTATUS pcw_op_disconnect(const void *in_raw, PVOID out_user,
                                  ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_HANDLE *in = in_raw;
  PCW_USER_REG_OBJ *reg = nullptr;
  NTSTATUS status = pcw_ref_obj(
    in->Handle, PCW_OBJ_USER_REG, PCW_ACCESS_QUERY, mode, (PVOID *)&reg);
  if (!NT_SUCCESS(status))
    return status;

  ExAcquireFastMutex(&g_pcw_lock);
  BOOLEAN in_flight = pcw_disconnect_reg_locked(reg);
  PVOID drop_port = reg->Port;
  reg->Port = nullptr;
  ExReleaseFastMutex(&g_pcw_lock);

  if (drop_port)
    ObDereferenceObject(drop_port);
  ObDereferenceObject(reg);

  status = pcw_copy_out(out_user, &in_flight, sizeof(in_flight), mode);
  if (NT_SUCCESS(status))
    *out_len = sizeof(in_flight);
  return status;
}

static NTSTATUS pcw_op_create_notifier(const void *in_raw, PVOID out_user,
                                       ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_CREATE_NOTIFIER *in = in_raw;
  UNICODE_STRING cs_name = {};
  NTSTATUS status = pcw_capture_ustr(
    &cs_name, in->CounterSetBuf, in->CounterSetLen, mode);
  if (!NT_SUCCESS(status))
    return status;

  PVOID obj = nullptr;
  status = ObCreateObject(
    g_pcw_type, nullptr, mode, sizeof(PCW_NOTIFIER_OBJ), &obj);
  if (!NT_SUCCESS(status)) {
    pcw_free_ustr(&cs_name);
    return status;
  }
  PCW_NOTIFIER_OBJ *not = obj;
  memset(not, 0, sizeof(*not));
  not->Kind = PCW_OBJ_NOTIFIER;
  not->Id.LowPart = (ULONG)__atomic_add_fetch(
    &g_pcw_luid_low, 1, __ATOMIC_RELAXED);
  not->Id.HighPart = 0;

  ExAcquireFastMutex(&g_pcw_lock);
  PCW_COUNTERSET *cs = pcw_find_cs_locked(&cs_name, TRUE);
  if (!cs) {
    ExReleaseFastMutex(&g_pcw_lock);
    pcw_free_ustr(&cs_name);
    ObDereferenceObject(obj);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  not->CounterSet = cs;
  not->Linked = TRUE;
  InsertTailList(&cs->Notifiers, &not->CsLink);
  ExReleaseFastMutex(&g_pcw_lock);
  pcw_free_ustr(&cs_name);

  HANDLE handle = nullptr;
  status = ObInsertObjectNamed(obj, nullptr, PCW_ACCESS_ALL, mode, &handle);
  if (!NT_SUCCESS(status))
    return status;

  ULONG64 hval = (ULONG64)(ULONG_PTR)handle;
  status = pcw_copy_out(out_user, &hval, sizeof(hval), mode);
  if (!NT_SUCCESS(status)) {
    NtClose(handle);
    return status;
  }
  *out_len = sizeof(hval);
  return STATUS_SUCCESS;
}

static NTSTATUS pcw_dispatch_notif(PCW_COUNTERSET *cs, LUID notifier_id,
                                   ULONG code, ULONG64 in_buf, ULONG in_len,
                                   BOOLEAN has_timeout, LARGE_INTEGER timeout,
                                   PVOID out_user, ULONG *out_len,
                                   KPROCESSOR_MODE mode)
{
  PUCHAR kinput = nullptr;
  if (in_len) {
    kinput = ExAllocatePool2(POOL_FLAG_NON_PAGED, in_len, PCW_TAG);
    if (!kinput)
      return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = pcw_copy_in(kinput, in_buf, in_len, mode);
    if (!NT_SUCCESS(status)) {
      ExFreePool(kinput);
      return status;
    }
  }

  PCW_NOTIFICATION *n = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*n), PCW_TAG);
  if (!n) {
    if (kinput)
      ExFreePool(kinput);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(n, 0, sizeof(*n));
  n->RefCount = 1;
  n->NotifierId = notifier_id;
  n->Code = code;
  n->Input = kinput;
  n->InputLen = in_len;
  n->ReplyLen = 8u;
  KeInitializeEvent(&n->Done, NotificationEvent, FALSE);

  ULONG sent = 0;
  ExAcquireFastMutex(&g_pcw_lock);
  if (cs) {
    for (LIST_ENTRY *e = cs->UserRegs.Flink; e != &cs->UserRegs;
         e = e->Flink) {
      PCW_USER_REG_OBJ *reg = CONTAINING_RECORD(
        e, PCW_USER_REG_OBJ, CsLink);
      if (reg->Disconnected || !reg->Port)
        continue;
      if (!reg->InFlight) {
        __atomic_add_fetch(&n->RefCount, 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(&n->Pending, 1, __ATOMIC_RELAXED);
        sent++;
        pcw_post_notif_locked(reg, n);
      }
      else {
        PCW_NOTIF_NODE *node = ExAllocatePool2(
          POOL_FLAG_NON_PAGED, sizeof(*node), PCW_TAG);
        if (!node)
          continue;
        __atomic_add_fetch(&n->RefCount, 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(&n->Pending, 1, __ATOMIC_RELAXED);
        node->Notif = n;
        InsertTailList(&reg->Queue, &node->Link);
        sent++;
      }
    }
  }
  ExReleaseFastMutex(&g_pcw_lock);

  NTSTATUS status = STATUS_SUCCESS;
  if (sent > 0) {
    PLARGE_INTEGER to = has_timeout ? &timeout : nullptr;
    status = KeWaitForSingleObject(&n->Done, Executive, KernelMode, TRUE, to);
    if (status != STATUS_SUCCESS) {
      ExAcquireFastMutex(&g_pcw_lock);
      n->Cancelled = TRUE;
      ExReleaseFastMutex(&g_pcw_lock);
      *out_len = 0;
      pcw_notif_release(n);
      return status;
    }
  }

  ULONG cap = *out_len;
  ULONG total = n->ReplyLen;
  *out_len = total;
  if (total > cap) {
    status = STATUS_BUFFER_OVERFLOW;
  }
  else {
    ULONG hdr[2] = {n->ReplyCount, total};
    if (n->Reply) {
      memcpy(n->Reply, hdr, sizeof(hdr));
      status = pcw_copy_out(out_user, n->Reply, total, mode);
    }
    else {
      status = pcw_copy_out(out_user, hdr, sizeof(hdr), mode);
    }
  }
  pcw_notif_release(n);
  return status;
}

static NTSTATUS pcw_op_send_notif(const void *in_raw, PVOID out_user,
                                  ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_SEND_NOTIF *in = in_raw;
  PCW_NOTIFIER_OBJ *not = nullptr;
  NTSTATUS status = pcw_ref_obj(
    in->NotifierHandle, PCW_OBJ_NOTIFIER, PCW_ACCESS_MODIFY, mode,
    (PVOID *)&not);
  if (!NT_SUCCESS(status))
    return status;

  status = pcw_dispatch_notif(
    not->CounterSet, not->Id, in->Code, in->InputBuf, in->InputLen,
    in->HasTimeout, in->Timeout, out_user, out_len, mode);
  ObDereferenceObject(not);
  return status;
}

static NTSTATUS pcw_op_send_stateless(const void *in_raw, PVOID out_user,
                                      ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_SEND_STATELESS *in = in_raw;
  UNICODE_STRING cs_name = {};
  NTSTATUS status = pcw_capture_ustr(
    &cs_name, in->CounterSetBuf, in->CounterSetLen, mode);
  if (!NT_SUCCESS(status))
    return status;

  ExAcquireFastMutex(&g_pcw_lock);
  PCW_COUNTERSET *cs = pcw_find_cs_locked(&cs_name, FALSE);
  ExReleaseFastMutex(&g_pcw_lock);
  pcw_free_ustr(&cs_name);

  LUID zero_id = {};
  return pcw_dispatch_notif(
    cs, zero_id, in->Code, in->InputBuf, in->InputLen,
    in->HasTimeout, in->Timeout, out_user, out_len, mode);
}

static NTSTATUS pcw_op_is_alive(const void *in_raw, PVOID out_user,
                                ULONG *out_len, KPROCESSOR_MODE mode)
{
  const PCW_IN_IS_ALIVE *in = in_raw;
  PCW_USER_REG_OBJ *reg = nullptr;
  NTSTATUS status = pcw_ref_obj(
    in->RegHandle, PCW_OBJ_USER_REG, PCW_ACCESS_QUERY, mode, (PVOID *)&reg);
  if (!NT_SUCCESS(status))
    return status;

  BOOLEAN alive = FALSE;
  ExAcquireFastMutex(&g_pcw_lock);
  PCW_COUNTERSET *cs = reg->CounterSet;
  if (cs) {
    for (LIST_ENTRY *e = cs->Notifiers.Flink; e != &cs->Notifiers;
         e = e->Flink) {
      PCW_NOTIFIER_OBJ *not = CONTAINING_RECORD(
        e, PCW_NOTIFIER_OBJ, CsLink);
      if (not->Id.LowPart == in->NotifierId.LowPart &&
          not->Id.HighPart == in->NotifierId.HighPart) {
        alive = TRUE;
        break;
      }
    }
  }
  ExReleaseFastMutex(&g_pcw_lock);
  ObDereferenceObject(reg);

  status = pcw_copy_out(out_user, &alive, sizeof(alive), mode);
  if (NT_SUCCESS(status))
    *out_len = sizeof(alive);
  return status;
}

static const struct {
  ULONG InSize;
  ULONG OutSize;
} g_pcw_ioctls[PCW_FUNC_COUNT] = {
  {8u, 8u},
  {56u, 4u},
  {16u, 0u},
  {24u, 0u},
  {8u, ~0u},
  {32u, ~0u},
  {24u, 0u},
  {16u, ~0u},
  {24u, 8u},
  {8u, ~0u},
  {24u, 1u},
  {8u, 1u},
  {16u, 8u},
  {40u, ~0u},
  {40u, ~0u},
  {16u, 1u},
};

static NTSTATUS pcw_complete_irp(PIRP irp, NTSTATUS status, ULONG_PTR info)
{
  irp->IoStatus.Status = status;
  irp->IoStatus.Information = info;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return status;
}

static NTSTATUS NTAPI pcw_create_close(PDEVICE_OBJECT device, PIRP irp)
{
  (void)device;
  return pcw_complete_irp(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI pcw_device_control(PDEVICE_OBJECT device, PIRP irp)
{
  (void)device;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
  ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
  ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
  PVOID in_user = stack->Parameters.DeviceIoControl.Type3InputBuffer;
  PVOID out_user = irp->UserBuffer;
  KPROCESSOR_MODE mode = irp->RequestorMode;

  if ((code | PCW_IOCTL_MASK) != PCW_IOCTL_EXPECTED)
    return pcw_complete_irp(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
  ULONG func = (code >> 2) & 0xFFFu;
  if (func >= PCW_FUNC_COUNT)
    return pcw_complete_irp(irp, STATUS_INVALID_DEVICE_REQUEST, 0);

  if (in_len != g_pcw_ioctls[func].InSize ||
      (g_pcw_ioctls[func].OutSize != ~0u &&
       out_len != g_pcw_ioctls[func].OutSize)) {
    return pcw_complete_irp(irp, PCW_STATUS_INVALID_BUFFER_SIZE, 0);
  }

  UCHAR in_buf[64] = {};
  NTSTATUS status = pcw_copy_in(
    in_buf, (ULONG64)(ULONG_PTR)in_user, in_len, mode);
  if (!NT_SUCCESS(status))
    return pcw_complete_irp(irp, status, 0);

  ULONG info = out_len;
  switch (func) {
  case 0:
    status = pcw_op_create_query(in_buf, out_user, &info, mode);
    break;
  case 1:
    status = pcw_op_add_item(in_buf, out_user, &info, mode);
    break;
  case 2:
    info = 0;
    status = pcw_op_remove_item(in_buf, mode);
    break;
  case 3:
    info = 0;
    status = pcw_op_set_user_data(in_buf, mode);
    break;
  case 4:
    status = pcw_op_collect(in_buf, out_user, &info, mode);
    break;
  case 5:
    status = pcw_op_enumerate(in_buf, out_user, &info, mode);
    break;
  case 6:
    info = 0;
    status = pcw_op_set_security(in_buf, mode);
    break;
  case 7:
    status = pcw_op_query_security(in_buf, out_user, &info, mode);
    break;
  case 8:
    status = pcw_op_register_cs(in_buf, out_user, &info, mode);
    break;
  case 9:
    status = pcw_op_read_notif(in_buf, out_user, &info, mode);
    break;
  case 10:
    status = pcw_op_complete_notif(in_buf, out_user, &info, mode);
    break;
  case 11:
    status = pcw_op_disconnect(in_buf, out_user, &info, mode);
    break;
  case 12:
    status = pcw_op_create_notifier(in_buf, out_user, &info, mode);
    break;
  case 13:
    status = pcw_op_send_notif(in_buf, out_user, &info, mode);
    break;
  case 14:
    status = pcw_op_send_stateless(in_buf, out_user, &info, mode);
    break;
  case 15:
    status = pcw_op_is_alive(in_buf, out_user, &info, mode);
    break;
  default:
    info = 0;
    status = STATUS_INVALID_DEVICE_REQUEST;
    break;
  }

  return pcw_complete_irp(irp, status, info);
}

static NTSTATUS NTAPI pcw_driver_entry(PDRIVER_OBJECT driver,
                                       PUNICODE_STRING registry)
{
  (void)registry;
  driver->MajorFunction[IRP_MJ_CREATE] = pcw_create_close;
  driver->MajorFunction[IRP_MJ_CLEANUP] = pcw_create_close;
  driver->MajorFunction[IRP_MJ_CLOSE] = pcw_create_close;
  driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = pcw_device_control;

  UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\PcwDrv");
  PDEVICE_OBJECT device = nullptr;
  NTSTATUS status = IoCreateDevice(
    driver, 0, &name, FILE_DEVICE_UNKNOWN, 0, FALSE, &device);
  if (NT_SUCCESS(status) && device)
    device->Flags &= ~(ULONG)DO_DEVICE_INITIALIZING;
  return status;
}

void ExInitializePcwDevice(void)
{
  pcw_ensure_init();
  OBJECT_TYPE_INITIALIZER init = {};
  init.ValidAccessMask = PCW_ACCESS_ALL;
  init.CloseProcedure = pcw_object_close;
  init.DeleteProcedure = pcw_object_delete;
  ObSetGenericMapping(&init, 0x00020001u, 0x00020002u, 0x00020000u,
                      PCW_ACCESS_ALL);
  g_pcw_type = ObCreateObjectType(L"PcwObject", &init);

  if (!NT_SUCCESS(IoCreateDriver(L"\\Driver\\Pcw", pcw_driver_entry, nullptr)))
    KiLogPrintf("pcw device failed to start");
}

NTSTATUS NTAPI PcwRegister(PVOID *registration, PVOID info_ptr)
{
  pcw_ensure_init();
  if (!registration || !info_ptr)
    return STATUS_INVALID_PARAMETER;
  *registration = nullptr;

  const PCW_REG_INFO *info = info_ptr;
  if (!info->Name || !info->Name->Length || (info->Name->Length & 1))
    return PCW_STATUS_INVALID_PARAM_2;
  if (info->Version != PCW_VERSION_1 && info->Version != PCW_VERSION_2)
    return PCW_STATUS_INVALID_PARAM_2;
  if (info->Version == PCW_VERSION_2 && (info->Flags & ~1u))
    return PCW_STATUS_INVALID_PARAM_2;

  PCW_KERNEL_REG *reg = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*reg), PCW_TAG);
  if (!reg)
    return STATUS_INSUFFICIENT_RESOURCES;
  memset(reg, 0, sizeof(*reg));

  if (info->CounterCount) {
    SIZE_T bytes = (SIZE_T)info->CounterCount * sizeof(PCW_COUNTER_DESC);
    reg->Counters = ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes, PCW_TAG);
    if (!reg->Counters) {
      ExFreePool(reg);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memcpy(reg->Counters, info->Counters, bytes);
    reg->CounterCount = info->CounterCount;
    for (ULONG i = 0; i < info->CounterCount; i++) {
      USHORT id = reg->Counters[i].Id;
      if (id < 64)
        reg->ValidMask |= (1ULL << id);
      ULONG need_blk = (ULONG)reg->Counters[i].StructIndex + 1u;
      if (need_blk > reg->DataBlockCount)
        reg->DataBlockCount = need_blk;
    }
  }
  reg->Callback = info->Callback;
  reg->CallbackContext = info->CallbackContext;
  InitializeListHead(&reg->Instances);

  ExAcquireFastMutex(&g_pcw_lock);
  PCW_COUNTERSET *cs = pcw_find_cs_locked(info->Name, TRUE);
  if (!cs) {
    ExReleaseFastMutex(&g_pcw_lock);
    if (reg->Counters)
      ExFreePool(reg->Counters);
    ExFreePool(reg);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  reg->CounterSet = cs;
  InsertTailList(&cs->KernelRegs, &reg->CsLink);
  ExReleaseFastMutex(&g_pcw_lock);

  *registration = reg;
  return STATUS_SUCCESS;
}

void NTAPI PcwUnregister(PVOID registration)
{
  if (!registration)
    return;
  PCW_KERNEL_REG *reg = registration;
  ExAcquireFastMutex(&g_pcw_lock);
  RemoveEntryList(&reg->CsLink);
  while (!IsListEmpty(&reg->Instances)) {
    PCW_INSTANCE *inst = CONTAINING_RECORD(
      RemoveHeadList(&reg->Instances), PCW_INSTANCE, Link);
    pcw_free_ustr(&inst->Name);
    ExFreePool(inst);
  }
  ExReleaseFastMutex(&g_pcw_lock);
  if (reg->Counters)
    ExFreePool(reg->Counters);
  ExFreePool(reg);
}

NTSTATUS NTAPI PcwCreateInstance(PVOID *instance, PVOID registration,
                                 PCUNICODE_STRING name, ULONG count,
                                 PVOID data_ptr)
{
  if (!instance || !registration)
    return STATUS_INVALID_PARAMETER;
  *instance = nullptr;
  PCW_KERNEL_REG *reg = registration;
  if (count != reg->DataBlockCount)
    return PCW_STATUS_INVALID_PARAM_4;

  const PCW_DATA_BLOCK *data = data_ptr;
  for (ULONG i = 0; i < reg->CounterCount; i++) {
    const PCW_COUNTER_DESC *d = &reg->Counters[i];
    if (!data || (ULONG)d->Offset + (ULONG)d->Size > data[d->StructIndex].Size)
      return PCW_STATUS_INVALID_BUFFER_SIZE;
  }

  SIZE_T alloc_sz = sizeof(PCW_INSTANCE) +
                    (SIZE_T)count * sizeof(PCW_DATA_BLOCK);
  PCW_INSTANCE *inst = ExAllocatePool2(POOL_FLAG_NON_PAGED, alloc_sz, PCW_TAG);
  if (!inst)
    return STATUS_INSUFFICIENT_RESOURCES;
  memset(inst, 0, alloc_sz);
  inst->Reg = reg;
  inst->Id = ~0u;
  inst->DataCount = count;
  if (count && data)
    memcpy(inst->Data, data, (SIZE_T)count * sizeof(PCW_DATA_BLOCK));

  if (name && name->Length) {
    inst->Name.Buffer = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, (SIZE_T)name->Length + sizeof(WCHAR), PCW_TAG);
    if (!inst->Name.Buffer) {
      ExFreePool(inst);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memcpy(inst->Name.Buffer, name->Buffer, name->Length);
    inst->Name.Buffer[name->Length / sizeof(WCHAR)] = 0;
    inst->Name.Length = name->Length;
    inst->Name.MaximumLength = (USHORT)(name->Length + sizeof(WCHAR));
  }

  ExAcquireFastMutex(&g_pcw_lock);
  InsertTailList(&reg->Instances, &inst->Link);
  ExReleaseFastMutex(&g_pcw_lock);

  *instance = inst;
  return STATUS_SUCCESS;
}

void NTAPI PcwCloseInstance(PVOID instance)
{
  if (!instance)
    return;
  PCW_INSTANCE *inst = instance;
  ExAcquireFastMutex(&g_pcw_lock);
  RemoveEntryList(&inst->Link);
  ExReleaseFastMutex(&g_pcw_lock);
  pcw_free_ustr(&inst->Name);
  ExFreePool(inst);
}

NTSTATUS NTAPI PcwAddInstance(PVOID buffer, PCUNICODE_STRING name, ULONG id,
                              ULONG count, PVOID data)
{
  if (!buffer)
    return STATUS_INVALID_PARAMETER;
  PCW_BUF *b = buffer;
  if (b->Mode == 1)
    return pcw_buf_add_enum(b, name, id);
  if (b->Mode == 0 && b->Reg)
    return pcw_buf_add_data(b, b->Reg, name, id, count, data);
  return STATUS_UNSUCCESSFUL;
}
