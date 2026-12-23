#include "../ntos.h"

#define HV_NO_HYPERVISOR_RESULT 0x1000
#define STATUS_NO_VSM_ ((NTSTATUS)0xC000009DL)

ULONG HvlpFlags;

static BOOLEAN g_hv_connected;
static BOOLEAN g_hv_root_partition;
static UCHAR g_hv_scheduler_type;
static ULONG g_hvl_enlightenments;
static BOOLEAN g_vsm_enabled;
static BOOLEAN g_hvci_enabled;
static ULONG g_vsl_npp_flags;
static PVOID g_vtl_call_va;
static PVOID g_vtl_return_va;
static BOOLEAN g_tpm_checked;
static BOOLEAN g_tpm_present;

static BOOLEAN hv_connected(void)
{
  if (g_hv_connected)
    return TRUE;
  static volatile UCHAR known;
  UCHAR state = __atomic_load_n(&known, __ATOMIC_RELAXED);
  if (!state) {
    ULONG leaves[1][4];
    state = KiQueryHypervisorLeaves(leaves, 1) ? 1 : 2;
    __atomic_store_n(&known, state, __ATOMIC_RELAXED);
  }
  return state == 1;
}

static ULONG64 hv_call(ULONG64 control, ULONG64 input, ULONG64 output)
{
  if (!hv_connected())
    return HV_NO_HYPERVISOR_RESULT;
#ifdef __x86_64__
  PVOID code = KiHypercallCodeVa();
  if (!code)
    return HV_NO_HYPERVISOR_RESULT;
  typedef ULONG64 (*HV_STUB)(ULONG64 control, ULONG64 input, ULONG64 output);
  return ((HV_STUB)code)(control, input, output);
#else
  return HalHyperVCall(control, input, output);
#endif
}

static NTSTATUS hv_to_nt_status(USHORT status)
{
  if (status == MIME_HV_SUCCESS)
    return STATUS_SUCCESS;
  if (status == MIME_HV_INSUFFICIENT_MEMORY ||
      status == MIME_HV_INSUFFICIENT_BUFFERS) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  if (status == MIME_HV_ACKNOWLEDGED)
    return (NTSTATUS)0x00350059;
  return (NTSTATUS)(0xC0350000u | status);
}

ULONG64 NTAPI HvlInvokeHypercall(ULONG64 control, ULONG64 input, ULONG64 output)
{
  return hv_call(control, input, output);
}

ULONG64 NTAPI HvlInvokeFastExtendedHypercall(ULONG64 control, const void *input,
                                             ULONG input_size, PVOID output,
                                             ULONG output_size)
{
  if (!hv_connected())
    return HV_NO_HYPERVISOR_RESULT;
#ifdef __x86_64__
  PVOID code = KiHypercallCodeVa();
  if (!code)
    return HV_NO_HYPERVISOR_RESULT;
  ULONG64 regs[14] = {};
  ULONG in = input_size < sizeof(regs) ? input_size : sizeof(regs);
  if (in && input)
    memcpy(regs, input, in);
  ULONG64 result;
  ULONG64 call = control | MIME_HV_FAST;
  __asm__ volatile(
      "movq (%[r]), %%rdx\n\t"
      "movq 8(%[r]), %%r8\n\t"
      "movdqu 16(%[r]), %%xmm0\n\t"
      "movdqu 32(%[r]), %%xmm1\n\t"
      "movdqu 48(%[r]), %%xmm2\n\t"
      "movdqu 64(%[r]), %%xmm3\n\t"
      "movdqu 80(%[r]), %%xmm4\n\t"
      "movdqu 96(%[r]), %%xmm5\n\t"
      "call *%[fn]\n\t"
      "movq %%rdx, (%[r])\n\t"
      "movq %%r8, 8(%[r])\n\t"
      "movdqu %%xmm0, 16(%[r])\n\t"
      "movdqu %%xmm1, 32(%[r])\n\t"
      "movdqu %%xmm2, 48(%[r])\n\t"
      "movdqu %%xmm3, 64(%[r])\n\t"
      "movdqu %%xmm4, 80(%[r])\n\t"
      "movdqu %%xmm5, 96(%[r])"
      : "=&a"(result), "+c"(call)
      : [r] "r"(regs), [fn] "r"(code)
      : "rdx", "r8", "r9", "r10", "r11", "xmm0", "xmm1", "xmm2", "xmm3",
        "xmm4", "xmm5", "memory");
  if (output_size && output) {
    ULONG at = (input_size + 15u) & ~15u;
    ULONG out = at < sizeof(regs) ? sizeof(regs) - at : 0;
    memcpy(output, (PUCHAR)regs + at, output_size < out ? output_size : out);
  }
  return result;
#else
  (void)control;
  (void)input;
  (void)input_size;
  (void)output;
  (void)output_size;
  return HV_NO_HYPERVISOR_RESULT;
#endif
}

ULONG64 HvlpGetRegister64(ULONG name, PULONG64 value)
{
  *value = 0;
  if (!hv_connected())
    return HV_NO_HYPERVISOR_RESULT;
  ULONG64 page = MmAllocatePage();
  if (!page)
    return MIME_HV_INSUFFICIENT_MEMORY;
  PUCHAR buf = HalPhysmap(page);
  memset(buf, 0, 0x120);
  *(PULONG64)(buf + 0) = MIME_HV_PARTITION_SELF;
  *(PULONG)(buf + 8) = KeGetCurrentPrcb()->Number;
  buf[12] = MIME_HV_VTL_ROOT;
  *(PULONG)(buf + 16) = name;
  ULONG64 control = MIME_HV_CALL_GET_VP_REGISTERS | MIME_HV_REP_VALUE(1, 0);
  ULONG64 res = hv_call(control, page, page + 0x100);
  if (MIME_HV_STATUS(res) == MIME_HV_SUCCESS)
    *value = *(PULONG64)(buf + 0x100);
  MmFreePage(page);
  return res;
}

ULONG64 HvlpSetRegister64(ULONG name, ULONG64 value)
{
  if (!hv_connected())
    return HV_NO_HYPERVISOR_RESULT;
  ULONG64 page = MmAllocatePage();
  if (!page)
    return MIME_HV_INSUFFICIENT_MEMORY;
  PUCHAR buf = HalPhysmap(page);
  memset(buf, 0, 0x40);
  *(PULONG64)(buf + 0) = MIME_HV_PARTITION_SELF;
  *(PULONG)(buf + 8) = KeGetCurrentPrcb()->Number;
  buf[12] = MIME_HV_VTL_ROOT;
  *(PULONG)(buf + 16) = name;
  *(PULONG64)(buf + 32) = value;
  ULONG64 control = MIME_HV_CALL_SET_VP_REGISTERS | MIME_HV_REP_VALUE(1, 0);
  ULONG64 res = hv_call(control, page, 0);
  MmFreePage(page);
  return res;
}

static UCHAR query_scheduler_type(void)
{
  ULONG64 page = MmAllocatePage();
  if (!page)
    return 0;
  PUCHAR buf = HalPhysmap(page);
  memset(buf, 0, 0x120);
  *(PULONG)(buf + 0) = MIME_HV_SYS_PROP_SCHEDULER_TYPE;
  ULONG64 res = hv_call(MIME_HV_CALL_GET_SYSTEM_PROPERTY, page, page + 0x100);
  UCHAR type = 0;
  if (MIME_HV_STATUS(res) == MIME_HV_SUCCESS)
    type = (UCHAR)(*(PULONG)(buf + 0x100));
  MmFreePage(page);
  return type;
}

static void enable_vtl1(void)
{
  ULONG64 page = MmAllocatePage();
  if (!page)
    return;
  PUCHAR buf = HalPhysmap(page);
  memset(buf, 0, 0x100);
  *(PULONG64)(buf + 0) = MIME_HV_PARTITION_SELF;
  buf[8] = MIME_HV_VTL_1;
  buf[9] = 1;
  hv_call(MIME_HV_CALL_ENABLE_PARTITION_VTL, page, 0);

  ULONG cpus = HalBootInfo ? HalBootInfo->cpu_count : 1;
  if (cpus > MAXIMUM_PROCESSORS)
    cpus = MAXIMUM_PROCESSORS;
  for (ULONG vp = 0; vp < cpus; vp++) {
    memset(buf, 0, 0x100);
    *(PULONG64)(buf + 0) = MIME_HV_PARTITION_SELF;
    *(PULONG)(buf + 8) = vp;
    buf[12] = MIME_HV_VTL_1;
    hv_call(MIME_HV_CALL_ENABLE_VP_VTL, page, 0);
  }
  MmFreePage(page);
}

void HvlInitializeVsm(void)
{
  ULONG leaves[8][4] = {};
  if (!KiQueryHypervisorLeaves(leaves, 8))
    return;

  g_hv_connected = TRUE;

  ULONG eax3 = leaves[3][0];
  ULONG ebx3 = leaves[3][1];
  ULONG edx3 = leaves[3][3];
  ULONG eax4 = leaves[4][0];
  ULONG ebx4 = leaves[4][1];
  ULONG eax6 = leaves[6][0];
  ULONG eax7 = leaves[7][0];
  ULONG ebx7 = leaves[7][1];
  ULONG flags = 0;
  ULONG en = 0;

  if (eax3 & 0x00000004u)
    flags |= 0x00000020u;
  if (eax3 & 0x00000010u)
    flags |= 0x00080000u;
  if ((eax3 & 0x00000202u) == 0x00000202u)
    en |= 0x00000100u;
  if (ebx3 & 0x00000001u)
    flags |= 0x02000000u;
  if (ebx3 & 0x00010000u)
    flags |= 0x00000040u;
  if (ebx3 & 0x00200000u)
    en |= 0x00008000u;
  if (!(edx3 & 0x00000008u))
    flags |= 0x00000004u;
  if (edx3 & 0x00000010u)
    en |= 0x00000080u;
  if (edx3 & 0x00000020u)
    en |= 0x00000200u;
  if (edx3 & 0x00000080u)
    en |= 0x00000800u;
  if (edx3 & 0x00000400u)
    en |= 0x00002000u;
  if (!(edx3 & 0x00004000u))
    flags |= 0x00002000u;
  if (edx3 & 0x00040000u)
    en |= 0x00100000u;

  if (eax4 & 0x00000004u) {
    en |= 0x00000004u;
#ifdef __x86_64__
    PKPRCB prcb = KeGetCurrentPrcb();
    if (!(eax4 & 0x00020000u) && (!prcb || prcb->CpuVendor != 2))
      en |= 0x00800000u;
#endif
  }
  if (eax4 & 0x00000008u) {
    flags |= 0x00000001u;
    en |= 0x00000010u;
  }
  if (eax4 & 0x00000020u)
    en |= 0x00000020u;
  if ((LONG)ebx4 > 0)
    en |= 0x00000040u;
  if (eax4 & 0x00000400u)
    en |= 0x00004000u;
  if (eax4 & 0x00000800u)
    flags |= 0x00000080u;
  if (!(eax4 & 0x00002000u) && (flags & 0x00000040u))
    flags |= 0x00020000u;

  if (eax6 & 0x00010000u)
    flags |= 0x00040000u;
  if (eax6 & 0x00800000u)
    flags |= 0x01000000u;

  if (ebx3 & 0x00001000u) {
    HvlpSetRegister64(MIME_HV_REG_CPU_MANAGEMENT_VERSION, 1ull);
    ULONG64 ver = 0;
    if (MIME_HV_STATUS(HvlpGetRegister64(MIME_HV_REG_CPU_MANAGEMENT_VERSION,
                                         &ver)) == MIME_HV_SUCCESS &&
        (ver & (1ull << 62))) {
      HvlpSetRegister64(MIME_HV_REG_CPU_MANAGEMENT_VERSION,
                        0x8000000000000001ull);
      flags |= 0x00000002u;
    }
  }

  if (flags & 0x00000002u) {
    if (ebx7 & 0x00000001u)
      en |= 0x00000400u;
    if (ebx7 & 0x00000002u)
      en |= 0x00020000u;
    if (ebx7 & 0x00000004u)
      en |= 0x00040000u;
    if (ebx7 & 0x00000008u)
      en |= 0x10000000u;
  }

  if (eax7 & 0x80000000u) {
    g_hv_root_partition = TRUE;
    en |= 0x00010000u;
  }

  UCHAR sched = query_scheduler_type();
  if (sched)
    g_hv_scheduler_type = sched;
  else if (g_hv_root_partition)
    g_hv_scheduler_type = MIME_HV_SCHEDULER_TYPE_ROOT;
  if (g_hv_scheduler_type == MIME_HV_SCHEDULER_TYPE_ROOT)
    en |= 0x00040000u;

  HvlpFlags = flags;
  g_hvl_enlightenments = en & 0x7CFFFFF7u;

  if ((ebx3 & 0x00010000u) && HalBootInfo && HalBootInfo->vbs_enabled) {
    ULONG64 offsets = 0;
    if (MIME_HV_STATUS(HvlpGetRegister64(MIME_HV_REG_VSM_CODE_PAGE_OFFSETS,
                                         &offsets)) == MIME_HV_SUCCESS &&
        KiHypercallCodeVa()) {
      PUCHAR base = (PUCHAR)KiHypercallCodeVa();
      g_vtl_call_va = base + (offsets & 0xFFFu);
      g_vtl_return_va = base + ((offsets >> 12) & 0xFFFu);
    }
    enable_vtl1();
    ULONG64 part_status = 0;
    if (MIME_HV_STATUS(HvlpGetRegister64(MIME_HV_REG_VSM_PARTITION_STATUS,
                                         &part_status)) == MIME_HV_SUCCESS &&
        (part_status & 0x2u)) {
      g_vsm_enabled = TRUE;
      g_vsl_npp_flags = 0x00000004u;
      if (HalBootInfo->hvci_enabled) {
        g_hvci_enabled = TRUE;
        g_vsl_npp_flags |= 0x00000001u | 0x00000002u | 0x00000020u;
      }
    }
  }
}

BOOLEAN VslIsVsmEnabled(void)
{
  return g_vsm_enabled;
}

BOOLEAN VslIsHvciEnabled(void)
{
  return g_hvci_enabled;
}

BOOLEAN VslIsSecureKernelRunning(void)
{
  return g_vsm_enabled;
}

ULONG VslGetNestedPageProtectionFlags(void)
{
  return g_vsl_npp_flags;
}

BOOLEAN VslIsEncryptionKeyAvailable(void)
{
  if (!g_vsm_enabled)
    return FALSE;
  if (!g_tpm_checked) {
    ULONG64 present = 0;
    HalHypercall(MIME_HC_TPM, MIME_TPM_OP_PRESENT, 0, 0, 0, 0, 0, &present);
    g_tpm_present = present != 0;
    g_tpm_checked = TRUE;
  }
  return g_tpm_present;
}

ULONG_PTR VslRegisterSecureSystemProcess(PEPROCESS process)
{
  if (!g_vsm_enabled || !process)
    return 0;
  ULONG_PTR handle = ((ULONG_PTR)process->UniqueProcessId << 4) | 1u;
  process->SecureState = handle;
  return handle;
}

NTSTATUS VslProtectPhysicalPages(ULONG64 start_pfn, SIZE_T page_count,
                                 ULONG vtl0_perms)
{
  if (!g_vsm_enabled || !page_count)
    return STATUS_SUCCESS;
  ULONG64 page = MmAllocatePage();
  if (!page)
    return STATUS_INSUFFICIENT_RESOURCES;
  PUCHAR buf = HalPhysmap(page);
  SIZE_T done = 0;
  NTSTATUS status = STATUS_SUCCESS;
  while (done < page_count) {
    ULONG chunk = (ULONG)(page_count - done < 510 ? page_count - done : 510);
    *(PULONG64)(buf + 0) = MIME_HV_PARTITION_SELF;
    *(PULONG)(buf + 8) = vtl0_perms & 0xFu;
    buf[12] = MIME_HV_VTL_ROOT;
    buf[13] = 0;
    buf[14] = 0;
    buf[15] = 0;
    PULONG64 pfns = (PULONG64)(buf + 16);
    for (ULONG i = 0; i < chunk; i++)
      pfns[i] = start_pfn + done + i;
    ULONG64 control = MIME_HV_CALL_MODIFY_VTL_PROTECTION_MASK |
                      MIME_HV_REP_VALUE(chunk, 0);
    ULONG64 res;
    if (g_vtl_call_va && g_vtl_return_va) {
      typedef void (*HV_VTL_STUB)(void);
      ULONG64 irq = KiDisableInterrupts();
      ((HV_VTL_STUB)g_vtl_call_va)();
      res = hv_call(control, page, 0);
      ((HV_VTL_STUB)g_vtl_return_va)();
      KiRestoreInterrupts(irq);
    }
    else {
      res = hv_call(control, page, 0);
    }
    ULONG reps = (ULONG)MIME_HV_REP_COUNT(res);
    status = hv_to_nt_status((USHORT)MIME_HV_STATUS(res));
    done += reps ? reps : chunk;
    if (!NT_SUCCESS(status))
      break;
  }
  MmFreePage(page);
  return status;
}

BOOLEAN NTAPI HviIsAnyHypervisorPresent(void)
{
  return hv_connected();
}

BOOLEAN NTAPI HviIsHypervisorVendorMicrosoft(void)
{
  return hv_connected();
}

void NTAPI HviGetHypervisorFeatures(ULONG out[4])
{
  ULONG leaves[4][4] = {};
  if (KiQueryHypervisorLeaves(leaves, 4))
    memcpy(out, leaves[3], sizeof(leaves[3]));
  else
    memset(out, 0, 4 * sizeof(ULONG));
}

void NTAPI HviGetHardwareFeatures(ULONG out[4])
{
  ULONG leaves[7][4] = {};
  if (KiQueryHypervisorLeaves(leaves, 7))
    memcpy(out, leaves[6], sizeof(leaves[6]));
  else
    memset(out, 0, 4 * sizeof(ULONG));
}

NTSTATUS NTAPI HvlQueryConnection(PVOID *code_va)
{
  if (!hv_connected() || !KiHypercallCodeVa())
    return STATUS_UNSUCCESSFUL;
  if (code_va)
    *code_va = KiHypercallCodeVa();
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI HvlQueryVsmConnection(PVOID *vtl_call, PVOID *vtl_return)
{
  if (!g_vsm_enabled)
    return FALSE;
  if (vtl_call)
    *vtl_call = g_vtl_call_va;
  if (vtl_return)
    *vtl_return = g_vtl_return_va;
  return TRUE;
}

void HvlQueryEnlightenmentInfo(PSYSTEM_HYPERVISOR_QUERY_INFORMATION out)
{
  memset(out, 0, sizeof(*out));
  if (hv_connected()) {
    out->HypervisorConnected = TRUE;
    out->HypervisorPresent = TRUE;
    out->Spare0[0] = g_hv_scheduler_type;
    out->EnabledEnlightenments = g_hvl_enlightenments;
  }
}

void HvlQueryVsmProtectionInfo(UCHAR out[4])
{
  ULONG leaves[7][4] = {};
  BOOLEAN have = KiQueryHypervisorLeaves(leaves, 7);
  BOOLEAN dma = have && (leaves[6][0] & 0x80u) != 0;
  out[0] = dma || (HalBootInfo && HalBootInfo->host_iommu);
  out[1] = (UCHAR)dma;
  out[2] = (HvlpFlags & 0x00020000u) != 0;
  out[3] = (HvlpFlags & 0x01000000u) != 0;
}

NTSTATUS NTAPI HvlUpdatePerformanceStateCountersForLp(ULONG lp)
{
  ULONG64 result =
      hv_call(MIME_HV_CALL_UPDATE_PERF_STATE_COUNTERS | MIME_HV_FAST, lp, 0);
  return hv_to_nt_status((USHORT)result);
}

NTSTATUS NTAPI HvlQueryNumaDistance(USHORT node1, USHORT node2,
                                    PULONG64 distance)
{
  ULONG64 page = MmAllocatePage();
  if (!page) {
    *distance = ~0ull;
    return STATUS_UNSUCCESSFUL;
  }
  PULONG input = HalPhysmap(page);
  input[0] = node1;
  input[1] = node2;
  ULONG64 result = hv_call(MIME_HV_CALL_GET_NUMA_DISTANCE, page,
                           page + PAGE_SIZE / 2);
  *distance = (USHORT)result ? ~0ull
                             : *(PULONG64)((PUCHAR)input + PAGE_SIZE / 2);
  MmFreePage(page);
  return (USHORT)result ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}

void NTAPI HvlReadPerformanceStateCounters(ULONG lp, ULONG which,
                                           PULONG64 first, PULONG64 second)
{
  (void)lp;
  (void)which;
  *first = 0;
  *second = 0;
}

NTSTATUS NTAPI HvlQueryActiveProcessors(PULONG count, PULONG lps)
{
  if (!g_hv_root_partition)
    return STATUS_ACCESS_DENIED;
  if (!count)
    return STATUS_INVALID_PARAMETER;
  ULONG n = HalBootInfo ? HalBootInfo->cpu_count : 1;
  ULONG cap = *count;
  *count = n;
  if (!lps || cap < n)
    return STATUS_BUFFER_TOO_SMALL;
  for (ULONG i = 0; i < n; i++)
    lps[i] = i;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HvlQueryStartedProcessors(PULONG count, PULONG lps)
{
  return HvlQueryActiveProcessors(count, lps);
}

static ULONG hvl_apic_id(ULONG lp)
{
#ifdef __x86_64__
  if (lp < MAXIMUM_PROCESSORS && KiProcessorBlock[lp])
    return KiProcessorBlock[lp]->InitialApicId;
#endif
  return lp;
}

static USHORT hvl_node_id(ULONG lp)
{
  if (HalBootInfo && HalBootInfo->cpu_node_count && lp < 64u)
    return (USHORT)HalBootInfo->cpu_node[lp];
  return 0;
}

static ULONG hvl_package_id(ULONG lp)
{
  if (HalBootInfo && HalBootInfo->cpu_package_count && lp < 64u)
    return (ULONG)HalBootInfo->cpu_package[lp];
  return 0;
}

NTSTATUS NTAPI HvlQueryProcessorTopologyEx(ULONG lp, PUSHORT node,
                                           PULONG package, PULONG core,
                                           PULONG processor)
{
  if (!g_hv_root_partition)
    return STATUS_ACCESS_DENIED;
  ULONG n = HalBootInfo ? HalBootInfo->cpu_count : 1;
  if (lp >= n)
    return STATUS_INVALID_PARAMETER;
  ULONG smt = KiProcessorSmtBits();
  ULONG apic = hvl_apic_id(lp);
  ULONG core_id = smt < 32 ? (apic >> smt) : 0;
  if (node)
    *node = hvl_node_id(lp);
  if (package)
    *package = hvl_package_id(lp);
  if (core)
    *core = core_id;
  if (processor)
    *processor = lp;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HvlQueryProcessorTopology(ULONG lp, PUSHORT node, PULONG package,
                                         PULONG core)
{
  return HvlQueryProcessorTopologyEx(lp, node, package, core, nullptr);
}

NTSTATUS NTAPI HvlQueryProcessorTopologyHighestId(PULONG package, PULONG core)
{
  if (!g_hv_root_partition)
    return STATUS_ACCESS_DENIED;
  ULONG n = HalBootInfo ? HalBootInfo->cpu_count : 1;
  ULONG smt = KiProcessorSmtBits();
  ULONG max_core = 0;
  ULONG max_pkg = 0;
  for (ULONG i = 0; i < n; i++) {
    ULONG cid = smt < 32 ? (hvl_apic_id(i) >> smt) : 0;
    if (cid > max_core)
      max_core = cid;
    ULONG pid = hvl_package_id(i);
    if (pid > max_pkg)
      max_pkg = pid;
  }
  if (package)
    *package = max_pkg;
  if (core)
    *core = max_core;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HvlQueryActiveHypervisorProcessorCount(PULONG count)
{
  if (!g_hv_root_partition)
    return STATUS_UNSUCCESSFUL;
  if (!count)
    return STATUS_INVALID_PARAMETER;
  *count = HalBootInfo ? HalBootInfo->cpu_count : 1;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HvlQueryHypervisorProcessorNodeNumber(ULONG lp, PUSHORT node)
{
  if (!g_hv_root_partition)
    return STATUS_UNSUCCESSFUL;
  ULONG n = HalBootInfo ? HalBootInfo->cpu_count : 1;
  if (lp >= n || !node)
    return STATUS_INVALID_PARAMETER;
  *node = hvl_node_id(lp);
  return STATUS_SUCCESS;
}

ULONG NTAPI HvlGetLpIndexFromApicId(ULONG apic_id)
{
  if (!g_hv_root_partition)
    return 0xFFFFFFFFu;
  ULONG n = HalBootInfo ? HalBootInfo->cpu_count : 1;
  for (ULONG i = 0; i < n; i++) {
    if (hvl_apic_id(i) == apic_id)
      return i;
  }
  return 0xFFFFFFFFu;
}

ULONG NTAPI HvlGetLpIndexFromProcessorIndex(ULONG index)
{
  return index;
}

ULONG HvlEnlightenments;
volatile LONG64 HvlSchedAssistAcked;
BOOLEAN VslSecurePciEnabled;

BOOLEAN NTAPI HvlIsSchedulerAssistAvailable(void)
{
  ULONG enl = __atomic_load_n(&HvlEnlightenments, __ATOMIC_ACQUIRE);
  return (enl & (1u << 15)) != 0;
}

void NTAPI HvlSchedulerAssistAcknowledgeEvents(ULONG64 events)
{
  if (!events)
    return;
  __atomic_add_fetch(&HvlSchedAssistAcked, (LONG64)events, __ATOMIC_RELAXED);
}

#define HV_INTERRUPT_CALLBACKS 5
#define HV_INTERRUPT_VECTOR_BASE 48

static PVOID volatile g_interrupt_callbacks[HV_INTERRUPT_CALLBACKS];

NTSTATUS NTAPI HvlRegisterInterruptCallback(ULONG index, PVOID routine,
                                            PULONG vector)
{
  if (index >= HV_INTERRUPT_CALLBACKS)
    return STATUS_INVALID_PARAMETER;
  if (!hv_connected())
    return STATUS_NOT_SUPPORTED;
  PVOID expected = nullptr;
  if (!__atomic_compare_exchange_n(&g_interrupt_callbacks[index], &expected,
                                   routine, FALSE, __ATOMIC_SEQ_CST,
                                   __ATOMIC_SEQ_CST)) {
    return STATUS_UNSUCCESSFUL;
  }
  if (vector)
    *vector = HV_INTERRUPT_VECTOR_BASE + index;
  return STATUS_SUCCESS;
}

void NTAPI HvlUnregisterInterruptCallback(ULONG index, PVOID routine)
{
  if (index < HV_INTERRUPT_CALLBACKS) {
    PVOID expected = routine;
    __atomic_compare_exchange_n(&g_interrupt_callbacks[index], &expected,
                                nullptr, FALSE, __ATOMIC_SEQ_CST,
                                __ATOMIC_SEQ_CST);
  }
}

static PVOID g_hvl_whea_callback;

NTSTATUS NTAPI HvlRegisterWheaErrorNotification(PVOID callback)
{
  if (!callback)
    return STATUS_INVALID_PARAMETER;
  g_hvl_whea_callback = callback;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HvlUnregisterWheaErrorNotification(PVOID callback)
{
  if (!callback || g_hvl_whea_callback != callback)
    return STATUS_NOT_FOUND;
  g_hvl_whea_callback = nullptr;
  return STATUS_SUCCESS;
}

static NTSTATUS dma_ranges(ULONG code, ULONG count, const void *ranges,
                           PULONG done)
{
  *done = 0;
  ULONG64 page = MmAllocatePage();
  if (!page)
    return STATUS_INSUFFICIENT_RESOURCES;
  NTSTATUS status = STATUS_SUCCESS;
  while (*done < count) {
    ULONG n = count - *done < 256 ? count - *done : 256;
    memcpy(HalPhysmap(page), (const UCHAR *)ranges + 16 * (SIZE_T)*done,
           16 * (SIZE_T)n);
    ULONG64 result = hv_call(code | (ULONG64)n << 32, page, 0);
    *done += (ULONG)(result >> 32) & 0xFFFu;
    status = hv_to_nt_status((USHORT)result);
    if (!NT_SUCCESS(status) || !((result >> 32) & 0xFFFu))
      break;
  }
  MmFreePage(page);
  return status;
}

NTSTATUS NTAPI HvlMapDmaRanges(ULONG count, PVOID ranges, PULONG mapped)
{
  return dma_ranges(MIME_HV_CALL_MAP_DEVICE_GPA_PAGES, count, ranges, mapped);
}

NTSTATUS NTAPI HvlUnmapDmaRanges(ULONG count, PVOID ranges, PULONG unmapped)
{
  return dma_ranges(MIME_HV_CALL_UNMAP_DEVICE_GPA_PAGES, count, ranges,
                    unmapped);
}

NTSTATUS NTAPI VslQuerySecureDevice(PVOID device, PVOID out)
{
  (void)device;
  if (!out)
    return STATUS_INVALID_PARAMETER;
  memset(out, 0, 16);
  return g_vsm_enabled ? STATUS_NOT_FOUND : STATUS_NO_VSM_;
}

BOOLEAN NTAPI VslGetSecurePciEnabled(void)
{
  return g_vsm_enabled &&
         __atomic_load_n(&VslSecurePciEnabled, __ATOMIC_ACQUIRE);
}

NTSTATUS NTAPI VslExchangeEntropy(PVOID entropy, SIZE_T size)
{
  if (!entropy || size == 0 || size > 0x1000)
    return STATUS_INVALID_PARAMETER;
  if (!g_vsm_enabled)
    return STATUS_NO_VSM_;
  PUCHAR out = entropy;
  SIZE_T offset = 0;
  while (offset < size) {
    ULONG64 word = MiRandom();
    SIZE_T chunk = size - offset;
    if (chunk > sizeof(word))
      chunk = sizeof(word);
    memcpy(out + offset, &word, chunk);
    offset += chunk;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HslExchangeEntropy(PVOID entropy, ULONG size)
{
  if (!entropy || size == 0 || size > 0x10000u)
    return STATUS_INVALID_PARAMETER;
  MimeRandomBytes(entropy, size);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI VslRetrieveMailbox(ULONG64 key, PVOID identity, UCHAR index,
                                  PMDL mdl, PSIZE_T size)
{
  (void)key;
  (void)index;
  (void)mdl;
  if (!identity || !size)
    return STATUS_INVALID_PARAMETER;
  const ULONG64 *id = identity;
  if (!(id[0] | id[1]) || *size - 1 > 0x1F9FFF)
    return STATUS_INVALID_PARAMETER;
  return g_vsm_enabled ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_NO_VSM_;
}

UCHAR NTAPI VslGetSecurePciDeviceAlternateFunctionNumberForVtl0Dma(
    ULONG segment, UCHAR bus, UCHAR device, UCHAR function)
{
  (void)segment;
  (void)bus;
  (void)device;
  (void)function;
  return 0xFF;
}

NTSTATUS NTAPI VslGetSecurePciDeviceBootConfiguration(
    ULONG segment, UCHAR bus, UCHAR device, UCHAR function, ULONG count,
    PVOID resources)
{
  (void)segment;
  (void)bus;
  (void)device;
  (void)function;
  if (count && !resources)
    return STATUS_INVALID_PARAMETER;
  return STATUS_NOT_FOUND;
}

NTSTATUS NTAPI VslCreateSecureSection(PHANDLE section_handle, PVOID params,
                                      ULONG flags)
{
  (void)params;
  (void)flags;
  if (!section_handle)
    return STATUS_INVALID_PARAMETER;
  LARGE_INTEGER sz;
  sz.QuadPart = PAGE_SIZE;
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, nullptr, OBJ_KERNEL_HANDLE, nullptr, nullptr);
  return ZwCreateSection(section_handle, SECTION_ALL_ACCESS, &oa, &sz,
                         PAGE_READWRITE, SEC_COMMIT, nullptr);
}

NTSTATUS NTAPI VslDeleteSecureSection(HANDLE section_handle)
{
  if (!section_handle)
    return STATUS_INVALID_PARAMETER;
  return ZwClose(section_handle);
}

NTSTATUS NTAPI SkIsSecureKernel(void)
{
  return 0;
}

void NTAPI NtosSecureKernelImportBugcheck(void)
{
  KeBugCheckEx(0x123, 0, 0, 0, 0);
}

void HvlpFreeOverlayPages(PVOID base)
{
  MmFreeContiguousMemory(base);
}

ULONG NTAPI HvlGetApicIdFromLpIndex(ULONG lp_index)
{
  ULONG n = HalBootInfo ? HalBootInfo->cpu_count : 1u;
  if (lp_index >= n)
    return 0xFFFFFFFFu;
  return hvl_apic_id(lp_index);
}

NTSTATUS NTAPI HvlLpReadMultipleMsr(ULONG count, const ULONG *msrs,
                                    PULONG64 values)
{
  if (!msrs || !values || !count)
    return STATUS_INVALID_PARAMETER;
  memset(values, 0, (SIZE_T)count * sizeof(ULONG64));
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HvlLpWriteMultipleMsr(ULONG count, const ULONG *msrs,
                                     const ULONG64 *values)
{
  if (!msrs || !values || !count)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HvlQueryProcessorTopologyCount(PULONG lp_count,
                                              PULONG vp_count)
{
  ULONG cpus = HalBootInfo ? HalBootInfo->cpu_count : (ULONG)KeNumberProcessors;
  if (!cpus)
    cpus = 1u;
  if (lp_count)
    *lp_count = cpus;
  if (vp_count)
    *vp_count = cpus;
  return STATUS_SUCCESS;
}
