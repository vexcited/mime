#include "../ntos.h"
#include <stdarg.h>

/*
 * what the driver verifier's extension calls back into: rule classes and their violations, plugins and their per
 * thread data, and the tracking of objects. the verifier never runs in mime, so no rule class is enabled, no plugin
 * loads and nothing is tracked; the configuration a caller registers is still kept and found.
 */
#define STATUS_VERIFIER_DISABLED_ ((NTSTATUS)0xC0000C74L)
#define CAR_TAG KI_TAG('C', 'a', 'r', 'N')
#define VIOLATION_DETAILS_SIZE 0x58

typedef struct RULE_CLASS {
    struct RULE_CLASS *Next;
    UCHAR Configuration[64];
    ULONG FirstRule, LastRule;
} RULE_CLASS;

static RULE_CLASS *g_classes;
static KSPIN_LOCK g_classes_lock;

NTSTATUS NTAPI CarInitializeRuleViolationDetails(PVOID details)
{
    if (!details)
        return STATUS_INVALID_PARAMETER;
    memset(details, 0, VIOLATION_DETAILS_SIZE);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI CarCreateRuleViolationDetails(PVOID *details)
{
    if (!details)
        return STATUS_INVALID_PARAMETER;
    *details = ExAllocatePool2(POOL_FLAG_NON_PAGED, VIOLATION_DETAILS_SIZE, CAR_TAG);
    return *details ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

void NTAPI CarDeleteRuleViolationDetails(PVOID *details)
{
    if (!details || !*details)
        return;
    ExFreePoolWithTag(*details, CAR_TAG);
    *details = nullptr;
}

static RULE_CLASS **find_class(ULONG id)
{
    RULE_CLASS **at = &g_classes;
    while (*at && ((PULONG)(*at)->Configuration)[1] != id)
        at = &(*at)->Next;
    return at;
}

void NTAPI CarDeregisterRuleClassConfiguration(ULONG id)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_classes_lock, &irql);
    RULE_CLASS **at = find_class(id), *gone = *at;
    if (gone)
        *at = gone->Next;
    KeReleaseSpinLock(&g_classes_lock, irql);
    if (gone)
        ExFreePoolWithTag(gone, CAR_TAG);
}

/* a rule class's configuration of 64 bytes, its id the second word; its rules take the ids of its range. */
NTSTATUS NTAPI CarRegisterRuleClassConfiguration(const UCHAR *configuration)
{
    if (!configuration)
        return STATUS_INVALID_PARAMETER;
    ULONG id = ((const ULONG *)configuration)[1];
    CarDeregisterRuleClassConfiguration(id);
    RULE_CLASS *c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), CAR_TAG);
    if (!c)
        return STATUS_NO_MEMORY;
    memcpy(c->Configuration, configuration, sizeof(c->Configuration));
    c->FirstRule = (id << 16) + 0x10000;
    c->LastRule = c->FirstRule | 0xFFFF;
    KIRQL irql;
    KeAcquireSpinLock(&g_classes_lock, &irql);
    c->Next = g_classes;
    g_classes = c;
    KeReleaseSpinLock(&g_classes_lock, irql);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI CarRegisterDefaultRuleClassConfiguration(ULONG type, ULONG id)
{
    ULONG configuration[16] = {type, id, 5, 3};
    return CarRegisterRuleClassConfiguration((const UCHAR *)configuration);
}

NTSTATUS NTAPI CarSetCustomRuleIdRange(ULONG id, ULONG first, ULONG last)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_classes_lock, &irql);
    RULE_CLASS *c = *find_class(id);
    if (c) {
        c->FirstRule = first;
        c->LastRule = last;
    }
    KeReleaseSpinLock(&g_classes_lock, irql);
    return c ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

/* an override of one rule's action, one to six; the actions never run without the verifier. */
NTSTATUS NTAPI CarRegisterRuleOverride(ULONG id, ULONG rule, ULONG action, ULONG flags, ULONG reserved)
{
    if (action - 1 > 5)
        return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&g_classes_lock, &irql);
    BOOLEAN found = *find_class(id) != nullptr;
    KeReleaseSpinLock(&g_classes_lock, irql);
    return found ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

extern BOOLEAN VfVerifierEnabled;

typedef struct _DIF_TRACKED_OBJ {
  struct _DIF_TRACKED_OBJ *Next;
  ULONG Plugin;
  ULONG Type;
  PVOID Object;
} DIF_TRACKED_OBJ;

typedef struct _DIF_THREAD_CTX {
  struct _DIF_THREAD_CTX *Next;
  PKTHREAD Thread;
  ULONG Plugin;
  ULONG Length;
  UCHAR Data[];
} DIF_THREAD_CTX;

typedef struct _DIF_PLUGIN_ENTRY {
  struct _DIF_PLUGIN_ENTRY *Next;
  ULONG Id;
  ULONG RuleClass;
  PVOID Plugin;
  PVOID Callbacks;
} DIF_PLUGIN_ENTRY;

typedef void(NTAPI *PDIF_OBJTRK_DELETE_CB)(PVOID object, ULONG type);

static volatile LONG64 g_car_violation_count;
static ULONG g_car_last_violation_rule;
static KSPIN_LOCK g_dif_lock;
static DIF_PLUGIN_ENTRY *g_dif_plugins;
static DIF_TRACKED_OBJ *g_dif_objs;
static DIF_THREAD_CTX *g_dif_tctx;

NTSTATUS NTAPI CarReportDifPluginRuleViolation(PVOID plugin, ULONG rule,
                                               PVOID context, PVOID details)
{
  (void)context;
  if (!plugin && !details)
    return STATUS_INVALID_PARAMETER;
  __atomic_store_n(&g_car_last_violation_rule, rule, __ATOMIC_RELEASE);
  __atomic_add_fetch(&g_car_violation_count, 1, __ATOMIC_RELAXED);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DifRegisterPlugin(PVOID plugin, ULONG id, ULONG rule_class,
                                 PVOID callbacks)
{
  if (!plugin || !callbacks)
    return STATUS_INVALID_PARAMETER;
  if (!__atomic_load_n(&VfVerifierEnabled, __ATOMIC_ACQUIRE))
    return STATUS_VERIFIER_DISABLED_;

  DIF_PLUGIN_ENTRY *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e),
                                        CAR_TAG);
  if (!e)
    return STATUS_NO_MEMORY;
  e->Id = id;
  e->RuleClass = rule_class;
  e->Plugin = plugin;
  e->Callbacks = callbacks;

  KIRQL irql;
  KeAcquireSpinLock(&g_dif_lock, &irql);
  e->Next = g_dif_plugins;
  g_dif_plugins = e;
  KeReleaseSpinLock(&g_dif_lock, irql);
  return STATUS_SUCCESS;
}

PVOID NTAPI DifGetPluginPerDriverData(ULONG plugin, PVOID driver)
{
  if (!driver)
    return nullptr;
  PVOID out = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_dif_lock, &irql);
  for (DIF_PLUGIN_ENTRY *e = g_dif_plugins; e; e = e->Next) {
    if (e->Id == plugin) {
      out = e->Plugin;
      break;
    }
  }
  KeReleaseSpinLock(&g_dif_lock, irql);
  return out;
}

NTSTATUS NTAPI DifRegisterObjectTracking(ULONG rule_class, ULONG flags,
                                         PVOID callbacks)
{
  (void)rule_class;
  (void)flags;
  if (!callbacks)
    return STATUS_INVALID_PARAMETER;
  if (!__atomic_load_n(&VfVerifierEnabled, __ATOMIC_ACQUIRE))
    return STATUS_ACCESS_DENIED;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DifObjTrkInsertItem(ULONG plugin, PVOID object, ULONG type)
{
  if (!object)
    return STATUS_INVALID_PARAMETER;
  DIF_TRACKED_OBJ *node = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*node),
                                          CAR_TAG);
  if (!node)
    return STATUS_NO_MEMORY;
  node->Plugin = plugin;
  node->Type = type;
  node->Object = object;

  KIRQL irql;
  KeAcquireSpinLock(&g_dif_lock, &irql);
  node->Next = g_dif_objs;
  g_dif_objs = node;
  KeReleaseSpinLock(&g_dif_lock, irql);
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI DifObjTrkRemoveItem(ULONG plugin, PVOID object, ULONG type)
{
  if (!object)
    return FALSE;
  DIF_TRACKED_OBJ *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_dif_lock, &irql);
  for (DIF_TRACKED_OBJ **pp = &g_dif_objs; *pp; pp = &(*pp)->Next) {
    if ((*pp)->Plugin == plugin && (*pp)->Object == object &&
        (*pp)->Type == type) {
      found = *pp;
      *pp = found->Next;
      break;
    }
  }
  KeReleaseSpinLock(&g_dif_lock, irql);
  if (!found)
    return FALSE;
  ExFreePoolWithTag(found, CAR_TAG);
  return TRUE;
}

void NTAPI DifObjTrkQeuryInvokeDeleteRange(PVOID start, SIZE_T size,
                                           PVOID callback, ULONG flags)
{
  (void)flags;
  if (!start || !size)
    return;
  ULONG_PTR lo = (ULONG_PTR)start;
  ULONG_PTR hi = lo + size;
  DIF_TRACKED_OBJ *removed = nullptr;

  KIRQL irql;
  KeAcquireSpinLock(&g_dif_lock, &irql);
  DIF_TRACKED_OBJ **pp = &g_dif_objs;
  while (*pp) {
    ULONG_PTR addr = (ULONG_PTR)(*pp)->Object;
    if (addr >= lo && addr < hi) {
      DIF_TRACKED_OBJ *cur = *pp;
      *pp = cur->Next;
      cur->Next = removed;
      removed = cur;
    }
    else {
      pp = &(*pp)->Next;
    }
  }
  KeReleaseSpinLock(&g_dif_lock, irql);

  PDIF_OBJTRK_DELETE_CB fn = (PDIF_OBJTRK_DELETE_CB)callback;
  while (removed) {
    DIF_TRACKED_OBJ *next = removed->Next;
    if (fn)
      fn(removed->Object, removed->Type);
    ExFreePoolWithTag(removed, CAR_TAG);
    removed = next;
  }
}

BOOLEAN NTAPI DifPluginSimplePerfControl(ULONG count, ULONG start, ULONG end)
{
  if (count > end)
    return FALSE;
  if (count < start)
    return TRUE;
  ULONG step = count >= 10000 * start  ? 100000
               : count >= 1000 * start ? 10000
               : count >= 100 * start  ? 1000
               : count >= 10 * start   ? 100
                                       : 10;
  return count == step * (count / step);
}

BOOLEAN NTAPI DifPopThreadContextData(ULONG plugin, PVOID data, ULONG length)
{
  PKTHREAD self = KiCurrentThread();
  DIF_THREAD_CTX *found = nullptr;
  KIRQL irql;

  KeAcquireSpinLock(&g_dif_lock, &irql);
  for (DIF_THREAD_CTX **pp = &g_dif_tctx; *pp; pp = &(*pp)->Next) {
    if ((*pp)->Thread == self && (*pp)->Plugin == plugin) {
      found = *pp;
      *pp = found->Next;
      break;
    }
  }
  KeReleaseSpinLock(&g_dif_lock, irql);

  if (!found)
    return FALSE;
  if (data && length) {
    ULONG copy = length < found->Length ? length : found->Length;
    memcpy(data, found->Data, copy);
  }
  ExFreePoolWithTag(found, CAR_TAG);
  return TRUE;
}

NTSTATUS NTAPI DifPushThreadContextData(ULONG plugin, const void *data,
                                        ULONG length)
{
  if (!data || !length || length > 0x10000u)
    return STATUS_INVALID_PARAMETER;
  DIF_THREAD_CTX *node = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                         sizeof(*node) + length, CAR_TAG);
  if (!node)
    return STATUS_NO_MEMORY;
  node->Thread = KiCurrentThread();
  node->Plugin = plugin;
  node->Length = length;
  memcpy(node->Data, data, length);

  KIRQL irql;
  KeAcquireSpinLock(&g_dif_lock, &irql);
  node->Next = g_dif_tctx;
  g_dif_tctx = node;
  KeReleaseSpinLock(&g_dif_lock, irql);
  return STATUS_SUCCESS;
}

PVOID NTAPI DifFindThreadContextData(ULONG plugin)
{
  PKTHREAD self = KiCurrentThread();
  PVOID result = nullptr;
  KIRQL irql;

  KeAcquireSpinLock(&g_dif_lock, &irql);
  for (DIF_THREAD_CTX *e = g_dif_tctx; e; e = e->Next) {
    if (e->Thread == self && e->Plugin == plugin) {
      result = e->Data;
      break;
    }
  }
  KeReleaseSpinLock(&g_dif_lock, irql);
  return result;
}

/* each driver under verification with data of the plugin; there are none. */
NTSTATUS NTAPI DifEnumeratePluginData(ULONG plugin, ULONG max, PVOID callback, PVOID context, PULONG count)
{
    if (!callback || !count)
        return STATUS_INVALID_PARAMETER;
    *count = 0;
    return STATUS_SUCCESS;
}

ULONG vDbgPrintEx(ULONG component, ULONG level, PCSTR format, va_list ap);

/* the verifier's debug output, at passive level only, as windows prints it. */
void __cdecl DifUtilDbgPrint(PCSTR format, ...)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;
    va_list ap;
    va_start(ap, format);
    vDbgPrintEx(101 /* DPFLTR_VERIFIER_ID */, 0, format, ap);
    va_end(ap);
}

typedef struct _CAR_OVERRIDE {
  struct _CAR_OVERRIDE *Next;
  ULONG ClassId;
  ULONG RuleId;
  ULONG Action;
  ULONG CustomId;
} CAR_OVERRIDE;

typedef struct _VF_CTX_ENTRY {
  struct _VF_CTX_ENTRY *Next;
  PVOID Object;
  ULONG ContextId;
  PVOID Context;
} VF_CTX_ENTRY;

static CAR_OVERRIDE *g_car_overrides;
static VF_CTX_ENTRY *g_vf_contexts;
static volatile LONG64 g_vf_driver_fails;

NTSTATUS NTAPI CarCopyRuleViolationDetails(PVOID dst, const void *src)
{
  if (!dst || !src)
    return STATUS_INVALID_PARAMETER;
  memcpy(dst, src, VIOLATION_DETAILS_SIZE);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI CarRegisterRuleOverrideAllContexts(ULONG id, ULONG rule,
                                                  ULONG action, ULONG flags)
{
  (void)flags;
  if (action - 1u > 5u)
    return STATUS_INVALID_PARAMETER;
  CAR_OVERRIDE *ov = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ov), CAR_TAG);
  if (!ov)
    return STATUS_NO_MEMORY;
  ov->ClassId = id;
  ov->RuleId = rule;
  ov->Action = action;
  ov->CustomId = 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_classes_lock, &irql);
  ov->Next = g_car_overrides;
  g_car_overrides = ov;
  KeReleaseSpinLock(&g_classes_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI CarRegisterRuleOverridesAllContexts(ULONG id, const ULONG *rules,
                                                   ULONG count, ULONG action,
                                                   ULONG flags)
{
  if (!rules || !count || action - 1u > 5u)
    return STATUS_INVALID_PARAMETER;
  for (ULONG i = 0; i < count; i++) {
    NTSTATUS st = CarRegisterRuleOverrideAllContexts(id, rules[i], action,
                                                     flags);
    if (!NT_SUCCESS(st))
      return st;
  }
  return STATUS_SUCCESS;
}

void NTAPI CarDeregisterRuleOverride(ULONG id, ULONG rule)
{
  CAR_OVERRIDE *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_classes_lock, &irql);
  for (CAR_OVERRIDE **pp = &g_car_overrides; *pp; pp = &(*pp)->Next) {
    if ((*pp)->ClassId == id && (*pp)->RuleId == rule) {
      found = *pp;
      *pp = found->Next;
      break;
    }
  }
  KeReleaseSpinLock(&g_classes_lock, irql);
  if (found)
    ExFreePoolWithTag(found, CAR_TAG);
}

NTSTATUS NTAPI CarSetCustomIdInRuleOverride(ULONG id, ULONG rule,
                                            ULONG custom_id)
{
  BOOLEAN found = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_classes_lock, &irql);
  for (CAR_OVERRIDE *ov = g_car_overrides; ov; ov = ov->Next) {
    if (ov->ClassId == id && ov->RuleId == rule) {
      ov->CustomId = custom_id;
      found = TRUE;
      break;
    }
  }
  KeReleaseSpinLock(&g_classes_lock, irql);
  return found ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

ULONG NTAPI CarQueryReportAction(ULONG id, ULONG rule)
{
  ULONG action = 0;
  KIRQL irql;
  KeAcquireSpinLock(&g_classes_lock, &irql);
  for (CAR_OVERRIDE *ov = g_car_overrides; ov; ov = ov->Next) {
    if (ov->ClassId == id && ov->RuleId == rule) {
      action = ov->Action;
      break;
    }
  }
  KeReleaseSpinLock(&g_classes_lock, irql);
  return action;
}

ULONG NTAPI CarQueryReportActionForTriage(ULONG id, ULONG rule)
{
  return CarQueryReportAction(id, rule);
}

void NTAPI VfFailDriver(ULONG code, ULONG_PTR p1, ULONG_PTR p2, ULONG_PTR p3,
                        ULONG_PTR p4, PCSTR message, PCSTR format, ...)
{
  (void)code;
  (void)p1;
  (void)p2;
  (void)p3;
  (void)p4;
  (void)message;
  (void)format;
  __atomic_add_fetch(&g_vf_driver_fails, 1, __ATOMIC_RELAXED);
}

NTSTATUS NTAPI VfInsertContext(PVOID object, ULONG context_id, PVOID context)
{
  if (!object || !context)
    return STATUS_INVALID_PARAMETER;
  VF_CTX_ENTRY *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), CAR_TAG);
  if (!e)
    return STATUS_NO_MEMORY;
  e->Object = object;
  e->ContextId = context_id;
  e->Context = context;
  KIRQL irql;
  KeAcquireSpinLock(&g_dif_lock, &irql);
  e->Next = g_vf_contexts;
  g_vf_contexts = e;
  KeReleaseSpinLock(&g_dif_lock, irql);
  return STATUS_SUCCESS;
}

static PVOID vf_query_context_common(PVOID object, ULONG context_id)
{
  if (!object)
    return nullptr;
  PVOID out = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_dif_lock, &irql);
  for (VF_CTX_ENTRY *e = g_vf_contexts; e; e = e->Next) {
    if (e->Object == object && e->ContextId == context_id) {
      out = e->Context;
      break;
    }
  }
  KeReleaseSpinLock(&g_dif_lock, irql);
  return out;
}

PVOID NTAPI VfQueryDeviceContext(PDEVICE_OBJECT device, ULONG context_id)
{
  return vf_query_context_common(device, context_id);
}

PVOID NTAPI VfQueryDriverContext(PDRIVER_OBJECT driver, ULONG context_id)
{
  return vf_query_context_common(driver, context_id);
}

PVOID NTAPI VfQueryIrpContext(PIRP irp, ULONG context_id)
{
  return vf_query_context_common(irp, context_id);
}

PVOID NTAPI VfRemoveContext(PVOID object, ULONG context_id)
{
  if (!object)
    return nullptr;
  VF_CTX_ENTRY *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_dif_lock, &irql);
  for (VF_CTX_ENTRY **pp = &g_vf_contexts; *pp; pp = &(*pp)->Next) {
    if ((*pp)->Object == object && (*pp)->ContextId == context_id) {
      found = *pp;
      *pp = found->Next;
      break;
    }
  }
  KeReleaseSpinLock(&g_dif_lock, irql);
  if (!found)
    return nullptr;
  PVOID ctx = found->Context;
  ExFreePoolWithTag(found, CAR_TAG);
  return ctx;
}
