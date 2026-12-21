#include "../ntos.h"

extern PVOID NTAPI HalAcpiGetTableEx(PVOID loader_block, ULONG signature,
                                     PCSTR oem_id, PCSTR oem_table_id);
extern ULONG ExpFirmwareType;
extern NTSTATUS NTAPI IoGetIommuInterface(ULONG version, PVOID interface);
extern NTSTATUS NTAPI IoGetIommuInterfaceEx(ULONG version, ULONG64 flags,
                                            PVOID interface);
#if defined(__x86_64__)
extern ULONG NTAPI HalGetBusDataByOffset(ULONG type, ULONG bus, ULONG slot,
                                         PVOID buffer, ULONG offset,
                                         ULONG length);
extern ULONG NTAPI HalSetBusDataByOffset(ULONG type, ULONG bus, ULONG slot,
                                         PVOID buffer, ULONG offset,
                                         ULONG length);
#endif

/*
 * the dispatch tables ntoskrnl exports for its hal, as windows lays them out with the routines its image starts
 * them with: the hal of a machine puts its own in some later, a hal mime does not have keeps these. drivers read the
 * version and call through them.
 */
#define HAL_DISPATCH_VERSION 6
#define HAL_PRIVATE_DISPATCH_VERSION 0x3D
#define STATUS_INVALID_LEVEL ((NTSTATUS)0xC0000148L)

typedef struct _HAL_DISPATCH {
    ULONG Version;
    PVOID Routines[22];
} HAL_DISPATCH;
MIME_STATIC_ASSERT(sizeof(HAL_DISPATCH) == 0xB8, "HAL_DISPATCH");

typedef struct _HAL_PRIVATE_DISPATCH {
    ULONG Version;
    PVOID Routines[162];
} HAL_PRIVATE_DISPATCH;
MIME_STATIC_ASSERT(sizeof(HAL_PRIVATE_DISPATCH) == 0x518, "HAL_PRIVATE_DISPATCH");

static ULONG_PTR NTAPI hal_zero(void)
{
    return 0;
}

static NTSTATUS NTAPI hal_not_supported(void)
{
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS NTAPI hal_not_implemented(void)
{
    return STATUS_NOT_IMPLEMENTED;
}

static NTSTATUS NTAPI hal_unsuccessful(void)
{
    return STATUS_UNSUCCESSFUL;
}

static NTSTATUS NTAPI hal_invalid_level(void)
{
    return STATUS_INVALID_LEVEL;
}

static void NTAPI hal_nothing(void)
{
}

static volatile LONG g_lbr_active;
static volatile ULONG g_lbr_options;

static BOOLEAN NTAPI hal_is_efi_runtime_active(void)
{
  return ExpFirmwareType == 2u;
}

static ULONG64 NTAPI hal_timer_query_cycle_counter(PULONG64 freq)
{
  if (freq) {
    *freq = HalBootInfo && HalBootInfo->timer_frequency
              ? HalBootInfo->timer_frequency
              : KiQpcFrequency();
  }
  return HalReadCounter();
}

#ifdef __x86_64__
ULONG_PTR NTAPI KeIpiGenericCall(ULONG_PTR(NTAPI *routine)(ULONG_PTR),
                                 ULONG_PTR argument);
extern BOOLEAN KiQueryArchLbrCaps(PULONG depth_mask, PULONG caps_ebx);
extern ULONG KiQueryAmdLbrV2Depth(void);

typedef struct {
  ULONG64 From;
  ULONG64 To;
  ULONG64 Info;
} HAL_LBR_ENTRY;

typedef struct {
  ULONG Mode;
  ULONG Depth;
  ULONG Options;
  BOOLEAN Enable;
} HAL_LBR_IPI_CTX;

static ULONG hal_lbr_mode(PULONG out_depth)
{
  ULONG depth = 0, opts = 0;
  EtwQueryLastBranchInfo(&depth, &opts);
  if (out_depth)
    *out_depth = depth;
  if (!depth)
    return 0;
  PKPRCB prcb = KeGetCurrentPrcb();
  UCHAR vendor = prcb ? prcb->CpuVendor : 0;
  if (vendor == 2) {
    ULONG bits = 0, caps = 0;
    if (KiQueryArchLbrCaps(&bits, &caps) && bits)
      return 1;
    return 2;
  }
  if (vendor == 1)
    return KiQueryAmdLbrV2Depth() ? 4 : 3;
  return 0;
}

static void hal_lbr_apply(ULONG mode, ULONG depth, ULONG options,
                          BOOLEAN enable)
{
  if (mode == 1) {
    if (enable) {
      ULONG bits = 0, caps = 0;
      if (!KiQueryArchLbrCaps(&bits, &caps) || !bits)
        return;
      ULONG max_depth = 8u * (31u - (ULONG)__builtin_clz(bits)) + 8u;
      ULONG eff_depth = depth && depth <= max_depth ? depth : max_depth;
      ULONG64 ctl = 1ull;
      if (caps & 1u) {
        if (options & 1u)
          ctl |= 1ull << 1;
        if (options & 2u)
          ctl |= 1ull << 2;
        if (!(options & 3u))
          ctl |= (1ull << 1) | (1ull << 2);
      }
      if ((caps & 4u) && (options & 0x200u))
        ctl |= 1ull << 3;
      if (caps & 2u)
        ctl |= ((ULONG64)((options >> 2) & 0x7Fu)) << 16;
      if (KiReadMsr(0x14CFu) != eff_depth)
        KiWriteMsr(0x14CFu, eff_depth);
      KiWriteMsr(0x14CEu, ctl);
    }
    else {
      KiWriteMsr(0x14CEu, 0);
    }
  }
  else if (mode == 2 || mode == 3) {
    ULONG64 d = KiReadMsr(0x1D9u);
    d = enable ? (d | 1ull) : (d & ~1ull);
    KiWriteMsr(0x1D9u, d);
  }
  else if (mode == 4) {
    ULONG64 cfg = KiReadMsr(0xC000010Fu);
    if (enable) {
      ULONG64 sel = 0;
      if (options & 3u) {
        if (!(options & 1u))
          sel |= 1ull;
        if (!(options & 2u))
          sel |= 2ull;
      }
      sel |= (ULONG64)(options & 0x1FCu);
      KiWriteMsr(0xC000010Eu, sel & 0x1FFull);
      KiWriteMsr(0xC000010Fu, cfg | (1ull << 6));
    }
    else {
      KiWriteMsr(0xC000010Fu, cfg & ~(1ull << 6));
    }
  }
}

static ULONG_PTR NTAPI hal_lbr_ipi_worker(ULONG_PTR arg)
{
  const HAL_LBR_IPI_CTX *ctx = (const HAL_LBR_IPI_CTX *)arg;
  if (ctx && ctx->Mode)
    hal_lbr_apply(ctx->Mode, ctx->Depth, ctx->Options, ctx->Enable);
  return 0;
}

static void hal_lbr_broadcast(ULONG mode, ULONG depth, ULONG options,
                              BOOLEAN enable)
{
  if (!mode)
    return;
  HAL_LBR_IPI_CTX ctx = {mode, depth, options, enable};
  if (KeNumberProcessors > 1)
    KeIpiGenericCall(hal_lbr_ipi_worker, (ULONG_PTR)&ctx);
  else
    hal_lbr_apply(mode, depth, options, enable);
}
#endif

static BOOLEAN NTAPI hal_get_last_branch_information(PULONG stack_size,
                                                     PULONG supported_options)
{
  ULONG depth = 0, opts = 0;
  EtwQueryLastBranchInfo(&depth, &opts);
  if (stack_size)
    *stack_size = depth;
  if (supported_options)
    *supported_options = opts;
  return depth != 0;
}

static NTSTATUS NTAPI hal_capture_last_branch_stack(ULONG max_entries,
                                                    PVOID entries, PULONG count)
{
  ULONG depth = 0, opts = 0;
  EtwQueryLastBranchInfo(&depth, &opts);
  if (!depth)
    return STATUS_NOT_SUPPORTED;
  if (!count)
    return STATUS_INVALID_PARAMETER;
  if (!__atomic_load_n(&g_lbr_active, __ATOMIC_ACQUIRE) ||
      !entries || !max_entries) {
    *count = 0;
    return STATUS_SUCCESS;
  }
  ULONG n = 0;
#ifdef __x86_64__
  ULONG mode = hal_lbr_mode(&depth);
  HAL_LBR_ENTRY *out = (HAL_LBR_ENTRY *)entries;
  ULONG lim = depth < max_entries ? depth : max_entries;
  if (mode == 1) {
    if (lim > 32u)
      lim = 32u;
    for (ULONG i = 0; i < lim; i++) {
      ULONG64 from = KiReadMsr(0x1500u + i);
      ULONG64 to = KiReadMsr(0x1600u + i);
      ULONG64 info = KiReadMsr(0x1200u + i);
      if (!from && !to)
        break;
      out[n++] = (HAL_LBR_ENTRY){from, to, info};
    }
  }
  else if (mode == 2 && depth) {
    ULONG raw_tos = (ULONG)KiReadMsr(0x1C9u);
    ULONG tos = (depth & (depth - 1u)) == 0
                  ? (raw_tos & (depth - 1u))
                  : (raw_tos % depth);
    for (ULONG k = 0; k < lim; k++) {
      ULONG idx = (tos + depth - k) % depth;
      ULONG64 from = KiReadMsr(0x680u + idx);
      ULONG64 to = KiReadMsr(0x6C0u + idx);
      if (!from && !to)
        break;
      out[n++] = (HAL_LBR_ENTRY){from, to, 0};
    }
  }
  else if (mode == 3) {
    ULONG64 from = KiReadMsr(0x1DBu);
    ULONG64 to = KiReadMsr(0x1DCu);
    if (from || to)
      out[n++] = (HAL_LBR_ENTRY){from, to, 0};
  }
  else if (mode == 4) {
    if (lim > 32u)
      lim = 32u;
    for (ULONG i = 0; i < lim; i++) {
      ULONG64 from = KiReadMsr(0xC0010300u + 2u * i);
      ULONG64 to = KiReadMsr(0xC0010301u + 2u * i);
      if (!from && !to)
        break;
      out[n++] = (HAL_LBR_ENTRY){from, to, 0};
    }
  }
#endif
  *count = n;
  return STATUS_SUCCESS;
}

static BOOLEAN NTAPI hal_clear_last_branch_stack(void)
{
  ULONG depth = 0, opts = 0;
  EtwQueryLastBranchInfo(&depth, &opts);
  if (!depth)
    return FALSE;
#ifdef __x86_64__
  ULONG mode = hal_lbr_mode(&depth);
  if (mode == 1) {
    KiWriteMsr(0x14CFu, depth);
  }
  else if (mode == 4) {
    ULONG lim = depth < 32u ? depth : 32u;
    for (ULONG i = 0; i < lim; i++) {
      KiWriteMsr(0xC0010300u + 2u * i, 0);
      KiWriteMsr(0xC0010301u + 2u * i, 0);
    }
  }
#endif
  return TRUE;
}

static NTSTATUS NTAPI hal_configure_last_branch(ULONG flags, ULONG options)
{
  (void)flags;
  ULONG depth = 0, opts = 0;
  EtwQueryLastBranchInfo(&depth, &opts);
  if (!depth)
    return STATUS_NOT_SUPPORTED;
  if ((options & ~opts) != 0)
    return STATUS_INVALID_PARAMETER;
  __atomic_store_n(&g_lbr_options, options, __ATOMIC_RELEASE);
#ifdef __x86_64__
  if (__atomic_load_n(&g_lbr_active, __ATOMIC_ACQUIRE)) {
    ULONG mode = hal_lbr_mode(&depth);
    hal_lbr_broadcast(mode, depth, options, TRUE);
  }
#endif
  return STATUS_SUCCESS;
}

static void NTAPI hal_resume_last_branch(UCHAR flags)
{
  (void)flags;
  if (!__atomic_load_n(&g_lbr_active, __ATOMIC_ACQUIRE))
    return;
  ULONG options = __atomic_load_n(&g_lbr_options, __ATOMIC_ACQUIRE);
#ifdef __x86_64__
  ULONG depth = 0;
  ULONG mode = hal_lbr_mode(&depth);
  if (mode)
    hal_lbr_apply(mode, depth, options, TRUE);
#else
  (void)options;
#endif
}

static NTSTATUS NTAPI hal_start_last_branch(ULONG options, PULONG stack_size)
{
  ULONG depth = 0, opts = 0;
  EtwQueryLastBranchInfo(&depth, &opts);
  if (!depth)
    return STATUS_NOT_SUPPORTED;
  if (stack_size)
    *stack_size = depth;
  ULONG masked = options & opts;
  __atomic_store_n(&g_lbr_options, masked, __ATOMIC_RELEASE);
  __atomic_store_n(&g_lbr_active, 1, __ATOMIC_RELEASE);
#ifdef __x86_64__
  ULONG mode = hal_lbr_mode(&depth);
  hal_lbr_broadcast(mode, depth, masked, TRUE);
#endif
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI hal_stop_last_branch(ULONG flags)
{
  (void)flags;
  ULONG depth = 0, opts = 0;
  EtwQueryLastBranchInfo(&depth, &opts);
  if (!depth)
    return STATUS_NOT_SUPPORTED;
  __atomic_store_n(&g_lbr_active, 0, __ATOMIC_RELEASE);
#ifdef __x86_64__
  ULONG mode = hal_lbr_mode(&depth);
  hal_lbr_broadcast(mode, depth, 0, FALSE);
#endif
  return STATUS_SUCCESS;
}

static BOOLEAN NTAPI hal_false(void)
{
    return FALSE;
}

static BOOLEAN NTAPI hal_true(void)
{
    return TRUE;
}

static LONG NTAPI hal_minus_one(void)
{
    return -1;
}

static void NTAPI hal_halt(void)
{
    for (;;)
        KiPause();
}

static ULONG NTAPI hal_vector(ULONG vector)
{
    return vector;
}

static NTSTATUS NTAPI hal_replay_state(PVOID interrupt, PULONG64 state)
{
    (void)interrupt;
    if (state)
        *state = 0;
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS NTAPI hal_restart_entry(PULONG64 entry)
{
    *entry = 0;
    return STATUS_NOT_SUPPORTED;
}

/* no partition table: the drives are the host's directories. */
static void NTAPI hal_examine_mbr(PDEVICE_OBJECT device, ULONG sector_size, ULONG type, PVOID *buffer)
{
    (void)device, (void)sector_size, (void)type;
    *buffer = nullptr;
}

static PVOID NTAPI hal_get_cached_acpi_table(ULONG signature, PCSTR oem_id,
                                             PCSTR oem_table_id)
{
  return HalAcpiGetTableEx(nullptr, signature, oem_id, oem_table_id);
}

static PVOID NTAPI kd_get_acpi_table_phase0(PVOID loader_block,
                                            ULONG signature)
{
  return HalAcpiGetTableEx(loader_block, signature, nullptr, nullptr);
}

#if defined(__x86_64__)
static ULONG NTAPI kd_get_pci_data_by_offset(ULONG bus, ULONG slot,
                                             PVOID buffer, ULONG offset,
                                             ULONG length)
{
  return HalGetBusDataByOffset(4u, bus, slot, buffer, offset, length);
}

static ULONG NTAPI kd_set_pci_data_by_offset(ULONG bus, ULONG slot,
                                             PVOID buffer, ULONG offset,
                                             ULONG length)
{
  return HalSetBusDataByOffset(4u, bus, slot, buffer, offset, length);
}
#endif

static BOOLEAN NTAPI hal_iommu_dma_remapping_capable(PVOID device_id,
                                                     PULONG capabilities)
{
  (void)device_id;
  BOOLEAN enabled = HalBootInfo && HalBootInfo->host_iommu != 0;
  if (capabilities)
    *capabilities = enabled ? 3u : 0u;
  return enabled;
}

#define HAL_QUERY_INSTALLED_BUS 0u
#define HAL_QUERY_PROFILE_SOURCE 1u
#define HAL_QUERY_PROCESSOR_SPEED 4u
#define HAL_QUERY_PROFILE_SOURCE_LIST 20u
#define HAL_QUERY_PROCESSOR_BRAND 23u
#define HAL_QUERY_HYPERVISOR_INFO 24u
#define HAL_QUERY_PLATFORM_TIMER 25u

typedef struct _HAL_BUS_INFO {
  ULONG BusType;
  ULONG ConfigurationType;
  ULONG BusNumber;
  ULONG Reserved;
} HAL_BUS_INFO;

typedef struct _HAL_PROFILE_SRC_INFO {
  ULONG Source;
  BOOLEAN Supported;
  UCHAR Pad[3];
  ULONG Interval;
} HAL_PROFILE_SRC_INFO;

typedef struct _HAL_PROFILE_SRC_LIST {
  ULONG Source;
  ULONG Pad;
  PWSTR Description;
} HAL_PROFILE_SRC_LIST;

typedef struct _HAL_PLATFORM_TIMER_INFO {
  ULONG ClockInterruptSource;
  ULONG PerformanceCounterSource;
} HAL_PLATFORM_TIMER_INFO;

static NTSTATUS NTAPI hal_query_system_information(ULONG info_class,
                                                   ULONG buffer_size,
                                                   PVOID buffer,
                                                   PULONG returned_length)
{
  if (returned_length)
    *returned_length = 0;

  switch (info_class) {
  case HAL_QUERY_INSTALLED_BUS: {
    static const HAL_BUS_INFO buses[2] = {
      {0u, 0xFFFFFFFFu, 0u, 0u},
      {5u, 4u, 0u, 0u},
    };
    ULONG need = sizeof(buses);
    if (returned_length)
      *returned_length = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    memcpy(buffer, buses, need);
    return STATUS_SUCCESS;
  }
  case HAL_QUERY_PROFILE_SOURCE: {
    ULONG need = sizeof(HAL_PROFILE_SRC_INFO);
    if (returned_length)
      *returned_length = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    HAL_PROFILE_SRC_INFO *info = (HAL_PROFILE_SRC_INFO *)buffer;
    info->Supported = info->Source == 0u ? TRUE : FALSE;
    info->Interval = info->Supported ? 10000u : 0u;
    return STATUS_SUCCESS;
  }
  case HAL_QUERY_PROCESSOR_SPEED: {
    ULONG need = sizeof(ULONG);
    if (returned_length)
      *returned_length = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    ULONG speed = KiProcessorMhz();
    memcpy(buffer, &speed, need);
    return STATUS_SUCCESS;
  }
  case HAL_QUERY_PROFILE_SOURCE_LIST: {
    static const WCHAR desc[] = L"Time";
    ULONG need = sizeof(HAL_PROFILE_SRC_LIST) + sizeof(desc);
    if (returned_length)
      *returned_length = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    HAL_PROFILE_SRC_LIST *entry = (HAL_PROFILE_SRC_LIST *)buffer;
    PWSTR str = (PWSTR)((PUCHAR)buffer + sizeof(HAL_PROFILE_SRC_LIST));
    entry->Source = 0u;
    entry->Pad = 0u;
    entry->Description = str;
    memcpy(str, desc, sizeof(desc));
    return STATUS_SUCCESS;
  }
  case HAL_QUERY_PROCESSOR_BRAND: {
    PCSTR brand = KiProcessorBrand();
    if (!brand)
      brand = "";
    ULONG need = (ULONG)strlen(brand) + 1u;
    if (returned_length)
      *returned_length = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    memcpy(buffer, brand, need);
    return STATUS_SUCCESS;
  }
  case HAL_QUERY_HYPERVISOR_INFO: {
    ULONG need = sizeof(SYSTEM_HYPERVISOR_QUERY_INFORMATION);
    if (returned_length)
      *returned_length = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    HvlQueryEnlightenmentInfo((PSYSTEM_HYPERVISOR_QUERY_INFORMATION)buffer);
    return STATUS_SUCCESS;
  }
  case HAL_QUERY_PLATFORM_TIMER: {
    ULONG need = sizeof(HAL_PLATFORM_TIMER_INFO);
    if (returned_length)
      *returned_length = need;
    if (!buffer || buffer_size < need)
      return STATUS_BUFFER_TOO_SMALL;
    HAL_PLATFORM_TIMER_INFO timer = {
#ifdef __x86_64__
      5u, 6u,
#else
      7u, 7u,
#endif
    };
    memcpy(buffer, &timer, need);
    return STATUS_SUCCESS;
  }
  default:
    return STATUS_INVALID_LEVEL;
  }
}

static void NTAPI hal_get_enlightenment_information(
  PSYSTEM_HYPERVISOR_QUERY_INFORMATION out)
{
  if (out)
    HvlQueryEnlightenmentInfo(out);
}

HAL_DISPATCH HalDispatchTable = {
    HAL_DISPATCH_VERSION,
    {
        hal_query_system_information, /* HalQuerySystemInformation */
        hal_invalid_level, /* HalSetSystemInformation */
        hal_not_supported, /* HalQueryBusSlots */
        nullptr, /* Spare1 */
        hal_examine_mbr, /* HalExamineMBR */
        hal_not_supported, /* HalIoReadPartitionTable */
        hal_not_supported, /* HalIoSetPartitionInformation */
        hal_not_supported, /* HalIoWritePartitionTable */
        hal_zero, /* HalReferenceHandlerForBus */
        hal_nothing, /* HalReferenceBusHandler */
        hal_nothing, /* HalDereferenceBusHandler */
        hal_not_supported, /* HalInitPnpDriver */
        hal_not_supported, /* HalInitPowerManagement */
        nullptr, /* HalGetDmaAdapter */
        hal_zero, /* HalGetInterruptTranslator */
        hal_not_supported, /* HalStartMirroring */
        hal_not_supported, /* HalEndMirroring */
        hal_not_supported, /* HalMirrorPhysicalMemory */
        hal_nothing, /* HalEndOfBoot */
        hal_not_supported, /* HalMirrorVerify */
        hal_get_cached_acpi_table, /* HalGetCachedAcpiTable */
        nullptr, /* HalSetPciErrorHandlerCallback */
    },
};

HAL_PRIVATE_DISPATCH HalPrivateDispatchTable = {
    HAL_PRIVATE_DISPATCH_VERSION,
    {
        hal_zero, /* HalHandlerForBus */
        hal_zero, /* HalHandlerForConfigSpace */
        hal_nothing, /* HalLocateHiberRanges */
        hal_not_supported, /* HalRegisterBusHandler */
        nullptr, /* HalSetWakeEnable */
        hal_not_supported, /* HalSetWakeAlarm */
        hal_false, /* HalPciTranslateBusAddress */
        hal_false, /* HalPciAssignSlotResources */
        hal_halt, /* HalHaltSystem */
        nullptr, /* HalFindBusAddressTranslation */
        nullptr, /* HalResetDisplay */
        hal_not_implemented, /* HalAllocateMapRegisters */
        hal_not_implemented, /* KdSetupPciDeviceForDebugging */
        hal_not_implemented, /* KdReleasePciDeviceForDebugging */
        kd_get_acpi_table_phase0, /* KdGetAcpiTablePhase0 */
        hal_nothing, /* KdCheckPowerButton */
        hal_vector, /* HalVectorToIDTEntry */
        hal_zero, /* KdMapPhysicalMemory64 */
        hal_nothing, /* KdUnmapVirtualAddress */
#if defined(__x86_64__)
        kd_get_pci_data_by_offset, /* KdGetPciDataByOffset */
        kd_set_pci_data_by_offset, /* KdSetPciDataByOffset */
#else
        nullptr, /* KdGetPciDataByOffset */
        nullptr, /* KdSetPciDataByOffset */
#endif
        hal_zero, /* HalGetInterruptVectorOverride */
        hal_not_supported, /* HalGetVectorInputOverride */
        hal_not_implemented, /* HalLoadMicrocode */
        hal_not_implemented, /* HalUnloadMicrocode */
        hal_not_implemented, /* HalPostMicrocodeUpdate */
        hal_not_supported, /* HalAllocateMessageTargetOverride */
        hal_nothing, /* HalFreeMessageTargetOverride */
        hal_not_supported, /* HalDpReplaceBegin */
        hal_nothing, /* HalDpReplaceTarget */
        hal_not_supported, /* HalDpReplaceControl */
        hal_nothing, /* HalDpReplaceEnd */
        hal_nothing, /* HalPrepareForBugcheck */
        hal_false, /* HalQueryWakeTime */
        hal_nothing, /* HalReportIdleStateUsage */
        hal_nothing, /* HalTscSynchronization */
        hal_not_supported, /* HalWheaInitProcessorGenericSection */
        hal_nothing, /* HalStopLegacyUsbInterrupts */
        hal_not_supported, /* HalReadWheaPhysicalMemory */
        hal_not_supported, /* HalWriteWheaPhysicalMemory */
        hal_not_supported, /* HalDpMaskLevelTriggeredInterrupts */
        hal_not_supported, /* HalDpUnmaskLevelTriggeredInterrupts */
        hal_replay_state, /* HalDpGetInterruptReplayState */
        hal_not_supported, /* HalDpReplayInterrupts */
        hal_true, /* HalQueryIoPortAccessSupported */
        hal_not_implemented, /* KdSetupIntegratedDeviceForDebugging */
        hal_not_implemented, /* KdReleaseIntegratedDeviceForDebugging */
        hal_get_enlightenment_information, /* HalGetEnlightenmentInformation */
        nullptr, /* HalAllocateEarlyPages */
        nullptr, /* HalMapEarlyPages */
        nullptr, /* Dummy1 */
        nullptr, /* Dummy2 */
        hal_nothing, /* HalNotifyProcessorFreeze */
        hal_not_supported, /* HalPrepareProcessorForIdle */
        hal_nothing, /* HalRegisterLogRoutine */
        hal_nothing, /* HalResumeProcessorFromIdle */
        nullptr, /* Dummy */
        hal_vector, /* HalVectorToIDTEntryEx */
        hal_not_supported, /* HalSecondaryInterruptQueryPrimaryInformation */
        hal_not_supported, /* HalMaskInterrupt */
        hal_not_supported, /* HalUnmaskInterrupt */
        hal_false, /* HalIsInterruptTypeSecondary */
        hal_not_supported, /* HalAllocateGsivForSecondaryInterrupt */
        hal_zero, /* HalAddInterruptRemapping */
        hal_nothing, /* HalRemoveInterruptRemapping */
        hal_nothing, /* HalSaveAndDisableHvEnlightenment */
        hal_nothing, /* HalRestoreHvEnlightenment */
        hal_nothing, /* HalFlushIoBuffersExternalCache */
        hal_nothing, /* HalFlushExternalCache */
        hal_zero, /* HalPciEarlyRestore */
        hal_not_supported, /* HalGetProcessorId */
        hal_not_supported, /* HalAllocatePmcCounterSet */
        hal_nothing, /* HalCollectPmcCounters */
        hal_nothing, /* HalFreePmcCounterSet */
        hal_not_supported, /* HalProcessorHalt */
        hal_timer_query_cycle_counter, /* HalTimerQueryCycleCounter */
        nullptr, /* Dummy3 */
        hal_nothing, /* HalPciMarkHiberPhase */
        hal_restart_entry, /* HalQueryProcessorRestartEntryPoint */
        hal_not_supported, /* HalRequestInterrupt */
        hal_not_supported, /* HalEnumerateUnmaskedInterrupts */
        hal_nothing, /* HalFlushAndInvalidatePageExternalCache */
        hal_not_implemented, /* KdEnumerateDebuggingDevices */
        hal_nothing, /* HalFlushIoRectangleExternalCache */
        hal_nothing, /* HalPowerEarlyRestore */
        hal_not_supported, /* HalQueryCapsuleCapabilities */
        hal_not_supported, /* HalUpdateCapsule */
        hal_true, /* HalPciMultiStageResumeCapable */
        hal_nothing, /* HalDmaFreeCrashDumpRegisters */
        hal_false, /* HalAcpiAoacCapable */
        hal_not_supported, /* HalInterruptSetDestination */
        hal_nothing, /* HalGetClockConfiguration */
        hal_nothing, /* HalClockTimerActivate */
        hal_nothing, /* HalClockTimerInitialize */
        hal_nothing, /* HalClockTimerStop */
        hal_not_supported, /* HalClockTimerArm */
        hal_false, /* HalTimerOnlyClockInterruptPending */
        hal_zero, /* HalAcpiGetMultiNode */
        hal_zero, /* HalPowerSetRebootHandler */
        hal_nothing, /* HalIommuRegisterDispatchTable */
        hal_nothing, /* HalTimerWatchdogStart */
        hal_nothing, /* HalTimerWatchdogResetCountdown */
        hal_nothing, /* HalTimerWatchdogStop */
        hal_false, /* HalTimerWatchdogGeneratedLastReset */
        hal_not_implemented, /* HalTimerWatchdogTriggerSystemReset */
        hal_not_supported, /* HalInterruptVectorDataToGsiv */
        hal_not_supported, /* HalInterruptGetHighestPriorityInterrupt */
        hal_not_supported, /* HalProcessorOn */
        hal_not_supported, /* HalProcessorOff */
        hal_not_supported, /* HalProcessorFreeze */
        hal_not_supported, /* HalDmaLinkDeviceObjectByToken */
        hal_not_supported, /* HalDmaCheckAdapterToken */
        nullptr, /* Dummy4 */
        hal_not_implemented, /* HalTimerConvertPerformanceCounterToAuxiliaryCounter */
        hal_not_implemented, /* HalTimerConvertAuxiliaryCounterToPerformanceCounter */
        hal_not_implemented, /* HalTimerQueryAuxiliaryCounterFrequency */
        hal_not_supported, /* HalConnectThermalInterrupt */
        hal_is_efi_runtime_active, /* HalIsEFIRuntimeActive */
        hal_minus_one, /* HalTimerQueryAndResetRtcErrors */
        hal_nothing, /* HalAcpiLateRestore */
        hal_unsuccessful, /* KdWatchdogDelayExpiration */
        hal_not_supported, /* HalGetProcessorStats */
        hal_zero, /* HalTimerWatchdogQueryDueTime */
        hal_not_supported, /* HalConnectSyntheticInterrupt */
        hal_nothing, /* HalPreprocessNmi */
        hal_not_supported, /* HalEnumerateEnvironmentVariablesWithFilter */
        hal_capture_last_branch_stack, /* HalCaptureLastBranchRecordStack */
        hal_clear_last_branch_stack, /* HalClearLastBranchRecordStack */
        hal_configure_last_branch, /* HalConfigureLastBranchRecord */
        hal_get_last_branch_information, /* HalGetLastBranchInformation */
        hal_resume_last_branch, /* HalResumeLastBranchRecord */
        hal_start_last_branch, /* HalStartLastBranchRecord */
        hal_stop_last_branch, /* HalStopLastBranchRecord */
        hal_not_implemented, /* HalIommuBlockDevice */
        hal_not_implemented, /* HalIommuUnblockDevice */
        IoGetIommuInterface, /* HalGetIommuInterface */
        hal_not_supported, /* HalRequestGenericErrorRecovery */
        hal_not_supported, /* HalTimerQueryHostPerformanceCounter */
        hal_not_supported, /* HalTopologyQueryProcessorRelationships */
        nullptr, /* HalInitPlatformDebugTriggers */
        nullptr, /* HalRunPlatformDebugTriggers */
        hal_zero, /* HalTimerGetReferencePage */
        nullptr, /* HalGetHiddenProcessorPowerInterface */
        nullptr, /* HalGetHiddenProcessorPackageId */
        nullptr, /* HalGetHiddenPackageProcessorCount */
        nullptr, /* HalGetHiddenProcessorApicIdByIndex */
        nullptr, /* HalRegisterHiddenProcessorIdleState */
        nullptr, /* HalIommuReportIommuFault */
        hal_iommu_dma_remapping_capable, /* HalIommuDmaRemappingCapable */
        hal_not_supported, /* HalAllocatePmcCounterSetEx */
        hal_not_supported, /* HalStartProfileInterruptEx */
        IoGetIommuInterfaceEx, /* HalGetIommuInterfaceEx */
        hal_nothing, /* HalNotifyIommuDomainPolicyChange */
        hal_false, /* HalPciGetDeviceLocationFromPhysicalAddress */
        hal_nothing, /* HalInvokeSmc */
        hal_nothing, /* HalInvokeHvc */
        hal_zero, /* HalGetSoftRebootDatabase */
        hal_not_supported, /* HalRequestPmuAccess */
        hal_not_supported, /* HalTopologyQueryProcessorCacheInformation */
        hal_nothing, /* HalReleasePmuAccessRequest */
        hal_minus_one, /* HalTimerQueryRtcErrors */
        nullptr, /* HalExternalPciConfigSpaceAccess */
    },
};
