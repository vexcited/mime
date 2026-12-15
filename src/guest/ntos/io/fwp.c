#include "../ntos.h"

#define FWP_TAG KI_TAG('F', 'w', 'p', 'K')

#define FWP_ENGINE_MAGIC 0x46575045u
#define FWP_ENUM_MAGIC   0x4657504Eu
#define FWP_SUB_MAGIC    0x46575053u

#define FWPM_SERVICE_RUNNING 3u

#define STATUS_FWP_CALLOUT_NOT_FOUND_          ((NTSTATUS)0xC0220001L)
#define STATUS_FWP_FILTER_NOT_FOUND_           ((NTSTATUS)0xC0220003L)
#define STATUS_FWP_LAYER_NOT_FOUND_            ((NTSTATUS)0xC0220004L)
#define STATUS_FWP_PROVIDER_NOT_FOUND_         ((NTSTATUS)0xC0220005L)
#define STATUS_FWP_PROVIDER_CONTEXT_NOT_FOUND_ ((NTSTATUS)0xC0220006L)
#define STATUS_FWP_SUBLAYER_NOT_FOUND_         ((NTSTATUS)0xC0220007L)
#define STATUS_FWP_NOT_FOUND_                  ((NTSTATUS)0xC0220008L)
#define STATUS_FWP_NULL_POINTER_               ((NTSTATUS)0xC022001CL)
#define STATUS_FWP_INVALID_ENUMERATOR_         ((NTSTATUS)0xC022001DL)
#define STATUS_FWP_INVALID_PARAMETER_          ((NTSTATUS)0xC0220022L)
#define STATUS_FWP_TXN_IN_PROGRESS_            ((NTSTATUS)0xC022002DL)
#define STATUS_FWP_NO_TXN_IN_PROGRESS_         ((NTSTATUS)0xC022002EL)

typedef struct _FWP_ENGINE {
  ULONG Magic;
  BOOLEAN InTransaction;
} FWP_ENGINE;

typedef struct _FWP_ENUM {
  ULONG Magic;
  FWP_ENGINE *Engine;
} FWP_ENUM;

typedef struct _FWP_SUB {
  ULONG Magic;
  PVOID Callback;
  PVOID Context;
} FWP_SUB;

static volatile LONG64 g_fwp_next_id = 1;

static FWP_ENGINE *fwp_engine_check(HANDLE handle)
{
  if (!handle || !MmIsAddressValid(handle))
    return nullptr;
  FWP_ENGINE *e = (FWP_ENGINE *)handle;
  if (e->Magic != FWP_ENGINE_MAGIC)
    return nullptr;
  return e;
}

static FWP_ENUM *fwp_enum_check(HANDLE handle)
{
  if (!handle || !MmIsAddressValid(handle))
    return nullptr;
  FWP_ENUM *en = (FWP_ENUM *)handle;
  if (en->Magic != FWP_ENUM_MAGIC)
    return nullptr;
  return en;
}

static ULONG NTAPI fwp_bfe_state_get(void)
{
  return FWPM_SERVICE_RUNNING;
}

static ULONG NTAPI fwp_bfe_reset_count(void)
{
  return 0;
}

static NTSTATUS NTAPI fwp_bfe_subscribe(PVOID device, PVOID callback,
                                        PVOID context, PHANDLE change_handle)
{
  (void)device;
  if (!callback || !change_handle)
    return STATUS_FWP_NULL_POINTER_;
  FWP_SUB *sub = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*sub), FWP_TAG);
  if (!sub)
    return STATUS_INSUFFICIENT_RESOURCES;
  sub->Magic = FWP_SUB_MAGIC;
  sub->Callback = callback;
  sub->Context = context;
  *change_handle = (HANDLE)sub;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_bfe_subscribe_no_device(PVOID callback, PVOID context,
                                                  PHANDLE change_handle)
{
  return fwp_bfe_subscribe(nullptr, callback, context, change_handle);
}

static NTSTATUS NTAPI fwp_bfe_unsubscribe(HANDLE change_handle)
{
  if (!change_handle)
    return STATUS_SUCCESS;
  if (!MmIsAddressValid(change_handle))
    return STATUS_FWP_INVALID_PARAMETER_;
  FWP_SUB *sub = (FWP_SUB *)change_handle;
  if (sub->Magic == FWP_SUB_MAGIC) {
    sub->Magic = 0;
    ExFreePool(sub);
  }
  return STATUS_SUCCESS;
}

static void NTAPI fwp_free_memory(PVOID *ptr)
{
  if (!ptr || !*ptr)
    return;
  if (MmIsAddressValid(*ptr))
    ExFreePool(*ptr);
  *ptr = nullptr;
}

static void NTAPI fwps_free_memory(PVOID ptr)
{
  if (ptr && MmIsAddressValid(ptr))
    ExFreePool(ptr);
}

static NTSTATUS NTAPI fwp_engine_open(PCWSTR server_name, ULONG authn_service,
                                      PVOID auth_identity, PVOID session,
                                      PHANDLE engine_handle)
{
  (void)server_name;
  (void)authn_service;
  (void)auth_identity;
  (void)session;
  if (!engine_handle)
    return STATUS_FWP_NULL_POINTER_;
  FWP_ENGINE *e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e), FWP_TAG);
  if (!e)
    return STATUS_INSUFFICIENT_RESOURCES;
  e->Magic = FWP_ENGINE_MAGIC;
  e->InTransaction = FALSE;
  *engine_handle = (HANDLE)e;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_engine_close(HANDLE engine_handle)
{
  FWP_ENGINE *e = fwp_engine_check(engine_handle);
  if (!e)
    return engine_handle ? STATUS_FWP_INVALID_PARAMETER_ : STATUS_SUCCESS;
  e->Magic = 0;
  ExFreePool(e);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_engine_get_option(HANDLE engine_handle, ULONG option,
                                            PVOID *value)
{
  (void)option;
  if (!fwp_engine_check(engine_handle))
    return STATUS_FWP_NULL_POINTER_;
  if (!value)
    return STATUS_FWP_NULL_POINTER_;
  ULONG64 *val = ExAllocatePool2(POOL_FLAG_NON_PAGED, 16, FWP_TAG);
  if (!val)
    return STATUS_INSUFFICIENT_RESOURCES;
  val[0] = 3; /* FWP_UINT32 */
  val[1] = 0;
  *value = val;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_engine_set_option(HANDLE engine_handle, ULONG option,
                                            PVOID value)
{
  (void)option;
  if (!fwp_engine_check(engine_handle))
    return STATUS_FWP_NULL_POINTER_;
  if (!value)
    return STATUS_FWP_NULL_POINTER_;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_txn_begin(HANDLE engine_handle, ULONG flags)
{
  (void)flags;
  FWP_ENGINE *e = fwp_engine_check(engine_handle);
  if (!e)
    return STATUS_FWP_NULL_POINTER_;
  if (e->InTransaction)
    return STATUS_FWP_TXN_IN_PROGRESS_;
  e->InTransaction = TRUE;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_txn_end(HANDLE engine_handle)
{
  FWP_ENGINE *e = fwp_engine_check(engine_handle);
  if (!e)
    return STATUS_FWP_NULL_POINTER_;
  if (!e->InTransaction)
    return STATUS_FWP_NO_TXN_IN_PROGRESS_;
  e->InTransaction = FALSE;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_create_enum(HANDLE engine_handle, PVOID tmpl,
                                      PHANDLE enum_handle)
{
  (void)tmpl;
  FWP_ENGINE *e = fwp_engine_check(engine_handle);
  if (!e || !enum_handle)
    return STATUS_FWP_NULL_POINTER_;
  FWP_ENUM *en = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*en), FWP_TAG);
  if (!en)
    return STATUS_INSUFFICIENT_RESOURCES;
  en->Magic = FWP_ENUM_MAGIC;
  en->Engine = e;
  *enum_handle = (HANDLE)en;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_enum_empty(HANDLE engine_handle, HANDLE enum_handle,
                                     ULONG requested, PVOID **entries,
                                     PULONG returned)
{
  (void)requested;
  if (!entries || !returned)
    return STATUS_FWP_NULL_POINTER_;
  *entries = nullptr;
  *returned = 0;
  if (!fwp_engine_check(engine_handle))
    return STATUS_FWP_NULL_POINTER_;
  if (enum_handle && !fwp_enum_check(enum_handle))
    return STATUS_FWP_INVALID_ENUMERATOR_;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_destroy_enum(HANDLE engine_handle, HANDLE enum_handle)
{
  (void)engine_handle;
  if (!enum_handle)
    return STATUS_SUCCESS;
  FWP_ENUM *en = fwp_enum_check(enum_handle);
  if (!en)
    return STATUS_FWP_INVALID_ENUMERATOR_;
  en->Magic = 0;
  ExFreePool(en);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_get_callout_not_found(HANDLE engine, PVOID id_or_key,
                                                PVOID *out)
{
  (void)id_or_key;
  if (!fwp_engine_check(engine) || !out)
    return STATUS_FWP_NULL_POINTER_;
  *out = nullptr;
  return STATUS_FWP_CALLOUT_NOT_FOUND_;
}

static NTSTATUS NTAPI fwp_get_filter_not_found(HANDLE engine, PVOID id_or_key,
                                               PVOID *out)
{
  (void)id_or_key;
  if (!fwp_engine_check(engine) || !out)
    return STATUS_FWP_NULL_POINTER_;
  *out = nullptr;
  return STATUS_FWP_FILTER_NOT_FOUND_;
}

static NTSTATUS NTAPI fwp_get_layer_not_found(HANDLE engine, PVOID id_or_key,
                                              PVOID *out)
{
  (void)id_or_key;
  if (!fwp_engine_check(engine) || !out)
    return STATUS_FWP_NULL_POINTER_;
  *out = nullptr;
  return STATUS_FWP_LAYER_NOT_FOUND_;
}

static NTSTATUS NTAPI fwp_get_provider_not_found(HANDLE engine, PVOID key,
                                                 PVOID *out)
{
  (void)key;
  if (!fwp_engine_check(engine) || !out)
    return STATUS_FWP_NULL_POINTER_;
  *out = nullptr;
  return STATUS_FWP_PROVIDER_NOT_FOUND_;
}

static NTSTATUS NTAPI fwp_get_pctx_not_found(HANDLE engine, PVOID id_or_key,
                                             PVOID *out)
{
  (void)id_or_key;
  if (!fwp_engine_check(engine) || !out)
    return STATUS_FWP_NULL_POINTER_;
  *out = nullptr;
  return STATUS_FWP_PROVIDER_CONTEXT_NOT_FOUND_;
}

static NTSTATUS NTAPI fwp_get_sublayer_not_found(HANDLE engine, PVOID key,
                                                 PVOID *out)
{
  (void)key;
  if (!fwp_engine_check(engine) || !out)
    return STATUS_FWP_NULL_POINTER_;
  *out = nullptr;
  return STATUS_FWP_SUBLAYER_NOT_FOUND_;
}

static NTSTATUS NTAPI fwp_get_generic_not_found(HANDLE engine, ULONG64 id,
                                                PVOID *out)
{
  (void)id;
  if (!fwp_engine_check(engine) || !out)
    return STATUS_FWP_NULL_POINTER_;
  *out = nullptr;
  return STATUS_FWP_NOT_FOUND_;
}

static NTSTATUS NTAPI fwp_add_id32(HANDLE engine, PVOID obj, PVOID sd,
                                   PULONG id_out)
{
  (void)sd;
  if (!fwp_engine_check(engine) || !obj)
    return STATUS_FWP_NULL_POINTER_;
  if (id_out)
    *id_out = (ULONG)__atomic_fetch_add(&g_fwp_next_id, 1, __ATOMIC_RELAXED);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_add_id64(HANDLE engine, PVOID obj, PVOID sd,
                                   PULONG64 id_out)
{
  (void)sd;
  if (!fwp_engine_check(engine) || !obj)
    return STATUS_FWP_NULL_POINTER_;
  if (id_out)
    *id_out = (ULONG64)__atomic_fetch_add(&g_fwp_next_id, 1, __ATOMIC_RELAXED);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_add_no_id(HANDLE engine, PVOID obj, PVOID sd)
{
  (void)sd;
  if (!fwp_engine_check(engine) || !obj)
    return STATUS_FWP_NULL_POINTER_;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwp_delete_ok(HANDLE engine, PVOID id_or_key)
{
  (void)id_or_key;
  if (!fwp_engine_check(engine))
    return STATUS_FWP_NULL_POINTER_;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwps_callout_register(PVOID device, PVOID callout,
                                            PULONG id_out)
{
  (void)device;
  if (!callout)
    return STATUS_FWP_NULL_POINTER_;
  if (id_out)
    *id_out = (ULONG)__atomic_fetch_add(&g_fwp_next_id, 1, __ATOMIC_RELAXED);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI fwps_callout_register_no_dev(PVOID callout, PULONG id_out)
{
  return fwps_callout_register(nullptr, callout, id_out);
}

static NTSTATUS NTAPI fwps_callout_unregister(PVOID id_or_key)
{
  (void)id_or_key;
  return STATUS_SUCCESS;
}

static const MIME_SYSIMAGE_CALL g_fwp_sys_calls[] = {
  {"fwpkclnt.sys", "FwpmBfeStateGet0", fwp_bfe_state_get, nullptr},
  {"fwpkclnt.sys", "FwppBfeStateGetResetCount0", fwp_bfe_reset_count, nullptr},
  {"fwpkclnt.sys", "FwpmBfeStateSubscribeChanges0", fwp_bfe_subscribe, nullptr},
  {"fwpkclnt.sys", "FwpmBfeStateSubscribeChangesWithoutDevice0",
   fwp_bfe_subscribe_no_device, nullptr},
  {"fwpkclnt.sys", "FwpmBfeStateUnsubscribeChanges0", fwp_bfe_unsubscribe,
   nullptr},
  {"fwpkclnt.sys", "FwpmFreeMemory0", fwp_free_memory, nullptr},
  {"fwpkclnt.sys", "FwpsFreeMemory0", fwps_free_memory, nullptr},
  {"fwpkclnt.sys", "FwpmEngineOpen0", fwp_engine_open, nullptr},
  {"fwpkclnt.sys", "FwpmEngineClose0", fwp_engine_close, nullptr},
  {"fwpkclnt.sys", "FwpmEngineGetOption0", fwp_engine_get_option, nullptr},
  {"fwpkclnt.sys", "FwpmEngineSetOption0", fwp_engine_set_option, nullptr},
  {"fwpkclnt.sys", "FwpmTransactionBegin0", fwp_txn_begin, nullptr},
  {"fwpkclnt.sys", "FwpmTransactionCommit0", fwp_txn_end, nullptr},
  {"fwpkclnt.sys", "FwpmTransactionAbort0", fwp_txn_end, nullptr},

  {"fwpkclnt.sys", "FwpmFilterCreateEnumHandle0", fwp_create_enum, nullptr},
  {"fwpkclnt.sys", "FwpmFilterEnum0", fwp_enum_empty, nullptr},
  {"fwpkclnt.sys", "FwpmFilterDestroyEnumHandle0", fwp_destroy_enum, nullptr},
  {"fwpkclnt.sys", "FwpmFilterGetById0", fwp_get_filter_not_found, nullptr},
  {"fwpkclnt.sys", "FwpmFilterGetByKey0", fwp_get_filter_not_found, nullptr},
  {"fwpkclnt.sys", "FwpmFilterAdd0", fwp_add_id64, nullptr},
  {"fwpkclnt.sys", "FwpmFilterDeleteById0", fwp_delete_ok, nullptr},
  {"fwpkclnt.sys", "FwpmFilterDeleteByKey0", fwp_delete_ok, nullptr},

  {"fwpkclnt.sys", "FwpmCalloutCreateEnumHandle0", fwp_create_enum, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutEnum0", fwp_enum_empty, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutDestroyEnumHandle0", fwp_destroy_enum, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutGetById0", fwp_get_callout_not_found, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutGetByKey0", fwp_get_callout_not_found, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutAdd0", fwp_add_id32, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutDeleteById0", fwp_delete_ok, nullptr},
  {"fwpkclnt.sys", "FwpmCalloutDeleteByKey0", fwp_delete_ok, nullptr},

  {"fwpkclnt.sys", "FwpmProviderCreateEnumHandle0", fwp_create_enum, nullptr},
  {"fwpkclnt.sys", "FwpmProviderEnum0", fwp_enum_empty, nullptr},
  {"fwpkclnt.sys", "FwpmProviderDestroyEnumHandle0", fwp_destroy_enum, nullptr},
  {"fwpkclnt.sys", "FwpmProviderGetByKey0", fwp_get_provider_not_found,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderAdd0", fwp_add_no_id, nullptr},
  {"fwpkclnt.sys", "FwpmProviderDeleteByKey0", fwp_delete_ok, nullptr},

  {"fwpkclnt.sys", "FwpmSubLayerCreateEnumHandle0", fwp_create_enum, nullptr},
  {"fwpkclnt.sys", "FwpmSubLayerEnum0", fwp_enum_empty, nullptr},
  {"fwpkclnt.sys", "FwpmSubLayerDestroyEnumHandle0", fwp_destroy_enum, nullptr},
  {"fwpkclnt.sys", "FwpmSubLayerGetByKey0", fwp_get_sublayer_not_found,
   nullptr},
  {"fwpkclnt.sys", "FwpmSubLayerAdd0", fwp_add_no_id, nullptr},
  {"fwpkclnt.sys", "FwpmSubLayerDeleteByKey0", fwp_delete_ok, nullptr},

  {"fwpkclnt.sys", "FwpmLayerCreateEnumHandle0", fwp_create_enum, nullptr},
  {"fwpkclnt.sys", "FwpmLayerEnum0", fwp_enum_empty, nullptr},
  {"fwpkclnt.sys", "FwpmLayerDestroyEnumHandle0", fwp_destroy_enum, nullptr},
  {"fwpkclnt.sys", "FwpmLayerGetById0", fwp_get_layer_not_found, nullptr},
  {"fwpkclnt.sys", "FwpmLayerGetByKey0", fwp_get_layer_not_found, nullptr},

  {"fwpkclnt.sys", "FwpmProviderContextCreateEnumHandle0", fwp_create_enum,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextEnum0", fwp_enum_empty, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextEnum1", fwp_enum_empty, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextEnum2", fwp_enum_empty, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextEnum3", fwp_enum_empty, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextDestroyEnumHandle0", fwp_destroy_enum,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetById0", fwp_get_pctx_not_found,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetById1", fwp_get_pctx_not_found,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetById2", fwp_get_pctx_not_found,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetById3", fwp_get_pctx_not_found,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetByKey0", fwp_get_pctx_not_found,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetByKey1", fwp_get_pctx_not_found,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetByKey2", fwp_get_pctx_not_found,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextGetByKey3", fwp_get_pctx_not_found,
   nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextAdd0", fwp_add_id64, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextAdd1", fwp_add_id64, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextAdd2", fwp_add_id64, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextAdd3", fwp_add_id64, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextDeleteById0", fwp_delete_ok, nullptr},
  {"fwpkclnt.sys", "FwpmProviderContextDeleteByKey0", fwp_delete_ok, nullptr},

  {"fwpkclnt.sys", "FwpmConnectionCreateEnumHandle0", fwp_create_enum, nullptr},
  {"fwpkclnt.sys", "FwpmConnectionEnum0", fwp_enum_empty, nullptr},
  {"fwpkclnt.sys", "FwpmConnectionDestroyEnumHandle0", fwp_destroy_enum,
   nullptr},
  {"fwpkclnt.sys", "FwpmConnectionGetById0", fwp_get_generic_not_found,
   nullptr},

  {"fwpkclnt.sys", "FwpmSessionCreateEnumHandle0", fwp_create_enum, nullptr},
  {"fwpkclnt.sys", "FwpmSessionEnum0", fwp_enum_empty, nullptr},
  {"fwpkclnt.sys", "FwpmSessionDestroyEnumHandle0", fwp_destroy_enum, nullptr},

  {"fwpkclnt.sys", "FwpsCalloutRegister0", fwps_callout_register, nullptr},
  {"fwpkclnt.sys", "FwpsCalloutRegister1", fwps_callout_register, nullptr},
  {"fwpkclnt.sys", "FwpsCalloutRegister2", fwps_callout_register, nullptr},
  {"fwpkclnt.sys", "FwpsCalloutRegister3", fwps_callout_register, nullptr},
  {"fwpkclnt.sys", "FwpsCalloutRegisterWithoutDevice0",
   fwps_callout_register_no_dev, nullptr},
  {"fwpkclnt.sys", "FwpsCalloutUnregisterById0", fwps_callout_unregister,
   nullptr},
  {"fwpkclnt.sys", "FwpsCalloutUnregisterByKey0", fwps_callout_unregister,
   nullptr},
};

void IopInitializeFwp(void)
{
  MiRegisterSystemImageCalls(g_fwp_sys_calls, RTL_NUMBER_OF(g_fwp_sys_calls));
}
