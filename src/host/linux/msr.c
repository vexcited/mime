#include "msr.h"
#include "../microcode.h"
#include "../vmm/pci.h"
#include "../vmm/vmm.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/kvm.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif

#define MSR_IA32_TSC 0x10u
#define MSR_IA32_FEATURE_CONTROL 0x3Au
#define MSR_IA32_BIOS_SIGN_ID 0x8Bu
#define MSR_IA32_PLATFORM_INFO 0xCEu
#define MSR_IA32_UMWAIT_CONTROL 0xE1u
#define MSR_IA32_MTRRCAP 0xFEu
#define MSR_IA32_ARCH_CAPABILITIES 0x10Au
#define MSR_IA32_TSX_CTRL 0x122u
#define MSR_IA32_MISC_ENABLE 0x1A0u
#define MSR_IA32_DEBUGCTL 0x1D9u
#define MSR_IA32_PAT 0x277u
#define MSR_IA32_MTRR_DEF_TYPE 0x2FFu
#define MSR_IA32_PERF_CAPABILITIES 0x345u
#define MSR_K7_HWCR 0xC0010015u
#define MSR_AMD_VM_CR 0xC0010114u
#define MSR_AMD_VM_HSAVE_PA 0xC0010117u
#define MSR_AMD_DE_CFG 0xC0011029u

static void host_cpuid_raw(uint32_t leaf, uint32_t subleaf, uint32_t out[4])
{
#if defined(__x86_64__)
  __asm__ volatile("cpuid"
                   : "=a"(out[0]), "=b"(out[1]), "=c"(out[2]), "=d"(out[3])
                   : "a"(leaf), "c"(subleaf));
#else
  (void)leaf;
  (void)subleaf;
  out[0] = out[1] = out[2] = out[3] = 0;
#endif
}

static uint64_t read_host_tsc(void)
{
#if defined(__x86_64__)
  return __rdtsc();
#else
  return 0;
#endif
}

static bool read_sysfs_str(const char *path, char *out, size_t size)
{
  FILE *f = fopen(path, "r");
  if (!f)
    return false;
  bool ok = fgets(out, (int)size, f) != nullptr;
  fclose(f);
  if (!ok)
    return false;
  size_t len = strlen(out);
  while (len && (out[len - 1] == '\n' || out[len - 1] == '\r' ||
                 out[len - 1] == ' ' || out[len - 1] == '\t'))
    out[--len] = 0;
  return len > 0;
}

static bool read_sysfs_u64(const char *path, int base, uint64_t *out)
{
  char buf[64] = {};
  if (!read_sysfs_str(path, buf, sizeof(buf)))
    return false;
  char *end = nullptr;
  unsigned long long v = strtoull(buf, &end, base);
  if (end == buf)
    return false;
  *out = (uint64_t)v;
  return true;
}

static bool read_sysfs_u64_fast(const char *path, uint64_t *out)
{
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return false;
  char buf[32];
  ssize_t n = read(fd, buf, sizeof(buf) - 1);
  close(fd);
  if (n <= 0)
    return false;
  buf[n] = 0;
  char *end = nullptr;
  unsigned long long v = strtoull(buf, &end, 10);
  if (end == buf)
    return false;
  *out = (uint64_t)v;
  return true;
}

static bool read_sysfs_flag(const char *path)
{
  char buf[16] = {};
  if (!read_sysfs_str(path, buf, sizeof(buf)))
    return false;
  return buf[0] == 'Y' || buf[0] == 'y' || buf[0] == '1';
}

static uint64_t monotonic_ns(clockid_t clk)
{
  struct timespec ts = {};
  if (clock_gettime(clk, &ts) != 0)
    return 0;
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint64_t phy_addr_mask(const MimeMsrVmConfig *cfg)
{
  uint8_t bits = cfg->max_phy_bits;
  if (bits == 0u)
    bits = 40u;
  if (bits >= 64u)
    return ~0ull;
  return (1ull << bits) - 1ull;
}

static inline bool intel_has_legacy_lbr_fmt(uint64_t perf_caps)
{
  uint64_t fmt = perf_caps & 0x3Fu;
  return fmt != 0 && fmt != 0x3Fu;
}

static uint32_t effective_lbr_depth(const MimeMsrVmConfig *cfg)
{
  uint32_t depth = cfg->intel_lbr_depth ? cfg->intel_lbr_depth : 32u;
  if (depth > 32u)
    depth = 32u;
  return depth;
}

static uint32_t intel_lbr_depth_for_model(uint32_t family, uint32_t model)
{
  if (family != 6u)
    return 32u;
  switch (model) {
    case 0x0Fu:
    case 0x16u:
    case 0x17u:
    case 0x1Cu:
    case 0x1Du:
    case 0x26u:
    case 0x27u:
    case 0x35u:
    case 0x36u:
    case 0x37u:
    case 0x4Au:
    case 0x4Cu:
    case 0x4Du:
    case 0x5Au:
    case 0x5Du:
      return 8u;
    case 0x1Au:
    case 0x1Eu:
    case 0x1Fu:
    case 0x25u:
    case 0x2Au:
    case 0x2Cu:
    case 0x2Du:
    case 0x2Eu:
    case 0x2Fu:
    case 0x3Au:
    case 0x3Cu:
    case 0x3Du:
    case 0x3Eu:
    case 0x3Fu:
    case 0x45u:
    case 0x46u:
    case 0x47u:
    case 0x4Fu:
    case 0x56u:
      return 16u;
    default:
      return 32u;
  }
}

MimeCpuVendor mime_cpu_vendor_from_string(const char *vendor)
{
  if (!vendor)
    return MIME_CPU_VENDOR_OTHER;
  if (strcmp(vendor, "GenuineIntel") == 0)
    return MIME_CPU_VENDOR_INTEL;
  if (strcmp(vendor, "AuthenticAMD") == 0)
    return MIME_CPU_VENDOR_AMD;
  if (strcmp(vendor, "HygonGenuine") == 0)
    return MIME_CPU_VENDOR_HYGON;
  if (strcmp(vendor, "CentaurHauls") == 0 ||
      strcmp(vendor, "  Shanghai  ") == 0)
    return MIME_CPU_VENDOR_ZHAOXIN;
  return MIME_CPU_VENDOR_OTHER;
}

MimeCpuVendor mime_cpu_detect_host_vendor(void)
{
#if defined(__x86_64__)
  uint32_t regs[4] = {};
  host_cpuid_raw(0u, 0u, regs);
  char vendor[13] = {};
  memcpy(vendor + 0, &regs[1], 4);
  memcpy(vendor + 4, &regs[3], 4);
  memcpy(vendor + 8, &regs[2], 4);
  return mime_cpu_vendor_from_string(vendor);
#else
  return MIME_CPU_VENDOR_OTHER;
#endif
}

bool mime_msr_is_canonical(uint64_t val, uint8_t virt_bits)
{
  if (virt_bits < 48u)
    virt_bits = 48u;
  else if (virt_bits > 57u)
    virt_bits = 57u;
  uint64_t sign = (val >> (virt_bits - 1u)) & 1ull;
  uint64_t upper = val >> virt_bits;
  uint64_t mask = (1ull << (64u - virt_bits)) - 1ull;
  return upper == (sign ? mask : 0ull);
}

bool mime_msr_is_valid_mem_type(uint8_t type)
{
  return type == 0u || type == 1u || type == 4u || type == 5u || type == 6u;
}

uint64_t mime_msr_derive_intel_misc_enable(const MimeMsrVmConfig *cfg)
{
  if (!cfg)
    return 1ull;
  uint64_t v = 1ull;
  if (cfg->has_tm1)
    v |= 1ull << 3;
  if (((cfg->enable_pmu && cfg->kvm_has_pmu) || cfg->emulate_intel_pmu) &&
      cfg->intel_pmu_ver > 0u)
    v |= 1ull << 7;
  if (!cfg->has_ds)
    v |= (1ull << 11) | (1ull << 12);
  if (cfg->has_eist)
    v |= 1ull << 16;
  if (cfg->mwait_enabled)
    v |= 1ull << 18;
  return v;
}

typedef struct IntelRaplInfo {
  bool probed;
  bool has_sysfs;
  bool has_dram;
  bool has_pp1;
  uint64_t pkg_power_info;
  uint64_t pkg_power_limit;
  uint64_t tdp_mw;
  char pkg_energy_path[256];
  char pp0_energy_path[256];
  char pp1_energy_path[256];
  char dram_energy_path[256];
} IntelRaplInfo;

static IntelRaplInfo g_rapl;

static bool intel_is_server_model(uint32_t family, uint32_t model)
{
  if (family != 6u) {
    return false;
  }
  switch (model) {
    case 0x2Du:
    case 0x3Eu:
    case 0x3Fu:
    case 0x4Fu:
    case 0x55u:
    case 0x56u:
    case 0x6Au:
    case 0x6Cu:
    case 0x8Fu:
    case 0xADu:
    case 0xAEu:
    case 0xCFu:
      return true;
    default:
      return false;
  }
}

static bool intel_model_has_rapl(const MimeMsrVmConfig *cfg)
{
  if (!cfg || cfg->vendor != MIME_CPU_VENDOR_INTEL) {
    return false;
  }
  if (cfg->family == 0u && cfg->model == 0u) {
    return true;
  }
  return cfg->family == 6u && cfg->model >= 0x2Au;
}

static bool intel_model_has_dram_rapl(const MimeMsrVmConfig *cfg)
{
  if (!intel_model_has_rapl(cfg)) {
    return false;
  }
  if (intel_is_server_model(cfg->family, cfg->model)) {
    return true;
  }
  return cfg->model >= 0x3Cu;
}

static bool intel_model_has_pp1_rapl(const MimeMsrVmConfig *cfg)
{
  if (!intel_model_has_rapl(cfg)) {
    return false;
  }
  return !intel_is_server_model(cfg->family, cfg->model);
}

static void probe_intel_rapl(const MimeMsrVmConfig *cfg)
{
  memset(&g_rapl, 0, sizeof(g_rapl));
  g_rapl.probed = true;

  static const char *const roots[] = {
    "/sys/class/powercap/intel-rapl:0",
    "/sys/class/powercap/intel-rapl-mmio:0",
  };
  const char *root = nullptr;
  for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
    if (access(roots[i], F_OK) == 0) {
      root = roots[i];
      break;
    }
  }

  uint64_t tdp_uw = 0;
  uint64_t max_uw = 0;
  uint64_t win_us = 0;
  if (root) {
    g_rapl.has_sysfs = true;
    snprintf(g_rapl.pkg_energy_path, sizeof(g_rapl.pkg_energy_path),
             "%s/energy_uj", root);
    char path[256];
    snprintf(path, sizeof(path), "%s/constraint_0_max_power_uw", root);
    if (!read_sysfs_u64(path, 10, &tdp_uw) || !tdp_uw) {
      snprintf(path, sizeof(path), "%s/constraint_0_power_limit_uw", root);
      (void)read_sysfs_u64(path, 10, &tdp_uw);
    }
    snprintf(path, sizeof(path), "%s/constraint_1_max_power_uw", root);
    (void)read_sysfs_u64(path, 10, &max_uw);
    snprintf(path, sizeof(path), "%s/constraint_0_max_time_window_us", root);
    (void)read_sysfs_u64(path, 10, &win_us);

    DIR *d = opendir(root);
    if (d) {
      struct dirent *e;
      while ((e = readdir(d))) {
        if (strncmp(e->d_name, "intel-rapl", 10) != 0) {
          continue;
        }
        char npath[320], name[64] = {};
        snprintf(npath, sizeof(npath), "%s/%s/name", root, e->d_name);
        if (!read_sysfs_str(npath, name, sizeof(name))) {
          continue;
        }
        if (strcmp(name, "core") == 0) {
          snprintf(g_rapl.pp0_energy_path, sizeof(g_rapl.pp0_energy_path),
                   "%s/%s/energy_uj", root, e->d_name);
        }
        else if (strcmp(name, "dram") == 0) {
          g_rapl.has_dram = true;
          snprintf(g_rapl.dram_energy_path, sizeof(g_rapl.dram_energy_path),
                   "%s/%s/energy_uj", root, e->d_name);
        }
        else if (strcmp(name, "uncore") == 0) {
          g_rapl.has_pp1 = true;
          snprintf(g_rapl.pp1_energy_path, sizeof(g_rapl.pp1_energy_path),
                   "%s/%s/energy_uj", root, e->d_name);
        }
      }
      closedir(d);
    }
  }
  else {
    g_rapl.has_dram = intel_model_has_dram_rapl(cfg);
    g_rapl.has_pp1 = intel_model_has_pp1_rapl(cfg);
  }

  if (!tdp_uw) {
    tdp_uw = intel_is_server_model(cfg->family, cfg->model)
      ? 150000000ull
      : 65000000ull;
  }
  g_rapl.tdp_mw = tdp_uw / 1000ull;
  uint64_t tdp_units = (tdp_uw * 8ull + 500000ull) / 1000000ull;
  if (tdp_units < 1ull) {
    tdp_units = 1ull;
  }
  else if (tdp_units > 0x7FFFull) {
    tdp_units = 0x7FFFull;
  }
  uint64_t max_units = 0;
  if (max_uw > tdp_uw) {
    max_units = (max_uw * 8ull + 500000ull) / 1000000ull;
    if (max_units > 0x7FFFull) {
      max_units = 0x7FFFull;
    }
  }
  uint64_t win_field = 0;
  if (win_us > 0) {
    uint64_t units = (win_us * 1024ull + 500000ull) / 1000000ull;
    uint32_t y = 0;
    while ((1ull << (y + 1u)) <= units && y < 31u) {
      y++;
    }
    win_field = (uint64_t)y;
  }
  g_rapl.pkg_power_info =
    tdp_units | (max_units << 32) | ((win_field & 0x3Full) << 48);
  g_rapl.pkg_power_limit = tdp_units | (1ull << 15);
}

static bool is_intel_rapl_msr(uint32_t idx)
{
  switch (idx) {
    case 0x606u:
    case 0x610u:
    case 0x611u:
    case 0x613u:
    case 0x614u:
    case 0x619u:
    case 0x639u:
    case 0x641u:
      return true;
    default:
      return false;
  }
}

static bool intel_rapl_msr_supported(const MimeMsrVmConfig *cfg, uint32_t idx)
{
  if (!intel_model_has_rapl(cfg) || !is_intel_rapl_msr(idx)) {
    return false;
  }
  if (idx == 0x619u) {
    return g_rapl.probed ? g_rapl.has_dram : intel_model_has_dram_rapl(cfg);
  }
  if (idx == 0x641u) {
    return g_rapl.probed ? g_rapl.has_pp1 : intel_model_has_pp1_rapl(cfg);
  }
  return true;
}

static bool amd_cfg_msr_valid(const MimeMsrVmConfig *cfg, uint32_t idx)
{
  if (cfg->family < 0x15u) {
    return false;
  }
  switch (idx) {
    case 0xC0011020u:
    case 0xC0011021u:
    case 0xC0011022u:
    case 0xC0011023u:
    case 0xC0011028u:
    case 0xC0011029u:
    case 0xC001102Au:
      return true;
    case 0xC0011024u:
    case 0xC0011025u:
    case 0xC0011026u:
    case 0xC0011027u:
    case 0xC001102Bu:
    case 0xC001102Cu:
      return cfg->family >= 0x17u;
    default:
      return false;
  }
}

static bool is_intel_pmu_msr(uint32_t idx)
{
  return (idx >= 0xC1u && idx <= 0xC8u) ||
         (idx >= 0x186u && idx <= 0x18Du) ||
         (idx >= 0x309u && idx <= 0x30Cu) ||
         (idx >= 0x38Du && idx <= 0x392u) ||
         (idx >= 0x4C1u && idx <= 0x4C8u);
}

static bool is_intel_arch_lbr_msr(uint32_t idx)
{
  return idx == 0x14CEu || idx == 0x14CFu ||
         (idx >= 0x1200u && idx <= 0x123Fu) ||
         (idx >= 0x1500u && idx <= 0x153Fu) ||
         (idx >= 0x1600u && idx <= 0x163Fu);
}

MimeMsrAction mime_msr_classify(const MimeMsrVmConfig *cfg, bool hv_vbs_active,
                                uint32_t idx, bool is_write)
{
  if (!cfg)
    return MIME_MSR_ACTION_FAULT;

  if (idx == 0x11u || idx == 0x12u)
    return MIME_MSR_ACTION_FAULT;
  if (idx >= 0x4B564D00u && idx <= 0x4B564D3Fu)
    return MIME_MSR_ACTION_FAULT;
  if (idx >= 0x40000000u && idx <= 0x40000FFFu) {
    if (hv_vbs_active && idx <= 0x400001FFu)
      return MIME_MSR_ACTION_EMULATE;
    return MIME_MSR_ACTION_FAULT;
  }

  MimeCpuVendor v = cfg->vendor;
  bool is_intel = v == MIME_CPU_VENDOR_INTEL;
  bool is_intel_like = mime_cpu_vendor_is_intel_like(v);
  bool is_amd_like = mime_cpu_vendor_is_amd_like(v);

  if (idx >= 0xC0010000u && idx <= 0xC0011FFFu) {
    if (!is_amd_like)
      return MIME_MSR_ACTION_FAULT;
    if (idx >= 0xC0010000u && idx <= 0xC0010007u) {
      if (cfg->enable_pmu)
        return MIME_MSR_ACTION_PASSTHROUGH;
      if (cfg->emulate_amd_pmu)
        return MIME_MSR_ACTION_EMULATE;
      return MIME_MSR_ACTION_FAULT;
    }
    if (idx >= 0xC0010200u && idx <= 0xC001020Bu) {
      if (cfg->enable_pmu)
        return MIME_MSR_ACTION_PASSTHROUGH;
      if (cfg->emulate_amd_pmu && cfg->amd_perf_ext_core)
        return MIME_MSR_ACTION_EMULATE;
      return MIME_MSR_ACTION_FAULT;
    }
    if (idx == 0xC0010010u || idx == 0xC001001Au || idx == 0xC001001Du ||
        idx == 0xC0010058u || idx == 0xC0010114u || idx == 0xC0010115u)
      return MIME_MSR_ACTION_EMULATE;
    if (idx == 0xC0010015u)
      return MIME_MSR_ACTION_PASSTHROUGH;
    if (idx == 0xC001001Bu || idx == 0xC001001Cu || idx == 0xC0010116u ||
        (idx >= 0xC0010118u && idx <= 0xC001011Du) || idx == 0xC001011Fu)
      return MIME_MSR_ACTION_FAULT;
    if (idx == 0xC0010117u)
      return cfg->host_svm_enabled ? MIME_MSR_ACTION_EMULATE
                                   : MIME_MSR_ACTION_FAULT;
    if (idx >= 0xC0010061u && idx <= 0xC001006Bu)
      return cfg->has_hw_pstate ? MIME_MSR_ACTION_EMULATE
                                : MIME_MSR_ACTION_FAULT;
    if (idx >= 0xC0010299u && idx <= 0xC001029Bu)
      return cfg->family >= 0x17u ? MIME_MSR_ACTION_EMULATE
                                  : MIME_MSR_ACTION_FAULT;
    if (idx >= 0xC00102B0u && idx <= 0xC00102B4u) {
      if (!cfg->has_cppc)
        return MIME_MSR_ACTION_FAULT;
      if (is_write && (idx == 0xC00102B0u || idx == 0xC00102B2u))
        return MIME_MSR_ACTION_FAULT;
      return MIME_MSR_ACTION_EMULATE;
    }
    if (idx >= 0xC0011020u && idx <= 0xC001102Cu)
      return amd_cfg_msr_valid(cfg, idx) ? MIME_MSR_ACTION_EMULATE
                                         : MIME_MSR_ACTION_FAULT;
    return MIME_MSR_ACTION_PASSTHROUGH;
  }

  switch (idx) {
    case 0x17u:
    case 0x34u:
    case 0xCEu:
    case 0x1A0u:
    case 0x1FCu:
      return is_intel ? MIME_MSR_ACTION_EMULATE : MIME_MSR_ACTION_FAULT;
    case 0x1A2u:
      return (is_intel && !is_write) ? MIME_MSR_ACTION_EMULATE
                                     : MIME_MSR_ACTION_FAULT;
    case 0x3Au:
      if (!is_intel_like)
        return MIME_MSR_ACTION_FAULT;
      return cfg->intel_vmx ? MIME_MSR_ACTION_PASSTHROUGH
                            : MIME_MSR_ACTION_EMULATE;
    case 0x3Bu:
      return cfg->has_tsc_adjust ? MIME_MSR_ACTION_PASSTHROUGH
                                 : MIME_MSR_ACTION_FAULT;
    case 0x48u:
      return cfg->has_spec_ctrl ? MIME_MSR_ACTION_PASSTHROUGH
                                : MIME_MSR_ACTION_FAULT;
    case 0x49u:
      return (cfg->has_pred_cmd && is_write) ? MIME_MSR_ACTION_PASSTHROUGH
                                             : MIME_MSR_ACTION_FAULT;
    case 0x79u:
      return (is_intel && is_write) ? MIME_MSR_ACTION_PASSTHROUGH
                                    : MIME_MSR_ACTION_FAULT;
    case 0x8Bu:
      if (!is_write || is_intel_like)
        return MIME_MSR_ACTION_PASSTHROUGH;
      return MIME_MSR_ACTION_FAULT;
    case 0xE1u:
      return cfg->intel_waitpkg ? MIME_MSR_ACTION_EMULATE
                                : MIME_MSR_ACTION_FAULT;
    case 0xE7u:
    case 0xE8u:
      return cfg->has_aperf_mperf ? MIME_MSR_ACTION_EMULATE
                                  : MIME_MSR_ACTION_FAULT;
    case 0xFEu:
    case 0x2FFu:
      return MIME_MSR_ACTION_EMULATE;
    case 0x10Au:
      return cfg->has_arch_caps ? MIME_MSR_ACTION_EMULATE
                                : MIME_MSR_ACTION_FAULT;
    case 0x122u:
      return (is_intel && cfg->has_arch_caps &&
              (cfg->arch_caps & (1ull << 7)))
                 ? MIME_MSR_ACTION_EMULATE
                 : MIME_MSR_ACTION_FAULT;
    case 0x140u:
      return (is_intel && (cfg->platform_info & (1ull << 31)))
                 ? MIME_MSR_ACTION_PASSTHROUGH
                 : MIME_MSR_ACTION_FAULT;
    case 0x198u:
      return (is_intel && cfg->has_eist && !is_write) ? MIME_MSR_ACTION_EMULATE
                                                      : MIME_MSR_ACTION_FAULT;
    case 0x199u:
      return (is_intel && cfg->has_eist) ? MIME_MSR_ACTION_EMULATE
                                         : MIME_MSR_ACTION_FAULT;
    case 0x19Au:
      return (is_intel && cfg->has_acpi) ? MIME_MSR_ACTION_EMULATE
                                         : MIME_MSR_ACTION_FAULT;
    case 0x19Bu:
      return (is_intel && (cfg->has_tm1 || cfg->has_dts))
                 ? MIME_MSR_ACTION_EMULATE
                 : MIME_MSR_ACTION_FAULT;
    case 0x19Cu:
      return (is_intel && (cfg->has_dts || cfg->has_tm1))
                 ? MIME_MSR_ACTION_EMULATE
                 : MIME_MSR_ACTION_FAULT;
    case 0x1B0u:
      return (is_intel && cfg->has_epb) ? MIME_MSR_ACTION_EMULATE
                                        : MIME_MSR_ACTION_FAULT;
    case 0x1B1u:
    case 0x1B2u:
      return (is_intel && cfg->has_ptm) ? MIME_MSR_ACTION_EMULATE
                                        : MIME_MSR_ACTION_FAULT;
    case 0xDA0u:
      return MIME_MSR_ACTION_PASSTHROUGH;
    case 0x345u:
      return (is_intel && cfg->intel_pdcm) ? MIME_MSR_ACTION_EMULATE
                                           : MIME_MSR_ACTION_FAULT;
    case 0x6E0u:
      return cfg->has_tsc_deadline ? MIME_MSR_ACTION_PASSTHROUGH
                                   : MIME_MSR_ACTION_FAULT;
    case 0x1D9u:
      return MIME_MSR_ACTION_EMULATE;
    case 0x1C9u:
      if (!is_intel || cfg->intel_arch_lbr)
        return MIME_MSR_ACTION_FAULT;
      return cfg->hw_lbr ? MIME_MSR_ACTION_PASSTHROUGH
                         : MIME_MSR_ACTION_EMULATE;
    case 0x1DBu:
    case 0x1DCu:
      if (is_amd_like ||
          (is_intel && !cfg->intel_arch_lbr &&
           !(cfg->family == 6u && cfg->model >= 0x1Au)))
        return cfg->hw_lbr ? MIME_MSR_ACTION_PASSTHROUGH
                           : MIME_MSR_ACTION_EMULATE;
      return MIME_MSR_ACTION_FAULT;
    case 0x1DDu:
    case 0x1DEu:
      if (is_amd_like || (is_intel && !cfg->intel_arch_lbr))
        return cfg->hw_lbr ? MIME_MSR_ACTION_PASSTHROUGH
                           : MIME_MSR_ACTION_EMULATE;
      return MIME_MSR_ACTION_FAULT;
    case 0xC0000082u:
    case 0xC0000083u:
      return cfg->lstar_msr_virt ? MIME_MSR_ACTION_EMULATE
                                 : MIME_MSR_ACTION_PASSTHROUGH;
    case 0xC0000103u:
      return cfg->has_rdtscp_or_rdpid ? MIME_MSR_ACTION_PASSTHROUGH
                                      : MIME_MSR_ACTION_FAULT;
    case 0xC0000104u:
      return (is_amd_like && cfg->has_tsc_rate_msr)
                 ? MIME_MSR_ACTION_PASSTHROUGH
                 : MIME_MSR_ACTION_FAULT;
    default:
      break;
  }

  if (idx >= 0x200u && idx <= 0x20Fu)
    return MIME_MSR_ACTION_EMULATE;
  if (idx >= 0x480u && idx <= 0x493u)
    return (is_intel_like && cfg->intel_vmx) ? MIME_MSR_ACTION_PASSTHROUGH
                                             : MIME_MSR_ACTION_FAULT;
  if (is_intel_rapl_msr(idx))
    return intel_rapl_msr_supported(cfg, idx) ? MIME_MSR_ACTION_EMULATE
                                              : MIME_MSR_ACTION_FAULT;
  if (idx >= 0x6A0u && idx <= 0x6A8u)
    return cfg->has_cet ? MIME_MSR_ACTION_PASSTHROUGH : MIME_MSR_ACTION_FAULT;
  if (idx >= 0x770u && idx <= 0x777u) {
    if (!is_intel || !cfg->has_hwp)
      return MIME_MSR_ACTION_FAULT;
    if (idx == 0x772u && !cfg->has_hwp_pkg_req)
      return MIME_MSR_ACTION_FAULT;
    if (idx == 0x773u && !cfg->has_hwp_notify)
      return MIME_MSR_ACTION_FAULT;
    if (is_write && (idx == 0x771u || idx == 0x775u))
      return MIME_MSR_ACTION_FAULT;
    return MIME_MSR_ACTION_EMULATE;
  }
  if ((idx >= 0x680u && idx <= 0x69Fu) || (idx >= 0x6C0u && idx <= 0x6DFu)) {
    if (!is_intel || cfg->intel_arch_lbr)
      return MIME_MSR_ACTION_FAULT;
    uint32_t slot = idx <= 0x69Fu ? (idx - 0x680u) : (idx - 0x6C0u);
    if (slot >= effective_lbr_depth(cfg))
      return MIME_MSR_ACTION_FAULT;
    return cfg->hw_lbr ? MIME_MSR_ACTION_PASSTHROUGH
                       : MIME_MSR_ACTION_EMULATE;
  }
  if (idx >= 0xDC0u && idx <= 0xDDFu) {
    if (!is_intel || cfg->intel_arch_lbr)
      return MIME_MSR_ACTION_FAULT;
    if (!intel_has_legacy_lbr_fmt(cfg->perf_caps) ||
        (cfg->perf_caps & 0x3Fu) < 5u)
      return MIME_MSR_ACTION_FAULT;
    uint32_t slot = idx - 0xDC0u;
    if (slot >= effective_lbr_depth(cfg))
      return MIME_MSR_ACTION_FAULT;
    return cfg->hw_lbr ? MIME_MSR_ACTION_PASSTHROUGH
                       : MIME_MSR_ACTION_EMULATE;
  }
  if (is_intel_pmu_msr(idx)) {
    if (!is_intel_like || cfg->intel_pmu_ver == 0u)
      return MIME_MSR_ACTION_FAULT;
    if (cfg->emulate_intel_pmu)
      return MIME_MSR_ACTION_EMULATE;
    if (cfg->enable_pmu && cfg->kvm_has_pmu)
      return MIME_MSR_ACTION_PASSTHROUGH;
    return MIME_MSR_ACTION_FAULT;
  }
  if (is_intel_arch_lbr_msr(idx)) {
    if (!is_intel || !cfg->intel_arch_lbr)
      return MIME_MSR_ACTION_FAULT;
    if (cfg->emulate_intel_arch_lbr) {
      if ((idx >= 0x1220u && idx <= 0x123Fu) ||
          (idx >= 0x1520u && idx <= 0x153Fu) ||
          (idx >= 0x1620u && idx <= 0x163Fu))
        return MIME_MSR_ACTION_FAULT;
      return MIME_MSR_ACTION_EMULATE;
    }
    if (cfg->enable_pmu && cfg->hw_lbr)
      return MIME_MSR_ACTION_PASSTHROUGH;
    return MIME_MSR_ACTION_FAULT;
  }

  return MIME_MSR_ACTION_PASSTHROUGH;
}

static void deny_bit(uint64_t *bm, uint32_t base, uint32_t nmsrs, uint32_t idx)
{
  if (idx < base)
    return;
  uint32_t off = idx - base;
  if (off >= nmsrs)
    return;
  bm[off >> 6] &= ~(1ull << (off & 63u));
}

static bool idx_in_filter_windows(uint32_t idx)
{
  return idx < 0x2000u ||
         (idx >= 0x40000000u && idx < 0x40001000u) ||
         (idx >= 0x4B564D00u && idx < 0x4B564D40u) ||
         (idx >= 0xC0000000u && idx < 0xC0000200u) ||
         (idx >= 0xC0010000u && idx < 0xC0012000u);
}

void mime_msr_build_filter_bitmaps(const MimeMsrVmConfig *cfg,
                                   bool hv_vbs_active,
                                   const uint32_t *kvm_msrs,
                                   uint32_t kvm_msr_count,
                                   MimeMsrFilterBitmaps *out)
{
  if (!out)
    return;
  memset(out, 0xFF, sizeof(*out));
  if (!cfg)
    return;

  if (!cfg->umsr_ok) {
    deny_bit(out->low_r, 0x0000u, 0x2000u, 0x11u);
    deny_bit(out->low_w, 0x0000u, 0x2000u, 0x11u);
    deny_bit(out->low_r, 0x0000u, 0x2000u, 0x12u);
    deny_bit(out->low_w, 0x0000u, 0x2000u, 0x12u);
    memset(out->kvm_rw, 0, sizeof(out->kvm_rw));
    if (!hv_vbs_active)
      memset(out->hv_rw, 0, sizeof(out->hv_rw));
    return;
  }

  for (uint32_t idx = 0x0000u; idx < 0x2000u; idx++) {
    if (mime_msr_classify(cfg, hv_vbs_active, idx, false) !=
        MIME_MSR_ACTION_PASSTHROUGH)
      deny_bit(out->low_r, 0x0000u, 0x2000u, idx);
    if (mime_msr_classify(cfg, hv_vbs_active, idx, true) !=
        MIME_MSR_ACTION_PASSTHROUGH)
      deny_bit(out->low_w, 0x0000u, 0x2000u, idx);
  }

  memset(out->hv_rw, 0, sizeof(out->hv_rw));
  memset(out->kvm_rw, 0, sizeof(out->kvm_rw));

  for (uint32_t idx = 0xC0000000u; idx < 0xC0000200u; idx++) {
    if (mime_msr_classify(cfg, hv_vbs_active, idx, false) !=
        MIME_MSR_ACTION_PASSTHROUGH)
      deny_bit(out->ext_r, 0xC0000000u, 0x200u, idx);
    if (mime_msr_classify(cfg, hv_vbs_active, idx, true) !=
        MIME_MSR_ACTION_PASSTHROUGH)
      deny_bit(out->ext_w, 0xC0000000u, 0x200u, idx);
  }

  for (uint32_t idx = 0xC0010000u; idx < 0xC0012000u; idx++) {
    if (mime_msr_classify(cfg, hv_vbs_active, idx, false) !=
        MIME_MSR_ACTION_PASSTHROUGH)
      deny_bit(out->amd_r, 0xC0010000u, 0x2000u, idx);
    if (mime_msr_classify(cfg, hv_vbs_active, idx, true) !=
        MIME_MSR_ACTION_PASSTHROUGH)
      deny_bit(out->amd_w, 0xC0010000u, 0x2000u, idx);
  }

  if (kvm_msrs) {
    for (uint32_t i = 0; i < kvm_msr_count; i++) {
      uint32_t idx = kvm_msrs[i];
      if (idx_in_filter_windows(idx))
        continue;
      if (mime_msr_classify(cfg, hv_vbs_active, idx, false) !=
              MIME_MSR_ACTION_PASSTHROUGH ||
          mime_msr_classify(cfg, hv_vbs_active, idx, true) !=
              MIME_MSR_ACTION_PASSTHROUGH) {
        mime_warn("msr 0x%x falls outside filter windows", idx);
      }
    }
  }
}

void mime_msr_init_vcpu_state_pure(const MimeMsrVmConfig *cfg,
                                   MimeMsrVcpuState *st)
{
  if (!st)
    return;
  memset(st, 0, sizeof(*st));
  if (!cfg)
    return;

  st->mtrr_def_type = 0xC06ull;
  st->epb = 6ull;

  if (mime_cpu_vendor_is_intel_like(cfg->vendor)) {
    st->pmu_ver = (uint8_t)cfg->intel_pmu_ver;
    st->pmu_gp_cnt =
        (uint8_t)(cfg->intel_pmu_gp_cnt <= 8u ? cfg->intel_pmu_gp_cnt : 8u);
    st->pmu_gp_width =
        (uint8_t)(cfg->intel_pmu_gp_width ? cfg->intel_pmu_gp_width : 48u);
    st->pmu_fixed_cnt =
        (uint8_t)(cfg->intel_pmu_fixed_cnt <= 4u ? cfg->intel_pmu_fixed_cnt
                                                 : 4u);
    st->pmu_fixed_width =
        (uint8_t)(cfg->intel_pmu_fixed_width ? cfg->intel_pmu_fixed_width
                                             : 48u);
  }

  if (cfg->vendor == MIME_CPU_VENDOR_INTEL) {
    uint64_t eff_mhz = cfg->scaled_mhz ? cfg->scaled_mhz : cfg->nominal_mhz;
    uint64_t ratio = eff_mhz ? (eff_mhz + 50u) / 100u : 24u;
    if (!cfg->scaled_mhz && ratio < 8ull)
      ratio = 8ull;
    else if (ratio < 1ull)
      ratio = 1ull;
    if (ratio > 80ull)
      ratio = 80ull;
    st->perf_ctl = ratio << 8;
    st->clock_mod = 0ull;
    st->therm_intr = 0ull;
    st->therm_status = 0x88320000ull;
    st->pkg_therm_status = 0x88320000ull;
    st->pkg_therm_intr = 0ull;
    st->ia32_xss = 0ull;
    st->misc_enable = mime_msr_derive_intel_misc_enable(cfg);
    st->power_ctl = 0x40050ull;
    st->arch_lbr_depth_mask = (uint8_t)(cfg->intel_arch_lbr_depth_mask & 0x0Fu);
    st->arch_lbr_max_depth =
        (uint8_t)(cfg->intel_arch_lbr_max_depth <= 32u
                      ? cfg->intel_arch_lbr_max_depth
                      : 32u);
    st->arch_lbr_caps_ebx = (uint8_t)(cfg->intel_arch_lbr_caps_ebx & 0x07u);
    st->arch_lbr_depth = st->arch_lbr_max_depth;

    uint8_t hmin = cfg->hwp_min_perf ? cfg->hwp_min_perf : 8u;
    uint8_t hnom = cfg->hwp_nom_perf ? cfg->hwp_nom_perf : (uint8_t)ratio;
    if (hnom < hmin)
      hnom = hmin;
    uint8_t hmax = cfg->hwp_max_perf ? cfg->hwp_max_perf : hnom;
    if (hmax < hnom)
      hmax = hnom;
    uint64_t def_req = (uint64_t)hmin | ((uint64_t)hmax << 8) |
                       (cfg->has_hwp_epp ? (0x80ull << 24) : 0ull);
    st->hwp_pm_enable = 0ull;
    st->hwp_request = def_req;
    st->hwp_request_pkg = def_req;
    st->hwp_interrupt = 0ull;
    st->hwp_ctl = 0ull;
    st->hwp_status = 0ull;
  }

  if (mime_cpu_vendor_is_amd_like(cfg->vendor)) {
    uint32_t gp = cfg->amd_pmu_gp_cnt ? cfg->amd_pmu_gp_cnt : 4u;
    if (gp > 8u)
      gp = 8u;
    st->pmu_gp_cnt = (uint8_t)gp;
    st->pmu_gp_width = 48u;
    st->vm_cr = cfg->host_svm_enabled ? 0ull : 0x18ull;
    st->top_mem = cfg->top_mem ? cfg->top_mem : 0x80000000ull;
    st->top_mem2 = cfg->top_mem2;
    st->mmio_conf_base = cfg->mmio_conf_base;
    st->syscfg =
        (st->top_mem2 > 0x100000000ull) ? 0x00740000ull : 0x00140000ull;

    uint8_t cmin = cfg->cppc_min_perf ? cfg->cppc_min_perf : 16u;
    uint8_t cmax = cfg->cppc_max_perf ? cfg->cppc_max_perf : 166u;
    if (cmax < cmin)
      cmax = cmin;
    st->cppc_enable = 0ull;
    st->cppc_req = (uint64_t)cmax | ((uint64_t)cmin << 8) | (0x80ull << 24);
    st->cppc_status = 0ull;

    if (cfg->family >= 0x19u) {
      st->amd_cfg[0] = 0x0004480000000000ull;
      st->amd_cfg[8] = 0x00000200248020C0ull;
      st->amd_cfg[11] = 0x000000002000CC15ull;
    }
    if (cfg->family >= 0x15u) {
      uint64_t de_cfg = cfg->amd_de_cfg;
      if (!de_cfg && cfg->family >= 0x17u)
        de_cfg = 0x2ull;
      st->amd_cfg[9] = de_cfg;
    }
  }
}

static void lbr_record_pure(const MimeMsrVmConfig *cfg, MimeMsrVcpuState *st,
                            const MimeMsrSyncOps *ops)
{
  uint64_t rip = (ops && ops->read_rip) ? ops->read_rip(ops->ctx) : 0ull;
  uint64_t br_from = 0;
  uint64_t br_to = 0;
  bool have_br = ops && ops->read_branch &&
                 ops->read_branch(ops->ctx, &br_from, &br_to) &&
                 br_from != 0ull && br_to != 0ull;
  if (!rip && !have_br)
    return;
  uint32_t depth =
      cfg->vendor == MIME_CPU_VENDOR_INTEL ? effective_lbr_depth(cfg) : 32u;
  uint32_t cur = (uint32_t)(st->lbr_tos % depth);
  uint64_t from = 0;
  uint64_t to = 0;
  if (have_br && (st->lbr_from[cur] != br_from || st->lbr_to[cur] != br_to)) {
    from = br_from;
    to = br_to;
  }
  else if (rip && st->lbr_last_rip && st->lbr_last_rip != rip) {
    from = st->lbr_last_rip;
    to = rip;
  }
  else if (have_br && st->lbr_from[cur] == 0ull) {
    from = br_from;
    to = br_to;
  }
  else if (rip && st->lbr_last_rip && st->lbr_last_rip == rip &&
           st->lbr_from[cur] == 0ull) {
    from = rip;
    to = rip + 2ull;
  }
  if (from && to) {
    uint32_t tos = (uint32_t)((st->lbr_tos + 1u) % depth);
    uint64_t cyc = ((from ^ to) & 0x1Full) + 4ull;
    st->lbr_tos = tos;
    st->lbr_from[tos] = from;
    st->lbr_to[tos] = to;
    st->lbr_info[tos] = (1ull << 60) | cyc;
  }
  if (rip)
    st->lbr_last_rip = rip;
}

static void arch_lbr_record_pure(MimeMsrVcpuState *st,
                                 const MimeMsrSyncOps *ops, uint32_t depth)
{
  if (depth == 0u)
    return;
  if (depth > 32u)
    depth = 32u;
  uint64_t rip = (ops && ops->read_rip) ? ops->read_rip(ops->ctx) : 0ull;
  uint64_t br_from = 0;
  uint64_t br_to = 0;
  bool have_br = ops && ops->read_branch &&
                 ops->read_branch(ops->ctx, &br_from, &br_to) &&
                 br_from != 0ull && br_to != 0ull;
  if (!rip && !have_br)
    return;
  uint64_t from = 0;
  uint64_t to = 0;
  if (have_br && (st->lbr_from[0] != br_from || st->lbr_to[0] != br_to)) {
    from = br_from;
    to = br_to;
  }
  else if (rip && st->lbr_last_rip && st->lbr_last_rip != rip) {
    from = st->lbr_last_rip;
    to = rip;
  }
  else if (have_br && st->lbr_from[0] == 0ull) {
    from = br_from;
    to = br_to;
  }
  else if (rip && st->lbr_last_rip && st->lbr_last_rip == rip &&
           st->lbr_from[0] == 0ull) {
    from = rip;
    to = rip + 2ull;
  }
  if (from && to) {
    for (uint32_t i = depth - 1u; i > 0u; i--) {
      st->lbr_from[i] = st->lbr_from[i - 1u];
      st->lbr_to[i] = st->lbr_to[i - 1u];
      st->lbr_info[i] = st->lbr_info[i - 1u];
    }
    uint64_t cyc = ((from ^ to) & 0x1Full) + 4ull;
    st->lbr_from[0] = from;
    st->lbr_to[0] = to;
    st->lbr_info[0] = (1ull << 60) | cyc;
  }
  if (rip)
    st->lbr_last_rip = rip;
}

static void pmu_effective_params(const MimeMsrVmConfig *cfg,
                                 const MimeMsrVcpuState *st, uint32_t *ver_out,
                                 uint32_t *gp_cnt_out, uint32_t *gp_w_out,
                                 uint32_t *fx_cnt_out, uint32_t *fx_w_out)
{
  uint32_t ver = st->pmu_ver ? st->pmu_ver : cfg->intel_pmu_ver;
  uint32_t gp_cnt = (st->pmu_ver || st->pmu_gp_cnt)
                        ? st->pmu_gp_cnt
                        : cfg->intel_pmu_gp_cnt;
  if (gp_cnt > 8u)
    gp_cnt = 8u;
  uint32_t gp_w =
      st->pmu_gp_width ? st->pmu_gp_width : cfg->intel_pmu_gp_width;
  if (!gp_w)
    gp_w = 48u;
  if (gp_w > 64u)
    gp_w = 64u;
  uint32_t fx_cnt = (st->pmu_ver || st->pmu_fixed_cnt)
                        ? st->pmu_fixed_cnt
                        : cfg->intel_pmu_fixed_cnt;
  if (ver < 2u)
    fx_cnt = 0u;
  if (fx_cnt > 4u)
    fx_cnt = 4u;
  uint32_t fx_w =
      st->pmu_fixed_width ? st->pmu_fixed_width : cfg->intel_pmu_fixed_width;
  if (!fx_w)
    fx_w = 48u;
  if (fx_w > 64u)
    fx_w = 64u;
  *ver_out = ver;
  *gp_cnt_out = gp_cnt;
  *gp_w_out = gp_w;
  *fx_cnt_out = fx_cnt;
  *fx_w_out = fx_w;
}

static bool pmu_step_clocks(MimeMsrVcpuState *st, const MimeMsrSyncOps *ops,
                            uint64_t *dtsc_out, uint64_t *daperf_out,
                            uint64_t *dinst_out)
{
  uint64_t tsc = (ops && ops->read_tsc) ? ops->read_tsc(ops->ctx) : 0ull;
  if (!tsc)
    return false;
  uint64_t aperf =
      (ops && ops->read_aperf) ? ops->read_aperf(ops->ctx, tsc) : 0ull;
  if (!st->pmu_last_tsc) {
    st->pmu_last_tsc = tsc;
    st->pmu_last_aperf = aperf;
    return false;
  }
  if (tsc <= st->pmu_last_tsc)
    return false;
  uint64_t dtsc = tsc - st->pmu_last_tsc;
  st->pmu_last_tsc = tsc;

  uint64_t daperf = dtsc;
  if (aperf) {
    if (st->pmu_last_aperf && aperf > st->pmu_last_aperf) {
      daperf = aperf - st->pmu_last_aperf;
    }
    else if (st->aperf_cached_num && st->aperf_cached_den) {
      daperf = (uint64_t)(((__uint128_t)dtsc * st->aperf_cached_num) /
                          st->aperf_cached_den);
    }
    st->pmu_last_aperf = aperf;
  }
  else if (st->aperf_cached_num && st->aperf_cached_den) {
    daperf = (uint64_t)(((__uint128_t)dtsc * st->aperf_cached_num) /
                        st->aperf_cached_den);
  }
  if (!daperf)
    daperf = 1ull;

  uint64_t ipc_num = 123ull + ((tsc >> 6) & 31ull);
  uint64_t dinst = (uint64_t)(((__uint128_t)daperf * ipc_num) / 100ull);
  if (!dinst)
    dinst = 1ull;

  *dtsc_out = dtsc;
  *daperf_out = daperf;
  *dinst_out = dinst;
  return true;
}

static void pmu_advance_pure(const MimeMsrVmConfig *cfg, MimeMsrVcpuState *st,
                             const MimeMsrSyncOps *ops)
{
  uint64_t dtsc = 0;
  uint64_t daperf = 0;
  uint64_t dinst = 0;
  if (!pmu_step_clocks(st, ops, &dtsc, &daperf, &dinst))
    return;

  uint32_t ver, gp_cnt, gp_w, fx_cnt, fx_w;
  pmu_effective_params(cfg, st, &ver, &gp_cnt, &gp_w, &fx_cnt, &fx_w);
  uint64_t gp_mask = gp_w >= 64u ? ~0ull : ((1ull << gp_w) - 1ull);
  uint64_t fx_mask = fx_w >= 64u ? ~0ull : ((1ull << fx_w) - 1ull);

  for (uint32_t k = 0; k < gp_cnt; k++) {
    bool en = (st->pmu_evtsel[k] & (1ull << 22)) != 0ull &&
              (st->pmu_evtsel[k] & ((1ull << 16) | (1ull << 17))) != 0ull;
    if (ver >= 2u)
      en = en && ((st->pmu_global_ctrl & (1ull << k)) != 0ull);
    if (!en)
      continue;
    uint8_t ev = (uint8_t)(st->pmu_evtsel[k] & 0xFFu);
    uint8_t umask = (uint8_t)((st->pmu_evtsel[k] >> 8) & 0xFFu);
    uint64_t inc;
    if (ev == 0x3Cu)
      inc = (umask == 0x01u) ? dtsc : daperf;
    else if (ev == 0xC0u)
      inc = dinst;
    else
      inc = (dtsc >> 3) ? (dtsc >> 3) : 1ull;
    uint64_t cur = st->pmu_pmc[k] & gp_mask;
    if (inc > gp_mask - cur)
      st->pmu_global_status |= 1ull << k;
    st->pmu_pmc[k] = (cur + inc) & gp_mask;
  }

  for (uint32_t k = 0; k < fx_cnt; k++) {
    bool en = (((st->pmu_fixed_ctrl >> (4u * k)) & 0x3ull) != 0ull) &&
              ((st->pmu_global_ctrl & (1ull << (32u + k))) != 0ull);
    if (!en)
      continue;
    uint64_t inc;
    if (k == 0u)
      inc = dinst;
    else if (k == 1u)
      inc = daperf;
    else if (k == 2u)
      inc = dtsc;
    else
      inc = daperf << 2;
    uint64_t cur = st->pmu_fixed[k] & fx_mask;
    if (inc > fx_mask - cur)
      st->pmu_global_status |= 1ull << (32u + k);
    st->pmu_fixed[k] = (cur + inc) & fx_mask;
  }
}

static void amd_pmu_advance_pure(const MimeMsrVmConfig *cfg,
                                 MimeMsrVcpuState *st,
                                 const MimeMsrSyncOps *ops)
{
  uint64_t dtsc = 0;
  uint64_t daperf = 0;
  uint64_t dinst = 0;
  if (!pmu_step_clocks(st, ops, &dtsc, &daperf, &dinst))
    return;

  uint32_t gp_cnt = cfg->amd_perf_ext_core ? 6u : 4u;
  uint64_t gp_mask = 0xFFFFFFFFFFFFull;

  for (uint32_t k = 0; k < gp_cnt; k++) {
    if (!(st->pmu_evtsel[k] & (1ull << 22)))
      continue;
    uint32_t ev = (uint32_t)((st->pmu_evtsel[k] & 0xFFu) |
                             (((st->pmu_evtsel[k] >> 32) & 0xFu) << 8));
    uint64_t inc;
    if (ev == 0x76u)
      inc = daperf;
    else if (ev == 0xC0u)
      inc = dinst;
    else if (ev == 0xC1u)
      inc = (uint64_t)(((__uint128_t)daperf * 157ull) / 100ull);
    else
      inc = (dtsc >> 3) ? (dtsc >> 3) : 1ull;
    if (!inc)
      inc = 1ull;
    st->pmu_pmc[k] = (st->pmu_pmc[k] + inc) & gp_mask;
  }
}

static bool handle_amd_pmu_msr_pure(const MimeMsrVmConfig *cfg,
                                    MimeMsrVcpuState *st,
                                    const MimeMsrSyncOps *ops, uint32_t idx,
                                    bool is_write, uint64_t *data)
{
  if (!cfg->emulate_amd_pmu)
    return false;

  uint32_t k = 0;
  bool is_ctr = false;
  if (idx >= 0xC0010000u && idx <= 0xC0010003u) {
    k = idx - 0xC0010000u;
    is_ctr = false;
  }
  else if (idx >= 0xC0010004u && idx <= 0xC0010007u) {
    k = idx - 0xC0010004u;
    is_ctr = true;
  }
  else if (idx >= 0xC0010200u && idx <= 0xC001020Bu) {
    if (!cfg->amd_perf_ext_core)
      return false;
    k = (idx - 0xC0010200u) >> 1;
    is_ctr = (idx & 1u) != 0u;
  }
  else {
    return false;
  }

  amd_pmu_advance_pure(cfg, st, ops);
  uint64_t val = *data;
  if (is_ctr) {
    if (is_write)
      st->pmu_pmc[k] = val & 0xFFFFFFFFFFFFull;
    else
      *data = st->pmu_pmc[k] & 0xFFFFFFFFFFFFull;
  }
  else {
    if (is_write) {
      if (val & ~0x000003FFFFFFFFFFull)
        return false;
      st->pmu_evtsel[k] = val;
    }
    else {
      *data = st->pmu_evtsel[k];
    }
  }
  return true;
}

static bool handle_intel_pmu_msr_pure(const MimeMsrVmConfig *cfg,
                                      MimeMsrVcpuState *st,
                                      const MimeMsrSyncOps *ops, uint32_t idx,
                                      bool is_write, uint64_t *data)
{
  if (!mime_cpu_vendor_is_intel_like(cfg->vendor) || !cfg->emulate_intel_pmu ||
      cfg->intel_pmu_ver == 0u)
    return false;

  uint32_t ver, gp_cnt, gp_w, fx_cnt, fx_w;
  pmu_effective_params(cfg, st, &ver, &gp_cnt, &gp_w, &fx_cnt, &fx_w);
  if (ver == 0u)
    return false;

  uint64_t val = *data;
  uint64_t gp_mask = gp_w >= 64u ? ~0ull : ((1ull << gp_w) - 1ull);
  uint64_t fx_mask = fx_w >= 64u ? ~0ull : ((1ull << fx_w) - 1ull);
  uint64_t global_mask =
      (gp_cnt ? ((1ull << gp_cnt) - 1ull) : 0ull) |
      (ver >= 2u && fx_cnt ? (((1ull << fx_cnt) - 1ull) << 32) : 0ull);
  uint64_t ovf_mask = global_mask | 0xE480000000000000ull;

  if (idx >= 0xC1u && idx <= 0xC8u) {
    uint32_t k = idx - 0xC1u;
    if (k >= gp_cnt)
      return false;
    pmu_advance_pure(cfg, st, ops);
    if (is_write) {
      uint64_t sext = (uint64_t)(int64_t)(int32_t)(uint32_t)val;
      bool ok_hi = (val >> 32) == 0ull || (val & ~gp_mask) == 0ull ||
                   sext == val;
      if (!ok_hi)
        return false;
      st->pmu_pmc[k] = sext & gp_mask;
    }
    else {
      *data = st->pmu_pmc[k] & gp_mask;
    }
    return true;
  }

  if (idx >= 0x4C1u && idx <= 0x4C8u) {
    uint32_t k = idx - 0x4C1u;
    if (k >= gp_cnt || !cfg->intel_pdcm || !(cfg->perf_caps & (1ull << 13)))
      return false;
    pmu_advance_pure(cfg, st, ops);
    if (is_write) {
      if (val & ~gp_mask)
        return false;
      st->pmu_pmc[k] = val;
    }
    else {
      *data = st->pmu_pmc[k] & gp_mask;
    }
    return true;
  }

  if (idx >= 0x186u && idx <= 0x18Du) {
    uint32_t k = idx - 0x186u;
    if (k >= gp_cnt)
      return false;
    pmu_advance_pure(cfg, st, ops);
    if (is_write) {
      uint64_t allowed = cfg->has_rtm ? 0x3FFFFFFFFull : 0xFFFFFFFFull;
      if (val & ~allowed)
        return false;
      st->pmu_evtsel[k] = val;
    }
    else {
      *data = st->pmu_evtsel[k];
    }
    return true;
  }

  if (idx >= 0x309u && idx <= 0x30Cu) {
    uint32_t k = idx - 0x309u;
    if (ver < 2u || k >= fx_cnt)
      return false;
    pmu_advance_pure(cfg, st, ops);
    if (is_write) {
      if (val & ~fx_mask)
        return false;
      st->pmu_fixed[k] = val;
    }
    else {
      *data = st->pmu_fixed[k] & fx_mask;
    }
    return true;
  }

  switch (idx) {
    case 0x38Du: {
      if (ver < 2u)
        return false;
      pmu_advance_pure(cfg, st, ops);
      if (is_write) {
        uint64_t allowed = fx_cnt ? ((1ull << (4u * fx_cnt)) - 1ull) : 0ull;
        if (val & ~allowed)
          return false;
        st->pmu_fixed_ctrl = val;
      }
      else {
        *data = st->pmu_fixed_ctrl;
      }
      return true;
    }
    case 0x38Eu:
      if (ver < 2u || is_write)
        return false;
      pmu_advance_pure(cfg, st, ops);
      *data = st->pmu_global_status;
      return true;
    case 0x38Fu:
      if (ver < 2u)
        return false;
      pmu_advance_pure(cfg, st, ops);
      if (is_write) {
        if (val & ~global_mask)
          return false;
        st->pmu_global_ctrl = val;
      }
      else {
        *data = st->pmu_global_ctrl;
      }
      return true;
    case 0x390u:
      if (ver < 2u)
        return false;
      if (is_write) {
        if (val & ~ovf_mask)
          return false;
        st->pmu_global_status &= ~val;
      }
      else {
        *data = 0;
      }
      return true;
    case 0x391u:
      if (ver < 4u)
        return false;
      if (is_write) {
        if (val & ~ovf_mask)
          return false;
        st->pmu_global_status |= val;
      }
      else {
        *data = 0;
      }
      return true;
    case 0x392u: {
      if (ver < 4u || is_write)
        return false;
      uint64_t inuse = 0;
      for (uint32_t k = 0; k < gp_cnt; k++) {
        if ((st->pmu_evtsel[k] & 0xFFull) != 0ull)
          inuse |= 1ull << k;
      }
      for (uint32_t k = 0; k < fx_cnt; k++) {
        if ((st->pmu_fixed_ctrl >> (4u * k)) & 0x3ull)
          inuse |= 1ull << (32u + k);
      }
      *data = inuse;
      return true;
    }
    default:
      return false;
  }
}

static bool handle_intel_arch_lbr_msr_pure(const MimeMsrVmConfig *cfg,
                                           MimeMsrVcpuState *st,
                                           const MimeMsrSyncOps *ops,
                                           uint32_t idx, bool is_write,
                                           uint64_t *data)
{
  if (cfg->vendor != MIME_CPU_VENDOR_INTEL || !cfg->intel_arch_lbr ||
      !cfg->emulate_intel_arch_lbr)
    return false;

  uint32_t depth_mask = st->arch_lbr_depth_mask
                            ? st->arch_lbr_depth_mask
                            : (cfg->intel_arch_lbr_depth_mask & 0x0Fu);
  uint32_t max_depth = st->arch_lbr_max_depth ? st->arch_lbr_max_depth
                                              : cfg->intel_arch_lbr_max_depth;
  if (max_depth > 32u)
    max_depth = 32u;
  if (!depth_mask || !max_depth)
    return false;

  uint32_t caps_ebx = st->arch_lbr_caps_ebx
                          ? st->arch_lbr_caps_ebx
                          : (cfg->intel_arch_lbr_caps_ebx & 0x07u);
  uint32_t cur_depth =
      (st->arch_lbr_depth >= 8ull && st->arch_lbr_depth <= max_depth)
          ? (uint32_t)st->arch_lbr_depth
          : max_depth;
  uint64_t val = *data;

  if (idx == 0x14CEu) {
    if (is_write) {
      uint64_t allowed = 1ull;
      if (caps_ebx & 1u)
        allowed |= 0x6ull;
      if (caps_ebx & 4u)
        allowed |= 0x8ull;
      if (caps_ebx & 2u)
        allowed |= 0x7F0000ull;
      if (val & ~allowed)
        return false;
      uint64_t prev = st->arch_lbr_ctl;
      if ((prev & 1ull) && !(val & 1ull))
        arch_lbr_record_pure(st, ops, cur_depth);
      st->arch_lbr_ctl = val;
      if ((val & 1ull) && !(prev & 1ull)) {
        st->lbr_last_rip =
            (ops && ops->read_rip) ? ops->read_rip(ops->ctx) : 0ull;
      }
      else if (!(val & 1ull)) {
        st->lbr_last_rip = 0;
      }
    }
    else {
      *data = st->arch_lbr_ctl;
    }
    return true;
  }

  if (idx == 0x14CFu) {
    if (is_write) {
      if (val < 8ull || val > 32ull || (val & 7ull) != 0ull)
        return false;
      uint32_t bit = (uint32_t)((val >> 3) - 1ull);
      if (!(depth_mask & (1u << bit)))
        return false;
      st->arch_lbr_depth = val;
      memset(st->lbr_from, 0, sizeof(st->lbr_from));
      memset(st->lbr_to, 0, sizeof(st->lbr_to));
      memset(st->lbr_info, 0, sizeof(st->lbr_info));
    }
    else {
      *data = cur_depth;
    }
    return true;
  }

  int kind = -1;
  uint32_t slot = 0;
  if (idx >= 0x1500u && idx <= 0x153Fu) {
    kind = 0;
    slot = idx - 0x1500u;
  }
  else if (idx >= 0x1600u && idx <= 0x163Fu) {
    kind = 1;
    slot = idx - 0x1600u;
  }
  else if (idx >= 0x1200u && idx <= 0x123Fu) {
    kind = 2;
    slot = idx - 0x1200u;
  }
  if (kind < 0 || slot >= max_depth)
    return false;

  if (is_write) {
    if (kind == 2) {
      if (val & 0x00FFFFFFFFFF0000ull)
        return false;
    }
    else if (val != 0ull) {
      uint8_t vbits = (ops && ops->active_virt_bits)
                          ? ops->active_virt_bits(ops->ctx)
                          : cfg->max_virt_bits;
      if (!mime_msr_is_canonical(val, vbits))
        return false;
    }
    if (slot >= cur_depth)
      return true;
    if (kind == 0)
      st->lbr_from[slot] = val;
    else if (kind == 1)
      st->lbr_to[slot] = val;
    else
      st->lbr_info[slot] = val;
  }
  else {
    if (slot >= cur_depth) {
      *data = 0;
      return true;
    }
    if (kind == 0 && slot == 0u && (st->arch_lbr_ctl & 1ull))
      arch_lbr_record_pure(st, ops, cur_depth);
    if (kind == 0)
      *data = st->lbr_from[slot];
    else if (kind == 1)
      *data = st->lbr_to[slot];
    else
      *data = st->lbr_info[slot];
  }
  return true;
}

static bool read_host_rapl_uj(const char *path, uint64_t *uj_out)
{
  uint64_t val = 0;
  if (!read_sysfs_u64_fast(path, &val))
    return false;
  *uj_out = val;
  return true;
}

static uint64_t amd_rapl_energy_ticks(bool is_core)
{
  uint64_t uj = 0;
  if (is_core &&
      read_host_rapl_uj("/sys/class/powercap/intel-rapl:0:0/energy_uj", &uj)) {
    return (uint64_t)((((__uint128_t)uj << 16) / 1000000ull) & 0xFFFFFFFFull);
  }
  if (read_host_rapl_uj("/sys/class/powercap/intel-rapl:0/energy_uj", &uj) ||
      read_host_rapl_uj(
        "/sys/class/powercap/intel-rapl-mmio:0/energy_uj", &uj)) {
    if (is_core)
      uj /= 4ull;
    return (uint64_t)((((__uint128_t)uj << 16) / 1000000ull) & 0xFFFFFFFFull);
  }
  uint64_t ns = monotonic_ns(CLOCK_MONOTONIC);
  uint64_t mw = is_core ? 5000ull : 25000ull;
  return (uint64_t)(
    (((__uint128_t)ns * mw * 65536ull) / 1000000000000ull) & 0xFFFFFFFFull);
}

static uint64_t intel_rapl_uj_to_ticks(uint64_t uj)
{
  return (uint64_t)((((__uint128_t)uj << 14) / 1000000ull) & 0xFFFFFFFFull);
}

static uint64_t intel_rapl_energy_ticks(uint32_t idx)
{
  uint64_t uj = 0;
  const char *sub = nullptr;
  if (idx == 0x639u && g_rapl.pp0_energy_path[0])
    sub = g_rapl.pp0_energy_path;
  else if (idx == 0x641u && g_rapl.pp1_energy_path[0])
    sub = g_rapl.pp1_energy_path;
  else if (idx == 0x619u && g_rapl.dram_energy_path[0])
    sub = g_rapl.dram_energy_path;
  if (sub && read_host_rapl_uj(sub, &uj))
    return intel_rapl_uj_to_ticks(uj);

  bool have_pkg = false;
  if (g_rapl.pkg_energy_path[0])
    have_pkg = read_host_rapl_uj(g_rapl.pkg_energy_path, &uj);
  if (!have_pkg) {
    have_pkg =
      read_host_rapl_uj("/sys/class/powercap/intel-rapl:0/energy_uj", &uj) ||
      read_host_rapl_uj("/sys/class/powercap/intel-rapl-mmio:0/energy_uj", &uj);
  }
  if (have_pkg) {
    if (idx == 0x639u)
      uj = (uj * 65ull) / 100ull;
    else if (idx == 0x641u)
      uj = (uj * 15ull) / 100ull;
    else if (idx == 0x619u)
      uj = (uj * 12ull) / 100ull;
    return intel_rapl_uj_to_ticks(uj);
  }

  uint64_t tdp_mw = g_rapl.tdp_mw ? g_rapl.tdp_mw : 65000ull;
  uint64_t pkg_mw = (tdp_mw * 35ull) / 100ull;
  if (pkg_mw < 8000ull) {
    pkg_mw = 8000ull;
  }
  else if (pkg_mw > 65000ull) {
    pkg_mw = 65000ull;
  }
  uint64_t mw = idx == 0x611u ? pkg_mw
              : idx == 0x639u ? (pkg_mw * 65ull) / 100ull
              : idx == 0x641u ? (pkg_mw * 15ull) / 100ull
                              : (pkg_mw * 12ull) / 100ull;
  uint64_t ns = monotonic_ns(CLOCK_MONOTONIC);
  return (uint64_t)((((__uint128_t)ns * mw) / 61035156ull) & 0xFFFFFFFFull);
}

/* only P0 is defined in the P-state registers from 0xC0010064 on. */
#define AMD_PSTATE_MAX 0ull

static bool handle_amd_msr_pure(const MimeMsrVmConfig *cfg,
                                MimeMsrVcpuState *st,
                                const MimeMsrSyncOps *ops, uint32_t idx,
                                bool is_write, uint64_t *data)
{
  if (!mime_cpu_vendor_is_amd_like(cfg->vendor))
    return false;

  if ((idx >= 0xC0010000u && idx <= 0xC0010007u) ||
      (idx >= 0xC0010200u && idx <= 0xC001020Bu))
    return handle_amd_pmu_msr_pure(cfg, st, ops, idx, is_write, data);

  uint64_t val = *data;
  uint64_t phy_mask = phy_addr_mask(cfg);

  switch (idx) {
    case 0xC0010010u:
      if (is_write) {
        if (val & ~0x7FFFFFull)
          return false;
        st->syscfg = val;
      }
      else {
        *data = st->syscfg;
      }
      return true;
    case 0xC001001Au:
    case 0xC001001Du: {
      uint64_t *slot = idx == 0xC001001Au ? &st->top_mem : &st->top_mem2;
      if (is_write) {
        if ((val & 0x7FFFFFull) || (val & ~phy_mask))
          return false;
        *slot = val;
      }
      else {
        *data = *slot;
      }
      return true;
    }
    case 0xC0010058u:
      if (is_write) {
        if ((val & 0xFFFC2ull) || (val & ~phy_mask))
          return false;
        st->mmio_conf_base = val;
      }
      else {
        *data = st->mmio_conf_base;
      }
      return true;
    case 0xC0010061u:
      if (!cfg->has_hw_pstate || is_write)
        return false;
      *data = AMD_PSTATE_MAX << 4;
      return true;
    case 0xC0010062u:
      if (!cfg->has_hw_pstate)
        return false;
      if (is_write) {
        if (val & ~7ull)
          return false;
        st->pstate_ctl = val > AMD_PSTATE_MAX ? AMD_PSTATE_MAX : val;
      }
      else {
        *data = st->pstate_ctl;
      }
      return true;
    case 0xC0010063u:
      if (!cfg->has_hw_pstate || is_write)
        return false;
      *data = st->pstate_ctl;
      return true;
    case 0xC0010114u:
      if (is_write) {
        if (val & ~0x1Full)
          return false;
        if ((st->vm_cr & 0x8ull) && ((val ^ st->vm_cr) & 0x18ull))
          return false;
        st->vm_cr = val;
        if (cfg->host_svm_enabled && ops && ops->set_msr)
          (void)ops->set_msr(ops->ctx, MSR_AMD_VM_CR, val);
      }
      else {
        *data = st->vm_cr;
      }
      return true;
    case 0xC0010115u:
      if (is_write) {
        if (val & ~1ull)
          return false;
      }
      else {
        *data = 0;
      }
      return true;
    case 0xC0010117u:
      if (!cfg->host_svm_enabled)
        return false;
      if (is_write) {
        if ((val & 0xFFFull) || (val & ~phy_mask))
          return false;
        st->hsave_pa = val;
        if (ops && ops->set_msr)
          (void)ops->set_msr(ops->ctx, MSR_AMD_VM_HSAVE_PA, val);
      }
      else {
        *data = st->hsave_pa;
      }
      return true;
    default:
      break;
  }

  if (idx >= 0xC0010064u && idx <= 0xC001006Bu) {
    if (!cfg->has_hw_pstate || is_write)
      return false;
    if (idx == 0xC0010064u) {
      uint64_t mhz = cfg->scaled_mhz ? cfg->scaled_mhz
                   : cfg->nominal_mhz ? cfg->nominal_mhz
                   : 2500ull;
      if (cfg->family >= 0x1Au) {
        uint64_t fid = (mhz + 2ull) / 5ull;
        if (fid < 1ull)
          fid = 1ull;
        if (fid > 0xFFFull)
          fid = 0xFFFull;
        *data = (1ull << 63) | fid;
      }
      else if (cfg->family >= 0x17u) {
        uint64_t best_fid = 16ull;
        uint64_t best_did = 8ull;
        uint64_t best_err = ~0ull;
        for (uint64_t did = 8ull; did <= 16ull; did++) {
          uint64_t fid = (mhz * did + 100ull) / 200ull;
          if (fid < 16ull)
            fid = 16ull;
          if (fid > 255ull)
            fid = 255ull;
          uint64_t actual = (200ull * fid) / did;
          uint64_t err = actual >= mhz ? actual - mhz : mhz - actual;
          if (err < best_err) {
            best_err = err;
            best_fid = fid;
            best_did = did;
            if (!err)
              break;
          }
        }
        *data = (1ull << 63) | ((best_did & 0x3Full) << 8) |
                (best_fid & 0xFFull);
      }
      else {
        uint64_t fid = mhz >= 1600ull ? (mhz / 100ull) - 16ull : 0ull;
        if (fid > 0x3Full)
          fid = 0x3Full;
        *data = (1ull << 63) | fid;
      }
    }
    else {
      *data = 0;
    }
    return true;
  }

  if (idx >= 0xC0010299u && idx <= 0xC001029Bu) {
    if (cfg->family < 0x17u || is_write)
      return false;
    if (idx == 0xC0010299u) {
      *data = 0x000A1003ull;
    }
    else {
      *data = amd_rapl_energy_ticks(idx == 0xC001029Au);
    }
    return true;
  }

  if (idx >= 0xC00102B0u && idx <= 0xC00102B4u) {
    if (!cfg->has_cppc)
      return false;
    switch (idx) {
      case 0xC00102B0u: {
        if (is_write)
          return false;
        uint8_t cmin = cfg->cppc_min_perf ? cfg->cppc_min_perf : 16u;
        uint8_t cnom = cfg->cppc_nom_perf ? cfg->cppc_nom_perf : 100u;
        if (cnom < cmin)
          cnom = cmin;
        uint8_t cmax = cfg->cppc_max_perf ? cfg->cppc_max_perf : 166u;
        if (cmax < cnom)
          cmax = cnom;
        uint8_t clow = cfg->cppc_low_nonlin_perf
                           ? cfg->cppc_low_nonlin_perf
                           : (uint8_t)(cmin + (cnom - cmin) / 3u);
        *data = (uint64_t)cmin | ((uint64_t)clow << 8) |
                ((uint64_t)cnom << 16) | ((uint64_t)cmax << 24);
        return true;
      }
      case 0xC00102B1u:
        if (is_write) {
          if (val & ~1ull)
            return false;
          if (val & 1ull)
            st->cppc_enable = 1ull;
        }
        else {
          *data = st->cppc_enable;
        }
        return true;
      case 0xC00102B2u:
        if (is_write)
          return false;
        *data = 0ull;
        return true;
      case 0xC00102B3u:
        if (is_write) {
          if (val & ~0xFFFFFFFFull)
            return false;
          st->cppc_req = val;
        }
        else {
          *data = st->cppc_req;
        }
        return true;
      case 0xC00102B4u:
        if (is_write) {
          if (val & ~3ull)
            return false;
          st->cppc_status &= val;
        }
        else {
          *data = st->cppc_status;
        }
        return true;
      default:
        return false;
    }
  }

  if (idx >= 0xC0011020u && idx <= 0xC001102Cu) {
    if (!amd_cfg_msr_valid(cfg, idx))
      return false;
    uint32_t off = idx - 0xC0011020u;
    if (is_write) {
      if (idx == 0xC0011027u && (val >> 32))
        return false;
      st->amd_cfg[off] = val;
    }
    else {
      *data = st->amd_cfg[off];
    }
    return true;
  }

  return false;
}

bool mime_msr_access_pure(const MimeMsrVmConfig *cfg, bool hv_vbs_active,
                          MimeMsrVcpuState *st, const MimeMsrSyncOps *ops,
                          uint32_t idx, bool is_write, uint64_t *data)
{
  if (!cfg || !st || !data)
    return false;

  uint64_t val = *data;

  if (idx == 0xC0000082u || idx == 0xC0000083u) {
    bool is_lstar = idx == 0xC0000082u;
    uint64_t *cached = is_lstar ? &st->lstar : &st->cstar;
    bool *valid = is_lstar ? &st->lstar_valid : &st->cstar_valid;
    if (is_write) {
      uint8_t vbits = (ops && ops->active_virt_bits)
                          ? ops->active_virt_bits(ops->ctx)
                          : cfg->max_virt_bits;
      if (!mime_msr_is_canonical(val, vbits))
        return false;
      uint64_t hw = val;
      if (ops && ops->exec_trap_redirect) {
        uint64_t redir = hw;
        if (ops->exec_trap_redirect(ops->ctx, is_lstar, val, &redir))
          hw = redir;
      }
      if (ops && ops->set_msr && !ops->set_msr(ops->ctx, idx, hw))
        return false;
      *cached = val;
      *valid = true;
    }
    else {
      if (!*valid) {
        uint64_t hw = 0;
        if (ops && ops->get_msr) {
          if (!ops->get_msr(ops->ctx, idx, &hw))
            return false;
        }
        *cached = hw;
        *valid = true;
      }
      *data = *cached;
    }
    return true;
  }

  if (idx >= 0x40000000u && idx <= 0x400001FFu) {
    if (!hv_vbs_active)
      return false;
    if (is_write)
      return ops && ops->hv_write && ops->hv_write(ops->ctx, idx, val);
    return ops && ops->hv_read && ops->hv_read(ops->ctx, idx, data);
  }

  if (idx >= 0xC0010000u && idx <= 0xC0011FFFu)
    return handle_amd_msr_pure(cfg, st, ops, idx, is_write, data);

  bool is_intel = cfg->vendor == MIME_CPU_VENDOR_INTEL;
  bool is_intel_like = mime_cpu_vendor_is_intel_like(cfg->vendor);
  bool is_amd_like = mime_cpu_vendor_is_amd_like(cfg->vendor);

  switch (idx) {
    case 0x17u:
      if (!is_intel || is_write)
        return false;
      *data = (cfg->platform_id & 7ull) << 50;
      return true;
    case 0x34u:
      if (!is_intel || is_write)
        return false;
      *data = 0;
      return true;
    case 0x3Au:
      if (!is_intel_like || cfg->intel_vmx || is_write)
        return false;
      *data = 1ull;
      return true;
    case 0xCEu:
      if (!is_intel || is_write)
        return false;
      *data = cfg->platform_info;
      return true;
    case 0xE1u:
      if (!cfg->intel_waitpkg)
        return false;
      if (is_write) {
        if (val & 0xFFFFFFFF00000002ull)
          return false;
        st->umwait_ctl = val;
        if (ops && ops->set_msr)
          (void)ops->set_msr(ops->ctx, MSR_IA32_UMWAIT_CONTROL, val);
      }
      else {
        *data = st->umwait_ctl;
      }
      return true;
    case 0xE7u:
    case 0xE8u: {
      if (!cfg->has_aperf_mperf)
        return false;
      uint64_t tsc = (ops && ops->read_tsc) ? ops->read_tsc(ops->ctx) : 0ull;
      uint64_t raw = tsc;
      if (idx == 0xE8u && ops && ops->read_aperf)
        raw = ops->read_aperf(ops->ctx, tsc);
      uint64_t *delta = idx == 0xE7u ? &st->mperf_delta : &st->aperf_delta;
      if (is_write)
        *delta = val - raw;
      else
        *data = raw + *delta;
      return true;
    }
    case 0xFEu:
      if (is_write)
        return false;
      *data = cfg->mtrr_cap ? cfg->mtrr_cap : 0x0508ull;
      return true;
    case 0x10Au:
      if (!cfg->has_arch_caps || is_write)
        return false;
      *data = cfg->arch_caps;
      return true;
    case 0x122u:
      if (!is_intel || !cfg->has_arch_caps ||
          !(cfg->arch_caps & (1ull << 7)))
        return false;
      if (is_write) {
        if (val & ~3ull)
          return false;
        st->tsx_ctrl = val;
        if (ops && ops->set_msr)
          (void)ops->set_msr(ops->ctx, MSR_IA32_TSX_CTRL, val);
      }
      else {
        *data = st->tsx_ctrl;
      }
      return true;
    case 0x198u:
      if (!is_intel || !cfg->has_eist || is_write)
        return false;
      *data = st->perf_ctl & 0xFFFFull;
      return true;
    case 0x199u:
      if (!is_intel || !cfg->has_eist)
        return false;
      if (is_write) {
        uint64_t allowed = 0xFFFFull | (cfg->has_turbo ? (1ull << 32) : 0ull);
        if (val & ~allowed)
          return false;
        st->perf_ctl = val;
      }
      else {
        *data = st->perf_ctl;
      }
      return true;
    case 0x19Au:
      if (!is_intel || !cfg->has_acpi)
        return false;
      if (is_write) {
        if (val & ~0x1Full)
          return false;
        st->clock_mod = val;
      }
      else {
        *data = st->clock_mod;
      }
      return true;
    case 0x19Bu:
      if (!is_intel || !(cfg->has_tm1 || cfg->has_dts))
        return false;
      if (is_write) {
        uint64_t allowed = 0x17ull;
        if (cfg->therm_thresholds >= 1u)
          allowed |= 0x0000FF00ull;
        if (cfg->therm_thresholds >= 2u)
          allowed |= 0x00FF0000ull;
        if (cfg->has_dts)
          allowed |= 0x01800000ull;
        if (val & ~allowed)
          return false;
        st->therm_intr = val;
      }
      else {
        *data = st->therm_intr;
      }
      return true;
    case 0x19Cu:
      if (!is_intel || !(cfg->has_dts || cfg->has_tm1))
        return false;
      if (is_write) {
        if (val & 0xFFFFFFFF00000000ull)
          return false;
        st->therm_status &= ~(0x00000AA2ull & ~val);
      }
      else {
        *data = st->therm_status;
      }
      return true;
    case 0x1A0u: {
      if (!is_intel)
        return false;
      if (is_write) {
        uint64_t ro_mask = (1ull << 7) | (1ull << 11) | (1ull << 12);
        uint64_t writable = (1ull << 0) | (1ull << 10) | (1ull << 22);
        if (cfg->has_tm1)
          writable |= 1ull << 3;
        if (cfg->has_eist)
          writable |= (1ull << 16) | (1ull << 20);
        if (cfg->mwait_enabled)
          writable |= 1ull << 18;
        if (cfg->has_xtpr)
          writable |= 1ull << 23;
        if (cfg->has_nx)
          writable |= 1ull << 34;
        if (cfg->has_turbo)
          writable |= 1ull << 38;
        if (val & ~(writable | ro_mask))
          return false;
        uint64_t next = (val & writable) | (st->misc_enable & ro_mask) |
                        (st->misc_enable & (1ull << 20));
        st->misc_enable = next;
        if (ops && ops->set_msr)
          (void)ops->set_msr(ops->ctx, MSR_IA32_MISC_ENABLE, next);
      }
      else {
        *data = st->misc_enable;
      }
      return true;
    }
    case 0x1A2u:
      if (!is_intel || is_write)
        return false;
      *data = 100ull << 16;
      return true;
    case 0x1B0u:
      if (!is_intel || !cfg->has_epb)
        return false;
      if (is_write) {
        if (val & ~0xFull)
          return false;
        st->epb = val;
      }
      else {
        *data = st->epb;
      }
      return true;
    case 0x1B1u:
      if (!is_intel || !cfg->has_ptm)
        return false;
      if (is_write) {
        if (val & 0xFFFFFFFF00000000ull)
          return false;
        st->pkg_therm_status &= ~(0x00000AA2ull & ~val);
      }
      else {
        *data = st->pkg_therm_status;
      }
      return true;
    case 0x1B2u:
      if (!is_intel || !cfg->has_ptm)
        return false;
      if (is_write) {
        if (val & ~0x01FFFF17ull)
          return false;
        st->pkg_therm_intr = val;
      }
      else {
        *data = st->pkg_therm_intr;
      }
      return true;
    case 0x1FCu:
      if (!is_intel)
        return false;
      if (is_write) {
        if (val & 0xFFFFFFFF00000000ull)
          return false;
        st->power_ctl = val;
      }
      else {
        *data = st->power_ctl;
      }
      return true;
    case 0x2FFu:
      if (is_write) {
        if (val & ~0xCFFull)
          return false;
        if (!mime_msr_is_valid_mem_type((uint8_t)(val & 0xFFu)))
          return false;
        st->mtrr_def_type = val;
        if (ops && ops->set_msr)
          (void)ops->set_msr(ops->ctx, MSR_IA32_MTRR_DEF_TYPE, val);
      }
      else {
        *data = st->mtrr_def_type;
      }
      return true;
    case 0x345u:
      if (!is_intel || !cfg->intel_pdcm || is_write)
        return false;
      *data = cfg->perf_caps;
      return true;
    case 0x1D9u: {
      bool no_legacy_lbr = is_intel && cfg->intel_arch_lbr;
      uint64_t allowed = no_legacy_lbr ? 0x2ull : 0x3ull;
      if (is_intel) {
        if (cfg->intel_bus_lock_detect)
          allowed |= 0x4ull;
        if (cfg->has_ds)
          allowed |= 0x7C0ull;
        if (cfg->intel_pmu_ver >= 2u)
          allowed |= 0x1800ull;
        if (cfg->intel_pdcm && (cfg->perf_caps & (1ull << 12)))
          allowed |= 0x4000ull;
        if (cfg->has_rtm)
          allowed |= 0x8000ull;
      }
      uint64_t hw_mask = 0x2ull;
      if (cfg->hw_lbr && !no_legacy_lbr)
        hw_mask |= 0x1ull;
      if (is_intel && cfg->intel_bus_lock_detect)
        hw_mask |= 0x4ull;
      if (is_intel && cfg->enable_pmu && cfg->kvm_has_pmu)
        hw_mask |= allowed & ~1ull;
      if (is_write) {
        if (val & ~allowed)
          return false;
        uint64_t hw = val & hw_mask;
        uint64_t hw_min = (cfg->hw_lbr && !no_legacy_lbr) ? (val & 1ull) : 0ull;
        uint64_t hw_btf = (val & 0x2ull) | hw_min;
        if (ops && ops->set_msr) {
          bool ok = ops->set_msr(ops->ctx, MSR_IA32_DEBUGCTL, hw);
          if (!ok && hw != hw_btf) {
            ok = ops->set_msr(ops->ctx, MSR_IA32_DEBUGCTL, hw_btf);
            hw = hw_btf;
          }
          if (!ok && hw != hw_min) {
            ok = ops->set_msr(ops->ctx, MSR_IA32_DEBUGCTL, hw_min);
            hw = hw_min;
          }
          uint64_t rb = 0;
          st->debugctl_hw_synced = ok && hw != 0 && ops->get_msr &&
                                   ops->get_msr(ops->ctx, MSR_IA32_DEBUGCTL,
                                                &rb) &&
                                   (rb & hw_mask) == (val & hw_mask);
        }
        else {
          st->debugctl_hw_synced = false;
        }
        uint64_t prev = st->debugctl;
        if (!cfg->hw_lbr && !cfg->intel_arch_lbr && (prev & 1ull) &&
            !(val & 1ull))
          lbr_record_pure(cfg, st, ops);
        st->debugctl = val;
        if (!cfg->hw_lbr && !cfg->intel_arch_lbr) {
          if ((val & 1ull) && !(prev & 1ull)) {
            st->lbr_last_rip =
                (ops && ops->read_rip) ? ops->read_rip(ops->ctx) : 0ull;
          }
          else if (!(val & 1ull)) {
            st->lbr_last_rip = 0;
          }
        }
      }
      else {
        if (st->debugctl_hw_synced && ops && ops->get_msr) {
          uint64_t hw = 0;
          if (ops->get_msr(ops->ctx, MSR_IA32_DEBUGCTL, &hw)) {
            st->debugctl = (st->debugctl & ~hw_mask) | (hw & hw_mask);
            if ((hw & hw_mask) == 0)
              st->debugctl_hw_synced = false;
          }
        }
        *data = st->debugctl;
      }
      return true;
    }
    case 0x1C9u: {
      if (cfg->hw_lbr || !is_intel || cfg->intel_arch_lbr)
        return false;
      uint32_t depth = effective_lbr_depth(cfg);
      if (is_write) {
        if ((val & ~((uint64_t)(depth - 1u))) || val >= depth)
          return false;
        st->lbr_tos = val;
      }
      else {
        if (st->debugctl & 1ull)
          lbr_record_pure(cfg, st, ops);
        *data = st->lbr_tos & ((uint64_t)(depth - 1u));
      }
      return true;
    }
    case 0x1DBu:
    case 0x1DCu: {
      if (cfg->hw_lbr)
        return false;
      if (!is_amd_like &&
          !(is_intel && !cfg->intel_arch_lbr &&
            !(cfg->family == 6u && cfg->model >= 0x1Au)))
        return false;
      if (is_write && is_amd_like)
        return false;
      if ((st->debugctl & 1ull) && !is_write)
        lbr_record_pure(cfg, st, ops);
      uint32_t tos = (uint32_t)(st->lbr_tos & 31u);
      if (is_write) {
        if (idx == 0x1DBu)
          st->lbr_from[tos] = val;
        else
          st->lbr_to[tos] = val;
      }
      else {
        *data = idx == 0x1DBu ? st->lbr_from[tos] : st->lbr_to[tos];
      }
      return true;
    }
    case 0x1DDu:
    case 0x1DEu: {
      if (cfg->hw_lbr || is_write)
        return false;
      if (!is_amd_like && !(is_intel && !cfg->intel_arch_lbr))
        return false;
      uint32_t tos = (uint32_t)(st->lbr_tos & 31u);
      *data = idx == 0x1DDu ? st->lbr_from[tos] : st->lbr_to[tos];
      return true;
    }
    default:
      break;
  }

  if (idx >= 0x200u && idx <= 0x20Fu) {
    uint64_t cap = cfg->mtrr_cap ? cfg->mtrr_cap : 0x0508ull;
    uint32_t vcnt = (uint32_t)(cap & 0xFFu);
    if (vcnt > 8u)
      vcnt = 8u;
    uint32_t k = idx - 0x200u;
    if (k >= vcnt * 2u)
      return false;
    if (is_write) {
      uint64_t phy_mask = phy_addr_mask(cfg);
      if ((k & 1u) == 0u) {
        if (!mime_msr_is_valid_mem_type((uint8_t)(val & 0xFFu)))
          return false;
        if ((val & 0xF00ull) || (val & ~phy_mask))
          return false;
      }
      else {
        if ((val & 0x7FFull) || (val & ~phy_mask))
          return false;
      }
      st->mtrr_var[k] = val;
      if (ops && ops->set_msr)
        (void)ops->set_msr(ops->ctx, idx, val);
    }
    else {
      *data = st->mtrr_var[k];
    }
    return true;
  }

  if (is_intel_rapl_msr(idx)) {
    if (!intel_rapl_msr_supported(cfg, idx) || is_write)
      return false;
    if (idx == 0x606u) {
      *data = 0x000A0E03ull;
    }
    else if (idx == 0x614u) {
      *data = g_rapl.pkg_power_info ? g_rapl.pkg_power_info : 0x208ull;
    }
    else if (idx == 0x610u) {
      *data = g_rapl.pkg_power_limit ? g_rapl.pkg_power_limit
                                     : (0x208ull | (1ull << 15));
    }
    else if (idx == 0x613u) {
      *data = 0;
    }
    else {
      *data = intel_rapl_energy_ticks(idx);
    }
    return true;
  }

  if (idx >= 0x770u && idx <= 0x777u) {
    if (!is_intel || !cfg->has_hwp)
      return false;
    switch (idx) {
      case 0x770u:
        if (is_write) {
          if (val & ~1ull)
            return false;
          if (val & 1ull)
            st->hwp_pm_enable = 1ull;
        }
        else {
          *data = st->hwp_pm_enable;
        }
        return true;
      case 0x771u: {
        if (is_write)
          return false;
        uint64_t eff_mhz = cfg->scaled_mhz ? cfg->scaled_mhz : cfg->nominal_mhz;
        uint64_t nom_r = eff_mhz ? (eff_mhz + 50u) / 100u : 24u;
        if (!cfg->scaled_mhz && nom_r < 8ull)
          nom_r = 8ull;
        else if (nom_r < 1ull)
          nom_r = 1ull;
        if (nom_r > 255ull)
          nom_r = 255ull;
        uint8_t hmin = cfg->hwp_min_perf ? cfg->hwp_min_perf : 8u;
        uint8_t hnom = cfg->hwp_nom_perf ? cfg->hwp_nom_perf : (uint8_t)nom_r;
        if (hnom < hmin)
          hnom = hmin;
        uint8_t hmax = cfg->hwp_max_perf ? cfg->hwp_max_perf : hnom;
        if (hmax < hnom)
          hmax = hnom;
        uint8_t heff = cfg->hwp_eff_perf
                           ? cfg->hwp_eff_perf
                           : (uint8_t)(hmin + (hnom - hmin) / 2u);
        *data = (uint64_t)hmax | ((uint64_t)hnom << 8) |
                ((uint64_t)heff << 16) | ((uint64_t)hmin << 24);
        return true;
      }
      case 0x772u:
        if (!cfg->has_hwp_pkg_req)
          return false;
        if (is_write) {
          uint64_t allowed = 0x00FFFFFFull;
          if (cfg->has_hwp_epp)
            allowed |= 0xFF000000ull;
          if (cfg->has_hwp_activity_window)
            allowed |= 0x3FF00000000ull;
          if (val & ~allowed)
            return false;
          st->hwp_request_pkg = val;
        }
        else {
          *data = st->hwp_request_pkg;
        }
        return true;
      case 0x773u:
        if (!cfg->has_hwp_notify)
          return false;
        if (is_write) {
          if (val & ~3ull)
            return false;
          st->hwp_interrupt = val;
        }
        else {
          *data = st->hwp_interrupt;
        }
        return true;
      case 0x774u:
        if (is_write) {
          uint64_t allowed = 0x00FFFFFFull;
          if (cfg->has_hwp_epp)
            allowed |= 0xFF000000ull;
          if (cfg->has_hwp_activity_window)
            allowed |= 0x3FF00000000ull;
          if (cfg->has_hwp_pkg_req) {
            allowed |= (1ull << 42) | (7ull << 61);
            if (cfg->has_hwp_epp)
              allowed |= 1ull << 60;
            if (cfg->has_hwp_activity_window)
              allowed |= 1ull << 59;
          }
          if (val & ~allowed)
            return false;
          st->hwp_request = val;
        }
        else {
          *data = st->hwp_request;
        }
        return true;
      case 0x775u:
        if (is_write)
          return false;
        *data = 0ull;
        return true;
      case 0x776u:
        if (is_write) {
          if (val & ~3ull)
            return false;
          st->hwp_ctl = val;
        }
        else {
          *data = st->hwp_ctl;
        }
        return true;
      case 0x777u:
        if (is_write) {
          if (val & ~5ull)
            return false;
          st->hwp_status &= val;
        }
        else {
          *data = st->hwp_status;
        }
        return true;
      default:
        return false;
    }
  }

  if ((idx >= 0x680u && idx <= 0x69Fu) || (idx >= 0x6C0u && idx <= 0x6DFu)) {
    if (cfg->hw_lbr || !is_intel || cfg->intel_arch_lbr)
      return false;
    bool is_from = idx <= 0x69Fu;
    uint32_t slot = is_from ? (idx - 0x680u) : (idx - 0x6C0u);
    if (slot >= effective_lbr_depth(cfg))
      return false;
    if (is_write) {
      if (is_from)
        st->lbr_from[slot] = val;
      else
        st->lbr_to[slot] = val;
    }
    else {
      uint32_t depth = effective_lbr_depth(cfg);
      if ((st->debugctl & 1ull) && slot == (uint32_t)(st->lbr_tos % depth) &&
          st->lbr_from[slot] == 0ull)
        lbr_record_pure(cfg, st, ops);
      *data = is_from ? st->lbr_from[slot] : st->lbr_to[slot];
    }
    return true;
  }

  if (idx >= 0xDC0u && idx <= 0xDDFu) {
    if (cfg->hw_lbr || !is_intel || cfg->intel_arch_lbr)
      return false;
    if (!intel_has_legacy_lbr_fmt(cfg->perf_caps) ||
        (cfg->perf_caps & 0x3Fu) < 5u)
      return false;
    uint32_t slot = idx - 0xDC0u;
    if (slot >= effective_lbr_depth(cfg))
      return false;
    if (is_write) {
      st->lbr_info[slot] = val;
    }
    else {
      *data = st->lbr_info[slot];
    }
    return true;
  }

  if (is_intel_pmu_msr(idx))
    return handle_intel_pmu_msr_pure(cfg, st, ops, idx, is_write, data);

  if (is_intel_arch_lbr_msr(idx))
    return handle_intel_arch_lbr_msr_pure(cfg, st, ops, idx, is_write, data);

  return false;
}

static const struct kvm_cpuid_entry2 *cpuid_find(
    const struct kvm_cpuid2 *cpuid, uint32_t fn, uint32_t idx)
{
  for (uint32_t i = 0; i < cpuid->nent; i++) {
    const struct kvm_cpuid_entry2 *e = &cpuid->entries[i];
    if (e->function == fn && e->index == idx)
      return e;
  }
  return nullptr;
}

static uint32_t cpuid_reg(const struct kvm_cpuid2 *cpuid, uint32_t fn,
                          uint32_t idx, int reg)
{
  const struct kvm_cpuid_entry2 *e = cpuid_find(cpuid, fn, idx);
  if (!e)
    return 0u;
  if (reg == 0)
    return e->eax;
  if (reg == 1)
    return e->ebx;
  if (reg == 2)
    return e->ecx;
  return e->edx;
}

static bool cpuid_bit(const struct kvm_cpuid2 *cpuid, uint32_t fn,
                      uint32_t idx, int reg, int bit)
{
  return (cpuid_reg(cpuid, fn, idx, reg) & (1u << bit)) != 0u;
}

static bool kvm_fd_get_msr(int fd, uint32_t idx, uint64_t *out)
{
  _Alignas(struct kvm_msrs) uint8_t buf[sizeof(struct kvm_msrs) +
                                        sizeof(struct kvm_msr_entry)] = {};
  struct kvm_msrs *m = (struct kvm_msrs *)buf;
  m->nmsrs = 1;
  m->entries[0].index = idx;
  if (ioctl(fd, KVM_GET_MSRS, m) != 1)
    return false;
  *out = m->entries[0].data;
  return true;
}

static bool kvm_fd_set_msr(int fd, uint32_t idx, uint64_t val)
{
  _Alignas(struct kvm_msrs) uint8_t buf[sizeof(struct kvm_msrs) +
                                        sizeof(struct kvm_msr_entry)] = {};
  struct kvm_msrs *m = (struct kvm_msrs *)buf;
  m->nmsrs = 1;
  m->entries[0].index = idx;
  m->entries[0].data = val;
  return ioctl(fd, KVM_SET_MSRS, m) == 1;
}

static bool probe_kvm_hw_lbr(int kvm_fd, const MimeMsrVmConfig *cfg,
                             const struct kvm_cpuid2 *cpuid)
{
  if (kvm_fd < 0 || !cfg)
    return false;
  int probe_vm = ioctl(kvm_fd, KVM_CREATE_VM, 0);
  if (probe_vm < 0)
    return false;
  int probe_vcpu = ioctl(probe_vm, KVM_CREATE_VCPU, 0);
  if (probe_vcpu < 0) {
    close(probe_vm);
    return false;
  }
  bool ok = false;
  if (!cpuid || ioctl(probe_vcpu, KVM_SET_CPUID2, cpuid) == 0) {
    uint64_t rb = 0;
    uint64_t dummy = 0;
    if (mime_cpu_vendor_is_amd_like(cfg->vendor)) {
      ok = kvm_fd_set_msr(probe_vcpu, MSR_IA32_DEBUGCTL, 1ull) &&
           kvm_fd_get_msr(probe_vcpu, MSR_IA32_DEBUGCTL, &rb) &&
           (rb & 1ull) == 1ull &&
           kvm_fd_get_msr(probe_vcpu, 0x1DBu, &dummy);
    }
    else if (cfg->vendor == MIME_CPU_VENDOR_INTEL && cfg->enable_pmu &&
             cfg->kvm_has_pmu && cfg->intel_arch_lbr &&
             !cfg->emulate_intel_arch_lbr &&
             cfg->intel_arch_lbr_max_depth > 0u) {
      ok = kvm_fd_get_msr(probe_vcpu, 0x14CEu, &dummy) &&
           kvm_fd_get_msr(probe_vcpu, 0x14CFu, &dummy);
    }
    else if (cfg->vendor == MIME_CPU_VENDOR_INTEL && cfg->enable_pmu &&
             cfg->kvm_has_pmu && !cfg->intel_arch_lbr &&
             cfg->intel_pmu_ver >= 2u && cfg->intel_pdcm &&
             intel_has_legacy_lbr_fmt(cfg->perf_caps)) {
      ok = kvm_fd_set_msr(probe_vcpu, MSR_IA32_PERF_CAPABILITIES,
                          cfg->perf_caps) &&
           kvm_fd_set_msr(probe_vcpu, MSR_IA32_DEBUGCTL, 1ull) &&
           kvm_fd_get_msr(probe_vcpu, MSR_IA32_DEBUGCTL, &rb) &&
           (rb & 1ull) == 1ull &&
           kvm_fd_get_msr(probe_vcpu, 0x1C9u, &dummy) &&
           kvm_fd_get_msr(probe_vcpu, 0x680u, &dummy);
    }
  }
  close(probe_vcpu);
  close(probe_vm);
  return ok;
}

static uint32_t *kvm_query_msr_list(int kvm_fd, unsigned long req,
                                    uint32_t *count_out)
{
  *count_out = 0;
  struct kvm_msr_list probe = {.nmsrs = 0};
  int r = ioctl(kvm_fd, req, &probe);
  if (r < 0 && errno != E2BIG)
    return nullptr;
  if (probe.nmsrs == 0)
    return nullptr;
  size_t sz = sizeof(struct kvm_msr_list) + probe.nmsrs * sizeof(uint32_t);
  struct kvm_msr_list *list = calloc(1, sz);
  if (!list)
    return nullptr;
  list->nmsrs = probe.nmsrs;
  if (ioctl(kvm_fd, req, list) != 0) {
    free(list);
    return nullptr;
  }
  uint32_t *indices = calloc(list->nmsrs, sizeof(uint32_t));
  if (!indices) {
    free(list);
    return nullptr;
  }
  memcpy(indices, list->indices, list->nmsrs * sizeof(uint32_t));
  *count_out = list->nmsrs;
  free(list);
  return indices;
}

static bool msr_list_contains(const uint32_t *list, uint32_t count,
                              uint32_t idx)
{
  for (uint32_t i = 0; i < count; i++) {
    if (list[i] == idx)
      return true;
  }
  return false;
}

static uint64_t detect_nominal_mhz(const struct kvm_cpuid2 *cpuid)
{
  const struct kvm_cpuid_entry2 *e16 = cpuid_find(cpuid, 0x16u, 0u);
  if (e16 && (e16->eax & 0xFFFFu))
    return (uint64_t)(e16->eax & 0xFFFFu);
  uint64_t khz = 0;
  if (read_sysfs_u64("/sys/devices/system/cpu/cpu0/cpufreq/base_frequency", 10,
                     &khz) &&
      khz >= 100000ull)
    return khz / 1000ull;
  if (read_sysfs_u64("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq",
                     10, &khz) &&
      khz >= 100000ull)
    return khz / 1000ull;
  return 2500ull;
}

static uint8_t clamp_u8_perf(uint64_t val, uint8_t lo, uint8_t hi)
{
  if (val < lo)
    return lo;
  if (val > hi)
    return hi;
  return (uint8_t)val;
}

static void detect_cpufreq_perf_bounds(MimeMsrVmConfig *cfg)
{
  uint64_t min_khz = 0;
  uint64_t nom_khz = 0;
  uint64_t max_khz = 0;
  if (!read_sysfs_u64(
        "/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_min_freq", 10,
        &min_khz)) {
    (void)read_sysfs_u64(
      "/sys/devices/system/cpu/cpu0/cpufreq/scaling_min_freq", 10, &min_khz);
  }
  if (!read_sysfs_u64(
        "/sys/devices/system/cpu/cpu0/cpufreq/base_frequency", 10, &nom_khz)) {
    nom_khz = cfg->nominal_mhz * 1000ull;
  }
  if (!read_sysfs_u64(
        "/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq", 10,
        &max_khz)) {
    (void)read_sysfs_u64(
      "/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq", 10, &max_khz);
  }
  if (!nom_khz)
    nom_khz = max_khz ? max_khz : 2500000ull;
  if (!max_khz || max_khz < nom_khz)
    max_khz = nom_khz;
  if (!min_khz || min_khz > nom_khz)
    min_khz = nom_khz >= 2400000ull ? 800000ull : nom_khz / 3ull;

  uint8_t hmin = clamp_u8_perf((min_khz + 50000ull) / 100000ull, 1u, 255u);
  uint8_t hnom = clamp_u8_perf((nom_khz + 50000ull) / 100000ull, hmin, 255u);
  uint8_t hmax = clamp_u8_perf((max_khz + 50000ull) / 100000ull, hnom, 255u);
  uint8_t heff = (uint8_t)(hmin + (hnom - hmin) / 2u);
  cfg->hwp_min_perf = hmin;
  cfg->hwp_eff_perf = heff;
  cfg->hwp_nom_perf = hnom;
  cfg->hwp_max_perf = hmax;

  uint64_t div = (max_khz + 254ull) / 255ull;
  if (div < 25000ull)
    div = 25000ull;
  uint8_t cmin = clamp_u8_perf((min_khz + div / 2ull) / div, 1u, 255u);
  uint8_t cnom = clamp_u8_perf((nom_khz + div / 2ull) / div, cmin, 255u);
  uint8_t cmax = clamp_u8_perf((max_khz + div / 2ull) / div, cnom, 255u);
  uint8_t clow = (uint8_t)(cmin + (cnom - cmin) / 3u);
  cfg->cppc_min_perf = cmin;
  cfg->cppc_low_nonlin_perf = clow;
  cfg->cppc_nom_perf = cnom;
  cfg->cppc_max_perf = cmax;
}

bool mime_msr_init_vm(MimeVm *vm, const struct kvm_cpuid2 *cpuid,
                      uint64_t phys_ram, bool umsr_ok, bool enable_pmu,
                      bool kvm_has_pmu, bool emulate_intel_pmu, bool intel_vmx,
                      bool intel_waitpkg, bool intel_arch_lbr,
                      bool emulate_intel_arch_lbr, bool host_svm_enabled,
                      bool mwait_enabled)
{
  if (!vm || !cpuid)
    return false;

  MimeMsrVmConfig *cfg = &vm->msr_cfg;
  memset(cfg, 0, sizeof(*cfg));

  const struct kvm_cpuid_entry2 *e0 = cpuid_find(cpuid, 0u, 0u);
  if (e0) {
    char vendor[13] = {};
    memcpy(vendor + 0, &e0->ebx, 4);
    memcpy(vendor + 4, &e0->edx, 4);
    memcpy(vendor + 8, &e0->ecx, 4);
    cfg->vendor = mime_cpu_vendor_from_string(vendor);
  }
  if (cfg->vendor == MIME_CPU_VENDOR_OTHER)
    cfg->vendor = mime_cpu_detect_host_vendor();

  uint32_t sig = 0;
  const struct kvm_cpuid_entry2 *e1 = cpuid_find(cpuid, 1u, 0u);
  if (e1) {
    sig = e1->eax;
  }
  else {
    uint32_t h1[4] = {};
    host_cpuid_raw(1u, 0u, h1);
    sig = h1[0];
  }
  uint32_t base_fam = (sig >> 8) & 0xFu;
  uint32_t base_mod = (sig >> 4) & 0xFu;
  uint32_t ext_fam = (sig >> 20) & 0xFFu;
  uint32_t ext_mod = (sig >> 16) & 0xFu;
  cfg->stepping = sig & 0xFu;
  cfg->family = base_fam == 0xFu ? (base_fam + ext_fam) : base_fam;
  cfg->model = (base_fam == 0x6u || base_fam == 0xFu)
                   ? ((ext_mod << 4) | base_mod)
                   : base_mod;

  uint32_t addr_sizes = 0;
  const struct kvm_cpuid_entry2 *e8 = cpuid_find(cpuid, 0x80000008u, 0u);
  if (e8) {
    addr_sizes = e8->eax;
  }
  else {
    uint32_t h8[4] = {};
    host_cpuid_raw(0x80000008u, 0u, h8);
    addr_sizes = h8[0];
  }
  uint8_t phy = (uint8_t)(addr_sizes & 0xFFu);
  uint8_t virt = (uint8_t)((addr_sizes >> 8) & 0xFFu);
  if (phy == 0u)
    phy = 40u;
  else if (phy > 52u)
    phy = 52u;
  if (virt < 48u)
    virt = 48u;
  else if (virt > 57u)
    virt = 57u;
  cfg->max_phy_bits = phy;
  cfg->max_virt_bits = virt;

  cfg->umsr_ok = umsr_ok;
  cfg->enable_pmu = enable_pmu;
  cfg->kvm_has_pmu = enable_pmu && kvm_has_pmu;
  cfg->intel_vmx = intel_vmx;
  cfg->intel_waitpkg = intel_waitpkg;
  cfg->intel_arch_lbr = intel_arch_lbr;
  cfg->host_svm_enabled = host_svm_enabled;
  cfg->mwait_enabled = mwait_enabled;

  cfg->intel_pdcm = cpuid_bit(cpuid, 1u, 0u, 2, 15);
  cfg->intel_bus_lock_detect = cpuid_bit(cpuid, 7u, 0u, 2, 24);
  cfg->has_tsc_deadline = cpuid_bit(cpuid, 1u, 0u, 2, 24);
  cfg->has_tsc_adjust = cpuid_bit(cpuid, 7u, 0u, 1, 1);
  cfg->has_aperf_mperf = cpuid_bit(cpuid, 6u, 0u, 2, 0);
  cfg->has_arch_caps = cpuid_bit(cpuid, 7u, 0u, 3, 29);
  cfg->has_cet = cpuid_bit(cpuid, 7u, 0u, 2, 7) ||
                 cpuid_bit(cpuid, 7u, 0u, 3, 20);
  cfg->has_rdtscp_or_rdpid = cpuid_bit(cpuid, 0x80000001u, 0u, 3, 27) ||
                             cpuid_bit(cpuid, 7u, 0u, 2, 22);
  cfg->has_spec_ctrl = cpuid_bit(cpuid, 7u, 0u, 3, 26) ||
                       cpuid_bit(cpuid, 7u, 0u, 3, 27) ||
                       cpuid_bit(cpuid, 7u, 0u, 3, 31) ||
                       (cpuid_reg(cpuid, 7u, 2u, 3) & 0x1Fu) != 0u ||
                       cpuid_bit(cpuid, 0x80000008u, 0u, 1, 14) ||
                       cpuid_bit(cpuid, 0x80000008u, 0u, 1, 15) ||
                       cpuid_bit(cpuid, 0x80000008u, 0u, 1, 24) ||
                       cpuid_bit(cpuid, 0x80000008u, 0u, 1, 28);
  cfg->has_pred_cmd = cpuid_bit(cpuid, 7u, 0u, 3, 26) ||
                      cpuid_bit(cpuid, 0x80000008u, 0u, 1, 12);
  cfg->has_epb = cpuid_bit(cpuid, 6u, 0u, 2, 3);
  cfg->has_dts = cpuid_bit(cpuid, 6u, 0u, 0, 0);
  cfg->has_ptm = cpuid_bit(cpuid, 6u, 0u, 0, 6);
  cfg->has_eist = cpuid_bit(cpuid, 1u, 0u, 2, 7);
  cfg->has_acpi = cpuid_bit(cpuid, 1u, 0u, 3, 22);
  cfg->has_tm1 = cpuid_bit(cpuid, 1u, 0u, 3, 29);
  cfg->has_tm2 = cpuid_bit(cpuid, 1u, 0u, 2, 8);
  cfg->has_xtpr = cpuid_bit(cpuid, 1u, 0u, 2, 14);
  cfg->has_ds = cpuid_bit(cpuid, 1u, 0u, 3, 21);
  cfg->has_rtm = cpuid_bit(cpuid, 7u, 0u, 1, 11);
  cfg->has_nx = cpuid_bit(cpuid, 0x80000001u, 0u, 3, 20);
  cfg->has_turbo = cpuid_bit(cpuid, 6u, 0u, 0, 1);
  cfg->has_hwp = cpuid_bit(cpuid, 6u, 0u, 0, 7);
  cfg->has_hwp_notify = cpuid_bit(cpuid, 6u, 0u, 0, 8);
  cfg->has_hwp_activity_window = cpuid_bit(cpuid, 6u, 0u, 0, 9);
  cfg->has_hwp_epp = cpuid_bit(cpuid, 6u, 0u, 0, 10);
  cfg->has_hwp_pkg_req = cpuid_bit(cpuid, 6u, 0u, 0, 11);
  cfg->has_hw_pstate = cpuid_bit(cpuid, 0x80000007u, 0u, 3, 7);
  cfg->has_cppc = cpuid_bit(cpuid, 0x80000008u, 0u, 1, 27);
  if (!cfg->has_cppc && mime_cpu_vendor_is_amd_like(cfg->vendor)) {
    uint32_t h8[4] = {};
    host_cpuid_raw(0x80000008u, 0u, h8);
    if ((h8[1] & (1u << 27)) != 0u)
      cfg->has_cppc = true;
  }
  cfg->has_tsc_rate_msr = cpuid_bit(cpuid, 0x8000000Au, 0u, 3, 4);
  cfg->therm_thresholds = cpuid_reg(cpuid, 6u, 0u, 1) & 0xFu;
  cfg->supported_xss = (uint64_t)cpuid_reg(cpuid, 0xDu, 1u, 2) |
                       ((uint64_t)cpuid_reg(cpuid, 0xDu, 1u, 3) << 32);

  if (mime_cpu_vendor_is_intel_like(cfg->vendor)) {
    const struct kvm_cpuid_entry2 *ea = cpuid_find(cpuid, 0xAu, 0u);
    if (ea) {
      cfg->intel_pmu_ver = ea->eax & 0xFFu;
      uint32_t gp = (ea->eax >> 8) & 0xFFu;
      if (gp > 8u)
        gp = 8u;
      cfg->intel_pmu_gp_cnt = gp;
      uint32_t gp_w = (ea->eax >> 16) & 0xFFu;
      cfg->intel_pmu_gp_width = (gp && !gp_w) ? 48u : gp_w;
      uint32_t fx = cfg->intel_pmu_ver >= 2u ? (ea->edx & 0x1Fu) : 0u;
      if (fx > 4u)
        fx = 4u;
      cfg->intel_pmu_fixed_cnt = fx;
      uint32_t fx_w =
          cfg->intel_pmu_ver >= 2u ? ((ea->edx >> 5) & 0xFFu) : 0u;
      cfg->intel_pmu_fixed_width = (fx && !fx_w) ? 48u : fx_w;
    }
    cfg->emulate_intel_pmu =
        umsr_ok && emulate_intel_pmu && cfg->intel_pmu_ver > 0u;
  }
  else if (mime_cpu_vendor_is_amd_like(cfg->vendor)) {
    cfg->amd_perf_ext_core = cpuid_bit(cpuid, 0x80000001u, 0u, 2, 23);
    cfg->amd_pmu_gp_cnt = cfg->amd_perf_ext_core ? 6u : 4u;
    cfg->emulate_amd_pmu = umsr_ok && !enable_pmu;
  }
  if (cfg->vendor == MIME_CPU_VENDOR_INTEL) {
    cfg->intel_lbr_depth = intel_lbr_depth_for_model(cfg->family, cfg->model);
    bool cpuid_arch_lbr = intel_arch_lbr && cpuid_bit(cpuid, 7u, 0u, 3, 19);
    if (cpuid_arch_lbr) {
      const struct kvm_cpuid_entry2 *e1c = cpuid_find(cpuid, 0x1Cu, 0u);
      if (e1c && (e1c->eax & 0x0Fu)) {
        cfg->intel_arch_lbr_depth_mask = e1c->eax & 0x0Fu;
        cfg->intel_arch_lbr_max_depth =
            8u * (32u - (uint32_t)__builtin_clz(cfg->intel_arch_lbr_depth_mask));
        cfg->intel_arch_lbr_caps_ebx = e1c->ebx & 0x07u;
      }
    }
    cfg->intel_arch_lbr = cpuid_arch_lbr && cfg->intel_arch_lbr_max_depth > 0u;
    cfg->emulate_intel_arch_lbr = umsr_ok && emulate_intel_arch_lbr &&
                                  cfg->intel_arch_lbr;
  }
  else {
    cfg->intel_arch_lbr = false;
  }

  cfg->nominal_mhz = detect_nominal_mhz(cpuid);
  detect_cpufreq_perf_bounds(cfg);
  cfg->mtrr_cap = 0x0508ull;
  uint64_t top_mem = vm->pci_mmio_floor ? (vm->pci_mmio_floor & ~0x7FFFFFull)
                                        : 0x80000000ull;
  if (!top_mem)
    top_mem = 0x80000000ull;
  cfg->top_mem = top_mem;

  uint64_t ram_span = phys_ram ? phys_ram : vm->ram_size;
  uint64_t top2 = MIME_RAM_BASE + ram_span;
  top2 = (top2 + 0x7FFFFFull) & ~0x7FFFFFull;
  uint64_t phy_max = phy_addr_mask(cfg) & ~0x7FFFFFull;
  if (top2 > phy_max)
    top2 = phy_max;
  cfg->top_mem2 = top2;

  uint64_t host_ucode = mime_host_microcode();
  uint64_t raw_ucode = (host_ucode >> 32) ? (host_ucode >> 32)
                                          : (host_ucode & 0xFFFFFFFFull);
  if (!raw_ucode)
    (void)read_sysfs_u64("/sys/devices/system/cpu/cpu0/microcode/version", 0,
                         &raw_ucode);
  if (!raw_ucode) {
    raw_ucode = mime_cpu_vendor_is_intel_like(cfg->vendor) ? 0x0000001Cull
                                                           : 0x0A001001ull;
  }
  cfg->microcode_rev = mime_cpu_vendor_is_intel_like(cfg->vendor)
                           ? (raw_ucode << 32)
                           : (raw_ucode & 0xFFFFFFFFull);

  uint32_t pf = mime_host_platform();
  cfg->platform_id = pf ? (uint64_t)__builtin_ctz(pf) : 0ull;

#ifdef KVM_GET_MSR_FEATURE_INDEX_LIST
  uint32_t feat_count = 0;
  uint32_t *feat_msrs =
      kvm_query_msr_list(vm->kvm_fd, KVM_GET_MSR_FEATURE_INDEX_LIST,
                         &feat_count);
  if (feat_msrs) {
    if (msr_list_contains(feat_msrs, feat_count, MSR_IA32_PLATFORM_INFO))
      (void)kvm_fd_get_msr(vm->kvm_fd, MSR_IA32_PLATFORM_INFO,
                           &cfg->platform_info);
    if (msr_list_contains(feat_msrs, feat_count, MSR_IA32_ARCH_CAPABILITIES))
      (void)kvm_fd_get_msr(vm->kvm_fd, MSR_IA32_ARCH_CAPABILITIES,
                           &cfg->arch_caps);
    if (cfg->intel_pdcm &&
        msr_list_contains(feat_msrs, feat_count, MSR_IA32_PERF_CAPABILITIES))
      (void)kvm_fd_get_msr(vm->kvm_fd, MSR_IA32_PERF_CAPABILITIES,
                           &cfg->perf_caps);
    if (msr_list_contains(feat_msrs, feat_count, MSR_AMD_DE_CFG))
      (void)kvm_fd_get_msr(vm->kvm_fd, MSR_AMD_DE_CFG, &cfg->amd_de_cfg);
    free(feat_msrs);
  }
#endif

  if (cfg->vendor == MIME_CPU_VENDOR_INTEL) {
    if (cfg->intel_arch_lbr) {
      cfg->hw_lbr = enable_pmu && cfg->kvm_has_pmu &&
                    !cfg->emulate_intel_arch_lbr && !emulate_intel_arch_lbr &&
                    cpuid_bit(cpuid, 7u, 0u, 3, 19) &&
                    cfg->intel_arch_lbr_max_depth > 0u &&
                    probe_kvm_hw_lbr(vm->kvm_fd, cfg, cpuid);
      if (!cfg->emulate_intel_arch_lbr && !cfg->hw_lbr) {
        if (umsr_ok && cfg->intel_arch_lbr_max_depth > 0u)
          cfg->emulate_intel_arch_lbr = true;
        else
          cfg->intel_arch_lbr = false;
      }
    }
    if (cfg->intel_pdcm && !cfg->perf_caps) {
      if (cfg->intel_arch_lbr)
        cfg->perf_caps = 0x0000303Full;
      else if (cfg->family == 6u && cfg->model >= 0x4Eu)
        cfg->perf_caps = 0x00003006ull;
      else if (cfg->family == 6u && cfg->model >= 0x3Cu)
        cfg->perf_caps = 0x00003005ull;
      else
        cfg->perf_caps = 0x00001004ull;
    }
    if (cfg->intel_pdcm && cfg->intel_arch_lbr)
      cfg->perf_caps = (cfg->perf_caps & ~0x3Full) | 0x3Full;
    if (!cfg->intel_arch_lbr) {
      cfg->hw_lbr = enable_pmu && cfg->kvm_has_pmu &&
                    cfg->intel_pmu_ver >= 2u && cfg->intel_pdcm &&
                    intel_has_legacy_lbr_fmt(cfg->perf_caps) &&
                    probe_kvm_hw_lbr(vm->kvm_fd, cfg, cpuid);
    }
  }
  else if (mime_cpu_vendor_is_amd_like(cfg->vendor)) {
    cfg->hw_lbr = read_sysfs_flag("/sys/module/kvm_amd/parameters/lbrv") &&
                  probe_kvm_hw_lbr(vm->kvm_fd, cfg, cpuid);
  }

  if (cfg->vendor == MIME_CPU_VENDOR_INTEL) {
    probe_intel_rapl(cfg);
    if (!cfg->platform_info) {
      uint64_t ratio = cfg->nominal_mhz / 100ull;
      if (ratio < 8ull)
        ratio = 8ull;
      if (ratio > 60ull)
        ratio = 60ull;
      cfg->platform_info = (ratio << 8) | (8ull << 40);
    }
  }
  if (mime_cpu_vendor_is_amd_like(cfg->vendor) && !cfg->amd_de_cfg &&
      cfg->family >= 0x17u)
    cfg->amd_de_cfg = 0x2ull;

  uint32_t kvm_msr_count = 0;
  uint32_t *kvm_msrs =
      kvm_query_msr_list(vm->kvm_fd, KVM_GET_MSR_INDEX_LIST, &kvm_msr_count);

  vm->lstar_msr_virt = false;
#ifdef KVM_X86_SET_MSR_FILTER
#ifdef KVM_EXIT_X86_RDMSR
  cfg->lstar_msr_virt = umsr_ok;
#endif
  MimeMsrFilterBitmaps *bm = calloc(1, sizeof(*bm));
  if (!bm) {
    free(kvm_msrs);
    return false;
  }
  mime_msr_build_filter_bitmaps(cfg, vm->hv_vbs_active, kvm_msrs,
                                kvm_msr_count, bm);

  struct kvm_msr_filter filter = {
    .flags = KVM_MSR_FILTER_DEFAULT_ALLOW,
  };
  uint32_t rw = KVM_MSR_FILTER_READ | KVM_MSR_FILTER_WRITE;
  filter.ranges[0] = (struct kvm_msr_filter_range){
    .flags = KVM_MSR_FILTER_READ,
    .nmsrs = 0x2000u,
    .base = 0x00000000u,
    .bitmap = (uint8_t *)bm->low_r,
  };
  filter.ranges[1] = (struct kvm_msr_filter_range){
    .flags = KVM_MSR_FILTER_WRITE,
    .nmsrs = 0x2000u,
    .base = 0x00000000u,
    .bitmap = (uint8_t *)bm->low_w,
  };
  filter.ranges[2] = (struct kvm_msr_filter_range){
    .flags = rw,
    .nmsrs = 0x1000u,
    .base = 0x40000000u,
    .bitmap = (uint8_t *)bm->hv_rw,
  };
  filter.ranges[3] = (struct kvm_msr_filter_range){
    .flags = rw,
    .nmsrs = 0x40u,
    .base = 0x4B564D00u,
    .bitmap = (uint8_t *)bm->kvm_rw,
  };
  filter.ranges[4] = (struct kvm_msr_filter_range){
    .flags = KVM_MSR_FILTER_READ,
    .nmsrs = 0x200u,
    .base = 0xC0000000u,
    .bitmap = (uint8_t *)bm->ext_r,
  };
  filter.ranges[5] = (struct kvm_msr_filter_range){
    .flags = KVM_MSR_FILTER_WRITE,
    .nmsrs = 0x200u,
    .base = 0xC0000000u,
    .bitmap = (uint8_t *)bm->ext_w,
  };
  filter.ranges[6] = (struct kvm_msr_filter_range){
    .flags = KVM_MSR_FILTER_READ,
    .nmsrs = 0x2000u,
    .base = 0xC0010000u,
    .bitmap = (uint8_t *)bm->amd_r,
  };
  filter.ranges[7] = (struct kvm_msr_filter_range){
    .flags = KVM_MSR_FILTER_WRITE,
    .nmsrs = 0x2000u,
    .base = 0xC0010000u,
    .bitmap = (uint8_t *)bm->amd_w,
  };

  if (ioctl(vm->vm_fd, KVM_X86_SET_MSR_FILTER, &filter) != 0) {
    mime_warn("KVM_X86_SET_MSR_FILTER failed: %s", strerror(errno));
    cfg->lstar_msr_virt = false;
  }
  else {
    vm->lstar_msr_virt = cfg->lstar_msr_virt;
  }
  free(bm);
#endif

  free(kvm_msrs);
  return true;
}

static bool vcpu_get_msr(MimeVcpu *vcpu, uint32_t index, uint64_t *out)
{
  return kvm_fd_get_msr(vcpu->fd, index, out);
}

static bool vcpu_set_msr(MimeVcpu *vcpu, uint32_t index, uint64_t val)
{
  return kvm_fd_set_msr(vcpu->fd, index, val);
}

static uint64_t vcpu_read_tsc(MimeVcpu *vcpu)
{
  if (vcpu->msr.tsc_offset_zero)
    return read_host_tsc();
  uint64_t tsc = 0;
  if (vcpu_get_msr(vcpu, MSR_IA32_TSC, &tsc))
    return tsc;
  return read_host_tsc();
}

static uint64_t clamp_aperf_khz(uint64_t cur, uint64_t base)
{
  uint64_t lo = base / 4ull;
  uint64_t hi = base * 3ull;
  if (lo && cur < lo)
    cur = lo;
  if (cur > hi)
    cur = hi;
  return cur;
}

static void refresh_vcpu_aperf_ratio(MimeVcpu *vcpu, uint64_t now_mono)
{
  MimeMsrVcpuState *st = &vcpu->msr;
  uint64_t base = st->aperf_cached_den;
  uint64_t cur = 0;
  if (base >= 100000ull) {
    char path[128];
    snprintf(path, sizeof(path),
             "/sys/devices/system/cpu/cpu%u/cpufreq/scaling_cur_freq",
             vcpu->host_cpu);
    read_sysfs_u64_fast(path, &cur);
  }
  uint64_t now_cpu = monotonic_ns(CLOCK_THREAD_CPUTIME_ID);
  uint64_t busy_pct = 95ull;
  if (now_mono > st->aperf_last_mono_ns &&
      now_cpu >= st->aperf_last_cpu_ns) {
    uint64_t dmono = now_mono - st->aperf_last_mono_ns;
    uint64_t dcpu = now_cpu - st->aperf_last_cpu_ns;
    busy_pct = dcpu * 100ull / dmono;
    if (busy_pct > 100ull)
      busy_pct = 100ull;
  }
  st->aperf_last_mono_ns = now_mono;
  st->aperf_last_cpu_ns = now_cpu;
  st->aperf_freq_ns = now_mono;
  if (cur && base >= 100000ull) {
    st->aperf_cached_num = clamp_aperf_khz(cur, base);
  }
  else if (base >= 100000ull) {
    st->aperf_cached_num = (base * (50ull + busy_pct / 2ull)) / 100ull;
  }
  else {
    st->aperf_cached_num = 50ull + (busy_pct / 2ull);
    st->aperf_cached_den = 100ull;
  }
}

static uint64_t advance_vcpu_aperf(MimeVcpu *vcpu, uint64_t tsc)
{
  MimeMsrVcpuState *st = &vcpu->msr;
  uint64_t now_mono = monotonic_ns(CLOCK_MONOTONIC);
  if (!st->aperf_cached_den ||
      now_mono - st->aperf_freq_ns >= 250000000ull)
    refresh_vcpu_aperf_ratio(vcpu, now_mono);
  if (tsc > st->mperf_last_tsc) {
    uint64_t dtsc = tsc - st->mperf_last_tsc;
    uint64_t num = st->aperf_cached_num ? st->aperf_cached_num : 98ull;
    uint64_t den = st->aperf_cached_den ? st->aperf_cached_den : 100ull;
    st->aperf_accum += (uint64_t)(((__uint128_t)dtsc * num) / den);
    st->mperf_last_tsc = tsc;
  }
  return st->aperf_accum;
}

bool mime_msr_init_vcpu(MimeVcpu *vcpu, const struct kvm_cpuid2 *cpuid)
{
  if (!vcpu || !vcpu->vm)
    return false;

  MimeVm *vm = vcpu->vm;
  MimeMsrVmConfig *cfg = &vm->msr_cfg;
  MimeMsrVcpuState *st = &vcpu->msr;

  bool same_tsc = false;
#if defined(__x86_64__) && defined(KVM_VCPU_TSC_CTRL)
  uint64_t tsc_offset = 0;
  struct kvm_device_attr tsc_attr = {
    .group = KVM_VCPU_TSC_CTRL,
    .attr = KVM_VCPU_TSC_OFFSET,
    .addr = (uint64_t)&tsc_offset,
  };
  same_tsc = ioctl(vcpu->fd, KVM_SET_DEVICE_ATTR, &tsc_attr) == 0;
#endif
  if (!same_tsc)
    (void)vcpu_set_msr(vcpu, MSR_IA32_TSC, read_host_tsc());

  uint64_t ucode = cfg->microcode_rev;
  if (!ucode) {
    ucode = mime_cpu_vendor_is_intel_like(cfg->vendor) ? (0x0000001Cull << 32)
                                                       : 0x0A001001ull;
  }
  (void)vcpu_set_msr(vcpu, MSR_IA32_BIOS_SIGN_ID, ucode);
  (void)vcpu_set_msr(vcpu, MSR_IA32_PAT, 0x0007010600070106ull);
  if (mime_cpu_vendor_is_intel_like(cfg->vendor)) {
    uint64_t fc = cfg->intel_vmx ? 5ull : 1ull;
    (void)vcpu_set_msr(vcpu, MSR_IA32_FEATURE_CONTROL, fc);
  }
  if (cfg->vendor == MIME_CPU_VENDOR_INTEL && cfg->enable_pmu &&
      cfg->kvm_has_pmu && cfg->intel_pdcm && cfg->perf_caps) {
    uint64_t kvm_pc = cfg->perf_caps;
    if (cfg->emulate_intel_arch_lbr)
      kvm_pc &= ~0x3Full;
    if (!vcpu_set_msr(vcpu, MSR_IA32_PERF_CAPABILITIES, kvm_pc) &&
        (kvm_pc & 0x3Full))
      (void)vcpu_set_msr(vcpu, MSR_IA32_PERF_CAPABILITIES, kvm_pc & ~0x3Full);
  }
  if (mime_cpu_vendor_is_amd_like(cfg->vendor)) {
    uint64_t hwcr = 0;
    (void)vcpu_get_msr(vcpu, MSR_K7_HWCR, &hwcr);
    (void)vcpu_set_msr(vcpu, MSR_K7_HWCR, hwcr | (1ull << 24));
  }

  pthread_mutex_lock(&vm->lock);
  if (!cfg->vcpu0_probed) {
    uint64_t cap = 0;
    if (vcpu_get_msr(vcpu, MSR_IA32_MTRRCAP, &cap) && cap) {
      if ((cap & 0xFFu) > 8u)
        cap = (cap & ~0xFFull) | 8ull;
      cap &= ~((1ull << 11) | (1ull << 12));
      cfg->mtrr_cap = cap;
    }
    if (cfg->has_arch_caps && !cfg->arch_caps) {
      uint64_t ac = 0;
      if (vcpu_get_msr(vcpu, MSR_IA32_ARCH_CAPABILITIES, &ac))
        cfg->arch_caps = ac;
    }
    if (mime_cpu_vendor_is_amd_like(cfg->vendor) && !cfg->mmio_conf_base) {
      uint64_t ecam_base = 0;
      uint32_t ecam_buses = 0;
      if (mime_pci_ecam_info(vm, &ecam_base, &ecam_buses) && ecam_base &&
          (ecam_base & 0xFFFFFull) == 0 &&
          (ecam_base & ~phy_addr_mask(cfg)) == 0) {
        uint32_t bus_range = 0;
        while (bus_range < 8u && (1u << bus_range) < ecam_buses)
          bus_range++;
        cfg->mmio_conf_base =
            (ecam_base & ~0xFFFFFull) | ((uint64_t)bus_range << 2) | 1ull;
      }
    }
    if (__atomic_load_n(&vm->tsc_scaled, __ATOMIC_ACQUIRE)) {
      uint64_t scaled_hz = __atomic_load_n(&vm->tsc_hz, __ATOMIC_ACQUIRE);
      if (!scaled_hz && vm->tsc_target_khz)
        scaled_hz = (uint64_t)vm->tsc_target_khz * 1000ull;
      uint64_t tsc_mhz = scaled_hz / 1000000ull;
      if (tsc_mhz) {
        cfg->scaled_mhz = tsc_mhz;
        if (cfg->vendor == MIME_CPU_VENDOR_INTEL) {
          uint64_t ratio = (tsc_mhz + 50ull) / 100ull;
          if (ratio < 1ull)
            ratio = 1ull;
          if (ratio > 0xFFull)
            ratio = 0xFFull;
          cfg->platform_info = (cfg->platform_info & ~0xFF00ull) | (ratio << 8);
          uint64_t eff = (cfg->platform_info >> 40) & 0xFFull;
          if (eff > ratio) {
            cfg->platform_info =
                (cfg->platform_info & ~(0xFFull << 40)) | (ratio << 40);
          }
        }
      }
    }
    cfg->vcpu0_probed = true;
  }
  pthread_mutex_unlock(&vm->lock);

  mime_msr_init_vcpu_state_pure(cfg, st);
  st->tsc_offset_zero =
      same_tsc && !__atomic_load_n(&vm->tsc_scaled, __ATOMIC_ACQUIRE);
  if (cpuid && mime_cpu_vendor_is_intel_like(cfg->vendor)) {
    const struct kvm_cpuid_entry2 *ea = cpuid_find(cpuid, 0xAu, 0u);
    if (ea && (ea->eax & 0xFFu) > 0u && ((ea->eax >> 8) & 0xFFu) > 0u) {
      uint32_t ver = ea->eax & 0xFFu;
      uint32_t gp = (ea->eax >> 8) & 0xFFu;
      if (gp > 8u)
        gp = 8u;
      uint32_t gp_w = (ea->eax >> 16) & 0xFFu;
      if (gp && !gp_w)
        gp_w = 48u;
      if (gp_w > 64u)
        gp_w = 64u;
      uint32_t fx = ver >= 2u ? (ea->edx & 0x1Fu) : 0u;
      if (fx > 4u)
        fx = 4u;
      uint32_t fx_w = ver >= 2u ? ((ea->edx >> 5) & 0xFFu) : 0u;
      if (fx && !fx_w)
        fx_w = 48u;
      if (fx_w > 64u)
        fx_w = 64u;
      st->pmu_ver = (uint8_t)ver;
      st->pmu_gp_cnt = (uint8_t)gp;
      st->pmu_gp_width = (uint8_t)gp_w;
      st->pmu_fixed_cnt = (uint8_t)fx;
      st->pmu_fixed_width = (uint8_t)fx_w;
    }
    if (cfg->vendor == MIME_CPU_VENDOR_INTEL) {
      const struct kvm_cpuid_entry2 *e1c = cpuid_find(cpuid, 0x1Cu, 0u);
      if (e1c && (e1c->eax & 0x0Fu)) {
        uint32_t dmask = e1c->eax & 0x0Fu;
        uint32_t mdepth = 8u * (32u - (uint32_t)__builtin_clz(dmask));
        st->arch_lbr_depth_mask = (uint8_t)dmask;
        st->arch_lbr_max_depth = (uint8_t)mdepth;
        st->arch_lbr_caps_ebx = (uint8_t)(e1c->ebx & 0x07u);
        st->arch_lbr_depth = mdepth;
      }
    }
  }

  uint64_t def = 0;
  if (vcpu_get_msr(vcpu, MSR_IA32_MTRR_DEF_TYPE, &def) && def &&
      !(def & ~0xCFFull) &&
      mime_msr_is_valid_mem_type((uint8_t)(def & 0xFFu)))
    st->mtrr_def_type = def;

  for (uint32_t m = 0; m < 16u; m++) {
    uint64_t val = 0;
    if (vcpu_get_msr(vcpu, 0x200u + m, &val))
      st->mtrr_var[m] = val;
  }

  uint64_t tsc = vcpu_read_tsc(vcpu);
  uint64_t now_mono = monotonic_ns(CLOCK_MONOTONIC);
  st->mperf_last_tsc = tsc;
  st->pmu_last_tsc = tsc;
  st->aperf_accum = tsc;
  st->pmu_last_aperf = tsc;
  st->aperf_last_mono_ns = now_mono;
  st->aperf_last_cpu_ns = monotonic_ns(CLOCK_THREAD_CPUTIME_ID);

  uint64_t base_khz = 0;
  if (__atomic_load_n(&vm->tsc_scaled, __ATOMIC_ACQUIRE)) {
    base_khz = __atomic_load_n(&vm->host_tsc_hz, __ATOMIC_ACQUIRE) / 1000ull;
  }
  else {
    base_khz = __atomic_load_n(&vm->tsc_hz, __ATOMIC_RELAXED) / 1000ull;
#ifdef KVM_GET_TSC_KHZ
    if (!base_khz) {
      int khz = ioctl(vcpu->fd, KVM_GET_TSC_KHZ, 0);
      if (khz > 0)
        base_khz = (uint64_t)khz;
    }
#endif
  }
  if (!base_khz)
    base_khz = cfg->nominal_mhz * 1000ull;
  if (!base_khz) {
    char path[128];
    snprintf(path, sizeof(path),
             "/sys/devices/system/cpu/cpu%u/cpufreq/base_frequency",
             vcpu->host_cpu);
    read_sysfs_u64_fast(path, &base_khz);
  }
  if (base_khz) {
    uint64_t cur = 0;
    char path[128];
    snprintf(path, sizeof(path),
             "/sys/devices/system/cpu/cpu%u/cpufreq/scaling_cur_freq",
             vcpu->host_cpu);
    if (read_sysfs_u64_fast(path, &cur) && cur)
      st->aperf_cached_num = clamp_aperf_khz(cur, base_khz);
    else
      st->aperf_cached_num = base_khz;
    st->aperf_cached_den = base_khz;
  }
  else {
    st->aperf_cached_num = 98ull;
    st->aperf_cached_den = 100ull;
  }
  st->aperf_freq_ns = now_mono;

  if (cfg->vendor == MIME_CPU_VENDOR_INTEL) {
    uint64_t derived = mime_msr_derive_intel_misc_enable(cfg);
    uint64_t kvm_val = 0;
    if (vcpu_get_msr(vcpu, MSR_IA32_MISC_ENABLE, &kvm_val) && kvm_val) {
      uint64_t keep = 1ull << 22;
      if (cfg->has_nx)
        keep |= 1ull << 34;
      if (cfg->has_turbo)
        keep |= 1ull << 38;
      st->misc_enable = derived | (kvm_val & keep);
    }
    else {
      st->misc_enable = derived;
    }
  }

  return true;
}

#ifdef KVM_EXIT_X86_RDMSR
static bool sync_get_msr(void *ctx, uint32_t idx, uint64_t *out)
{
  return vcpu_get_msr((MimeVcpu *)ctx, idx, out);
}

static bool sync_set_msr(void *ctx, uint32_t idx, uint64_t val)
{
  return vcpu_set_msr((MimeVcpu *)ctx, idx, val);
}

static uint64_t sync_read_tsc(void *ctx)
{
  return vcpu_read_tsc((MimeVcpu *)ctx);
}

static uint64_t sync_read_aperf(void *ctx, uint64_t tsc)
{
  return advance_vcpu_aperf((MimeVcpu *)ctx, tsc);
}

static uint64_t sync_read_rip(void *ctx)
{
  return ((MimeVcpu *)ctx)->run->s.regs.regs.rip;
}

static bool msr_guest_va_to_gpa(MimeVm *vm, uint64_t cr3, uint64_t va,
                                uint64_t *gpa_out)
{
  uint64_t table = cr3 & 0x000FFFFFFFFFF000ull;
  for (int level = 0; level < 4; level++) {
    int shift = 39 - 9 * level;
    const uint64_t *t = mime_vm_phys(vm, table, 4096);
    if (!t)
      return false;
    uint64_t e = t[(va >> shift) & 0x1FFu];
    if (!(e & 1ull))
      return false;
    if (level == 3 || (level > 0 && (e & 0x80ull))) {
      uint64_t mask = (1ull << shift) - 1ull;
      *gpa_out = (e & 0x000FFFFFFFFFF000ull & ~mask) | (va & mask);
      return true;
    }
    table = e & 0x000FFFFFFFFFF000ull;
  }
  return false;
}

static bool msr_guest_read(MimeVm *vm, uint64_t cr3, uint64_t va, uint8_t *out,
                           size_t len)
{
  size_t done = 0;
  while (done < len) {
    uint64_t cur = va + done;
    uint64_t gpa = 0;
    if (!msr_guest_va_to_gpa(vm, cr3, cur, &gpa))
      return false;
    size_t chunk = (size_t)(MIME_PAGE_SIZE - (cur & (MIME_PAGE_SIZE - 1u)));
    if (chunk > len - done)
      chunk = len - done;
    const uint8_t *p = mime_vm_phys(vm, gpa, chunk);
    if (!p)
      return false;
    memcpy(out + done, p, chunk);
    done += chunk;
  }
  return true;
}

static bool msr_probe_call_site(MimeVm *vm, uint64_t cr3, uint64_t rip,
                                uint64_t ret_va, uint8_t vbits, bool is_kern,
                                bool is_top, uint64_t *from_out,
                                uint64_t *to_out, bool *exact_out)
{
  if (ret_va < 0x10000ull || !mime_msr_is_canonical(ret_va, vbits) ||
      ((ret_va >> 63) != 0ull) != is_kern)
    return false;
  uint8_t b[7] = {};
  if (!msr_guest_read(vm, cr3, ret_va - 7ull, b, sizeof(b)))
    return false;
  if (b[2] == 0xE8u) {
    int32_t rel = 0;
    memcpy(&rel, b + 3, sizeof(rel));
    uint64_t target = ret_va + (uint64_t)(int64_t)rel;
    uint8_t probe = 0;
    if (mime_msr_is_canonical(target, vbits) &&
        ((target >> 63) != 0ull) == is_kern &&
        msr_guest_read(vm, cr3, target, &probe, 1)) {
      *from_out = ret_va - 5ull;
      *to_out = target;
      *exact_out = rip >= target && (rip - target) < 0x10000ull;
      return true;
    }
  }
  if (is_top) {
    if (b[5] == 0xFFu && (b[6] & 0xF8u) == 0xD0u) {
      *from_out = ret_va - 2ull;
      *to_out = rip;
      *exact_out = false;
      return true;
    }
    if ((b[4] & 0xFEu) == 0x40u && b[5] == 0xFFu && (b[6] & 0xF8u) == 0xD0u) {
      *from_out = ret_va - 3ull;
      *to_out = rip;
      *exact_out = false;
      return true;
    }
    if (b[1] == 0xFFu && b[2] == 0x15u) {
      *from_out = ret_va - 6ull;
      *to_out = rip;
      *exact_out = false;
      return true;
    }
  }
  return false;
}

#define BRANCH_STACK_SLOTS 128u
#define BRANCH_NEAR_SLOTS 32u

static bool sync_read_branch(void *ctx, uint64_t *from_out, uint64_t *to_out)
{
  MimeVcpu *vcpu = ctx;
  MimeVm *vm = vcpu->vm;
  if (!vm || !vcpu->run)
    return false;
  uint64_t rip = vcpu->run->s.regs.regs.rip;
  uint64_t rsp = vcpu->run->s.regs.regs.rsp;
  uint64_t rbp = vcpu->run->s.regs.regs.rbp;
  if (!rip || !rsp)
    return false;

  uint64_t cr3 = 0;
  uint64_t cr4 = 0;
#ifdef KVM_SYNC_X86_SREGS
  if (vcpu->run->kvm_valid_regs & KVM_SYNC_X86_SREGS) {
    cr3 = vcpu->run->s.regs.sregs.cr3;
    cr4 = vcpu->run->s.regs.sregs.cr4;
  }
  else
#endif
  {
    struct kvm_sregs sregs = {};
    if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) != 0)
      return false;
    cr3 = sregs.cr3;
    cr4 = sregs.cr4;
  }
  if (!cr3)
    return false;

  uint8_t vbits = (cr4 & (1ull << 12)) ? vm->msr_cfg.max_virt_bits : 48u;
  bool is_kern = (rip >> 63) != 0ull;
  uint64_t best_from = 0;
  uint64_t best_to = 0;

  uint64_t stack[BRANCH_STACK_SLOTS] = {};
  size_t got = 0;
  /* the pages past the first may end the stack. */
  while (got < sizeof(stack)) {
    uint64_t va = rsp + got;
    size_t chunk = MIME_PAGE_SIZE - (size_t)(va & (MIME_PAGE_SIZE - 1u));
    if (chunk > sizeof(stack) - got)
      chunk = sizeof(stack) - got;
    if (!msr_guest_read(vm, cr3, va, (uint8_t *)stack + got, chunk))
      break;
    got += chunk;
  }
  size_t slots = got / sizeof(uint64_t);
  size_t best_slot = BRANCH_STACK_SLOTS;
  for (size_t k = 0; k < slots; k++) {
    if (k == BRANCH_NEAR_SLOTS && best_from)
      break;
    uint64_t f = 0;
    uint64_t t = 0;
    bool exact = false;
    if (msr_probe_call_site(vm, cr3, rip, stack[k], vbits, is_kern, k == 0,
                            &f, &t, &exact)) {
      if (exact) {
        *from_out = f;
        *to_out = t;
        return true;
      }
      if (!best_from) {
        best_from = f;
        best_to = t;
        best_slot = k;
      }
    }
  }
  /* a frame pointer is worth more than an inexact call site far up. */
  if (best_slot >= BRANCH_NEAR_SLOTS && rbp && (rbp & 7ull) == 0ull &&
      rbp != rsp && mime_msr_is_canonical(rbp + 8ull, vbits)) {
    uint64_t ret_va = 0;
    uint64_t f = 0;
    uint64_t t = 0;
    bool exact = false;
    if (msr_guest_read(vm, cr3, rbp + 8ull, (uint8_t *)&ret_va,
                       sizeof(ret_va)) &&
        msr_probe_call_site(vm, cr3, rip, ret_va, vbits, is_kern, true, &f, &t,
                            &exact)) {
      best_from = f;
      best_to = t;
    }
  }
  if (best_from && best_to) {
    *from_out = best_from;
    *to_out = best_to;
    return true;
  }
  return false;
}

static bool sync_hv_read(void *ctx, uint32_t idx, uint64_t *out)
{
  return mime_hv_msr_read((MimeVcpu *)ctx, idx, out);
}

static bool sync_hv_write(void *ctx, uint32_t idx, uint64_t val)
{
  return mime_hv_msr_write((MimeVcpu *)ctx, idx, val);
}

static bool sync_exec_trap_redirect(void *ctx, bool is_lstar,
                                    uint64_t guest_va, uint64_t *hw_out)
{
  MimeVcpu *vcpu = ctx;
  MimeVm *vm = vcpu->vm;
  if (!__atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE))
    return false;
  uint64_t trap_va =
      is_lstar ? vm->exec_trap_lstar_va : vm->exec_trap_cstar_va;
  uint64_t trap_target =
      is_lstar ? vm->exec_trap_lstar_target : vm->exec_trap_cstar_target;
  if (trap_va && trap_target && guest_va == trap_va) {
    *hw_out = trap_target;
    return true;
  }
  return false;
}

static uint8_t sync_active_virt_bits(void *ctx)
{
  MimeVcpu *vcpu = ctx;
  uint8_t max_vb = vcpu->vm->msr_cfg.max_virt_bits;
  if (max_vb <= 48u)
    return 48u;
#ifdef KVM_SYNC_X86_SREGS
  if (vcpu->run && (vcpu->run->kvm_valid_regs & KVM_SYNC_X86_SREGS)) {
    uint64_t cr4 = vcpu->run->s.regs.sregs.cr4;
    return (cr4 & (1ull << 12)) ? max_vb : 48u;
  }
#endif
  struct kvm_sregs sregs = {};
  if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) == 0)
    return (sregs.cr4 & (1ull << 12)) ? max_vb : 48u;
  return max_vb;
}
#endif

void mime_msr_handle(MimeVcpu *vcpu, bool is_write)
{
#ifdef KVM_EXIT_X86_RDMSR
  if (!vcpu || !vcpu->vm || !vcpu->run)
    return;
  uint32_t idx = vcpu->run->msr.index;
  uint64_t val = vcpu->run->msr.data;
  MimeMsrSyncOps ops = {
    .ctx = vcpu,
    .get_msr = sync_get_msr,
    .set_msr = sync_set_msr,
    .read_tsc = sync_read_tsc,
    .read_aperf = sync_read_aperf,
    .read_rip = sync_read_rip,
    .read_branch = sync_read_branch,
    .hv_read = sync_hv_read,
    .hv_write = sync_hv_write,
    .exec_trap_redirect = sync_exec_trap_redirect,
    .active_virt_bits = sync_active_virt_bits,
  };
  bool ok = mime_msr_access_pure(&vcpu->vm->msr_cfg, vcpu->vm->hv_vbs_active,
                                 &vcpu->msr, &ops, idx, is_write, &val);
  if (ok && !is_write)
    vcpu->run->msr.data = val;
  vcpu->run->msr.error = ok ? 0 : 1;
#else
  (void)vcpu;
  (void)is_write;
#endif
}
