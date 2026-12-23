#ifndef MIME_LINUX_MSR_H
#define MIME_LINUX_MSR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct MimeVm MimeVm;
typedef struct MimeVcpu MimeVcpu;
struct kvm_cpuid2;

typedef enum MimeCpuVendor {
  MIME_CPU_VENDOR_OTHER = 0,
  MIME_CPU_VENDOR_INTEL = 1,
  MIME_CPU_VENDOR_AMD = 2,
  MIME_CPU_VENDOR_HYGON = 3,
  MIME_CPU_VENDOR_ZHAOXIN = 4,
} MimeCpuVendor;

typedef enum MimeMsrAction {
  MIME_MSR_ACTION_PASSTHROUGH = 0,
  MIME_MSR_ACTION_EMULATE = 1,
  MIME_MSR_ACTION_FAULT = 2,
} MimeMsrAction;

typedef struct MimeMsrVmConfig {
  MimeCpuVendor vendor;
  uint32_t family;
  uint32_t model;
  uint32_t stepping;
  uint8_t max_phy_bits;
  uint8_t max_virt_bits;
  bool umsr_ok;
  bool enable_pmu;
  bool kvm_has_pmu;
  bool emulate_intel_pmu;
  bool emulate_amd_pmu;
  bool amd_perf_ext_core;
  bool emulate_intel_arch_lbr;
  bool hw_lbr;
  bool intel_arch_lbr;
  bool intel_vmx;
  bool intel_waitpkg;
  bool intel_pdcm;
  bool intel_bus_lock_detect;
  bool has_tsc_deadline;
  bool has_tsc_adjust;
  bool has_aperf_mperf;
  bool has_arch_caps;
  bool has_cet;
  bool has_rdtscp_or_rdpid;
  bool has_spec_ctrl;
  bool has_pred_cmd;
  bool has_epb;
  bool has_dts;
  bool has_ptm;
  bool has_eist;
  bool has_acpi;
  bool has_tm1;
  bool has_tm2;
  bool has_xtpr;
  bool has_ds;
  bool has_rtm;
  bool has_nx;
  bool has_turbo;
  bool has_hw_pstate;
  bool has_hwp;
  bool has_hwp_notify;
  bool has_hwp_activity_window;
  bool has_hwp_epp;
  bool has_hwp_pkg_req;
  bool has_cppc;
  bool host_svm_enabled;
  bool has_tsc_rate_msr;
  bool mwait_enabled;
  uint8_t hwp_min_perf;
  uint8_t hwp_eff_perf;
  uint8_t hwp_nom_perf;
  uint8_t hwp_max_perf;
  uint8_t cppc_min_perf;
  uint8_t cppc_low_nonlin_perf;
  uint8_t cppc_nom_perf;
  uint8_t cppc_max_perf;
  uint32_t therm_thresholds;
  uint64_t supported_xss;
  uint32_t intel_pmu_ver;
  uint32_t intel_pmu_gp_cnt;
  uint32_t intel_pmu_gp_width;
  uint32_t intel_pmu_fixed_cnt;
  uint32_t intel_pmu_fixed_width;
  uint32_t amd_pmu_gp_cnt;
  uint32_t intel_lbr_depth;
  uint32_t intel_arch_lbr_depth_mask;
  uint32_t intel_arch_lbr_max_depth;
  uint32_t intel_arch_lbr_caps_ebx;
  uint64_t arch_caps;
  uint64_t platform_info;
  uint64_t perf_caps;
  uint64_t amd_de_cfg;
  uint64_t mtrr_cap;
  uint64_t top_mem;
  uint64_t top_mem2;
  uint64_t mmio_conf_base;
  uint64_t microcode_rev;
  uint64_t platform_id;
  uint64_t nominal_mhz;
  uint64_t scaled_mhz;
  bool lstar_msr_virt;
  bool vcpu0_probed;
} MimeMsrVmConfig;

typedef struct MimeMsrVcpuState {
  uint64_t debugctl;
  uint64_t misc_enable;
  uint64_t power_ctl;
  uint64_t tsx_ctrl;
  uint64_t umwait_ctl;
  uint64_t vm_cr;
  uint64_t hsave_pa;
  uint64_t syscfg;
  uint64_t top_mem;
  uint64_t top_mem2;
  uint64_t mmio_conf_base;
  uint64_t pstate_ctl;
  uint64_t amd_cfg[16];
  uint64_t mperf_delta;
  uint64_t aperf_delta;
  uint64_t mperf_last_tsc;
  uint64_t aperf_accum;
  uint64_t aperf_last_cpu_ns;
  uint64_t aperf_last_mono_ns;
  uint64_t aperf_cached_num;
  uint64_t aperf_cached_den;
  uint64_t aperf_freq_ns;
  uint64_t lbr_tos;
  uint64_t lbr_last_rip;
  uint64_t lbr_from[32];
  uint64_t lbr_to[32];
  uint64_t lbr_info[32];
  uint8_t pmu_ver;
  uint8_t pmu_gp_cnt;
  uint8_t pmu_gp_width;
  uint8_t pmu_fixed_cnt;
  uint8_t pmu_fixed_width;
  uint8_t arch_lbr_depth_mask;
  uint8_t arch_lbr_max_depth;
  uint8_t arch_lbr_caps_ebx;
  uint64_t pmu_pmc[8];
  uint64_t pmu_evtsel[8];
  uint64_t pmu_fixed[4];
  uint64_t pmu_fixed_ctrl;
  uint64_t pmu_global_ctrl;
  uint64_t pmu_global_status;
  uint64_t pmu_last_tsc;
  uint64_t pmu_last_aperf;
  uint64_t arch_lbr_ctl;
  uint64_t arch_lbr_depth;
  uint64_t mtrr_def_type;
  uint64_t mtrr_var[16];
  uint64_t lstar;
  uint64_t cstar;
  uint64_t epb;
  uint64_t perf_ctl;
  uint64_t clock_mod;
  uint64_t therm_intr;
  uint64_t therm_status;
  uint64_t pkg_therm_status;
  uint64_t pkg_therm_intr;
  uint64_t ia32_xss;
  uint64_t hwp_pm_enable;
  uint64_t hwp_request_pkg;
  uint64_t hwp_interrupt;
  uint64_t hwp_request;
  uint64_t hwp_ctl;
  uint64_t hwp_status;
  uint64_t cppc_enable;
  uint64_t cppc_req;
  uint64_t cppc_status;
  bool lstar_valid;
  bool cstar_valid;
  bool debugctl_hw_synced;
  bool tsc_offset_zero;
} MimeMsrVcpuState;

typedef struct MimeMsrFilterBitmaps {
  uint64_t low_r[128];
  uint64_t low_w[128];
  uint64_t hv_rw[64];
  uint64_t kvm_rw[1];
  uint64_t ext_r[8];
  uint64_t ext_w[8];
  uint64_t amd_r[128];
  uint64_t amd_w[128];
} MimeMsrFilterBitmaps;

typedef struct MimeMsrSyncOps {
  void *ctx;
  bool (*get_msr)(void *ctx, uint32_t idx, uint64_t *out);
  bool (*set_msr)(void *ctx, uint32_t idx, uint64_t val);
  uint64_t (*read_tsc)(void *ctx);
  uint64_t (*read_aperf)(void *ctx, uint64_t tsc);
  uint64_t (*read_rip)(void *ctx);
  bool (*read_branch)(void *ctx, uint64_t *from_out, uint64_t *to_out);
  bool (*hv_read)(void *ctx, uint32_t idx, uint64_t *out);
  bool (*hv_write)(void *ctx, uint32_t idx, uint64_t val);
  bool (*exec_trap_redirect)(void *ctx, bool is_lstar, uint64_t guest_va,
                             uint64_t *hw_out);
  uint8_t (*active_virt_bits)(void *ctx);
} MimeMsrSyncOps;

static inline bool mime_cpu_vendor_is_amd_like(MimeCpuVendor v)
{
  return v == MIME_CPU_VENDOR_AMD || v == MIME_CPU_VENDOR_HYGON;
}

static inline bool mime_cpu_vendor_is_intel_like(MimeCpuVendor v)
{
  return v == MIME_CPU_VENDOR_INTEL || v == MIME_CPU_VENDOR_ZHAOXIN;
}

MimeCpuVendor mime_cpu_vendor_from_string(const char *vendor);
MimeCpuVendor mime_cpu_detect_host_vendor(void);

bool mime_msr_is_canonical(uint64_t val, uint8_t virt_bits);
bool mime_msr_is_valid_mem_type(uint8_t type);
uint64_t mime_msr_derive_intel_misc_enable(const MimeMsrVmConfig *cfg);

MimeMsrAction mime_msr_classify(const MimeMsrVmConfig *cfg, bool hv_vbs_active,
                                uint32_t idx, bool is_write);

void mime_msr_build_filter_bitmaps(const MimeMsrVmConfig *cfg,
                                   bool hv_vbs_active,
                                   const uint32_t *kvm_msrs,
                                   uint32_t kvm_msr_count,
                                   MimeMsrFilterBitmaps *out);

void mime_msr_init_vcpu_state_pure(const MimeMsrVmConfig *cfg,
                                   MimeMsrVcpuState *st);

bool mime_msr_access_pure(const MimeMsrVmConfig *cfg, bool hv_vbs_active,
                          MimeMsrVcpuState *st, const MimeMsrSyncOps *ops,
                          uint32_t idx, bool is_write, uint64_t *data);

bool mime_msr_init_vm(MimeVm *vm, const struct kvm_cpuid2 *cpuid,
                      uint64_t phys_ram, bool umsr_ok, bool enable_pmu,
                      bool kvm_has_pmu, bool emulate_intel_pmu, bool intel_vmx,
                      bool intel_waitpkg, bool intel_arch_lbr,
                      bool emulate_intel_arch_lbr, bool host_svm_enabled,
                      bool mwait_enabled);

bool mime_msr_init_vcpu(MimeVcpu *vcpu, const struct kvm_cpuid2 *cpuid);
void mime_msr_handle(MimeVcpu *vcpu, bool is_write);

#endif
