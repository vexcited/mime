#include "../ntos.h"

/*
 * the feature configuration manager of the kernel, CmFc. a machine carries no feature configuration buffers, so a
 * query finds nothing and the change stamp stays where boot left it. the usage of features drivers record goes to
 * no one: windows publishes it to its telemetry, which mime does not have. providers are still asked to flush as
 * windows asks them, five minutes after one arms the notification.
 */
typedef struct _WORK_QUEUE_ITEM {
    LIST_ENTRY List;
    void(NTAPI *WorkerRoutine)(PVOID parameter);
    PVOID Parameter;
} WORK_QUEUE_ITEM;
NTKERNELAPI void NTAPI ExQueueWorkItem(WORK_QUEUE_ITEM *item, ULONG type);

#define FC_TAG KI_TAG('C', 'm', 'F', 'c')
#define STATUS_NOT_FOUND_ ((NTSTATUS)0xC0000225L)
#define FEATURE_CONFIGURATION_TYPES 2

typedef void(NTAPI *FC_CHANGE_CALLBACK)(PVOID context);
typedef void(NTAPI *FC_USAGE_CALLBACK)(ULONG reason, PVOID reserved, PVOID context);

/* what RtlRegisterFeatureUsageProvider is given besides its callback; the context is passed back to it. */
typedef struct _FC_USAGE_PROVIDER_INFO {
    ULONG64 Reserved[2];
    PVOID Context;
    ULONG Flags;
} FC_USAGE_PROVIDER_INFO;

typedef struct _FC_CHANGE {
    LIST_ENTRY Links;
    FC_CHANGE_CALLBACK Callback;
    PVOID Context;
    WORK_QUEUE_ITEM Item;
    LONG Pending;
} FC_CHANGE;

typedef struct _FC_PROVIDER {
    LIST_ENTRY Links;
    FC_USAGE_CALLBACK Callback;
    PVOID Context;
    LONG Armed;
} FC_PROVIDER;

ULONG64 CmFcChangeStamp = 1;
static volatile LONG64 g_usage_records_total;
static volatile LONG64 g_usage_notifies_total;
static FAST_MUTEX g_lock;
static LONG g_lock_ready;
static LIST_ENTRY g_changes = {&g_changes, &g_changes};
static LIST_ENTRY g_providers = {&g_providers, &g_providers};
static PKTIMER g_flush_timer;
static PKDPC g_flush_dpc;
static WORK_QUEUE_ITEM g_flush_item;
static LONG g_flush_queued, g_timer_set;

typedef struct _RTL_FEATURE_USAGE_REPORT {
  ULONG FeatureId;
  USHORT ReportingKind;
  USHORT ReportingOptions;
} RTL_FEATURE_USAGE_REPORT;

typedef struct _RTL_FEATURE_CONFIGURATION {
  ULONG FeatureId;
  ULONG Flags;
  ULONG VariantPayload;
} RTL_FEATURE_CONFIGURATION, *PRTL_FEATURE_CONFIGURATION;

typedef struct _FC_TABLE {
  PRTL_FEATURE_CONFIGURATION Entries;
  SIZE_T Count;
} FC_TABLE;

static FC_TABLE g_public_tables[FEATURE_CONFIGURATION_TYPES];
static FC_TABLE g_internal_tables[FEATURE_CONFIGURATION_TYPES];
static PUCHAR g_internal_variant_data;
static SIZE_T g_internal_variant_size;
static volatile LONG64 g_usage_flushes_total;

#define STATUS_BUFFER_OVERFLOW_ ((NTSTATUS)0x80000005L)

static void NTAPI flush_providers(PVOID parameter);

static void NTAPI flush_dpc(PKDPC dpc, PVOID context, PVOID a, PVOID b)
{
    __atomic_store_n(&g_timer_set, 0, __ATOMIC_RELEASE);
    if (!__atomic_exchange_n(&g_flush_queued, 1, __ATOMIC_ACQ_REL))
        ExQueueWorkItem(&g_flush_item, 1 /* DelayedWorkQueue */);
}

/* the lock and the timer, made by the first caller: every routine here runs after phase 0. */
static void ready(void)
{
    LONG state = __atomic_load_n(&g_lock_ready, __ATOMIC_ACQUIRE);
    if (state == 2)
        return;
    LONG expected = 0;
    if (__atomic_compare_exchange_n(&g_lock_ready, &expected, 1, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        ExInitializeFastMutex(&g_lock);
        g_flush_timer = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                        sizeof(*g_flush_timer), FC_TAG);
        g_flush_dpc = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                      sizeof(*g_flush_dpc), FC_TAG);
        if (g_flush_timer && g_flush_dpc) {
          PKDEFERRED_ROUTINE dpc_fn =
            (PKDEFERRED_ROUTINE)MiBindKernelDpcRoutine(2u, (PVOID)flush_dpc);
          KeInitializeTimer(g_flush_timer);
          KeInitializeDpc(g_flush_dpc, dpc_fn, nullptr);
        }
        g_flush_item.WorkerRoutine = flush_providers;
        __atomic_store_n(&g_lock_ready, 2, __ATOMIC_RELEASE);
        return;
    }
    while (__atomic_load_n(&g_lock_ready, __ATOMIC_ACQUIRE) != 2)
        KiPause();
}

NTSTATUS NTAPI RtlQueryFeatureConfiguration(ULONG id, ULONG type,
                                            PULONG64 change_stamp,
                                            PVOID configuration)
{
  (void)id;
  (void)configuration;
  if (type >= FEATURE_CONFIGURATION_TYPES || !change_stamp)
    return STATUS_INVALID_PARAMETER;
  *change_stamp = __atomic_load_n(&CmFcChangeStamp, __ATOMIC_ACQUIRE);
  return STATUS_NOT_FOUND_;
}

ULONG64 NTAPI RtlQueryFeatureConfigurationChangeStamp(void)
{
  return __atomic_load_n(&CmFcChangeStamp, __ATOMIC_ACQUIRE);
}

static void NTAPI change_worker(PVOID parameter)
{
    FC_CHANGE *change = parameter;
    change->Callback(change->Context);
    __atomic_store_n(&change->Pending, 0, __ATOMIC_RELEASE);
}

/* a caller whose stamp is already old is told at once, from a work item. */
NTSTATUS NTAPI RtlRegisterFeatureConfigurationChangeNotification(FC_CHANGE_CALLBACK callback, PVOID context,
                                                                  PULONG64 change_stamp, PVOID *handle)
{
    ready();
    FC_CHANGE *change = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*change), FC_TAG);
    if (!change)
        return STATUS_INSUFFICIENT_RESOURCES;
    change->Callback = callback;
    change->Context = context;
    change->Item.WorkerRoutine = change_worker;
    change->Item.Parameter = change;
    ExAcquireFastMutex(&g_lock);
    InsertTailList(&g_changes, &change->Links);
    ExReleaseFastMutex(&g_lock);
    if (change_stamp && *change_stamp != RtlQueryFeatureConfigurationChangeStamp()) {
        change->Pending = 1;
        ExQueueWorkItem(&change->Item, 1 /* DelayedWorkQueue */);
    }
    *handle = change;
    return STATUS_SUCCESS;
}

void NTAPI RtlUnregisterFeatureConfigurationChangeNotification(PVOID handle)
{
    FC_CHANGE *change = handle;
    ready();
    ExAcquireFastMutex(&g_lock);
    RemoveEntryList(&change->Links);
    ExReleaseFastMutex(&g_lock);
    /* CmpWorkItemRundown: a notification queued already runs before the memory goes. */
    while (__atomic_load_n(&change->Pending, __ATOMIC_ACQUIRE))
        KeDelayExecutionThread(KernelMode, FALSE, &(LARGE_INTEGER){.QuadPart = -10000});
    ExFreePoolWithTag(change, FC_TAG);
}

NTSTATUS NTAPI RtlRegisterFeatureUsageProvider(FC_USAGE_CALLBACK callback, const FC_USAGE_PROVIDER_INFO *info,
                                               PVOID *handle)
{
    ready();
    FC_PROVIDER *provider = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*provider), FC_TAG);
    if (!provider)
        return STATUS_INSUFFICIENT_RESOURCES;
    provider->Callback = callback;
    provider->Context = info ? info->Context : nullptr;
    provider->Armed = 0;
    ExAcquireFastMutex(&g_lock);
    InsertTailList(&g_providers, &provider->Links);
    ExReleaseFastMutex(&g_lock);
    *handle = provider;
    return STATUS_SUCCESS;
}

/* the callbacks run under the lock, so taking it out of the list waits for one that runs. */
void NTAPI RtlUnregisterFeatureUsageProvider(PVOID handle)
{
    FC_PROVIDER *provider = handle;
    ready();
    ExAcquireFastMutex(&g_lock);
    RemoveEntryList(&provider->Links);
    ExReleaseFastMutex(&g_lock);
    ExFreePoolWithTag(provider, FC_TAG);
}

static void NTAPI flush_providers(PVOID parameter)
{
    __atomic_store_n(&g_flush_queued, 0, __ATOMIC_RELEASE);
    ExAcquireFastMutex(&g_lock);
    for (PLIST_ENTRY l = g_providers.Flink; l != &g_providers; l = l->Flink) {
        FC_PROVIDER *provider = CONTAINING_RECORD(l, FC_PROVIDER, Links);
        if (__atomic_exchange_n(&provider->Armed, 0, __ATOMIC_ACQ_REL))
            provider->Callback(1, nullptr, provider->Context);
    }
    ExReleaseFastMutex(&g_lock);
}

/* CmFcpManagerArmFeatureUsageProviderFlushNotification: the first arming starts the flush timer of 300 seconds. */
void NTAPI RtlArmFeatureUsageProviderFlushNotification(PVOID handle, UCHAR flags)
{
    FC_PROVIDER *provider = handle;
    __atomic_store_n(&provider->Armed, 1, __ATOMIC_RELEASE);
    if (!(flags & 1) || KiCurrentIrql() >= HIGH_LEVEL || __atomic_exchange_n(&g_timer_set, 1, __ATOMIC_ACQ_REL))
        return;
    ready();
    if (g_flush_timer && g_flush_dpc) {
      KeSetTimer(g_flush_timer, (LARGE_INTEGER){.QuadPart = -3000000000LL},
                 g_flush_dpc);
    }
}

void NTAPI RtlRecordFeatureUsage(PVOID usage, ULONG_PTR count)
{
  if (!usage || !count)
    return;
  __atomic_add_fetch(&g_usage_records_total, (LONG64)count, __ATOMIC_RELAXED);
}

NTSTATUS NTAPI RtlNotifyFeatureUsage(PVOID report)
{
  if (!report)
    return STATUS_INVALID_PARAMETER;
  const RTL_FEATURE_USAGE_REPORT *r = (const RTL_FEATURE_USAGE_REPORT *)report;
  if (!r->FeatureId)
    return STATUS_INVALID_PARAMETER;
  __atomic_add_fetch(&g_usage_notifies_total, 1, __ATOMIC_RELAXED);
  return STATUS_SUCCESS;
}

static NTSTATUS fc_query_single(const FC_TABLE *tables, ULONG feature_id,
                                ULONG type, PULONG64 change_stamp,
                                PRTL_FEATURE_CONFIGURATION out)
{
  if (type >= FEATURE_CONFIGURATION_TYPES || !out) {
    return STATUS_INVALID_PARAMETER;
  }

  ready();
  ExAcquireFastMutex(&g_lock);
  ULONG64 stamp = __atomic_load_n(&CmFcChangeStamp, __ATOMIC_ACQUIRE);
  const FC_TABLE *t = &tables[type];
  NTSTATUS status = STATUS_NOT_FOUND_;

  for (SIZE_T i = 0; i < t->Count; i++) {
    if (t->Entries[i].FeatureId == feature_id) {
      *out = t->Entries[i];
      status = STATUS_SUCCESS;
      break;
    }
  }

  ExReleaseFastMutex(&g_lock);
  if (change_stamp) {
    *change_stamp = stamp;
  }
  return status;
}

static NTSTATUS fc_query_all(const FC_TABLE *tables, ULONG type,
                             PULONG64 change_stamp,
                             PRTL_FEATURE_CONFIGURATION out, PSIZE_T count)
{
  if (type >= FEATURE_CONFIGURATION_TYPES || !count) {
    return STATUS_INVALID_PARAMETER;
  }

  ready();
  ExAcquireFastMutex(&g_lock);
  ULONG64 stamp = __atomic_load_n(&CmFcChangeStamp, __ATOMIC_ACQUIRE);
  const FC_TABLE *t = &tables[type];
  SIZE_T avail = *count;
  SIZE_T need = t->Count;
  NTSTATUS status = STATUS_SUCCESS;

  *count = need;
  if (need > avail) {
    status = STATUS_BUFFER_OVERFLOW_;
  }
  else if (need && out) {
    memcpy(out, t->Entries, need * sizeof(RTL_FEATURE_CONFIGURATION));
  }
  else if (need && !out) {
    status = STATUS_BUFFER_OVERFLOW_;
  }

  ExReleaseFastMutex(&g_lock);
  if (change_stamp) {
    *change_stamp = stamp;
  }
  return status;
}

NTSTATUS NTAPI RtlFlushFeatureUsage(ULONG flags, PVOID context)
{
  ready();
  ExAcquireFastMutex(&g_lock);

  for (PLIST_ENTRY l = g_providers.Flink; l != &g_providers; l = l->Flink) {
    FC_PROVIDER *provider = CONTAINING_RECORD(l, FC_PROVIDER, Links);
    LONG was_armed = __atomic_exchange_n(&provider->Armed, 0, __ATOMIC_ACQ_REL);
    if (was_armed || (flags & 1u)) {
      provider->Callback(flags ? flags : 1u, context, provider->Context);
    }
  }

  __atomic_store_n(&g_timer_set, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&g_flush_queued, 0, __ATOMIC_RELEASE);
  __atomic_add_fetch(&g_usage_flushes_total, 1, __ATOMIC_RELAXED);
  ExReleaseFastMutex(&g_lock);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlQueryInternalFeatureConfiguration(ULONG feature_id,
                                                    ULONG type,
                                                    PULONG64 change_stamp,
                                                    PVOID configuration)
{
  return fc_query_single(g_internal_tables, feature_id, type, change_stamp,
                         (PRTL_FEATURE_CONFIGURATION)configuration);
}

NTSTATUS NTAPI RtlQueryAllFeatureConfigurations(ULONG type,
                                                PULONG64 change_stamp,
                                                PVOID configurations,
                                                PSIZE_T count)
{
  return fc_query_all(g_public_tables, type, change_stamp,
                      (PRTL_FEATURE_CONFIGURATION)configurations, count);
}

NTSTATUS NTAPI RtlQueryAllInternalFeatureConfigurations(ULONG type,
                                                        PULONG64 change_stamp,
                                                        PVOID configurations,
                                                        PSIZE_T count)
{
  return fc_query_all(g_internal_tables, type, change_stamp,
                      (PRTL_FEATURE_CONFIGURATION)configurations, count);
}

NTSTATUS NTAPI RtlQueryAllInternalRuntimeFeatureConfigurations(
    PULONG64 change_stamp, PVOID configurations, PSIZE_T count,
    PVOID variant_buffer, PSIZE_T variant_size)
{
  if (!count) {
    return STATUS_INVALID_PARAMETER;
  }

  NTSTATUS status =
      fc_query_all(g_internal_tables, 1, change_stamp,
                   (PRTL_FEATURE_CONFIGURATION)configurations, count);
  if (!NT_SUCCESS(status) && status != STATUS_BUFFER_OVERFLOW_) {
    return status;
  }

  if (variant_size) {
    ready();
    ExAcquireFastMutex(&g_lock);
    SIZE_T avail = *variant_size;
    SIZE_T need = g_internal_variant_size;
    *variant_size = need;

    if (need > avail || (need && !variant_buffer)) {
      status = STATUS_BUFFER_OVERFLOW_;
    }
    else if (need && g_internal_variant_data) {
      memcpy(variant_buffer, g_internal_variant_data, need);
    }

    ExReleaseFastMutex(&g_lock);
  }

  return status;
}
