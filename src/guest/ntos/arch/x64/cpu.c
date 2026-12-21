/*
 * processor identification from cpuid, for the processor features, SYSTEM_INFO
 * and the CentralProcessor key. the guest sees the host's own processor.
 */
#include "../../ntos.h"
#include "../../cm/cm.h"

static ULONG g_leaf1[4], g_leaf7[4], g_leaf7_2[4], g_ext1[4], g_max_leaf;
static ULONG g_max_ext;
static char g_vendor[13], g_brand[49];
static ULONG64 g_hypercall_page;
static PVOID g_hypercall_va;
static ULONG64 g_apic_hz;
static ULONG g_max_pmc_counters;
static BOOLEAN g_pmc_counters_init;
static BOOLEAN g_arch_lbr_init;
static ULONG g_arch_lbr_depth_mask;
static ULONG g_arch_lbr_caps_ebx;
static BOOLEAN g_amd_lbrv2_init;
static ULONG g_amd_lbrv2_depth;
static volatile LONG g_topo_sync_lock;

static BOOLEAN vendor_is_amd_str(const char *v)
{
  return !strcmp(v, "AuthenticAMD") || !strcmp(v, "HygonGenuine");
}

static BOOLEAN vendor_is_intel_str(const char *v)
{
  return !strcmp(v, "GenuineIntel") || !strcmp(v, "CentaurHauls") ||
         !strcmp(v, "  Shanghai  ");
}

static BOOLEAN amd_like(void)
{
  return vendor_is_amd_str(g_vendor);
}

static BOOLEAN intel_like(void)
{
  return vendor_is_intel_str(g_vendor);
}

static void read_cpuid_globals(void)
{
  if (g_vendor[0])
    return;
  ULONG regs[4] = {};
  KiCpuid(0, 0, regs);
  g_max_leaf = regs[0];
  memcpy(g_vendor, &regs[1], 4);
  memcpy(g_vendor + 4, &regs[3], 4);
  memcpy(g_vendor + 8, &regs[2], 4);
  g_vendor[12] = 0;
  KiCpuid(1, 0, g_leaf1);
  if (g_max_leaf >= 7) {
    KiCpuid(7, 0, g_leaf7);
    if (g_leaf7[0] >= 2)
      KiCpuid(7, 2, g_leaf7_2);
  }
  KiCpuid(0x80000000u, 0, regs);
  g_max_ext = regs[0];
  if (g_max_ext >= 0x80000001u)
    KiCpuid(0x80000001u, 0, g_ext1);
  for (ULONG i = 0; i < 3 && g_max_ext >= 0x80000004u; i++) {
    KiCpuid(0x80000002u + i, 0, regs);
    memcpy(g_brand + i * 16, regs, 16);
  }
}

#define MSR_X2APIC_TMCCT 0x839

static volatile ULONG *apic_mmio_reg(ULONG msr)
{
  ULONG_PTR base = (ULONG_PTR)HalPhysmap(MIME_APIC_BASE);
  return (volatile ULONG *)(base + (((ULONG_PTR)msr - 0x800u) << 4));
}

static ULONG apic_read_raw(BOOLEAN xapic, ULONG msr)
{
  return xapic ? *apic_mmio_reg(msr) : (ULONG)KiReadMsr(msr);
}

static void apic_write_raw(BOOLEAN xapic, ULONG msr, ULONG val)
{
  if (xapic)
    *apic_mmio_reg(msr) = val;
  else
    KiWriteMsr(msr, val);
}

static ULONG64 calibrate_apic_hz(ULONG64 tsc_hz)
{
  if (g_apic_hz)
    return g_apic_hz;
  ULONG64 apic_base = KiReadMsr(MSR_APIC_BASE);
  if (!(apic_base & (1ull << 11)) || tsc_hz < 100000000ULL)
    return 0;

  BOOLEAN xapic = !(apic_base & (1ull << 10));
  ULONG64 flags = KiDisableInterrupts();
  ULONG saved_svr = apic_read_raw(xapic, MSR_X2APIC_SVR);
  ULONG saved_lvt = apic_read_raw(xapic, MSR_X2APIC_LVT_TIMER);
  ULONG saved_tdcr = apic_read_raw(xapic, MSR_X2APIC_TDCR);
  ULONG saved_tmict = apic_read_raw(xapic, MSR_X2APIC_TMICT);

  if (!(saved_svr & 0x100u))
    apic_write_raw(xapic, MSR_X2APIC_SVR, saved_svr | 0x100u);
  apic_write_raw(xapic, MSR_X2APIC_LVT_TIMER, 0x10000u);
  apic_write_raw(xapic, MSR_X2APIC_TDCR, 0xBu);
  apic_write_raw(xapic, MSR_X2APIC_TMICT, 0xFFFFFFFFu);

  ULONG64 target = tsc_hz / 500ULL;
  ULONG64 t0 = HalReadCounter();
  ULONG c0 = apic_read_raw(xapic, MSR_X2APIC_TMCCT);
  ULONG64 t1;
  do {
    KiPause();
    t1 = HalReadCounter();
  } while (t1 - t0 < target);
  ULONG c1 = apic_read_raw(xapic, MSR_X2APIC_TMCCT);

  apic_write_raw(xapic, MSR_X2APIC_TMICT, 0);
  apic_write_raw(xapic, MSR_X2APIC_TDCR, saved_tdcr);
  apic_write_raw(xapic, MSR_X2APIC_LVT_TIMER, saved_lvt);
  if (saved_tmict)
    apic_write_raw(xapic, MSR_X2APIC_TMICT, saved_tmict);
  if (!(saved_svr & 0x100u))
    apic_write_raw(xapic, MSR_X2APIC_SVR, saved_svr);
  KiRestoreInterrupts(flags);

  ULONG64 dt = t1 - t0;
  ULONG64 dc = c0 >= c1 ? (ULONG64)(c0 - c1) : 0;
  if (!dt || !dc)
    return 0;
  ULONG64 hi, lo;
  __asm__("mulq %3" : "=a"(lo), "=d"(hi) : "a"(dc), "r"(tsc_hz));
  ULONG64 half = dt >> 1;
  lo += half;
  if (lo < half)
    hi++;
  if (hi >= dt)
    return 0;
  ULONG64 q, rem;
  __asm__("divq %4" : "=a"(q), "=d"(rem) : "a"(lo), "d"(hi), "r"(dt));
  (void)rem;
  g_apic_hz = q;
  return g_apic_hz;
}

static ULONG64 read_microcode_rev(void)
{
  if (intel_like()) {
    KiWriteMsr(0x8B, 0);
    ULONG regs[4] = {};
    KiCpuid(1, 0, regs);
  }
  return KiReadMsr(0x8B);
}

static void populate_pcr_processor_info(void)
{
  read_cpuid_globals();
  PKPCR pcr = KeGetPcr();
  PKPRCB prcb = pcr->CurrentPrcb;
  if (!prcb)
    return;

  ULONG regs[4] = {};
  char vendor[13] = {};
  KiCpuid(0, 0, regs);
  ULONG max_leaf = regs[0];
  memcpy(vendor, &regs[1], 4);
  memcpy(vendor + 4, &regs[3], 4);
  memcpy(vendor + 8, &regs[2], 4);
  memcpy(prcb->VendorString, vendor, sizeof(prcb->VendorString));

  UCHAR cpu_vendor = 0;
  if (!strcmp(vendor, "AuthenticAMD") || !strcmp(vendor, "HygonGenuine"))
    cpu_vendor = 1;
  else if (!strcmp(vendor, "GenuineIntel"))
    cpu_vendor = 2;
  else if (!strcmp(vendor, "CentaurHauls") || !strcmp(vendor, "  Shanghai  "))
    cpu_vendor = 3;
  prcb->CpuVendor = cpu_vendor;

  ULONG leaf1[4] = {};
  KiCpuid(1, 0, leaf1);
  ULONG f = (leaf1[0] >> 8) & 0xFu;
  ULONG eff_family = f == 0xFu ? f + ((leaf1[0] >> 20) & 0xFFu) : f;
  ULONG model = (leaf1[0] >> 4) & 0xFu;
  if (f == 6 || f == 0xFu)
    model |= ((leaf1[0] >> 16) & 0xFu) << 4;
  prcb->CpuType = (UCHAR)eff_family;
  prcb->CpuStep = (USHORT)((model << 8) | (leaf1[0] & 0xFu));

  ULONG smt_bits = KiProcessorSmtBits();
  ULONG lp_per_core = 0;
  if (max_leaf >= 0x1Fu) {
    ULONG sub[4] = {};
    KiCpuid(0x1Fu, 0, sub);
    if (sub[1] & 0xFFFFu)
      lp_per_core = sub[1] & 0xFFFFu;
  }
  if (!lp_per_core && max_leaf >= 0xBu) {
    ULONG sub[4] = {};
    KiCpuid(0xBu, 0, sub);
    if (sub[1] & 0xFFFFu)
      lp_per_core = sub[1] & 0xFFFFu;
  }
  if (!lp_per_core)
    lp_per_core = 1u << (smt_bits < 7 ? smt_bits : 0);
  ULONG logical_per_pkg = HalBootInfo && HalBootInfo->cpu_count
                            ? HalBootInfo->cpu_count
                            : 1;
  if (HalBootInfo && HalBootInfo->cpu_package_count > 1 && prcb->Number < 64u) {
    UCHAR my_pkg = HalBootInfo->cpu_package[prcb->Number];
    ULONG pkg_lps = 0;
    for (ULONG j = 0; j < HalBootInfo->cpu_count && j < 64u; j++) {
      if (HalBootInfo->cpu_package[j] == my_pkg)
        pkg_lps++;
    }
    if (pkg_lps)
      logical_per_pkg = pkg_lps;
  }
  if (max_leaf >= 0x1Fu) {
    for (ULONG s = 0; s < 6; s++) {
      ULONG topo[4] = {};
      KiCpuid(0x1Fu, s, topo);
      ULONG type = (topo[2] >> 8) & 0xFFu;
      if (!type)
        break;
      if (type == 2u && (topo[1] & 0xFFFFu))
        logical_per_pkg = topo[1] & 0xFFFFu;
    }
  }
  else if (max_leaf >= 0xBu) {
    ULONG topo[4] = {};
    KiCpuid(0xBu, 1, topo);
    if ((topo[1] & 0xFFFFu) && ((topo[2] >> 8) & 0xFFu) == 2)
      logical_per_pkg = topo[1] & 0xFFFFu;
  }
  else {
    ULONG ext0[4] = {};
    KiCpuid(0x80000000u, 0, ext0);
    if (ext0[0] >= 0x80000008u) {
      ULONG ext8[4] = {};
      KiCpuid(0x80000008u, 0, ext8);
      if ((ext8[2] & 0xFFu) != 0)
        logical_per_pkg = (ext8[2] & 0xFFu) + 1;
    }
  }
  if (lp_per_core > logical_per_pkg)
    lp_per_core = logical_per_pkg;
  if (lp_per_core > 0xFFu)
    lp_per_core = 0xFFu;
  ULONG cores_per_pkg = logical_per_pkg / (lp_per_core ? lp_per_core : 1);
  if (!cores_per_pkg)
    cores_per_pkg = 1;
  if (cores_per_pkg > 0xFFu)
    cores_per_pkg = 0xFFu;
  prcb->BuildType = 0;
  if (!prcb->CoresPerPhysicalProcessor)
    prcb->CoresPerPhysicalProcessor = (UCHAR)cores_per_pkg;
  prcb->LogicalProcessorsPerCore = (UCHAR)lp_per_core;
  prcb->Group = 0;
  prcb->GroupIndex = (UCHAR)prcb->Number;

  ULONG ext0[4] = {};
  KiCpuid(0x80000000u, 0, ext0);
  ULONG max_ext = ext0[0];
  ULONG ext1[4] = {};
  if (max_ext >= 0x80000001u)
    KiCpuid(0x80000001u, 0, ext1);

  ULONG apic_id = (leaf1[1] >> 24) & 0xFFu;
  if (max_leaf >= 0x1Fu) {
    ULONG topo1f[4] = {};
    KiCpuid(0x1Fu, 0, topo1f);
    if (topo1f[1] & 0xFFFFu)
      apic_id = topo1f[3];
  }
  else if (max_leaf >= 0xBu) {
    ULONG topob[4] = {};
    KiCpuid(0xBu, 0, topob);
    if (topob[1] & 0xFFFFu)
      apic_id = topob[3];
  }
  else if (cpu_vendor == 1 && max_ext >= 0x8000001Eu &&
           (ext1[2] & (1u << 22))) {
    ULONG ext1e[4] = {};
    KiCpuid(0x8000001Eu, 0, ext1e);
    apic_id = ext1e[0];
  }

  while (__atomic_exchange_n(&g_topo_sync_lock, 1, __ATOMIC_ACQUIRE))
    KiPause();
  prcb->InitialApicId = apic_id;
  prcb->CpuID = 1;
  ULONG count = HalBootInfo && HalBootInfo->cpu_count
                  ? HalBootInfo->cpu_count
                  : 1;
  if (count > MAXIMUM_PROCESSORS)
    count = MAXIMUM_PROCESSORS;
  UCHAR my_pkg =
    (HalBootInfo && HalBootInfo->cpu_package_count > 1 && prcb->Number < 64u)
      ? HalBootInfo->cpu_package[prcb->Number]
      : 0;
  ULONG seen[MAXIMUM_PROCESSORS];
  ULONG pkg_total = 0;
  ULONG pkg_populated = 0;
  ULONG distinct_cores = 0;
  for (ULONG j = 0; j < count; j++) {
    UCHAR j_pkg =
      (HalBootInfo && HalBootInfo->cpu_package_count > 1 && j < 64u)
        ? HalBootInfo->cpu_package[j]
        : 0;
    if (j_pkg != my_pkg)
      continue;
    pkg_total++;
    PKPRCB p = KiProcessorBlock[j];
    if (!p || !p->CpuID)
      continue;
    pkg_populated++;
    ULONG core_id = smt_bits < 32 ? (p->InitialApicId >> smt_bits) : 0;
    BOOLEAN found = FALSE;
    for (ULONG k = 0; k < distinct_cores; k++) {
      if (seen[k] == core_id) {
        found = TRUE;
        break;
      }
    }
    if (!found && distinct_cores < MAXIMUM_PROCESSORS)
      seen[distinct_cores++] = core_id;
  }
  if (distinct_cores &&
      (distinct_cores > cores_per_pkg || pkg_populated == pkg_total)) {
    UCHAR val = (UCHAR)(distinct_cores > 0xFFu ? 0xFFu : distinct_cores);
    for (ULONG j = 0; j < count; j++) {
      UCHAR j_pkg =
        (HalBootInfo && HalBootInfo->cpu_package_count > 1 && j < 64u)
          ? HalBootInfo->cpu_package[j]
          : 0;
      if (j_pkg != my_pkg)
        continue;
      PKPRCB p = KiProcessorBlock[j];
      if (p && p->CpuID)
        p->CoresPerPhysicalProcessor = val;
    }
  }
  __atomic_store_n(&g_topo_sync_lock, 0, __ATOMIC_RELEASE);

  ULONG pmc = 0;
  if (cpu_vendor == 2) {
    if (max_leaf >= 0xAu) {
      ULONG leafa[4] = {};
      KiCpuid(0xAu, 0, leafa);
      ULONG ver = leafa[0] & 0xFFu;
      ULONG gp = (leafa[0] >> 8) & 0xFFu;
      ULONG fixed = ver >= 2u ? (leafa[3] & 0x1Fu) : 0u;
      pmc = gp + fixed;
    }
  }
  else if (cpu_vendor == 1) {
    ULONG core = 4u;
    if (max_ext >= 0x80000001u) {
      if (ext1[2] & 0x800000u)
        core = 6u;
      if (max_ext >= 0x80000022u) {
        ULONG ext22[4] = {};
        KiCpuid(0x80000022u, 0, ext22);
        if ((ext22[0] & 1u) && (ext22[1] & 0xFu))
          core = ext22[1] & 0xFu;
      }
      pmc = core;
      if ((ext1[2] & 0x1000000u) && (ext1[2] & 0x400000u))
        pmc += 4u;
      if ((ext1[2] & 0x10000000u) && (ext1[2] & 0x400000u))
        pmc += prcb->CpuType == 22 ? 4u : 6u;
    }
  }

  ULONG local_lbr_mask = 0;
  ULONG local_lbr_caps = 0;
  if (cpu_vendor == 2 && max_leaf >= 0x1Cu) {
    ULONG l7[4] = {};
    KiCpuid(7, 0, l7);
    if (l7[3] & 0x80000u) {
      ULONG l1c[4] = {};
      KiCpuid(0x1Cu, 0, l1c);
      local_lbr_mask = l1c[0] & 0xFFu;
      local_lbr_caps = l1c[1] & 0x07u;
    }
  }

  ULONG local_amd_lbrv2 = 0;
  if (cpu_vendor == 1 && max_ext >= 0x80000022u) {
    ULONG ext22[4] = {};
    KiCpuid(0x80000022u, 0, ext22);
    if (ext22[0] & 2u)
      local_amd_lbrv2 = (ext22[1] >> 4) & 0x3Fu;
  }

  while (__atomic_exchange_n(&g_topo_sync_lock, 1, __ATOMIC_ACQUIRE))
    KiPause();
  if (!g_pmc_counters_init) {
    g_pmc_counters_init = TRUE;
    __atomic_store_n(&g_max_pmc_counters, pmc, __ATOMIC_RELEASE);
  }
  else {
    ULONG cur = __atomic_load_n(&g_max_pmc_counters, __ATOMIC_RELAXED);
    if (pmc < cur)
      __atomic_store_n(&g_max_pmc_counters, pmc, __ATOMIC_RELEASE);
  }
  if (cpu_vendor == 2) {
    if (!g_arch_lbr_init) {
      g_arch_lbr_init = TRUE;
      __atomic_store_n(&g_arch_lbr_depth_mask, local_lbr_mask,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&g_arch_lbr_caps_ebx, local_lbr_caps, __ATOMIC_RELEASE);
    }
    else {
      ULONG cur_mask = __atomic_load_n(&g_arch_lbr_depth_mask,
                                       __ATOMIC_RELAXED);
      ULONG cur_caps = __atomic_load_n(&g_arch_lbr_caps_ebx, __ATOMIC_RELAXED);
      __atomic_store_n(&g_arch_lbr_depth_mask, cur_mask & local_lbr_mask,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&g_arch_lbr_caps_ebx, cur_caps & local_lbr_caps,
                       __ATOMIC_RELEASE);
    }
  }
  else if (cpu_vendor == 1) {
    if (!g_amd_lbrv2_init) {
      g_amd_lbrv2_init = TRUE;
      __atomic_store_n(&g_amd_lbrv2_depth, local_amd_lbrv2, __ATOMIC_RELEASE);
    }
    else {
      ULONG cur_d = __atomic_load_n(&g_amd_lbrv2_depth, __ATOMIC_RELAXED);
      if (local_amd_lbrv2 < cur_d) {
        __atomic_store_n(&g_amd_lbrv2_depth, local_amd_lbrv2,
                         __ATOMIC_RELEASE);
      }
    }
  }
  __atomic_store_n(&g_topo_sync_lock, 0, __ATOMIC_RELEASE);

  UCHAR eff = 0;
  if (max_leaf >= 0x1Au) {
    ULONG leaf1a[4] = {};
    KiCpuid(0x1Au, 0, leaf1a);
    UCHAR core_type = (UCHAR)(leaf1a[0] >> 24);
    if (core_type == 0x40u)
      eff = 1;
    else if (core_type == 0x20u)
      eff = 0;
  }
  else if (cpu_vendor == 1 && max_ext >= 0x80000026u) {
    ULONG ext26[4] = {};
    KiCpuid(0x80000026u, 0, ext26);
    if ((ext26[0] & (1u << 30)) && ((ext26[2] >> 8) & 0xFFu) != 0) {
      UCHAR amd_core = (UCHAR)((ext26[1] >> 28) & 0xFu);
      eff = amd_core == 0 ? 1 : 0;
    }
  }
  prcb->EfficiencyClass = eff;

  KI_CACHE local_caches[5] = {};
  ULONG ncache = KiQueryCaches(local_caches, 5);
  prcb->CacheCount = ncache;
  for (ULONG k = 0; k < ncache; k++) {
    prcb->Cache[k].Level = local_caches[k].Level;
    prcb->Cache[k].Associativity = local_caches[k].Associativity;
    prcb->Cache[k].LineSize = local_caches[k].LineSize;
    prcb->Cache[k].Size = local_caches[k].Size;
    prcb->Cache[k].Type = local_caches[k].Type;
    prcb->CacheShared[k] = local_caches[k].Shared;
    prcb->CacheShareBits[k] = local_caches[k].ShareBits;
  }

  ULONG64 tsc_hz = HalBootInfo && HalBootInfo->timer_frequency > 100000000ULL
                     ? HalBootInfo->timer_frequency
                     : (ULONG64)(HalBootInfo ? HalBootInfo->cpu_mhz : 0) *
                         1000000ULL;
  ULONG mhz = tsc_hz ? (ULONG)((tsc_hz + 500000ULL) / 1000000ULL) : 0;
  ULONG64 rounded_10k =
    tsc_hz ? 10000ULL * ((tsc_hz + 5000ULL) / 10000ULL) : 0;
  pcr->StallScaleFactor = mhz;
  pcr->HalReserved[0] = (ULONG)rounded_10k;
  pcr->HalReserved[1] = (ULONG)(rounded_10k >> 32);
  ULONG64 apic_hz = g_apic_hz;
  if (!apic_hz && max_leaf >= 0x15u) {
    ULONG leaf15[4] = {};
    KiCpuid(0x15u, 0, leaf15);
    if (leaf15[2]) {
      apic_hz = leaf15[2];
    }
    else if (leaf15[0] && leaf15[1] && tsc_hz) {
      ULONG64 hi = 0, lo = 0;
      ULONG64 den = leaf15[0], num = leaf15[1];
      __asm__("mulq %3" : "=a"(lo), "=d"(hi) : "a"(tsc_hz), "r"(den));
      ULONG64 half = num >> 1;
      lo += half;
      if (lo < half)
        hi++;
      if (hi < num) {
        ULONG64 q = 0, rem = 0;
        __asm__("divq %4" : "=a"(q), "=d"(rem) : "a"(lo), "d"(hi), "r"(num));
        (void)rem;
        apic_hz = q;
      }
    }
  }
  if (!apic_hz) {
    ULONG64 measured = calibrate_apic_hz(tsc_hz);
    if (measured && measured < 500000000ULL)
      apic_hz = measured;
    else
      apic_hz = 100000000ULL;
  }
  g_apic_hz = apic_hz;
  pcr->HalReserved[3] = (ULONG)(10000ULL * ((apic_hz + 5000ULL) / 10000ULL));
  prcb->MHz = mhz;

  if (g_vendor[0]) {
    prcb->FeatureBits = (ULONG64)KiProcessorFeatureBits() |
                        ((ULONG64)KiProcessorFeatureBitsHigh() << 32);
    prcb->UpdateSignature = read_microcode_rev();
  }
}

void KiReadProcessorIds(void)
{
  read_cpuid_globals();
  populate_pcr_processor_info();
}

/* the 48 characters of the brand leaves as they are, the spaces an amd processor pads them with included. */
PCSTR KiProcessorBrand(void)
{
    return g_brand[0] ? g_brand : HalBootInfo->cpu_name;
}

/*
 * the speed of the processor in megahertz. windows measures the time stamp counter at boot and tells its frequency
 * in ~MHz and in the cycle counts, the nominal one a program finds again by timing rdtsc, not the peak of the
 * model: measured on windows 11, 3094 for a counter of 3094 MHz on a processor sold as 4.5 GHz.
 */
ULONG KiProcessorMhz(void)
{
    if (HalBootInfo->timer_frequency > 100000000)
        return (ULONG)((HalBootInfo->timer_frequency + 500000) / 1000000);
    return HalBootInfo->cpu_mhz;
}

BOOLEAN KiQueryHypervisorLeaves(ULONG leaves[][4], ULONG count)
{
  ULONG regs[4];
  if (!(g_leaf1[2] >> 31 & 1))
    return FALSE;
  KiCpuid(0x40000000, 0, regs);
  if (memcmp(&regs[1], "Micr", 4) || memcmp(&regs[2], "osof", 4) ||
      memcmp(&regs[3], "t Hv", 4)) {
    return FALSE;
  }
  ULONG max_leaf = regs[0] >= 0x40000000u ? regs[0] - 0x40000000u + 1u : 1u;
  for (ULONG i = 0; i < count; i++) {
    if (i < max_leaf)
      KiCpuid(0x40000000u + i, 0, leaves[i]);
    else
      memset(leaves[i], 0, 4 * sizeof(ULONG));
  }
  return TRUE;
}

PVOID KiHypercallCodeVa(void)
{
  return g_hypercall_va;
}

static ULONG64 hypercall_msr_value(ULONG64 pa)
{
  ULONG leaves[4][4] = {};
  ULONG64 flags = 1ull;
  if (KiQueryHypervisorLeaves(leaves, 4) && (leaves[3][3] & (1u << 18)))
    flags |= 2ull;
  return pa | flags;
}

void KiPrepareHypervisor(void)
{
  populate_pcr_processor_info();
  ULONG leaves[1][4];
  if (!KiQueryHypervisorLeaves(leaves, 1))
    return;
  if (!KiReadMsr(MIME_HV_MSR_GUEST_OS_ID)) {
    KiWriteMsr(MIME_HV_MSR_GUEST_OS_ID,
               0x0001040A00000000ull | MIME_NT_BUILD_NUMBER);
  }
  if (g_hypercall_page) {
    ULONG64 cur = KiReadMsr(MIME_HV_MSR_HYPERCALL);
    if ((cur & 3ull) == 0)
      KiWriteMsr(MIME_HV_MSR_HYPERCALL, hypercall_msr_value(g_hypercall_page));
  }
}

void KiIdentifyToHypervisor(void)
{
  ULONG leaves[1][4];
  if (!KiQueryHypervisorLeaves(leaves, 1))
    return;
  KiPrepareHypervisor();
  ULONG64 pa = MmAllocateContiguous(1);
  PVOID va = pa ? MmAllocateSystemVa(1) : nullptr;
  if (!va)
    return;
  MiMapPage(MiKernelRoot(), (ULONG_PTR)va, pa, MM_PTE_ACCESSED | MM_PTE_DIRTY);
  g_hypercall_page = pa;
  g_hypercall_va = va;
  KiWriteMsr(MIME_HV_MSR_HYPERCALL, hypercall_msr_value(pa));
  HvlInitializeVsm();
}

static BOOLEAN bit(const ULONG *regs, int reg, int n)
{
    return (regs[reg] >> n) & 1;
}

static BOOLEAN has_sse_daz(void)
{
  if (!bit(g_leaf1, 3, 24))
    return FALSE;
  struct {
    UCHAR Bytes[512];
  } __attribute__((aligned(16))) fx = {};
  __asm__ volatile("fxsave64 %0" : "=m"(fx));
  ULONG mxcsr_mask = 0;
  memcpy(&mxcsr_mask, fx.Bytes + 28, sizeof(mxcsr_mask));
  return (mxcsr_mask & 0x40u) != 0;
}

static BOOLEAN has_slat(void)
{
  if (amd_like() && bit(g_ext1, 2, 2)) {
    if (!(KiReadMsr(0xC0010114) & 0x10) && g_max_ext >= 0x8000000Au) {
      ULONG svm[4] = {};
      KiCpuid(0x8000000Au, 0, svm);
      if (svm[3] & 1u)
        return TRUE;
    }
  }
  else if (intel_like() && bit(g_leaf1, 2, 5)) {
    if (KiReadMsr(0x3A) & 4ull) {
      if ((KiReadMsr(0x482) & (1ull << 63)) &&
          (KiReadMsr(0x48B) & (1ull << 33))) {
        return TRUE;
      }
    }
  }
  ULONG leaves[7][4] = {};
  BOOLEAN has_hv = KiQueryHypervisorLeaves(leaves, 7);
  BOOLEAN hv =
    VslIsVsmEnabled() || has_hv || (HalBootInfo && HalBootInfo->vbs_enabled);
  if (hv) {
    if (HalBootInfo && (HalBootInfo->host_virt_caps & 2u))
      return TRUE;
    if (VslIsVsmEnabled() || (has_hv && (leaves[6][0] & 0x08u) != 0))
      return TRUE;
  }
  return FALSE;
}

void KiSetProcessorFeatures(BOOLEAN *features)
{
  const ULONG *l1 = g_leaf1, *l7 = g_leaf7, *e1 = g_ext1;
  features[1] = FALSE;
  features[2] = TRUE;
  features[3] = bit(l1, 3, 23);
  features[6] = bit(l1, 3, 25);
  features[7] = bit(e1, 3, 31);
  features[8] = TRUE;
  features[9] = TRUE;
  features[10] = bit(l1, 3, 26);
  features[11] = has_sse_daz();
  features[12] = TRUE;
  features[13] = bit(l1, 2, 0);
  features[14] = bit(l1, 2, 13);
  features[17] = bit(l1, 2, 27);
  features[20] = has_slat();
  features[21] = (KiVirtualizationFlags() & 1) != 0;
  features[22] = bit(l7, 1, 0);
  features[23] = TRUE;
  features[28] = bit(l1, 2, 30);
  features[32] = bit(e1, 3, 27);
  features[33] = bit(l7, 2, 22);
  features[35] = amd_like() && bit(e1, 2, 29);
  features[36] = bit(l1, 2, 9);
  features[37] = bit(l1, 2, 19);
  features[38] = bit(l1, 2, 20);
  features[39] = bit(l1, 2, 28) && (KiXsaveMask & 6) == 6;
  features[40] = bit(l7, 1, 5) && (KiXsaveMask & 6) == 6;
  features[41] = bit(l7, 1, 16) && (KiXsaveMask & 0xE6) == 0xE6;
  features[42] = bit(l7, 1, 9);
  features[60] = bit(l7, 1, 8);
  features[61] = bit(l7, 2, 28);
}

UCHAR KiVirtualizationFlags(void)
{
  UCHAR flags = 0;
  if (amd_like() && bit(g_ext1, 2, 2)) {
    if (!(KiReadMsr(0xC0010114) & 0x10))
      flags |= 1;
  }
  else if (intel_like() && bit(g_leaf1, 2, 5)) {
    ULONG64 control = KiReadMsr(0x3A);
    if (control & 4)
      flags |= 1;
    if (control & 1)
      flags |= 2;
  }
  ULONG leaves[7][4] = {};
  BOOLEAN has_hv = KiQueryHypervisorLeaves(leaves, 7);
  BOOLEAN hv =
    VslIsVsmEnabled() || has_hv || (HalBootInfo && HalBootInfo->vbs_enabled);
  if (hv) {
    if (HalBootInfo && (HalBootInfo->host_virt_caps & 1u)) {
      flags |= 1;
      if (intel_like())
        flags |= 2;
    }
    if (!(flags & 1) &&
        (VslIsVsmEnabled() || (has_hv && (leaves[6][0] & 0x08u))))
      flags |= 1;
  }
  return flags;
}

/*
 * CyclesPerYield as windows measures it: the tsc across 256 pauses with interrupts off, divided by 256, between 1
 * and 0xFFFF. windows measures once; the shortest of a few runs keeps a preempted virtual processor out of it.
 */
USHORT KiMeasureCyclesPerYield(void)
{
    ULONG64 best = ~0ull;
    for (int run = 0; run < 8; run++) {
        ULONG64 flags = KiDisableInterrupts();
        ULONG64 start = __builtin_ia32_rdtsc();
        for (int i = 0; i < 256; i++)
            KiPause();
        ULONG64 cycles = __builtin_ia32_rdtsc() - start;
        KiRestoreInterrupts(flags);
        if (cycles < best)
            best = cycles;
    }
    best >>= 8;
    return best > 0xFFFF ? 0xFFFF : best ? (USHORT)best : 1;
}

PCSTR KiProcessorVendor(void)
{
    return g_vendor;
}

static ULONG family(void)
{
    ULONG f = (g_leaf1[0] >> 8) & 0xF;
    return f == 0xF ? f + ((g_leaf1[0] >> 20) & 0xFF) : f;
}

/* the processor level windows reports is the family. */
USHORT KiProcessorLevel(void)
{
    return (USHORT)family();
}

USHORT KiProcessorModel(void)
{
    ULONG f = (g_leaf1[0] >> 8) & 0xF;
    ULONG model = (g_leaf1[0] >> 4) & 0xF;
    if (f == 6 || f == 0xF)
        model |= ((g_leaf1[0] >> 16) & 0xF) << 4;
    return (USHORT)model;
}

/* model in the high byte, stepping in the low one. */
USHORT KiProcessorRevision(void)
{
    return (USHORT)(KiProcessorModel() << 8 | (g_leaf1[0] & 0xF));
}

/*
 * the KeFeatureBits low dword SYSTEM_PROCESSOR_INFORMATION carries, the KF_ flags windows derives from cpuid.
 */
ULONG KiProcessorFeatureBits(void)
{
    /* v86, rdtsc, cr4, cmov, global and large pages, mtrr, cmpxchg8b, and the fast system call of long mode. */
    ULONG bits = 0x000010FF;
    const ULONG *l1 = g_leaf1, *l7 = g_leaf7;
    ULONG regs[4] = {};
    if (bit(l1, 3, 23)) bits |= 0x00000100; /* KF_MMX */
    if (bit(l1, 3, 16)) bits |= 0x00000400; /* KF_PAT */
    if (bit(l1, 3, 24)) bits |= 0x00000800; /* KF_FXSR */
    if (bit(l1, 3, 25)) bits |= 0x00002000; /* KF_XMMI */
    if (bit(l1, 2, 26)) {
        bits |= 0x00800000;                 /* KF_XSTATE */
        KiCpuid(0xD, 1, regs);
        if (regs[0] & 1) bits |= 0x00008000; /* KF_XSAVEOPT */
    }
    if (bit(l1, 3, 26)) bits |= 0x00010000; /* KF_XMMI64 */
    bits |= 0x00020000;                     /* KF_BRANCH */
    if (bit(l1, 2, 0))  bits |= 0x00080000; /* KF_SSE3 */
    if (bit(l1, 2, 13)) bits |= 0x00100000; /* KF_CMPXCHG16B */
    if (amd_like())
      bits |= 0x00200000;
    if (intel_like())
      bits |= 0x01000000;
    KiCpuid(0, 0, regs);
    if (regs[0] >= 6) {
        KiCpuid(6, 0, regs);
        if (regs[2] & 1) bits |= 0x00400000; /* KF_ACNT2, the aperf and mperf counters */
    }
    if (has_slat())
      bits |= 0x04000000u;
    if (KiVirtualizationFlags() & 1)
      bits |= 0x08000000u;
    if (bit(l7, 1, 0))  bits |= 0x10000000; /* KF_RDWRFSGSBASE */
    bits |= 0xA0000000;                     /* KF_NX_BIT and KF_NX_ENABLED */
    return bits;
}

ULONG KiProcessorFeatureBitsHigh(void)
{
  const ULONG *l1 = g_leaf1, *l7 = g_leaf7;
  BOOLEAN intel = intel_like();
  ULONG ext[4] = {}, regs[4] = {};
  if (g_max_ext >= 0x80000001)
    KiCpuid(0x80000001, 0, ext);
  ULONG hi = 0;
  if (bit(l1, 2, 30))
    hi |= 1u << 0;
  if (bit(l7, 1, 20))
    hi |= 1u << 1;
  if (bit(ext, 3, 27))
    hi |= 1u << 2;
  if (bit(l7, 1, 23))
    hi |= 1u << 3;
  if (bit(l7, 1, 24))
    hi |= 1u << 4;
  if (bit(ext, 3, 26))
    hi |= 1u << 5;
  if (intel) {
    KiCpuid(0, 0, regs);
    if (regs[0] >= 6) {
      KiCpuid(6, 0, regs);
      if (bit(regs, 0, 13))
        hi |= 1u << 7;
    }
  }
  if (bit(l1, 2, 17))
    hi |= 1u << 10;
  if (bit(l7, 1, 10))
    hi |= 1u << 13;
  if (bit(l1, 2, 9))
    hi |= 1u << 15;
  if (bit(l1, 2, 19))
    hi |= 1u << 16;
  if (bit(l1, 2, 20))
    hi |= 1u << 17;
  if (bit(l1, 2, 28))
    hi |= 1u << 18;
  if (bit(l7, 1, 5))
    hi |= 1u << 19;
  if (bit(l7, 1, 16))
    hi |= 1u << 20;
  if (intel && bit(l7, 3, 15))
    hi |= 1u << 21;
  if (bit(l7, 1, 9))
    hi |= 1u << 22;
  if (bit(l7, 1, 8))
    hi |= 1u << 25;
  if (bit(l7, 2, 28))
    hi |= 1u << 26;
  return hi;
}

BOOLEAN KiHasCetShadowStack(void)
{
    return bit(g_leaf7, 2, 7);
}

void KiFormatProcessorIdentifier(PWCHAR text, ULONG chars)
{
  BOOLEAN intel = intel_like();
  _snwprintf(text, chars, L"%ls Family %u Model %u Stepping %u",
             intel ? L"Intel64" : L"AMD64", family(), KiProcessorModel(),
             g_leaf1[0] & 0xF);
}

void KiSetProcessorRegistryValues(PCWSTR key, KI_SET_REGISTRY_VALUE set)
{
  ULONG feature_set = KiProcessorFeatureBits() & 0x3FFFFFFFu;
  set(key, L"FeatureSet", REG_DWORD, &feature_set, sizeof(feature_set));
  ULONG64 update = read_microcode_rev();
  set(key, L"Update Revision", REG_BINARY, &update, sizeof(update));
  set(key, L"Previous Update Revision", REG_BINARY, &update, sizeof(update));
  ULONG update_status = 2;
  set(key, L"Update Status", REG_DWORD, &update_status, sizeof(update_status));
  ULONG platform = HalBootInfo->cpu_platform;
  set(key, L"Platform Specific Field 1", REG_DWORD, &platform,
      sizeof(platform));
  set(key, L"CPU Meta Data", REG_DWORD, &platform, sizeof(platform));
}

PCSTR KiProcessorSmbiosManufacturer(void)
{
  if (!strcmp(g_vendor, "GenuineIntel"))
    return "Intel(R) Corporation";
  if (!strcmp(g_vendor, "AuthenticAMD"))
    return "Advanced Micro Devices, Inc.";
  if (!strcmp(g_vendor, "HygonGenuine"))
    return "Hygon";
  return g_vendor;
}

/* the associativity the l2 and l3 fields of leaf 0x80000006 encode. */
static UCHAR legacy_associativity(ULONG code)
{
    static const UCHAR ways[16] = {0, 1, 2, 3, 4, 6, 8, 0, 16, 0, 32, 48, 64, 96, 128, 0xFF};
    return ways[code & 15];
}

static ULONG deterministic_caches(ULONG leaf, KI_CACHE *caches, ULONG room)
{
    ULONG n = 0, regs[4];
    for (ULONG i = 0; n < room; i++) {
        KiCpuid(leaf, i, regs);
        ULONG type = regs[0] & 31;
        if (!type)
            break;
        ULONG line = (regs[1] & 0xFFF) + 1, partitions = (regs[1] >> 12 & 0x3FF) + 1, ways = (regs[1] >> 22) + 1;
        caches[n].Level = (UCHAR)(regs[0] >> 5 & 7);
        caches[n].Associativity = (regs[0] & 0x200) || ways > 0xFF ? 0xFF : (UCHAR)ways;
        caches[n].LineSize = (USHORT)line;
        caches[n].Size = ways * partitions * line * (regs[2] + 1);
        caches[n].Type = type == 1 ? 2 : type == 2 ? 1 : 0;
        /* as windows reads it: a cache whose sharing field reaches other processors' ids is theirs too. */
        ULONG sharing = regs[0] >> 14 & 0xFFF;
        caches[n].Shared = sharing != 0;
        caches[n].ShareBits = 0;
        while ((1u << caches[n].ShareBits) <= sharing)
            caches[n].ShareBits++;
        n++;
    }
    return n;
}

/*
 * what the processor tells of the speculation flaws, in the terms both classes below use: the control bits of leaf
 * 7, amd's names for the same in leaf 0x80000008, and the capability register of an intel processor.
 */
typedef struct {
  BOOLEAN Amd, Ibrs, Ibpb, Stibp, Ssbd, SsbNo, Smep, MdClear, L1dFlush, Tsx;
  ULONG Leaf7_2Edx;
  ULONG AmdExt8Ebx;
  ULONG AmdExt21Eax;
  ULONG64 Capabilities;
} KI_SPECULATION;

static KI_SPECULATION speculation(void)
{
  const ULONG *l7 = g_leaf7;
  ULONG regs[4] = {};
  if (g_max_ext >= 0x80000008u)
    KiCpuid(0x80000008u, 0, regs);
  ULONG amd = regs[1];
  ULONG ext21[4] = {};
  if (amd_like() && g_max_ext >= 0x80000021u)
    KiCpuid(0x80000021u, 0, ext21);
  KI_SPECULATION s = {
    .Amd = amd_like(),
    .Ibrs = bit(l7, 3, 26) || (amd >> 14 & 1),
    .Ibpb = bit(l7, 3, 26) || (amd >> 12 & 1),
    .Stibp = bit(l7, 3, 27) || (amd >> 15 & 1),
    .Ssbd = bit(l7, 3, 31) || (amd >> 24 & 3),
    .Smep = bit(l7, 1, 7),
    .MdClear = bit(l7, 3, 10),
    .L1dFlush = bit(l7, 3, 28),
    .Tsx = bit(l7, 1, 11) && !bit(l7, 3, 11),
    .Leaf7_2Edx = g_leaf7_2[3],
    .AmdExt8Ebx = amd,
    .AmdExt21Eax = ext21[0],
    .Capabilities = bit(l7, 3, 29) ? KiReadMsr(0x10A) : 0,
  };
  s.SsbNo = (s.Capabilities >> 4 & 1) || (amd >> 26 & 1);
  return s;
}

/*
 * SystemKernelVaShadowInformation. the shadow is required, and told as on, for an intel processor that does not
 * enumerate RDCL_NO; the kernel always knows whether it is required and always has the l1tf mitigation.
 */
static BOOLEAN intel_rdcl_no_override(void)
{
  if (KiProcessorLevel() != 6)
    return FALSE;
  USHORT model = KiProcessorModel();
  return model == 0x1Cu || model == 0x26u || model == 0x27u ||
         model == 0x35u || model == 0x36u;
}

ULONG KiKernelVaShadowFlags(void)
{
  KI_SPECULATION s = speculation();
  ULONG flags = 1u << 5 | 1u << 13;
  BOOLEAN kva_needed = intel_like() &&
                       !(s.Capabilities & 1u) && !intel_rdcl_no_override();
  if (kva_needed) {
    ULONG phys_bits = 36;
    if (g_max_ext >= 0x80000008) {
      ULONG regs[4] = {};
      KiCpuid(0x80000008, 0, regs);
      if (regs[0] & 0xFF)
        phys_bits = regs[0] & 0xFF;
    }
    if (phys_bits > 0)
      flags |= ((phys_bits - 1) & 0x3Fu) << 6;
  }
  if (s.L1dFlush)
    flags |= 1u << 12;
  if (kva_needed) {
    flags |= 1u << 0 | 1u << 4;
    ULONG64 cr4 = 0;
    __asm__ volatile("movq %%cr4, %0" : "=r"(cr4));
    if (bit(g_leaf1, 2, 17) && (cr4 & (1ull << 17)))
      flags |= 1u << 2;
    if (bit(g_leaf7, 1, 10))
      flags |= 1u << 3;
  }
  return flags;
}

/*
 * SystemSpeculationControlInformation, with the defaults of a windows 11 client where a bit is a choice of the
 * system. the named bits follow the processor. measured on an intel machine with enhanced ibrs and on the amd
 * reference machine, which this reproduces bit for bit but for the three bits of a hypervisor's l1tf status.
 */
void KiSpeculationControlFlags(ULONG flags[2])
{
  KI_SPECULATION s = speculation();
  ULONG64 c = s.Capabilities;
  ULONG l7_2 = s.Leaf7_2Edx;
  ULONG amd8 = s.AmdExt8Ebx;
  ULONG amd21 = s.AmdExt21Eax;
  BOOLEAN enhanced = (c >> 1 & 1) != 0 ||
                     (s.Amd && ((amd8 >> 16 & 1) || (amd21 >> 8 & 1)));
  ULONG first = 1u << 15 | 1u << 23 | 1u << 26 | 1u << 29;
  first |= s.Ibpb ? 1u << 0 | 1u << 4 : 1u << 2;
  if (s.Ibrs)
    first |= 1u << 3 | 1u << 5;
  if (s.Stibp)
    first |= 1u << 6;
  if (s.Smep)
    first |= 1u << 7;
  if (s.Ssbd)
    first |= 1u << 8 | 1u << 9;
  if (!s.SsbNo)
    first |= 1u << 12;
  first |= enhanced ? 1u << 16 : 1u << 14;
  if (s.Amd || (c >> 5 & 1))
    first |= 1u << 24;
  if (s.MdClear && !s.Amd && (!(c >> 5 & 1) || (c >> 17 & 1)))
    first |= 1u << 25;
  if (!s.Tsx)
    first |= 3u << 27;
  if (s.Amd || (c >> 8 & 1))
    first |= 1u << 30;
  ULONG second = 1u << 4 | 1u << 10 | 1u << 11 | 1u << 20;
  second |= (ULONG)(c >> 13 & 7);
  if (c >> 17 & 1)
    second |= 1u << 3;
  if (!s.Amd && ((l7_2 >> 4 & 1) || !(c >> 20 & 1)))
    second |= 1u << 6;
  if (s.Amd || (c >> 20 & 1))
    second |= 1u << 7;
  if (s.Amd) {
    second |= (amd8 >> 29 & 1) ? (2u << 8) : (1u << 8);
    if ((amd21 >> 9 & 1) || (amd21 >> 27 & 1) || s.Ibpb)
      second |= 1u << 21;
  }
  else {
    second |= 2u << 8;
  }
  if (s.Amd || (c & 1))
    second |= 1u << 12;
  if (s.Amd || (amd8 >> 2 & 1) || (amd21 & 1) || intel_like())
    second |= 1u << 13;
  if (s.Amd || (c >> 19 & 1) || (l7_2 >> 2 & 1))
    second |= 1u << 15;
  if (c >> 24 & 1)
    second |= 1u << 16;
  second |= 1u << 17 | 1u << 22;
  if (s.Amd || (c >> 26 & 1))
    second |= 1u << 18;
  if (!s.Amd && ((c >> 26 & 1) || (c >> 25 & 1) || !bit(g_leaf7, 1, 16)))
    second |= 1u << 19;
  if (s.Amd || (c >> 27 & 1))
    second |= 1u << 23;
  if ((c >> 28 & 1) || s.MdClear)
    second |= 1u << 24;
  if (s.Amd || (l7_2 >> 5 & 1))
    second |= 1u << 25;
  if (s.Amd && ((amd8 >> 28 & 1) || (amd21 >> 8 & 1)))
    second |= 1u << 26;
  if (!s.Amd && (l7_2 & 0x0Fu))
    second |= 1u << 27;
  flags[0] = first;
  flags[1] = second;
}

ULONG KiProcessorSmtBits(void)
{
  read_cpuid_globals();
  ULONG regs[4] = {};
  KiCpuid(0, 0, regs);
  if (regs[0] >= 0xBu) {
    ULONG sub[4] = {};
    KiCpuid(0xBu, 0, sub);
    if ((sub[1] & 0xFFFFu) && ((sub[2] >> 8) & 0xFFu) == 1u)
      return sub[0] & 0x1Fu;
  }
  if (amd_like()) {
    ULONG ext0[4] = {};
    KiCpuid(0x80000000u, 0, ext0);
    if (ext0[0] >= 0x8000001Eu) {
      ULONG ext1[4] = {};
      KiCpuid(0x80000001u, 0, ext1);
      if (ext1[2] & (1u << 22)) {
        ULONG ext1e[4] = {};
        KiCpuid(0x8000001Eu, 0, ext1e);
        ULONG tpc = ((ext1e[1] >> 8) & 0xFFu) + 1u;
        ULONG bits = 0;
        while ((1u << bits) < tpc)
          bits++;
        return bits;
      }
    }
  }
  return 0;
}

ULONG KiProcessorModuleBits(void)
{
  read_cpuid_globals();
  ULONG smt = KiProcessorSmtBits();
  ULONG regs[4] = {};
  KiCpuid(0, 0, regs);
  if (intel_like() && regs[0] >= 0x1Fu) {
    ULONG core_shift = 0;
    for (ULONG s = 0; s < 6; s++) {
      ULONG sub[4] = {};
      KiCpuid(0x1Fu, s, sub);
      ULONG type = (sub[2] >> 8) & 0xFFu;
      if (!type)
        break;
      if (type == 2u)
        core_shift = sub[0] & 0x1Fu;
      else if (type == 3u && core_shift > smt)
        return core_shift;
    }
  }
  else if (amd_like() && g_max_ext >= 0x80000026u) {
    for (ULONG s = 0; s < 6; s++) {
      ULONG sub[4] = {};
      KiCpuid(0x80000026u, s, sub);
      ULONG type = (sub[2] >> 8) & 0xFFu;
      if (!type)
        break;
      if (type == 2u) {
        ULONG ccx_shift = sub[0] & 0x1Fu;
        if (ccx_shift > smt)
          return ccx_shift;
      }
    }
  }
  return smt;
}

ULONG KiProcessorMaxPmcCounters(void)
{
  return __atomic_load_n(&g_max_pmc_counters, __ATOMIC_ACQUIRE);
}

BOOLEAN KiQueryArchLbrCaps(PULONG depth_mask, PULONG caps_ebx)
{
  ULONG mask = 0;
  ULONG caps = 0;
  if (__atomic_load_n(&g_arch_lbr_init, __ATOMIC_ACQUIRE)) {
    mask = __atomic_load_n(&g_arch_lbr_depth_mask, __ATOMIC_ACQUIRE);
    caps = __atomic_load_n(&g_arch_lbr_caps_ebx, __ATOMIC_ACQUIRE);
  }
  else if (intel_like() && g_max_leaf >= 0x1Cu && (g_leaf7[3] & 0x80000u)) {
    ULONG l1c[4] = {};
    KiCpuid(0x1Cu, 0, l1c);
    mask = l1c[0] & 0xFFu;
    caps = l1c[1] & 0x07u;
  }
  if (depth_mask)
    *depth_mask = mask;
  if (caps_ebx)
    *caps_ebx = caps;
  return mask != 0;
}

ULONG KiQueryAmdLbrV2Depth(void)
{
  if (__atomic_load_n(&g_amd_lbrv2_init, __ATOMIC_ACQUIRE))
    return __atomic_load_n(&g_amd_lbrv2_depth, __ATOMIC_ACQUIRE);
  if (amd_like() && g_max_ext >= 0x80000022u) {
    ULONG ext22[4] = {};
    KiCpuid(0x80000022u, 0, ext22);
    if (ext22[0] & 2u)
      return (ext22[1] >> 4) & 0x3Fu;
  }
  return 0;
}

/*
 * the caches of a core, in the order windows lists them: the data and the instruction l1, the l2, the l3.
 * an amd processor without the topology extensions is read from leaves 0x80000005
 * and 0x80000006, and each core gets a cache of its own at every level, the l3 too.
 */
ULONG KiQueryCaches(KI_CACHE *caches, ULONG room)
{
  ULONG regs[4] = {};
  KiCpuid(0, 0, regs);
  if (regs[0] >= 4) {
    ULONG n = deterministic_caches(4, caches, room);
    if (n)
      return n;
  }
  ULONG ext0[4] = {};
  KiCpuid(0x80000000u, 0, ext0);
  ULONG max_ext = ext0[0];
  ULONG ext1[4] = {};
  if (max_ext >= 0x80000001u)
    KiCpuid(0x80000001u, 0, ext1);
  if ((ext1[2] & (1u << 22)) && max_ext >= 0x8000001Du) {
    ULONG n = deterministic_caches(0x8000001Du, caches, room);
    if (n)
      return n;
  }
  ULONG n = 0;
  if (max_ext >= 0x80000005u) {
    KiCpuid(0x80000005u, 0, regs);
    for (ULONG k = 0; k < 2 && n < room; k++) {
      ULONG v = regs[2 + k];
      if (!(v >> 24))
        continue;
      caches[n++] = (KI_CACHE){1, (UCHAR)(v >> 16), (USHORT)(v & 0xFFu),
                               (v >> 24) * 1024u, k ? 1u : 2u, FALSE, 0};
    }
  }
  if (max_ext >= 0x80000006u) {
    KiCpuid(0x80000006u, 0, regs);
    if ((regs[2] >> 16) && n < room) {
      caches[n++] = (KI_CACHE){2, legacy_associativity(regs[2] >> 12),
                               (USHORT)(regs[2] & 0xFFu),
                               (regs[2] >> 16) * 1024u, 0, FALSE, 0};
    }
    if ((regs[3] >> 18) && n < room) {
      caches[n++] = (KI_CACHE){3, legacy_associativity(regs[3] >> 12),
                               (USHORT)(regs[3] & 0xFFu),
                               (regs[3] >> 18) * 512u * 1024u, 0, FALSE, 0};
    }
  }
  return n;
}
