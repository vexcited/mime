/* VM monitor using Hypervisor.framework on macOS and KVM on Linux. */
#ifndef MIME_VMM_H
#define MIME_VMM_H

#include "../mime_host.h"
#include "../../include/mime/abi.h"
#ifdef __linux__
#include "../linux/msr.h"
#endif

#include <pthread.h>
#include <sys/stat.h>
#include <time.h>

#define MIME_VMM_MAX_VCPUS 64
#define MIME_VMM_FALLBACK_RAM (4ull << 30)
#ifdef __x86_64__
#define MIME_VMM_MAX_RAM (MIME_ROM_BASE - MIME_RAM_BASE)
#else
#define MIME_VMM_MAX_RAM (MIME_WINDOW_BASE - MIME_RAM_BASE)
#endif

/* physical layout used by the loader at the start of guest ram. */
#define MIME_LAYOUT_SHARED 0x0000ull
#define MIME_LAYOUT_BOOT_INFO 0x1000ull
#define MIME_LAYOUT_SBKEYS 0x10000ull
#define MIME_LAYOUT_SBKEYS_MAX 0x40000ull
#define MIME_LAYOUT_WBCL 0x50000ull
#define MIME_LAYOUT_WBCL_MAX 0x40000ull
#define MIME_LAYOUT_BOOT_STACK 0x100000ull
#define MIME_LAYOUT_BOOT_STACK_SIZE 0x10000ull
/* the host's firmware, in the gap between the boot stack and the kernel at 0x200000. */
#define MIME_LAYOUT_FIRMWARE 0x110000ull
#ifdef __x86_64__
#define MIME_LAYOUT_KERNEL 0x600000ull
#else
#define MIME_LAYOUT_KERNEL 0x200000ull
#endif
_Static_assert(MIME_LAYOUT_FIRMWARE + MIME_FIRMWARE_MAX <= MIME_LAYOUT_KERNEL,
               "firmware region overlaps kernel");
_Static_assert(MIME_LAYOUT_BOOT_INFO + sizeof(MimeBootInfo) <=
                 MIME_LAYOUT_SBKEYS,
               "boot info overlaps the secure boot keys");

typedef struct MimeVm MimeVm;

/* the time fields of struct stat are named alike on both hosts. */
#ifdef __APPLE__
#define st_atim st_atimespec
#define st_mtim st_mtimespec
#define st_ctim st_ctimespec
#endif

/* host time zone and corresponding Windows registry name. */
bool mime_host_time_zone(char *out, size_t size);
const char *mime_windows_time_zone(const char *iana);

typedef struct MimeVcpu {
    MimeVm *vm;
    uint32_t index;
#ifdef __linux__
    int fd;
    struct kvm_run *run;
    volatile bool running; /* in KVM_RUN, where a signal kicks it out. */
    MimeMsrVcpuState msr;
    uint32_t host_cpu;
    uint32_t apic_id;
    uint32_t core_id;
    uint32_t cluster_id;
    uint32_t package_id;
    uint32_t node_id;
    uint32_t threads_per_core;
    uint32_t module_threads;
#else
    uint64_t handle; /* hv_vcpu_t */
    void *exit_info; /* hv_vcpu_exit_t */
    uint64_t vtimer_offset;
#endif
    pthread_t thread;
    /* where a secondary starts, set by MIME_HC_CPU_START. */
    bool started;
    uint64_t start_pc, start_x0, start_sp;
    /* the guest-visible microsoft hypervisor state of this processor. */
    uint64_t hv_assist_page;
    uint64_t hv_root_assist_page;
    uint64_t hv_npiep_config;
    uint64_t hv_scontrol;
    uint64_t hv_siefp;
    uint64_t hv_simp;
    uint64_t hv_sint[16];
    uint64_t hv_stimer_cfg[4];
    uint64_t hv_stimer_cnt[4];
    uint64_t hv_vp_runtime_ns;
    uint64_t hv_vp_entry_ns;
    uint64_t hv_tpr;
    uint64_t hv_icr;
    uint64_t hv_unhalted_timer_cfg;
    uint64_t hv_unhalted_timer_cnt;
    uint64_t hv_vsm_vina;
    uint64_t hv_vsm_vp_secure_cfg_vtl0;
    uint8_t hv_vtl_active;
    uint8_t hv_vtl_enabled_mask;
} MimeVcpu;

/* a queued control message waiting for MIME_HC_CTRL_RECV. */
typedef struct MimeCtrlNode {
    struct MimeCtrlNode *next;
    uint32_t size;
    uint8_t data[];
} MimeCtrlNode;

typedef struct MimeFsOldPath {
  struct MimeFsOldPath *next;
  char *path;
} MimeFsOldPath;

typedef struct MimeFsHandle {
    int fd;
    uint32_t volume;
    bool is_dir;
    bool is_user_profile;
    bool is_link;
    bool delete_on_close;
    char *host_path;
    MimeFsOldPath *old_paths; /* a request may still be reading these. */
    void *dir_entries; /* cached directory listing. */
    uint32_t dir_count;
    uint8_t frozen;        /* MIME_FS_TIME_* this handle no longer updates on its own. */
    bool no_access_update; /* reads leave the access time alone. */
    bool touch_failed;     /* the host refused to set the access time of this file. */
    int64_t touched_ns;    /* when this handle last set the access time. */
    int append_fd;         /* the file opened to append, once an append asked for it. */
    bool append_tried;
} MimeFsHandle;

/* the host page size: guest memory goes back to the host in these units. */
#ifdef __APPLE__
#define MIME_HOST_PAGE 0x4000u
#else
#define MIME_HOST_PAGE 0x1000u
#endif

/* guest physical memory filled on first touch, see lazy.c. */
#define MIME_LAZY_PAGE 0x4000u   /* the host page size. */
#define MIME_LAZY_CHUNK 0x4000u /* filled per fault. */

typedef struct MimeLazyRegion {
    uint64_t ipa;
    uint64_t size;
    uint8_t *host;      /* anonymous memory behind the region. */
    int fd;             /* source file, owned, or -1. */
    const uint8_t *src; /* source memory when there is no file. */
    uint64_t src_size;
    uint64_t *filled; /* one bit per chunk. */
    uint64_t filled_bytes;
    uint64_t last_use;
} MimeLazyRegion;

/* guest file handles: chunks of slots made as the guest opens more files at once, up to a million. */
#define MIME_VMM_FS_CHUNK 4096
#define MIME_VMM_FS_CHUNKS 256
#define MIME_VMM_MAX_WINDOWS 1024
#define MIME_VMM_INPUT_QUEUE 1024

#ifdef __linux__
/* a host file mapped read only into the guest from the page cache, inside the memory slots over the window range. */
typedef struct MimeFileWindow {
    uint64_t ipa;
    uint64_t size;
    uint64_t id;       /* distinguishes later windows reusing this address. */
    int fd;            /* duplicated descriptor for detecting truncation, or -1. */
    int watch;         /* its inotify watch. */
    uint64_t lost_from; /* offset of the first replaced page, or size if none. */
} MimeFileWindow;
#endif

typedef struct MimeHvProtRange {
  uint64_t start_pfn;
  uint64_t page_count;
  uint32_t perms;
  uint32_t pad;
} MimeHvProtRange;

typedef struct MimeTpmCrb {
  uint64_t base;
  uint64_t ctrl_area;
  uint32_t intf_id;
  uint32_t intf_id_hi;
  uint32_t loc_state;
  uint32_t loc_sts[5];
  uint32_t active_loc;
  uint32_t ctrl_sts;
  uint32_t ctrl_cancel;
  uint32_t ctrl_start;
  uint32_t int_enable;
  uint32_t int_sts;
  uint32_t cmd_size;
  uint64_t cmd_addr;
  uint32_t rsp_size;
  uint64_t rsp_addr;
  uint32_t data_cap; /* bytes of the buffer behind ctrl_area, fixed at init. */
  uint8_t data[0x0F80];
  bool initialized;
} MimeTpmCrb;

typedef struct MimeTpmPcrBank {
  uint16_t alg_id;
  uint16_t digest_size;
  uint8_t values[24][64];
} MimeTpmPcrBank;

typedef struct MimeTpmPcrs {
  bool valid;
  uint32_t bank_count;
  uint32_t update_counter;
  MimeTpmPcrBank banks[4];
} MimeTpmPcrs;

#define MIME_TPM_OBJECTS 32u

/* a transient object of the guest, saved out of the host tpm when idle. */
typedef struct MimeTpmObject {
  bool used;
  bool resident;
  uint32_t live;
  uint32_t context_len;
  uint64_t last_use;
  uint8_t context[4096 - 10];
} MimeTpmObject;

typedef struct MimePitChan {
  uint16_t reload;
  uint16_t latch;
  uint8_t mode;
  uint8_t access;
  uint8_t read_hi;
  uint8_t write_hi;
  bool latched;
  bool active;
  uint64_t start_ns;
} MimePitChan;

struct MimeVm {
    const MimePaths *paths;
    uint8_t *ram;
    uint64_t ram_size;
    uint64_t phys_ram_size;
    MimeBootInfo *boot;
    void *firmware; /* MimeFirmware read from this machine, copied into ram and freed, zero without one. */
    size_t firmware_size;
    MimeSharedPage *shared;
    uint64_t kernel_entry;
    uint64_t kernel_text_start;
    uint64_t kernel_text_end;
    uint64_t boot_stack_top;
    uint32_t irq_intid;
    uint32_t vcpu_count;
    MimeVcpu vcpus[MIME_VMM_MAX_VCPUS];
#ifdef __linux__
    int kvm_fd;
    int vm_fd;
    int irq_fd; /* eventfd raising the host interrupt through KVM's irqfd. */
    uint32_t next_slot;
    uint32_t free_slots[MIME_VMM_MAX_WINDOWS];
    uint32_t free_slot_count;
    uint64_t tsc_hz;
    uint64_t host_tsc_hz;
    uint32_t tsc_target_khz;
    bool tsc_scaled;
    bool huge_pages; /* RAM is backed by transparent huge pages. */
    bool sync_sregs;
    uint32_t max_apic_id;
    uint32_t nodes_per_pkg;
    uint32_t pkg_count;
    uint32_t cores_per_pkg;
    uint32_t logical_per_pkg;
    bool has_module_level;
    uint32_t module_shift;
    uint64_t physmap_base;
    uint64_t pci_mmio_floor;
    uint64_t low_base_phys;
    uint64_t low_base_size;
    uint64_t low_ram_base;
    uint64_t low_ram_size;
    uint64_t acpi_reclaim_base;
    uint64_t acpi_reclaim_size;
    uint64_t acpi_rsdp_phys;
    uint64_t acpi_smbios_phys;
    uint32_t acpi_smbios_size;
    uint8_t acpi_smbios_major;
    uint8_t acpi_smbios_minor;
    uint8_t acpi_smbios_revision;
    uint8_t acpi_smbios_pad;
#endif
    /* the framework fixes the topology once a vCPU runs: every one is created before the first runs. */
    pthread_cond_t vcpu_cond;
    uint32_t vcpus_created;

    pthread_mutex_t lock;
    volatile bool stopping;
    volatile bool halted;
    int exit_code;
    volatile bool guest_ready;
    volatile bool restart; /* the guest asked to be started again once stopped. */
    char restart_by[17];   /* image name of the program that asked. */

    MimeCtrlNode *ctrl_head, *ctrl_tail;

    MimeInputEvent input[MIME_VMM_INPUT_QUEUE];
    uint32_t input_head, input_tail;

    pthread_mutex_t fs_lock;
    pthread_mutex_t window_lock; /* separate Linux window lock for slow memory map changes. */
    int tpm_fd;
    pthread_mutex_t tpm_lock;
    MimeTpmCrb tpm_crb;
    MimeTpmPcrs tpm_pcrs;
    MimeTpmObject tpm_objects[MIME_TPM_OBJECTS];
    uint64_t tpm_object_clock;
    uint64_t hpet_base;
    uint64_t hpet_start_ns;
    uint64_t hpet_gen_conf;
    uint64_t hpet_counter_base;
    uint64_t hpet_int_status;
    uint32_t hpet_block_id;
    uint32_t hpet_period_fs;
    uint64_t hpet_freq_hz;
    uint16_t pm_tmr_port;
    bool pm_tmr_32bit;
    uint64_t pm_tmr_start_ns;
    uint32_t ioapic_count;
    uint64_t ioapic_bases[4];
    uint32_t ioapic_sels[4];
    uint32_t ioapic_ids[4];
    uint32_t ioapic_redir[4][48];
    uint32_t iommu_count;
    uint64_t iommu_bases[4];
    bool iommu_is_amd[4];
    uint8_t iommu_dmar_haw;
    uint8_t cmos_idx[2];
    uint8_t cmos_ram[256];
    MimePitChan pit_ch[3];
    uint8_t port61;
    bool bios_rom_ready;
    uint8_t bios_rom[0x20000];
#ifdef __linux__
    uint8_t *bios_rom_slot;
    uint8_t *low_bda_slot;
    uint8_t *low_base_slot;
    uint8_t *low_ram_slot;
    uint8_t *acpi_reclaim_slot;
#endif
    MimeFsHandle **fs_handles[MIME_VMM_FS_CHUNKS];
    uint32_t fs_handle_slots; /* in the chunks made so far. */
    uint32_t fs_handle_next;  /* where the search for a free slot starts. */
#ifdef __linux__
    MimeFileWindow windows[MIME_VMM_MAX_WINDOWS]; /* host files of MIME_HC_FS_MAP, sorted by ipa. */
#else
    MimeLazyRegion rom;
    MimeLazyRegion windows[MIME_VMM_MAX_WINDOWS]; /* host files of MIME_HC_FS_MAP, sorted by ipa. */
#endif
#ifdef __linux__
    uint8_t *window_host;        /* the host addresses behind the window range, files are mapped over them. */
    uint64_t window_registered;  /* bytes of the range from its start that have memory slots. */
#endif
    uint32_t window_count;
    uint64_t window_bytes; /* filled bytes of every window. */
    uint64_t window_clock;
    uint64_t memory_released; /* bytes of free guest pages the guest reported and the host dropped. */

    char host_root_label[8];

    struct MimePciBus *pci; /* the host's pci functions as the guest sees them, see pci.h. */

    pthread_mutex_t hv_lock;
    bool hv_vbs_active;
    bool hv_host_iommu;
    bool hv_host_apicv;
    bool hv_host_pmu;
    bool hv_is_amd;
    uint8_t hv_host_virt_caps;
    uint8_t hv_phys_bits;
    uint64_t hv_guest_os_id;
    uint64_t hv_hypercall_msr;
    uint64_t hv_hypercall_gpa;
    bool hv_hypercall_trap_active;
    uint8_t *hv_hypercall_shadow;
    uint64_t hv_reference_tsc;
    uint64_t hv_crash_ctl;
    uint64_t hv_crash[5];
    uint64_t hv_reenlightenment_ctl;
    uint64_t hv_tsc_emulation_ctl;
    uint64_t hv_tsc_emulation_status;
    uint64_t hv_tsc_invariant_ctl;
    uint64_t hv_stats_pages[4];
    uint64_t hv_syndbg[6];
    uint64_t hv_boot_ns;
    uint64_t hv_boot_host_tsc;
    uint64_t hv_now_floor;
    uint64_t hv_cpu_mgmt_ver;
    uint64_t hv_vsm_partition_cfg;
    uint64_t hv_vsm_enabled_vtls;
    uint64_t hv_vsm_mbec_vtls;
    uint64_t hv_isolation_state;
    MimeHvProtRange *hv_prot_ranges;
    uint32_t hv_prot_count;
    uint32_t hv_prot_cap;
    uint64_t hv_kernel_text_start;
    uint64_t hv_kernel_text_end;
    uint64_t hv_kernel_text_phys_start;
    uint64_t hv_kernel_text_phys_end;
    bool hv_kernel_text_locked;

#ifdef __linux__
    MimeMsrVmConfig msr_cfg;
    pthread_mutex_t exec_trap_lock;
    pthread_cond_t exec_trap_cond;
    volatile uint32_t exec_trap_park_req;
    volatile bool exec_trap_active;
    bool lstar_msr_virt;
    uint64_t exec_trap_lstar_va;
    uint64_t exec_trap_lstar_target;
    uint64_t exec_trap_cstar_va;
    uint64_t exec_trap_cstar_target;
    uint32_t exec_trap_page_count;
    uint64_t exec_trap_gpa[MIME_EXEC_TRAP_MAX_PAGES];
    uint8_t *exec_trap_shadow;
    uint64_t exec_trap_va_min;
    uint64_t exec_trap_va_max;
    uint32_t exec_trap_entry_count;
    MimeExecTrapEntry exec_trap_entries[MIME_EXEC_TRAP_MAX_ENTRIES];
    uint16_t exec_trap_hash[1024];
#endif
};

/* fs_lock held, index below fs_handle_slots. */
static inline MimeFsHandle **mime_fs_handle_slot(MimeVm *vm, uint32_t index)
{
    return &vm->fs_handles[index / MIME_VMM_FS_CHUNK][index % MIME_VMM_FS_CHUNK];
}

/* machine.c, shared by every host. */
uint64_t mime_unix_to_filetime(struct timespec ts);
bool mime_vm_init_boot(MimeVm *vm);
void mime_vm_publish_acpi_reclaim(MimeVm *vm);
void mime_vm_record_kernel_text(MimeVm *vm);
void mime_tpm_crb_init(MimeVm *vm);
bool mime_tpm_mmio(MimeVm *vm, uint64_t addr, uint32_t len, bool write,
                   uint8_t *data);
void mime_wbcl_hash(uint16_t alg_id, uint16_t alg_size, const uint8_t *data,
                    size_t len, uint8_t *out);
bool mime_wbcl_replay_pcrs(const uint8_t *wbcl, size_t wbcl_len,
                           MimeTpmPcrs *out);
void mime_firmware_patch_smbios_speed(uint8_t *dmi, size_t dmi_len,
                                      uint16_t speed_mhz);
void mime_platform_timers_init(MimeVm *vm);
bool mime_platform_mmio(MimeVm *vm, uint64_t addr, uint32_t len, bool write,
                        uint8_t *data);
bool mime_platform_io(MimeVm *vm, uint16_t port, uint32_t size, bool write,
                      uint8_t *data);
/* the guest's boot record, see MIME_HC_BOOT_STATUS. */
void mime_vm_boot_status(MimeVm *vm, uint64_t what, const char *key, size_t length);

/* vm.c on macOS, linux/kvm.c on linux. */
void mime_host_volume_label(char *out, size_t size);
void mime_host_drive_info(const char *path, MimeBootDrive *out);
void mime_host_sb_vars(uint8_t *ram, uint64_t ram_base,
                       MimeBootEfiVar out[MIME_BOOT_EFI_VARS]);
void mime_host_tpm_wbcl(uint8_t *ram, uint64_t ram_base, MimeBootInfo *boot);
void mime_host_uefi_state(MimeBootInfo *boot);
uint32_t mime_host_gpu_pci(MimeBootGpu *gpus, uint32_t *vendors);
/* sleeps while the guest word at host address word holds value, at most timeout_ns; wakes every sleeper. */
void mime_host_wait_word(uint32_t *word, uint32_t value, uint64_t timeout_ns);
void mime_host_wake_word(uint32_t *word);
void mime_host_wake_word_one(uint32_t *word);
uint64_t mime_vm_default_ram(void);
/* tpm_fd is an open host /dev/tpmrm0, or -1. */
bool mime_vm_create(MimeVm *vm, const MimePaths *paths, uint64_t ram_size,
                    int tpm_fd);
bool mime_vm_start(MimeVm *vm);
void mime_vm_request_stop(MimeVm *vm, int exit_code);
void mime_vm_destroy(MimeVm *vm);
/* releases host references to guest memory after the machine stops. */
void mime_vm_shutdown(MimeVm *vm);
void *mime_vm_phys(MimeVm *vm, uint64_t pa, uint64_t len);
void *mime_vm_phys_write(MimeVm *vm, uint64_t pa, uint64_t len);
void mime_vm_discard(MimeVm *vm, uint64_t pa, uint64_t len);
void mime_vm_advise(MimeVm *vm, uint64_t pa, uint64_t len, uint32_t advice);
#ifdef __linux__
bool mime_kvm_prefault(MimeVm *vm, uint64_t gpa, uint64_t size);
#endif
void mime_vm_raise_irq(MimeVm *vm, uint32_t bits);
/* starts the thread that asks the guest for memory back when the host runs short; linux/memory.c, nothing on macOS. */
void mime_memory_monitor_start(MimeVm *vm);
/* Only files selected for this boot have a descriptor. */
bool mime_genuine_open_all(MimeVm *vm);
int mime_genuine_dup(uint32_t index, char *path, size_t size);
/* host memory for guest RAM it has not used yet: what the host grants of want bytes, and what it could still grant. */
uint64_t mime_memory_grant(MimeVm *vm, uint64_t want);
/* clears the bytes of the runs no huge page backs and counts the others. */
uint32_t mime_memory_whole(MimeVm *vm, MimeReportRun *runs, uint32_t count,
                           bool make);
void mime_memory_publish(MimeVm *vm);
/* what the host process itself may still allocate before the desktop's floor or its cgroup's limit. */
uint64_t mime_memory_room(void);
/* the same for memory the kernel may swap out, which takes half of the free swap as guest RAM does. */
uint64_t mime_memory_pageable_room(void);
/* the memory of a host of total bytes no grant takes, left for the desktop. */
uint64_t mime_memory_floor(uint64_t total);
void mime_vm_queue_ctrl(MimeVm *vm, const void *msg, uint32_t size);
void mime_vm_queue_input(MimeVm *vm, const MimeInputEvent *ev);

/* loader.c */
bool mime_vm_load_kernel(MimeVm *vm);

/* vcpu.c */
bool mime_vcpu_start(MimeVcpu *vcpu);
void mime_vcpu_kick(MimeVcpu *vcpu);
/* Host thread wake primitive signalled by host or caller-gated guest I/O. */
typedef struct MimeWake MimeWake;
MimeWake *mime_wake_create_port(MimeVm *vm, uint16_t port, uint32_t number);
MimeWake *mime_wake_create(MimeVm *vm, uint32_t number);
void mime_wake_destroy(MimeVm *vm, MimeWake *wake);
void mime_wake_signal(MimeWake *wake);
/* false when the time ran out with no wake. */
bool mime_wake_wait(MimeWake *wake, uint32_t milliseconds);
void mime_vcpu_request_dump(MimeVm *vm);
bool mime_vcpu_start_secondary(MimeVm *vm, uint32_t index, uint64_t pc, uint64_t x0, uint64_t sp);

/* hcall.c */
void mime_hcall_dispatch(MimeVcpu *vcpu, uint64_t regs[8]);
void mime_hv_init(MimeVm *vm);
void mime_hv_destroy(MimeVm *vm);
void mime_hv_cpuid_leaf(MimeVm *vm, uint32_t leaf, uint32_t out[4]);
bool mime_hv_msr_read(MimeVcpu *vcpu, uint32_t idx, uint64_t *val);
bool mime_hv_msr_write(MimeVcpu *vcpu, uint32_t idx, uint64_t val);
void mime_hv_dispatch(MimeVcpu *vcpu, bool legacy, uint64_t regs[18]);
void mime_hv_dispatch_x64(MimeVcpu *vcpu, uint64_t control,
                          uint64_t *rdx_io, uint64_t *r8_io,
                          uint8_t xmm[6][16], bool *xmm_dirty,
                          uint64_t *rax_out);
bool mime_hv_is_gpa_protected(MimeVm *vm, uint64_t gpa, uint64_t len);
bool mime_vm_vtl_protect(MimeVm *vm, uint64_t gpa, uint64_t len,
                         bool writable);
bool mime_vcpu_get_cr3(MimeVcpu *vcpu, uint64_t *cr3_out);
#ifdef __linux__
bool mime_vcpu_vtl_call_allowed(MimeVcpu *vcpu);
bool mime_vm_hv_hypercall_transition(MimeVm *vm, uint64_t new_gpa,
                                     uint64_t old_gpa, bool old_vtl_protected);
bool mime_vm_exec_trap_install(MimeVm *vm, uint64_t cfg_gpa, uint64_t cfg_len);
bool mime_vm_is_exec_trap_gpa(MimeVm *vm, uint64_t gpa, uint64_t len);
const uint8_t *mime_vm_exec_trap_shadow(MimeVm *vm, uint64_t gpa, uint64_t len);
#endif
#ifndef __linux__
uint64_t mime_vcpu_sysreg(MimeVcpu *vcpu, uint32_t reg);
#endif

/* fs.c */
uint64_t mime_fs_hcall(MimeVm *vm, uint64_t nr, uint64_t regs[8]);
/* fsdrives.c, the host drives the guest has as letters, followed while the machine runs. */
void mime_fs_drives_start(MimeVm *vm);
void mime_fs_drives_stop(void);
bool mime_fs_volume_root(MimeVm *vm, uint32_t volume, char *out, size_t size);
uint64_t mime_fs_drives(MimeVm *vm, uint64_t pa, uint64_t capacity, uint64_t *count);
/* the host directory of a drive letter of the guest. */
bool mime_fs_letter_root(MimeVm *vm, char letter, char *out, size_t size);
/* the letter of the host drive a host path is on and the length of its mount point, 0 when it is on none. */
char mime_fs_drive_of(const char *host, size_t *root_length);
/* catindex.c, the digests of the catalogs of C:, read ahead at the start. */
void mime_catalog_index_start(MimeVm *vm);
uint64_t mime_catalog_index_read(MimeVm *vm, uint64_t offset, uint64_t pa,
                                 uint64_t length, uint64_t *done);
void mime_catalog_stamp(const MimePaths *paths, uint8_t stamp[static 32]);
/* signatures.c, what the guest found out about the signatures of files. */
void mime_signatures_start(MimeVm *vm);
uint64_t mime_signature(MimeVm *vm, uint64_t handle, uint64_t pa, bool done);
void mime_signatures_save(MimeVm *vm);
/* fslink.c, hard links and ids. */
uint64_t mime_fs_link(MimeVm *vm, MimeFsHandle *src, MimeFsHandle *dir, const char *leaf, uint32_t flags,
                      uint64_t *links);
uint64_t mime_fs_links(MimeVm *vm, MimeFsHandle *file, uint64_t pa, uint64_t capacity, uint64_t *needed);
bool mime_fs_path_of_id(MimeVm *vm, uint32_t volume, const uint16_t *id, uint32_t chars, char *out, size_t size);
uint32_t mime_fs_guest_name(MimeVm *vm, uint32_t volume, const char *host, uint16_t *out, size_t capacity);
bool mime_fs_find_entry(const char *dir, const char *leaf, char *found, size_t size);
MimeFsHandle *mime_fs_handle(MimeVm *vm, uint64_t h);
/* fs_lock held. */
void mime_fs_handle_moved(MimeFsHandle *fh, const char *path);
/* fsreparse.c, symbolic links and junctions. */
int mime_fs_find_link(const char *path, size_t root_length, bool last_is_the_file, size_t *through);
uint32_t mime_fs_guest_prefix(const uint16_t *path, uint32_t chars, int component);
bool mime_fs_link_read(MimeVm *vm, const char *link, MimeFsReparse *r);
bool mime_fs_link_kind(const char *link, uint32_t *tag, bool *directory);
int mime_fs_open_link(const char *path);
uint64_t mime_fs_reparse_set(MimeVm *vm, MimeFsHandle *fh, uint64_t pa);
uint64_t mime_fs_reparse_get(MimeVm *vm, MimeFsHandle *fh, uint64_t pa);
uint64_t mime_fs_reparse_delete(MimeVm *vm, MimeFsHandle *fh, uint32_t expected);
uint64_t mime_fs_status_of(int err);
void mime_fs_match_case(char *path, size_t root_length);

/* fstimes.c, the creation and change times a file keeps for windows. */
typedef struct MimeFsStat {
    struct stat st;
    struct timespec birth; /* the host's own birth time, where it has one. */
    bool has_birth;
} MimeFsStat;
typedef struct MimeFsTimes {
    uint64_t creation, access, write, change; /* filetimes. */
    /* the attributes of windows the host has no place for, when the guest set them: MIME_FS_KEPT_ATTRIBUTES. */
    uint32_t attributes;
    bool has_attributes;
} MimeFsTimes;
/*
 * hidden, system, archive, temporary, offline, not content indexed and no scrub data, which are the ones windows lets
 * a program set, read only for a directory, and sparse, which only FSCTL_SET_SPARSE changes. the read only of a file
 * is the host's permission to write it.
 */
#define MIME_FS_KEPT_ATTRIBUTES 0x23327u
uint64_t mime_fs_now(void);
int mime_fs_stat(const char *path, MimeFsStat *out);
int mime_fs_fstat(int fd, MimeFsStat *out);
/* the same of a link itself and not of what it points to. */
int mime_fs_lstat(const char *path, MimeFsStat *out);
int mime_fs_lstat_at(int dirfd, const char *name, MimeFsStat *out);
void mime_fs_times(const char *path, int fd, const MimeFsStat *s, MimeFsTimes *t);
/* a file made by the guest: the creation time is now, kept apart where the host has no birth time. */
void mime_fs_times_created(const char *path, int fd, const MimeFsStat *s);
/* the creation and change times the guest sets, or NULL to leave them as they are. */
void mime_fs_times_set(const char *path, int fd, const uint64_t *creation, const uint64_t *change);
/* the attributes among MIME_FS_KEPT_ATTRIBUTES the guest gives the file, kept with its times. */
void mime_fs_attributes_set(const char *path, int fd, uint32_t attributes);
/* the file changed in a way the host's write time does not show: its change time is now. */
void mime_fs_times_changed(const char *path, int fd);
/* the file is gone, with the times kept in memory for it. */
void mime_fs_times_forget(const struct stat *st);
/* sets the access time to now, at most once a second for a handle unless force is set. */
void mime_fs_touch_access(MimeFsHandle *fh, bool force);
/* a file that lost its name can give its creation time to a new file of that name for a short while. */
void mime_fs_tunnel_add(const char *path, uint64_t creation);
bool mime_fs_tunnel_take(const char *path, uint64_t *creation);
/* Linux directory notifications from host programs; see fswatch.c. */
enum {
    MIME_FSWATCH_CREATE,
    MIME_FSWATCH_REMOVE,
    MIME_FSWATCH_MOVE_FROM,
    MIME_FSWATCH_MOVE_TO,
    MIME_FSWATCH_MODIFY,
    MIME_FSWATCH_UNDO_CREATE,
    MIME_FSWATCH_UNDO_REMOVE,
    MIME_FSWATCH_UNDO_MOVE,
};
uint64_t mime_fswatch_add(MimeVm *vm, const char *path, uint32_t id, uint32_t filter, bool tree);
void mime_fswatch_remove(uint32_t id);
uint64_t mime_fswatch_fetch(MimeVm *vm, uint64_t pa, uint64_t capacity, uint64_t *bytes);
/* records an imminent guest change to suppress its host notification echo. */
void mime_fswatch_self(const char *path, int kind);
void mime_fswatch_stop(void);
/*
 * case-insensitive name comparison and directory spelling lookup. *known is false if the directory could not
 * be queried and must be read.
 */
bool mime_names_same(const char *a, const char *b);
bool mime_dir_spelling(const char *dir, const char *component, char *spelling, bool *known);
void mime_fs_close_all(MimeVm *vm);
bool mime_fs_lazy_fault(MimeVm *vm, uint64_t ipa);

/* window.c, with fs_lock held: host files mapped into the guest. */
uint64_t mime_window_map(MimeVm *vm, int fd, bool writable, uint64_t *ipa_out);
uint64_t mime_window_unmap(MimeVm *vm, uint64_t ipa);
void mime_window_unmap_all(MimeVm *vm);
#ifdef __linux__
void mime_window_warm(MimeVm *vm, uint64_t ipa);
/* maps the pages into the tables of the guest in the background. */
void mime_window_prefault(MimeVm *vm, uint64_t ipa, uint64_t size);
/* takes the host addresses behind the range, under window_lock. */
bool mime_window_reserve(MimeVm *vm);
/* reports pages lost to host file changes before releasing them. */
uint64_t mime_window_lost(MimeVm *vm, uint64_t pa);
/* the fatal signal handler, for a bus error on a window: the page is replaced by zeros and true is returned. */
bool mime_window_bus_fault(void *address);
#endif

/* net.c */
uint64_t mime_net_hcall(MimeVm *vm, uint64_t nr, uint64_t regs[8]);
uint64_t mime_net_config(MimeVm *vm, uint64_t pa, uint64_t size, uint64_t *value);
void mime_net_close_all(void);
/* offline, the guest reaches loopback alone and its connections to other hosts are aborted. */
void mime_net_set_offline(bool offline);
bool mime_net_offline(void);
#ifdef __linux__
int mime_net_bind_helper(int argc, char **argv);
void mime_net_set_bind_fd(int fd);
int mime_net_take_bind_fd(void);
int mime_net_privileged_bind(int fd, const void *addr, uint32_t addrlen, bool stream, uint32_t pid,
                             const char *process);
void mime_net_privileged_bind_shutdown(void);
#endif

/* lazy.c */
bool mime_lazy_init(MimeLazyRegion *r, uint64_t ipa, uint64_t size, int fd, const void *src, uint64_t src_size);
bool mime_lazy_contains(const MimeLazyRegion *r, uint64_t ipa);
bool mime_lazy_fill(MimeLazyRegion *r, uint64_t ipa);
void mime_lazy_drop(MimeLazyRegion *r);
void mime_lazy_free(MimeLazyRegion *r);

/* daemon.c, events emitted by the guest. */
void mime_daemon_guest_event(MimeVm *vm, const MimeCtrlHeader *msg);
void mime_daemon_guest_halted(MimeVm *vm, int exit_code);

#endif
