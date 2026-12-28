/*
 * x64 KVM backend with split irqchip. local APICs, timers, IPIs and HLT never leave the kernel. host interrupts use
 * an irqfd routed as MSI; port-write hypercalls exchange registers through kvm_run.
 */
#include "msr.h"
#include "../vmm/vmm.h"
#include "../codec.h"
#include "../firmware.h"
#include "../vmm/pci.h"

#include "../rom.h"
#include "../audio/audio.h"
#include "../camera/camera.h"
#include "../gpu/gpu.h"
#include "../identity.h"

#include <mime/hyperv.h>

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <sched.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <linux/kvm.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <x86intrin.h>

#define KICK_SIGNAL SIGUSR2

/* newer kvm reports a triple fault before the processor state is reset. */
#ifndef KVM_EXIT_TRIPLE_FAULT
#define KVM_EXIT_TRIPLE_FAULT 18
#endif
#define IRQ_GSI 24 /* past the routes KVM keeps for a userspace ioapic, which mime has none of. */

#define CR0_PE (1ull << 0)
#define CR0_MP (1ull << 1)
#define CR0_ET (1ull << 4)
#define CR0_NE (1ull << 5)
#define CR0_WP (1ull << 16)
#define CR0_PG (1ull << 31)
#define CR4_PAE (1ull << 5)
#define CR4_OSFXSR (1ull << 9)
#define CR4_OSXMMEXCPT (1ull << 10)
#define EFER_SCE (1ull << 0)
#define EFER_LME (1ull << 8)
#define EFER_LMA (1ull << 10)
#define EFER_NXE (1ull << 11)

enum {
  SLOT_RAM = 0,
  SLOT_ROM = 1,
  SLOT_BIOS_ROM = 2,
  SLOT_LOW_BDA = 3,
  SLOT_LOW_BASE = 4,
  SLOT_LOW_RAM = 5,
  SLOT_ACPI_RECLAIM = 6,
  SLOT_FIRST_WINDOW = 7,
};

static int g_vcpu_mmap_size;
static size_t g_xsave_size = sizeof(struct kvm_xsave);
static struct kvm_cpuid2 *g_cpuid;
static uint32_t g_cpuid_room;
static MimeCpuVendor g_vendor;
static bool g_intel_vmx;
static bool g_intel_waitpkg;
static bool g_intel_arch_lbr;
static bool g_intel_hybrid;
static bool g_emulate_intel_pmu;
static bool g_emulate_amd_pmu;
static bool g_emulate_intel_arch_lbr;
static bool g_kvm_intel_pmu;
static bool g_kvm_arch_lbr;
static uint32_t g_kvm_cpuid_0a[4];
static uint32_t g_kvm_cpuid_1c[4];
static bool g_enable_pmu;
static bool g_xapic;
static bool g_mwaitx;
static bool g_mwait_enabled;
static bool g_host_svm_enabled;
static uint32_t g_threads_per_core = 1;
static uint32_t g_physical_cores = 1;
static uint32_t g_smt_shift;
static uint32_t g_pkg_shift;
static bool g_amd_pin_needed;
static uint32_t g_pkg_count = 1;
static uint32_t g_node_count = 1;
static uint64_t g_apic_hz;
static volatile bool g_dump_requested;
static int g_prefault_fd = -1;
static pthread_mutex_t g_prefault_lock = PTHREAD_MUTEX_INITIALIZER;

static bool vendor_is_intel(void)
{
  return g_vendor == MIME_CPU_VENDOR_INTEL;
}

static bool vendor_is_amd_like(void)
{
  return mime_cpu_vendor_is_amd_like(g_vendor);
}

static bool vendor_is_intel_like(void)
{
  return mime_cpu_vendor_is_intel_like(g_vendor);
}

static bool mount_source_dev(const char *target, dev_t *out);

static void unescape_udev_label(const char *src, char *out, size_t size)
{
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < size; i++) {
        if (src[i] == '\\' && src[i + 1] == 'x' && src[i + 2] && src[i + 3]) {
            unsigned int v = 0;
            if (sscanf(src + i + 2, "%2x", &v) == 1) {
                out[j++] = (char)v;
                i += 3;
                continue;
            }
        }
        out[j++] = src[i];
    }
    out[j] = 0;
}

void mime_host_volume_label(char *out, size_t size)
{
    if (!size)
        return;
    out[0] = 0;
    dev_t dev = 0;
    if (!mount_source_dev("/", &dev))
        return;
    DIR *d = opendir("/dev/disk/by-label");
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "/dev/disk/by-label/%s", e->d_name);
        struct stat st;
        if (stat(full, &st) == 0 && S_ISBLK(st.st_mode) && st.st_rdev == dev) {
            unescape_udev_label(e->d_name, out, size);
            break;
        }
    }
    closedir(d);
}

static bool read_sysfs_str(const char *path, char *out, size_t size)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    char buf[256];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return false;
    buf[n] = 0;
    char *s = buf;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    size_t len = strlen(s);
    while (len && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n'))
        s[--len] = 0;
    if (!len)
        return false;
    mime_strlcpy(out, s, size);
    return true;
}

static bool read_sysfs_u64(const char *path, int base, uint64_t *out)
{
    char buf[64];
    if (!read_sysfs_str(path, buf, sizeof(buf)))
        return false;
    char *end = nullptr;
    unsigned long long val = strtoull(buf, &end, base);
    if (end == buf)
        return false;
    *out = (uint64_t)val;
    return true;
}

static bool mount_source_dev(const char *target, dev_t *out)
{
    char resolved[PATH_MAX];
    if (!realpath(target, resolved))
        return false;
    FILE *f = fopen("/proc/self/mountinfo", "r");
    if (!f)
        return false;
    char line[4096], best_src[PATH_MAX] = {};
    size_t best_len = 0, target_len = strlen(resolved);
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        for (int field = 0; field < 4 && p; field++) {
            p = strchr(p, ' ');
            if (p)
                p++;
        }
        if (!p)
            continue;
        char *mp_end = strchr(p, ' ');
        if (!mp_end)
            continue;
        size_t mp_len = (size_t)(mp_end - p);
        if (mp_len > target_len || memcmp(resolved, p, mp_len) != 0)
            continue;
        if (mp_len > 1 && resolved[mp_len] != 0 && resolved[mp_len] != '/')
            continue;
        char *sep = strstr(mp_end, " - ");
        if (!sep)
            continue;
        char *fstype = sep + 3;
        char *src = strchr(fstype, ' ');
        if (!src)
            continue;
        src++;
        char *src_end = strchr(src, ' ');
        if (src_end)
            *src_end = 0;
        if (mp_len >= best_len && src[0] == '/') {
            best_len = mp_len;
            mime_strlcpy(best_src, src, sizeof(best_src));
        }
    }
    fclose(f);
    if (!best_src[0])
        return false;
    struct stat st;
    if (stat(best_src, &st) != 0 || !S_ISBLK(st.st_mode))
        return false;
    *out = st.st_rdev;
    return true;
}

static bool resolve_whole_disk(dev_t dev, char *sysdir, size_t size)
{
    char link[128], cur[PATH_MAX];
    snprintf(link, sizeof(link), "/sys/dev/block/%u:%u", major(dev), minor(dev));
    if (!realpath(link, cur))
        return false;
    for (int depth = 0; depth < 8; depth++) {
        char probe[PATH_MAX + 64];
        snprintf(probe, sizeof(probe), "%s/partition", cur);
        if (access(probe, F_OK) == 0) {
            char *slash = strrchr(cur, '/');
            if (!slash || slash == cur)
                break;
            *slash = 0;
            continue;
        }
        snprintf(probe, sizeof(probe), "%s/slaves", cur);
        DIR *d = opendir(probe);
        if (!d)
            break;
        char next[PATH_MAX] = {};
        struct dirent *e;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.')
                continue;
            char slave[PATH_MAX + 320];
            snprintf(slave, sizeof(slave), "%s/%s", probe, e->d_name);
            if (realpath(slave, next))
                break;
        }
        closedir(d);
        if (!next[0])
            break;
        mime_strlcpy(cur, next, sizeof(cur));
    }
    mime_strlcpy(sysdir, cur, size);
    return true;
}

static bool parse_eui(const char *text, uint8_t out[8])
{
    unsigned v[8];
    if (sscanf(text, "%2x %2x %2x %2x %2x %2x %2x %2x",
               &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) != 8)
        return false;
    for (int i = 0; i < 8; i++)
        out[i] = (uint8_t)v[i];
    return true;
}

static uint32_t millicelsius_to_kelvin(uint64_t mc)
{
    return mc ? (uint32_t)((mc + 500) / 1000 + 273) : 0;
}

static bool read_hwmon_dir(const char *hwdir, MimeBootDrive *out)
{
  char tp[PATH_MAX + 320];
  uint64_t v = 0;
  snprintf(tp, sizeof(tp), "%s/temp1_input", hwdir);
  if (!read_sysfs_u64(tp, 10, &v) || !v)
    return false;
  out->temp_kelvin = millicelsius_to_kelvin(v);
  snprintf(tp, sizeof(tp), "%s/temp1_max", hwdir);
  if (read_sysfs_u64(tp, 10, &v))
    out->wctemp_kelvin = millicelsius_to_kelvin(v);
  snprintf(tp, sizeof(tp), "%s/temp1_crit", hwdir);
  if (read_sysfs_u64(tp, 10, &v))
    out->cctemp_kelvin = millicelsius_to_kelvin(v);
  snprintf(tp, sizeof(tp), "%s/temp1_alarm", hwdir);
  if (read_sysfs_u64(tp, 10, &v))
    out->temp_alarm = v ? 1 : 0;
  snprintf(tp, sizeof(tp), "%s/temp2_input", hwdir);
  if (read_sysfs_u64(tp, 10, &v))
    out->temp_sensor1_kelvin = millicelsius_to_kelvin(v);
  snprintf(tp, sizeof(tp), "%s/temp3_input", hwdir);
  if (read_sysfs_u64(tp, 10, &v))
    out->temp_sensor2_kelvin = millicelsius_to_kelvin(v);
  return true;
}

static bool scan_hwmon_parent(const char *dir_path, MimeBootDrive *out)
{
  DIR *d = opendir(dir_path);
  if (!d)
    return false;
  struct dirent *e;
  bool found = false;
  while ((e = readdir(d))) {
    if (strncmp(e->d_name, "hwmon", 5) != 0 || !e->d_name[5])
      continue;
    char hwdir[PATH_MAX + 288];
    snprintf(hwdir, sizeof(hwdir), "%s/%s", dir_path, e->d_name);
    if (read_hwmon_dir(hwdir, out)) {
      found = true;
      break;
    }
  }
  closedir(d);
  return found;
}

static void read_drive_hwmon(const char *sysdir, MimeBootDrive *out)
{
  char devdir[PATH_MAX + 48];
  snprintf(devdir, sizeof(devdir), "%s/device", sysdir);
  if (scan_hwmon_parent(devdir, out))
    return;
  snprintf(devdir, sizeof(devdir), "%s/device/hwmon", sysdir);
  scan_hwmon_parent(devdir, out);
}

static uint8_t detect_bus_type(const char *sysdir, const char *base,
                               uint8_t is_nvme)
{
  if (is_nvme)
    return 0x11;
  if (strstr(sysdir, "/usb"))
    return 0x07;
  if (strstr(sysdir, "/mmc") || strncmp(base, "mmcblk", 6) == 0)
    return 0x0D;
  if (strstr(sysdir, "/ata"))
    return 0x0B;
  if (strstr(sysdir, "/virtio") || strncmp(base, "vd", 2) == 0)
    return 0x0B;
  if (strstr(sysdir, "/scsi") || strstr(sysdir, "/target"))
    return 0x01;
  return 0x0B;
}

static bool probe_by_id_serial(const char *sysdir, char *dst, size_t cap)
{
  char p[PATH_MAX + 64];
  char devtxt[32];
  unsigned maj = 0;
  unsigned min = 0;
  snprintf(p, sizeof(p), "%s/dev", sysdir);
  if (!read_sysfs_str(p, devtxt, sizeof(devtxt)) ||
      sscanf(devtxt, "%u:%u", &maj, &min) != 2)
    return false;
  dev_t target = makedev(maj, min);
  DIR *d = opendir("/dev/disk/by-id");
  if (!d)
    return false;
  bool found = false;
  struct dirent *e;
  while ((e = readdir(d))) {
    const char *name = e->d_name;
    if (name[0] == '.' || strstr(name, "-part"))
      continue;
    size_t plen = 0;
    bool is_virtio = false;
    bool is_nvme = false;
    if (strncmp(name, "nvme-", 5) == 0 && strncmp(name, "nvme-eui.", 9) != 0) {
      plen = 5;
      is_nvme = true;
    }
    else if (strncmp(name, "ata-", 4) == 0) {
      plen = 4;
    }
    else if (strncmp(name, "scsi-", 5) == 0) {
      plen = 5;
    }
    else if (strncmp(name, "usb-", 4) == 0) {
      plen = 4;
    }
    else if (strncmp(name, "virtio-", 7) == 0) {
      plen = 7;
      is_virtio = true;
    }
    else {
      continue;
    }
    char full[PATH_MAX];
    snprintf(full, sizeof(full), "/dev/disk/by-id/%s", name);
    struct stat st;
    if (stat(full, &st) != 0 || !S_ISBLK(st.st_mode) || st.st_rdev != target)
      continue;
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", name + plen);
    char *ser = buf;
    if (!is_virtio) {
      if (is_nvme) {
        char *u = strrchr(buf, '_');
        size_t tail_len = u ? strlen(u + 1) : 0;
        if (u && tail_len > 0 && tail_len <= 3) {
          bool all_digits = true;
          for (char *q = u + 1; *q; q++) {
            if (*q < '0' || *q > '9') {
              all_digits = false;
              break;
            }
          }
          if (all_digits && strchr(buf, '_') != u)
            *u = 0;
        }
      }
      char *sep = strrchr(buf, '_');
      if (!sep || !sep[1])
        continue;
      ser = sep + 1;
    }
    size_t slen = strlen(ser);
    if (slen < 4)
      continue;
    if (slen >= cap)
      slen = cap - 1;
    memcpy(dst, ser, slen);
    dst[slen] = 0;
    found = true;
    break;
  }
  closedir(d);
  return found;
}

static bool fill_drive_from_sysdir(const char *sysdir, MimeBootDrive *out)
{
  char p[PATH_MAX + 64];
  snprintf(p, sizeof(p), "%s/device/model", sysdir);
  if (!read_sysfs_str(p, out->model, sizeof(out->model))) {
    snprintf(p, sizeof(p), "%s/device/name", sysdir);
    if (!read_sysfs_str(p, out->model, sizeof(out->model)))
      return false;
  }
    snprintf(p, sizeof(p), "%s/device/serial", sysdir);
    if (!read_sysfs_str(p, out->serial, sizeof(out->serial))) {
        snprintf(p, sizeof(p), "%s/device/vpd_pg80", sysdir);
        int vfd = open(p, O_RDONLY | O_CLOEXEC);
        if (vfd >= 0) {
            uint8_t vpd[68];
            ssize_t vn = read(vfd, vpd, sizeof(vpd));
            close(vfd);
            if (vn > 4) {
                size_t len = (size_t)(vn - 4);
                size_t plen = ((size_t)vpd[2] << 8) | (size_t)vpd[3];
                if (plen < len)
                    len = plen;
                const char *s = (const char *)(vpd + 4);
                while (len && (*s == ' ' || *s == '\t' || *s == '\0')) {
                    s++;
                    len--;
                }
                while (len && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                               s[len - 1] == '\0' || s[len - 1] == '\r' ||
                               s[len - 1] == '\n'))
                    len--;
                if (len) {
                    if (len >= sizeof(out->serial))
                        len = sizeof(out->serial) - 1;
                    memcpy(out->serial, s, len);
                    out->serial[len] = 0;
                }
            }
        }
    }
    if (!out->serial[0])
      probe_by_id_serial(sysdir, out->serial, sizeof(out->serial));
    snprintf(p, sizeof(p), "%s/device/firmware_rev", sysdir);
    if (!read_sysfs_str(p, out->firmware, sizeof(out->firmware))) {
        snprintf(p, sizeof(p), "%s/device/rev", sysdir);
        read_sysfs_str(p, out->firmware, sizeof(out->firmware));
    }
    snprintf(p, sizeof(p), "%s/device/subsysnqn", sysdir);
    read_sysfs_str(p, out->subsysnqn, sizeof(out->subsysnqn));
    uint64_t val = 0;
    snprintf(p, sizeof(p), "%s/size", sysdir);
    if (read_sysfs_u64(p, 10, &val))
        out->size_bytes = val * 512ull;
    snprintf(p, sizeof(p), "%s/nuse", sysdir);
    if (read_sysfs_u64(p, 10, &val))
        out->nuse_blocks = val;
    snprintf(p, sizeof(p), "%s/queue/logical_block_size", sysdir);
    if (read_sysfs_u64(p, 10, &val) && val)
        out->sector_size = (uint32_t)val;
    snprintf(p, sizeof(p), "%s/queue/physical_block_size", sysdir);
    if (read_sysfs_u64(p, 10, &val) && val)
        out->physical_sector_size = (uint32_t)val;
    snprintf(p, sizeof(p), "%s/queue/rotational", sysdir);
    if (read_sysfs_u64(p, 10, &val))
        out->rotational = val ? 1 : 0;
    snprintf(p, sizeof(p), "%s/queue/discard_max_bytes", sysdir);
    if (read_sysfs_u64(p, 10, &val))
        out->trim_supported = val ? 1 : 0;
    const char *base = strrchr(sysdir, '/');
    base = base ? base + 1 : sysdir;
    snprintf(p, sizeof(p), "%s/device/transport", sysdir);
    out->is_nvme =
        (access(p, F_OK) == 0 || strncmp(base, "nvme", 4) == 0) ? 1 : 0;
    out->bus_type = detect_bus_type(sysdir, base, out->is_nvme);
    char walk_dir[PATH_MAX];
    char dev_link[PATH_MAX];
    snprintf(dev_link, sizeof(dev_link), "%s/device", sysdir);
    if (!realpath(dev_link, walk_dir) && !realpath(sysdir, walk_dir)) {
      mime_strlcpy(walk_dir, sysdir, sizeof(walk_dir));
    }
    for (int depth = 0; depth < 10 && (!out->vendor_id || !out->subsystem_vendor_id);
         depth++) {
      char vbuf[32] = {};
      if (!out->vendor_id) {
        snprintf(p, sizeof(p), "%s/vendor", walk_dir);
        if (read_sysfs_str(p, vbuf, sizeof(vbuf)) &&
            strncmp(vbuf, "0x", 2) == 0) {
          out->vendor_id = (uint16_t)strtoull(vbuf, nullptr, 16);
        }
      }
      if (!out->vendor_id) {
        snprintf(p, sizeof(p), "%s/idVendor", walk_dir);
        if (read_sysfs_u64(p, 16, &val) && val) {
          out->vendor_id = (uint16_t)val;
        }
      }
      if (!out->subsystem_vendor_id) {
        snprintf(p, sizeof(p), "%s/subsystem_vendor", walk_dir);
        if (read_sysfs_str(p, vbuf, sizeof(vbuf)) &&
            strncmp(vbuf, "0x", 2) == 0) {
          out->subsystem_vendor_id = (uint16_t)strtoull(vbuf, nullptr, 16);
        }
      }
      if (strcmp(walk_dir, "/sys/devices") == 0 || strcmp(walk_dir, "/") == 0) {
        break;
      }
      char *slash = strrchr(walk_dir, '/');
      if (!slash || slash == walk_dir) {
        break;
      }
      *slash = 0;
    }
    if (out->vendor_id && !out->subsystem_vendor_id) {
      out->subsystem_vendor_id = out->vendor_id;
    }
    snprintf(p, sizeof(p), "%s/device/cntlid", sysdir);
    if (read_sysfs_u64(p, 10, &val))
      out->cntlid = (uint16_t)val;
    char eui_buf[64];
    snprintf(p, sizeof(p), "%s/eui", sysdir);
    if (read_sysfs_str(p, eui_buf, sizeof(eui_buf)) &&
        parse_eui(eui_buf, out->eui))
      out->has_eui = 1;
    read_drive_hwmon(sysdir, out);
    return true;
}

static bool parse_guid_le(const char *text, uint8_t out[16])
{
    uint32_t d1 = 0, d2 = 0, d3 = 0, d4a = 0, d4b = 0, d4c = 0;
    if (sscanf(text, "%8x-%4x-%4x-%4x-%4x%8x", &d1, &d2, &d3, &d4a, &d4b, &d4c) != 6)
        return false;
    /* Windows GUID layout: Data1/Data2/Data3 little-endian, Data4 big-endian. */
    out[0] = (uint8_t)d1;
    out[1] = (uint8_t)(d1 >> 8);
    out[2] = (uint8_t)(d1 >> 16);
    out[3] = (uint8_t)(d1 >> 24);
    out[4] = (uint8_t)d2;
    out[5] = (uint8_t)(d2 >> 8);
    out[6] = (uint8_t)d3;
    out[7] = (uint8_t)(d3 >> 8);
    out[8] = (uint8_t)(d4a >> 8);
    out[9] = (uint8_t)d4a;
    out[10] = (uint8_t)(d4b >> 8);
    out[11] = (uint8_t)d4b;
    out[12] = (uint8_t)(d4c >> 24);
    out[13] = (uint8_t)(d4c >> 16);
    out[14] = (uint8_t)(d4c >> 8);
    out[15] = (uint8_t)d4c;
    return true;
}

static bool find_dev_uuid(dev_t dev, uint8_t out[16])
{
    static const char *const dirs[] = {"/dev/disk/by-partuuid", "/dev/disk/by-uuid"};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        DIR *d = opendir(dirs[i]);
        if (!d)
            continue;
        struct dirent *e;
        bool found = false;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.')
                continue;
            char full[PATH_MAX];
            snprintf(full, sizeof(full), "%s/%s", dirs[i], e->d_name);
            struct stat st;
            if (stat(full, &st) == 0 && S_ISBLK(st.st_mode) && st.st_rdev == dev && parse_guid_le(e->d_name, out)) {
                found = true;
                break;
            }
        }
        closedir(d);
        if (found)
            return true;
    }
    return false;
}

static bool scan_sys_block_drive(MimeBootDrive *out)
{
  DIR *d = opendir("/sys/block");
  if (!d)
    return false;
  char sysdir[PATH_MAX] = {};
  MimeBootDrive fallback = {};
  bool has_fallback = false;
  struct dirent *e;
  while ((e = readdir(d))) {
    if (e->d_name[0] == '.' || strncmp(e->d_name, "loop", 4) == 0 ||
        strncmp(e->d_name, "zram", 4) == 0 ||
        strncmp(e->d_name, "dm-", 3) == 0 ||
        strncmp(e->d_name, "ram", 3) == 0 ||
        strncmp(e->d_name, "sr", 2) == 0 ||
        strncmp(e->d_name, "nbd", 3) == 0 ||
        strncmp(e->d_name, "md", 2) == 0)
      continue;
    char blk[PATH_MAX];
    snprintf(blk, sizeof(blk), "/sys/block/%s", e->d_name);
    if (!realpath(blk, sysdir))
      continue;
    MimeBootDrive cand = {};
    if (!fill_drive_from_sysdir(sysdir, &cand))
      continue;
    if (cand.is_nvme) {
      *out = cand;
      closedir(d);
      return true;
    }
    if (!has_fallback) {
      fallback = cand;
      has_fallback = true;
    }
  }
  closedir(d);
  if (has_fallback) {
    *out = fallback;
    return true;
  }
  return false;
}

void mime_host_drive_info(const char *path, MimeBootDrive *out)
{
  memset(out, 0, sizeof(*out));
  dev_t root_dev = 0;
  if (mount_source_dev("/", &root_dev) &&
      find_dev_uuid(root_dev, out->host_part_uuid))
    out->has_host_part_uuid = 1;
  char sysdir[PATH_MAX] = {};
  if (path && path[0]) {
    struct stat st;
    if (stat(path, &st) == 0) {
      dev_t dev = st.st_dev;
      if (major(dev) == 0)
        mount_source_dev(path, &dev);
      if (major(dev) != 0) {
        if (find_dev_uuid(dev, out->part_uuid))
          out->has_part_uuid = 1;
        if (resolve_whole_disk(dev, sysdir, sizeof(sysdir)) &&
            fill_drive_from_sysdir(sysdir, out))
          return;
      }
    }
  }
  uint8_t saved_uuid[16];
  uint8_t saved_host_uuid[16];
  uint8_t has_uuid = out->has_part_uuid;
  uint8_t has_host_uuid = out->has_host_part_uuid;
  memcpy(saved_uuid, out->part_uuid, sizeof(saved_uuid));
  memcpy(saved_host_uuid, out->host_part_uuid, sizeof(saved_host_uuid));
  if (scan_sys_block_drive(out)) {
    if (has_uuid) {
      memcpy(out->part_uuid, saved_uuid, sizeof(saved_uuid));
      out->has_part_uuid = 1;
    }
    if (has_host_uuid) {
      memcpy(out->host_part_uuid, saved_host_uuid, sizeof(saved_host_uuid));
      out->has_host_part_uuid = 1;
    }
    return;
  }
  out->bus_type = 0x0B;
}

void mime_host_sb_vars(uint8_t *ram, uint64_t ram_base,
                       MimeBootEfiVar out[MIME_BOOT_EFI_VARS])
{
  memset(out, 0, MIME_BOOT_EFI_VARS * sizeof(*out));
  static const char *const paths[MIME_BOOT_EFI_VARS] = {
    "/sys/firmware/efi/efivars/PK-8be4df61-93ca-11d2-aa0d-00e098032b8c",
    "/sys/firmware/efi/efivars/KEK-8be4df61-93ca-11d2-aa0d-00e098032b8c",
    "/sys/firmware/efi/efivars/db-d719b2cb-3d3a-4596-a3bc-dad00e67656f",
    "/sys/firmware/efi/efivars/dbx-d719b2cb-3d3a-4596-a3bc-dad00e67656f",
    "/sys/firmware/efi/efivars/"
    "PKDefault-8be4df61-93ca-11d2-aa0d-00e098032b8c",
    "/sys/firmware/efi/efivars/"
    "KEKDefault-8be4df61-93ca-11d2-aa0d-00e098032b8c",
    "/sys/firmware/efi/efivars/"
    "dbDefault-8be4df61-93ca-11d2-aa0d-00e098032b8c",
    "/sys/firmware/efi/efivars/"
    "dbxDefault-8be4df61-93ca-11d2-aa0d-00e098032b8c",
    "/sys/firmware/efi/efivars/"
    "SignatureSupport-8be4df61-93ca-11d2-aa0d-00e098032b8c",
    nullptr,
    nullptr,
    "/sys/firmware/efi/efivars/"
    "MemoryOverwriteRequestControlLock-"
    "bb983ccf-151d-40e1-a07b-4a17be168292",
    "/sys/firmware/efi/efivars/"
    "MemoryOverwriteRequestControl-"
    "e20939be-32d4-41be-a150-897f85d49829",
  };
  uint64_t at = 0;
  for (int i = 0; i < MIME_BOOT_EFI_VARS; i++) {
    if (!paths[i])
      continue;
    int fd = open(paths[i], O_RDONLY | O_CLOEXEC);
    if (fd < 0)
      continue;
    uint32_t attrs = 0;
    ssize_t n = read(fd, &attrs, sizeof(attrs));
    if (n != (ssize_t)sizeof(attrs)) {
      close(fd);
      continue;
    }
    uint64_t aligned = (at + 7ull) & ~7ull;
    if (aligned >= MIME_LAYOUT_SBKEYS_MAX) {
      close(fd);
      break;
    }
    uint8_t *dst = ram + MIME_LAYOUT_SBKEYS + aligned;
    size_t cap = (size_t)(MIME_LAYOUT_SBKEYS_MAX - aligned);
    size_t total = 0;
    while (total < cap && (n = read(fd, dst + total, cap - total)) > 0)
      total += (size_t)n;
    close(fd);
    if (!total)
      continue;
    out[i].phys = ram_base + MIME_LAYOUT_SBKEYS + aligned;
    out[i].size = (uint32_t)total;
    out[i].attributes = attrs;
    at = aligned + total;
  }
  if (access("/sys/firmware/efi", F_OK) == 0) {
    static const uint32_t boot_attrs[2] = {0x06u, 0x07u};
    for (int k = 0; k < 2; k++) {
      uint64_t aligned = (at + 7ull) & ~7ull;
      if (aligned + 2 > MIME_LAYOUT_SBKEYS_MAX)
        break;
      uint16_t entry = 0x0001u;
      memcpy(ram + MIME_LAYOUT_SBKEYS + aligned, &entry, sizeof(entry));
      out[9 + k].phys = ram_base + MIME_LAYOUT_SBKEYS + aligned;
      out[9 + k].size = sizeof(entry);
      out[9 + k].attributes = boot_attrs[k];
      at = aligned + sizeof(entry);
    }
  }
}

void mime_host_tpm_wbcl(uint8_t *ram, uint64_t ram_base, MimeBootInfo *boot)
{
  boot->tpm_wbcl_phys = 0;
  boot->tpm_wbcl_size = 0;
  int fd = open("/sys/kernel/security/tpm0/binary_bios_measurements",
                O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return;
  uint8_t *dst = ram + MIME_LAYOUT_WBCL;
  size_t cap = (size_t)MIME_LAYOUT_WBCL_MAX;
  size_t total = 0;
  ssize_t n;
  while (total < cap && (n = read(fd, dst + total, cap - total)) > 0)
    total += (size_t)n;
  close(fd);
  if (total > 0) {
    boot->tpm_wbcl_phys = ram_base + MIME_LAYOUT_WBCL;
    boot->tpm_wbcl_size = (uint32_t)total;
  }
}

#define SECURE_BOOT_VARIABLE \
  "/sys/firmware/efi/efivars/SecureBoot-8be4df61-93ca-11d2-aa0d-00e098032b8c"

static bool read_efivar_u8(const char *path, uint8_t *out)
{
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return false;
  uint8_t buf[5];
  ssize_t n = read(fd, buf, sizeof(buf));
  int error = n < 0 ? errno : EIO;
  close(fd);
  if (n < (ssize_t)sizeof(buf)) {
    errno = error;
    return false;
  }
  *out = buf[4];
  return true;
}

static bool read_secure_boot(uint8_t *out)
{
  static bool warned;
  if (read_efivar_u8(SECURE_BOOT_VARIABLE, out))
    return true;
  if (errno == EACCES && !warned) {
    warned = true;
    mime_warn("cannot read %s: %s, the host's Secure Boot counts as off",
              SECURE_BOOT_VARIABLE, strerror(EACCES));
  }
  return false;
}

static bool secure_boot_forced(void)
{
  const char *env = getenv("MIME_SECURE_BOOT");
  return env && strcmp(env, "1") == 0;
}

void mime_host_uefi_state(MimeBootInfo *boot)
{
    boot->host_uefi = access("/sys/firmware/efi", F_OK) == 0 ? 1 : 0;
    boot->sb_enabled = 0;
    boot->sb_setup_mode = 0;
    boot->sb_audit_mode = 0;
    boot->sb_deployed_mode = 0;
    boot->sb_vendor_keys = 0;
    boot->sb_flags = 0;
  if (boot->host_uefi) {
    static const struct {
      const char *path;
      uint8_t bit;
    } vars[5] = {
      {
        SECURE_BOOT_VARIABLE,
        1u << 0,
      },
      {
        "/sys/firmware/efi/efivars/"
        "SetupMode-8be4df61-93ca-11d2-aa0d-00e098032b8c",
        1u << 1,
      },
      {
        "/sys/firmware/efi/efivars/"
        "AuditMode-8be4df61-93ca-11d2-aa0d-00e098032b8c",
        1u << 2,
      },
      {
        "/sys/firmware/efi/efivars/"
        "DeployedMode-8be4df61-93ca-11d2-aa0d-00e098032b8c",
        1u << 3,
      },
      {
        "/sys/firmware/efi/efivars/"
        "VendorKeys-8be4df61-93ca-11d2-aa0d-00e098032b8c",
        1u << 4,
      },
    };
    uint8_t *dst[5] = {
      &boot->sb_enabled,
      &boot->sb_setup_mode,
      &boot->sb_audit_mode,
      &boot->sb_deployed_mode,
      &boot->sb_vendor_keys,
    };
    for (int i = 0; i < 5; i++) {
      uint8_t v = 0;
      if (i == 0 ? read_secure_boot(&v) : read_efivar_u8(vars[i].path, &v)) {
        *dst[i] = v;
        boot->sb_flags |= vars[i].bit;
      }
    }
    /* firmware enforces Secure Boot in neither setup nor audit mode. */
    if (!boot->sb_enabled && secure_boot_forced()) {
      boot->sb_enabled = 1;
      boot->sb_setup_mode = 0;
      boot->sb_audit_mode = 0;
      boot->sb_flags |= vars[0].bit | vars[1].bit;
      mime_warn("MIME_SECURE_BOOT=1: Secure Boot is on for the guest alone");
    }
  }
  else if (secure_boot_forced()) {
    mime_warn("MIME_SECURE_BOOT=1 is ignored, the host has no UEFI firmware");
  }
    /* host IOMMU presence from /sys/class/iommu. */
    boot->host_iommu = 0;
    DIR *iommu = opendir("/sys/class/iommu");
    if (iommu) {
        struct dirent *e;
        while ((e = readdir(iommu))) {
            if (e->d_name[0] != '.') {
                boot->host_iommu = 1;
                break;
            }
        }
        closedir(iommu);
    }
    /* host battery and AC status from /sys/class/power_supply. */
    boot->host_battery_present = 0;
    boot->host_ac_online = 1;
    boot->host_battery_charging = 0;
    boot->host_lid_present = 0;
    boot->host_backlight_present = 0;
    boot->host_backlight_level = 0;
    boot->host_backlight_max = 0;
    DIR *ps = opendir("/sys/class/power_supply");
    if (ps) {
        struct dirent *e;
        bool saw_mains = false, mains_on = false;
        bool saw_usb_ac = false, usb_ac_on = false;
        bool bat_is_system = false;
        while ((e = readdir(ps))) {
            if (e->d_name[0] == '.')
                continue;
            char p[PATH_MAX], type[32] = {}, scope[32] = {};
            snprintf(p, sizeof(p), "/sys/class/power_supply/%s/type", e->d_name);
            if (!read_sysfs_str(p, type, sizeof(type)))
                continue;
            snprintf(p, sizeof(p), "/sys/class/power_supply/%s/scope", e->d_name);
            bool has_scope = read_sysfs_str(p, scope, sizeof(scope));
            if (has_scope && strcmp(scope, "Device") == 0)
                continue;
            if (strcmp(type, "Mains") == 0) {
                uint64_t on = 0;
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/online", e->d_name);
                if (read_sysfs_u64(p, 10, &on)) {
                    saw_mains = true;
                    if (on)
                        mains_on = true;
                }
            }
            else if (strcmp(type, "USB") == 0 || strcmp(type, "USB_PD") == 0 ||
                     strcmp(type, "USB_PD_DRP") == 0 ||
                     strcmp(type, "USB_DCP") == 0 ||
                     strcmp(type, "USB_CDP") == 0 ||
                     strcmp(type, "USB_ACA") == 0 ||
                     strcmp(type, "USB_C") == 0) {
                uint64_t on = 0;
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/online", e->d_name);
                if (read_sysfs_u64(p, 10, &on)) {
                    saw_usb_ac = true;
                    if (on)
                        usb_ac_on = true;
                }
            }
            else if (strcmp(type, "Battery") == 0) {
                bool is_system = has_scope && strcmp(scope, "System") == 0;
                if (boot->host_battery_present && (bat_is_system || !is_system))
                    continue;
                uint64_t pres = 1;
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/present", e->d_name);
                read_sysfs_u64(p, 10, &pres);
                if (!pres)
                    continue;
                boot->host_battery_present = 1;
                boot->host_battery_charging = 0;
                boot->host_battery_voltage_mv = 0;
                boot->host_battery_design_mwh = 0;
                boot->host_battery_full_mwh = 0;
                boot->host_battery_now_mwh = 0;
                boot->host_battery_rate_mw = 0;
                bat_is_system = is_system;
                uint64_t v = 0, vmin = 0, e_des = 0, e_full = 0, e_now = 0, p_now = 0;
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/voltage_now", e->d_name);
                read_sysfs_u64(p, 10, &v);
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/voltage_min_design", e->d_name);
                read_sysfs_u64(p, 10, &vmin);
                if (!v)
                    v = vmin;
                boot->host_battery_voltage_mv = (uint32_t)(v / 1000ull);
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/energy_full_design", e->d_name);
                if (read_sysfs_u64(p, 10, &e_des)) {
                    boot->host_battery_design_mwh = (uint32_t)(e_des / 1000ull);
                    snprintf(p, sizeof(p), "/sys/class/power_supply/%s/energy_full", e->d_name);
                    if (read_sysfs_u64(p, 10, &e_full))
                        boot->host_battery_full_mwh = (uint32_t)(e_full / 1000ull);
                    snprintf(p, sizeof(p), "/sys/class/power_supply/%s/energy_now", e->d_name);
                    if (read_sysfs_u64(p, 10, &e_now))
                        boot->host_battery_now_mwh = (uint32_t)(e_now / 1000ull);
                }
                else if (v) {
                    snprintf(p, sizeof(p), "/sys/class/power_supply/%s/charge_full_design", e->d_name);
                    if (read_sysfs_u64(p, 10, &e_des))
                        boot->host_battery_design_mwh = (uint32_t)((e_des * (v / 1000ull)) / 1000000ull);
                    snprintf(p, sizeof(p), "/sys/class/power_supply/%s/charge_full", e->d_name);
                    if (read_sysfs_u64(p, 10, &e_full))
                        boot->host_battery_full_mwh = (uint32_t)((e_full * (v / 1000ull)) / 1000000ull);
                    snprintf(p, sizeof(p), "/sys/class/power_supply/%s/charge_now", e->d_name);
                    if (read_sysfs_u64(p, 10, &e_now))
                        boot->host_battery_now_mwh = (uint32_t)((e_now * (v / 1000ull)) / 1000000ull);
                }
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/power_now", e->d_name);
                if (read_sysfs_u64(p, 10, &p_now) && p_now) {
                  boot->host_battery_rate_mw = (uint32_t)(p_now / 1000ull);
                }
                else if (v) {
                  char cur_s[32] = {};
                  snprintf(p, sizeof(p),
                           "/sys/class/power_supply/%s/current_now", e->d_name);
                  if (read_sysfs_str(p, cur_s, sizeof(cur_s))) {
                    long long cur_ua = strtoll(cur_s, nullptr, 10);
                    if (cur_ua < 0)
                      cur_ua = -cur_ua;
                    if (cur_ua > 0) {
                      boot->host_battery_rate_mw = (uint32_t)(
                        ((unsigned __int128)(uint64_t)cur_ua * v) /
                        1000000000ull);
                    }
                  }
                }
                char st[32] = {};
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/status", e->d_name);
                if (read_sysfs_str(p, st, sizeof(st)) && strcmp(st, "Charging") == 0)
                    boot->host_battery_charging = 1;
            }
        }
        if (saw_mains)
            boot->host_ac_online = mains_on ? 1 : 0;
        else if (saw_usb_ac)
            boot->host_ac_online = usb_ac_on ? 1 : 0;
        closedir(ps);
    }
    DIR *lid = opendir("/proc/acpi/button/lid");
    if (lid) {
        struct dirent *e;
        while ((e = readdir(lid))) {
            if (e->d_name[0] != '.') {
                boot->host_lid_present = 1;
                break;
            }
        }
        closedir(lid);
    }
    DIR *bl = opendir("/sys/class/backlight");
    if (bl) {
        struct dirent *e;
        int best_rank = 0;
        while ((e = readdir(bl))) {
            if (e->d_name[0] == '.')
                continue;
            char p[PATH_MAX], btype[32] = {};
            uint64_t max_b = 0, cur_b = 0;
            snprintf(p, sizeof(p), "/sys/class/backlight/%s/max_brightness",
                     e->d_name);
            if (!read_sysfs_u64(p, 10, &max_b) || !max_b)
                continue;
            snprintf(p, sizeof(p), "/sys/class/backlight/%s/type", e->d_name);
            read_sysfs_str(p, btype, sizeof(btype));
            int rank = strcmp(btype, "raw") == 0 ? 3
                       : strcmp(btype, "platform") == 0 ? 2 : 1;
            if (rank <= best_rank)
                continue;
            snprintf(p, sizeof(p), "/sys/class/backlight/%s/actual_brightness",
                     e->d_name);
            if (!read_sysfs_u64(p, 10, &cur_b)) {
                snprintf(p, sizeof(p), "/sys/class/backlight/%s/brightness",
                         e->d_name);
                read_sysfs_u64(p, 10, &cur_b);
            }
            best_rank = rank;
            boot->host_backlight_present = 1;
            boot->host_backlight_level = (uint32_t)cur_b;
            boot->host_backlight_max = (uint32_t)max_b;
        }
        closedir(bl);
    }
    /* host TPM version, ACPI HID, and interface type (FIFO vs CRB). */
    uint64_t tpm_ver = 0;
    if (read_sysfs_u64("/sys/class/tpm/tpm0/tpm_version_major", 10, &tpm_ver))
        boot->host_tpm_version = (uint8_t)tpm_ver;
    if (!read_sysfs_str("/sys/class/tpm/tpm0/device/firmware_node/hid", boot->host_tpm_hid,
                        sizeof(boot->host_tpm_hid))) {
        read_sysfs_str("/sys/class/tpm/tpm0/device/hid", boot->host_tpm_hid, sizeof(boot->host_tpm_hid));
    }
    char drv_link[PATH_MAX] = {};
    ssize_t dl = readlink("/sys/class/tpm/tpm0/device/driver", drv_link, sizeof(drv_link) - 1);
    if (dl > 0) {
        drv_link[dl] = 0;
        if (strstr(drv_link, "crb"))
            boot->host_tpm_interface = 2; /* CRB fTPM */
        else
            boot->host_tpm_interface = 1; /* FIFO/TIS discrete */
    } else if (boot->host_tpm_version) {
        boot->host_tpm_interface = 1;
    }
}

void mime_host_wait_word(uint32_t *word, uint32_t value, uint64_t timeout_ns)
{
    struct timespec ts = {(time_t)(timeout_ns / 1000000000u), (long)(timeout_ns % 1000000000u)};
    syscall(SYS_futex, word, FUTEX_WAIT_PRIVATE, value, &ts, nullptr, 0);
}

void mime_host_wake_word(uint32_t *word)
{
    syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, INT32_MAX, nullptr, nullptr, 0);
}

void mime_host_wake_word_one(uint32_t *word)
{
    syscall(SYS_futex, word, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
}

/*
 * the guest's memory is all of the host's. programs size their caches by what they are told, so they get what a native
 * machine would tell them. none of it is reserved: the host backs a page when the guest first writes it, the guest asks
 * for each new host block with MIME_HC_MEM_GRANT, which keeps a floor for the desktop, and free pages go back through
 * MIME_HC_MEM_REPORT.
 */
uint64_t mime_vm_default_ram(void)
{
    long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGESIZE);
    if (pages <= 0 || page <= 0)
        return MIME_VMM_FALLBACK_RAM;
    uint64_t mem = (uint64_t)pages * (uint64_t)page;
    return MIME_ALIGN_DOWN(MIME_MIN(mem, MIME_VMM_MAX_RAM), 2ull << 20);
}

/* every processor the machine may run on, up to the 64 of the guest's one processor group. */
static uint32_t host_cpu_count(void)
{
    cpu_set_t set;
    long n = sched_getaffinity(0, sizeof(set), &set) == 0 ? CPU_COUNT(&set) : sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1)
        n = 1;
    return (uint32_t)MIME_MIN((uint64_t)n, MIME_VMM_MAX_VCPUS);
}

/* checks whether transparent huge pages are always enabled or enabled on request. */
static bool thp_enabled_always(void)
{
  char mode[128] = {};
  FILE *f = fopen("/sys/kernel/mm/transparent_hugepage/enabled", "r");
  if (f) {
    if (!fgets(mode, sizeof(mode), f))
      mode[0] = 0;
    fclose(f);
  }
  return strstr(mode, "[always]") != nullptr;
}

static bool transparent_huge_pages(MimeVm *vm)
{
    char mode[128] = {};
    FILE *f = fopen("/sys/kernel/mm/transparent_hugepage/enabled", "r");
    if (f) {
        if (!fgets(mode, sizeof(mode), f))
            mode[0] = 0;
        fclose(f);
    }
    return strstr(mode, "[always]") || (vm->huge_pages && strstr(mode, "[madvise]"));
}

/* host swap substitutes for a guest paging file. */
static uint64_t host_swap_size(void)
{
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f)
        return 0;
    char line[128];
    unsigned long long kb = 0;
    while (fgets(line, sizeof(line), f))
        if (sscanf(line, "SwapTotal: %llu kB", &kb) == 1)
            break;
    fclose(f);
    return (uint64_t)kb * 1024;
}

static bool set_slot(MimeVm *vm, uint32_t slot, uint64_t ipa, uint64_t size, void *host, bool readonly)
{
    struct kvm_userspace_memory_region region = {
        .slot = slot,
        .flags = readonly ? KVM_MEM_READONLY : 0,
        .guest_phys_addr = ipa,
        .memory_size = size,
        .userspace_addr = (uint64_t)(uintptr_t)host,
    };
    if (ioctl(vm->vm_fd, KVM_SET_USER_MEMORY_REGION, &region) != 0) {
        mime_error("cannot map guest memory at %#llx (%llu bytes): %s", (unsigned long long)ipa,
                   (unsigned long long)size, strerror(errno));
        return false;
    }
    return true;
}

uint32_t mime_kvm_alloc_slot(MimeVm *vm)
{
    if (vm->free_slot_count)
        return vm->free_slots[--vm->free_slot_count];
    return vm->next_slot++;
}

void mime_kvm_free_slot(MimeVm *vm, uint32_t slot)
{
    if (vm->free_slot_count < MIME_VMM_MAX_WINDOWS)
        vm->free_slots[vm->free_slot_count++] = slot;
}

bool mime_kvm_set_slot(MimeVm *vm, uint32_t slot, uint64_t ipa, uint64_t size, void *host, bool readonly)
{
    return set_slot(vm, slot, ipa, size, host, readonly);
}

static void set_leaf(uint32_t function, uint32_t index, bool indexed,
                     uint32_t eax, uint32_t ebx, uint32_t ecx, uint32_t edx)
{
  struct kvm_cpuid_entry2 *e = nullptr;
  for (uint32_t i = 0; i < g_cpuid->nent && !e; i++) {
    if (g_cpuid->entries[i].function == function &&
        g_cpuid->entries[i].index == index)
      e = &g_cpuid->entries[i];
  }
  if (!e) {
    if (g_cpuid->nent >= g_cpuid_room) {
      uint32_t new_room = g_cpuid_room ? g_cpuid_room * 2u : 64u;
      size_t sz = sizeof(*g_cpuid) +
                  (size_t)new_room * sizeof(struct kvm_cpuid_entry2);
      struct kvm_cpuid2 *grown = realloc(g_cpuid, sz);
      if (!grown) {
        mime_warn("cannot grow cpuid table for leaf %#x:%u", function, index);
        return;
      }
      g_cpuid = grown;
      g_cpuid_room = new_room;
    }
    e = &g_cpuid->entries[g_cpuid->nent++];
  }
  *e = (struct kvm_cpuid_entry2){
    .function = function,
    .index = index,
    .flags = indexed ? KVM_CPUID_FLAG_SIGNIFCANT_INDEX : 0,
    .eax = eax,
    .ebx = ebx,
    .ecx = ecx,
    .edx = edx,
  };
}

static void host_cpuid(uint32_t function, uint32_t index, uint32_t out[4])
{
    __asm__ volatile("cpuid" : "=a"(out[0]), "=b"(out[1]), "=c"(out[2]), "=d"(out[3]) : "a"(function), "c"(index));
}

/*
 * amd's avic runs the reads and writes of the local apic in the guest, with no exit for an end of interrupt or an
 * ipi to a running processor. it does so for the msrs of x2apic mode only on processors with x2avic, zen 4 and
 * later: before those the guest is left in xapic mode, whose registers are memory. without avic that memory is
 * emulated an instruction at a time and x2apic is the cheaper one.
 */
static bool host_wants_xapic(uint32_t max_apic_id)
{
    char on = 'N';
    int fd = open("/sys/module/kvm_amd/parameters/avic", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    ssize_t n = read(fd, &on, 1);
    close(fd);
    if (n != 1 || (on != 'Y' && on != '1'))
        return false;
    uint32_t host[4];
    host_cpuid(0x80000000, 0, host);
    if (host[0] < 0x8000000A)
        return false;
    host_cpuid(0x8000000A, 0, host);
    /* an xapic id is eight bits and 255 names every processor. */
    return (host[3] & (1u << 13)) && !(host[3] & (1u << 18)) &&
           max_apic_id <= 254u;
}

/*
 * mwait run by the guest itself: an idle processor that waits in it is woken by a write of another one with no
 * exit on either side, where a halt costs both an exit and the wait for a thread of the host. only mwaitx ends
 * such a wait by a timer of its own, the guest arms its clock for the end of an mwait. it must be asked for before
 * the first vcpu exists.
 */
static bool configure_disabled_exits(MimeVm *vm, bool want_mwait)
{
  int exits = ioctl(vm->vm_fd, KVM_CHECK_EXTENSION, KVM_CAP_X86_DISABLE_EXITS);
  if (exits <= 0)
    return false;
  long online = sysconf(_SC_NPROCESSORS_ONLN);
  const char *pin_env = getenv("MIME_PIN_VCPUS");
  bool dedicated = (pin_env && pin_env[0] == '1') ||
                   (online > 0 && vm->vcpu_count <= (uint32_t)online);
  uint64_t mask = 0;
  if (want_mwait && (exits & KVM_X86_DISABLE_EXITS_MWAIT))
    mask |= KVM_X86_DISABLE_EXITS_MWAIT;
  if (dedicated && (exits & KVM_X86_DISABLE_EXITS_PAUSE))
    mask |= KVM_X86_DISABLE_EXITS_PAUSE;
  if (!mask)
    return false;
  struct kvm_enable_cap cap = {
    .cap = KVM_CAP_X86_DISABLE_EXITS,
    .args = {mask},
  };
  if (ioctl(vm->vm_fd, KVM_ENABLE_CAP, &cap) == 0)
    return (mask & KVM_X86_DISABLE_EXITS_MWAIT) != 0;
  if ((mask & KVM_X86_DISABLE_EXITS_MWAIT) &&
      (mask & KVM_X86_DISABLE_EXITS_PAUSE)) {
    cap.args[0] = KVM_X86_DISABLE_EXITS_MWAIT;
    if (ioctl(vm->vm_fd, KVM_ENABLE_CAP, &cap) == 0)
      return true;
    cap.args[0] = KVM_X86_DISABLE_EXITS_PAUSE;
    (void)ioctl(vm->vm_fd, KVM_ENABLE_CAP, &cap);
  }
  return false;
}

static bool guest_runs_mwaitx(MimeVm *vm)
{
  uint32_t host[4];
  bool has_mwaitx = false;
  host_cpuid(0x80000000, 0, host);
  if (host[0] >= 0x80000001) {
    host_cpuid(0x80000001, 0, host);
    has_mwaitx = (host[2] & (1u << 29)) != 0;
  }
  bool has_mwait = has_mwaitx;
  if (!has_mwait) {
    host_cpuid(1, 0, host);
    has_mwait = (host[2] & (1u << 3)) != 0;
  }
  g_mwait_enabled = configure_disabled_exits(vm, has_mwait);
  return has_mwaitx && g_mwait_enabled;
}

static uint32_t read_cpu_numa_node(uint32_t host_cpu)
{
  char path[96];
  snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%u", host_cpu);
  DIR *d = opendir(path);
  if (!d)
    return 0;
  uint32_t node = 0;
  struct dirent *e;
  while ((e = readdir(d))) {
    if (strncmp(e->d_name, "node", 4) == 0 && e->d_name[4] >= '0' &&
        e->d_name[4] <= '9') {
      node = (uint32_t)strtoul(e->d_name + 4, nullptr, 10);
      break;
    }
  }
  closedir(d);
  return node;
}

static void host_cpuid_pinned(uint32_t host_cpu, uint32_t leaf,
                              uint32_t subleaf, uint32_t out[4])
{
  cpu_set_t prev, target;
  bool saved = sched_getaffinity(0, sizeof(prev), &prev) == 0;
  CPU_ZERO(&target);
  if (host_cpu < (uint32_t)CPU_SETSIZE)
    CPU_SET((int)host_cpu, &target);
  if (saved)
    sched_setaffinity(0, sizeof(target), &target);
  host_cpuid(leaf, subleaf, out);
  if (saved)
    sched_setaffinity(0, sizeof(prev), &prev);
}

/*
 * How high the core boosts beside the others. The firmware ranks them, as no
 * two cores of a chip are equally good.
 */
static uint32_t read_cpu_rank(uint32_t host_cpu)
{
  char path[96];
  snprintf(path, sizeof(path),
           "/sys/devices/system/cpu/cpu%u/acpi_cppc/highest_perf", host_cpu);
  FILE *f = fopen(path, "re");
  if (!f)
    return 0;
  uint32_t rank = 0;
  if (fscanf(f, "%u", &rank) != 1)
    rank = 0;
  fclose(f);
  return rank;
}

static bool vcpus_pinned(const MimeVm *vm)
{
  const char *pin = getenv("MIME_PIN_VCPUS");
  if (pin && (pin[0] == '0' || pin[0] == '1'))
    return pin[0] == '1';
  long online = sysconf(_SC_NPROCESSORS_ONLN);
  return g_intel_hybrid || g_amd_pin_needed ||
         (online > 0 && vm->vcpu_count <= (uint32_t)online);
}

static void fill_cpu_ranks(MimeVm *vm)
{
  if (!vcpus_pinned(vm))
    return;

  uint32_t rank[64] = {}, best = 0;
  for (uint32_t i = 0; i < vm->vcpu_count && i < 64u; i++) {
    rank[i] = read_cpu_rank(vm->vcpus[i].host_cpu);
    if (rank[i] > best)
      best = rank[i];
  }
  for (uint32_t i = 0; i < 64u; i++)
    vm->boot->cpu_rank[i] =
      (uint8_t)(best > 255u ? (uint64_t)rank[i] * 255u / best : rank[i]);
}

static uint32_t g_amd_ccx_shift;

static void compute_guest_topology(MimeVm *vm)
{
  uint32_t n = vm->vcpu_count;
  if (!n)
    n = 1;
  uint32_t allowed[MIME_VMM_MAX_VCPUS];
  uint32_t got = 0;
  cpu_set_t set;
  if (sched_getaffinity(0, sizeof(set), &set) == 0) {
    for (int cpu = 0; cpu < CPU_SETSIZE && got < n; cpu++) {
      if (CPU_ISSET(cpu, &set))
        allowed[got++] = (uint32_t)cpu;
    }
  }
  long online = sysconf(_SC_NPROCESSORS_ONLN);
  if (online < 1)
    online = 1;
  while (got < n) {
    allowed[got] = got % (uint32_t)online;
    got++;
  }

  vm->has_module_level = false;
  vm->module_shift = 0;
  g_amd_ccx_shift = 0;
  uint32_t max_std[4] = {};
  host_cpuid(0, 0, max_std);
  if (vendor_is_intel() && max_std[0] >= 0x1Fu) {
    uint32_t seen_types[8] = {};
    uint32_t seen_cnt = 0;
    for (uint32_t i = 0; i < n; i++) {
      uint32_t ctype = 0;
      if (max_std[0] >= 0x1Au) {
        uint32_t h1a[4] = {};
        host_cpuid_pinned(allowed[i], 0x1Au, 0, h1a);
        ctype = (h1a[0] >> 24) & 0xFFu;
      }
      bool seen = false;
      for (uint32_t k = 0; k < seen_cnt; k++) {
        if (seen_types[k] == ctype) {
          seen = true;
          break;
        }
      }
      if (seen)
        continue;
      if (seen_cnt < 8u)
        seen_types[seen_cnt++] = ctype;
      uint32_t core_shift = 0;
      for (uint32_t sub = 0; sub < 6u; sub++) {
        uint32_t h[4] = {};
        host_cpuid_pinned(allowed[i], 0x1Fu, sub, h);
        uint32_t ltype = (h[2] >> 8) & 0xFFu;
        if (!ltype)
          break;
        if (ltype == 2u) {
          core_shift = h[0] & 0x1Fu;
        }
        else if (ltype == 3u) {
          vm->has_module_level = true;
          if (core_shift > vm->module_shift)
            vm->module_shift = core_shift;
          break;
        }
      }
      if (max_std[0] < 0x1Au)
        break;
    }
  }

  uint32_t raw_pkg[MIME_VMM_MAX_VCPUS] = {};
  uint32_t raw_die[MIME_VMM_MAX_VCPUS] = {};
  uint32_t raw_core[MIME_VMM_MAX_VCPUS] = {};
  uint32_t raw_cluster[MIME_VMM_MAX_VCPUS] = {};
  uint32_t raw_mod[MIME_VMM_MAX_VCPUS] = {};
  uint32_t raw_node[MIME_VMM_MAX_VCPUS] = {};
  for (uint32_t i = 0; i < n; i++) {
    uint32_t hc = allowed[i];
    char path[128];
    uint64_t val = 0;
    snprintf(path, sizeof(path),
             "/sys/devices/system/cpu/cpu%u/topology/physical_package_id", hc);
    raw_pkg[i] = read_sysfs_u64(path, 10, &val) ? (uint32_t)val : 0u;
    snprintf(path, sizeof(path),
             "/sys/devices/system/cpu/cpu%u/topology/die_id", hc);
    raw_die[i] = read_sysfs_u64(path, 10, &val) ? (uint32_t)val : 0u;
    snprintf(path, sizeof(path),
             "/sys/devices/system/cpu/cpu%u/topology/core_id", hc);
    raw_core[i] = read_sysfs_u64(path, 10, &val) ? (uint32_t)val : i;
    snprintf(path, sizeof(path),
             "/sys/devices/system/cpu/cpu%u/topology/cluster_id", hc);
    raw_cluster[i] = read_sysfs_u64(path, 10, &val) ? (uint32_t)val : 0xFFFFu;
    raw_node[i] = read_cpu_numa_node(hc);
    if (vm->has_module_level && vm->module_shift > 0u) {
      uint32_t h[4] = {};
      host_cpuid_pinned(hc, 0x1Fu, 0u, h);
      raw_mod[i] = h[3] >> vm->module_shift;
      if (raw_cluster[i] == 0xFFFFu)
        raw_cluster[i] = raw_mod[i];
    }
    else {
      raw_mod[i] = raw_cluster[i];
    }
  }

  uint32_t core_rank[MIME_VMM_MAX_VCPUS] = {};
  uint32_t thread_rank[MIME_VMM_MAX_VCPUS] = {};
  uint32_t core_tpc[MIME_VMM_MAX_VCPUS] = {};
  uint32_t uniq_pkg[MIME_VMM_MAX_VCPUS] = {};
  uint32_t uniq_die[MIME_VMM_MAX_VCPUS] = {};
  uint32_t uniq_core[MIME_VMM_MAX_VCPUS] = {};
  uint32_t num_cores = 0;
  for (uint32_t i = 0; i < n; i++) {
    uint32_t found = num_cores;
    for (uint32_t c = 0; c < num_cores; c++) {
      if (uniq_pkg[c] == raw_pkg[i] && uniq_die[c] == raw_die[i] &&
          uniq_core[c] == raw_core[i]) {
        found = c;
        break;
      }
    }
    if (found == num_cores) {
      uniq_pkg[num_cores] = raw_pkg[i];
      uniq_die[num_cores] = raw_die[i];
      uniq_core[num_cores] = raw_core[i];
      core_tpc[num_cores] = 0;
      num_cores++;
    }
    core_rank[i] = found;
    thread_rank[i] = core_tpc[found]++;
  }

  uint32_t max_tpc = 1u;
  for (uint32_t c = 0; c < num_cores; c++) {
    if (core_tpc[c] > max_tpc)
      max_tpc = core_tpc[c];
  }
  g_threads_per_core = max_tpc;
  g_physical_cores = num_cores ? num_cores : 1u;
  g_smt_shift = 0;
  while ((1u << g_smt_shift) < max_tpc && g_smt_shift < 4u)
    g_smt_shift++;

  uint32_t mod_rank[MIME_VMM_MAX_VCPUS] = {};
  uint32_t in_mod_core[MIME_VMM_MAX_VCPUS] = {};
  uint32_t mod_threads[MIME_VMM_MAX_VCPUS] = {};
  if (vm->has_module_level) {
    uint32_t uniq_mpkg[MIME_VMM_MAX_VCPUS] = {};
    uint32_t uniq_mdie[MIME_VMM_MAX_VCPUS] = {};
    uint32_t uniq_mod[MIME_VMM_MAX_VCPUS] = {};
    uint32_t mod_core_cnt[MIME_VMM_MAX_VCPUS] = {};
    uint32_t core_in_mod[MIME_VMM_MAX_VCPUS] = {};
    bool core_seen[MIME_VMM_MAX_VCPUS] = {};
    uint32_t num_mods = 0;
    for (uint32_t i = 0; i < n; i++) {
      uint32_t found = num_mods;
      for (uint32_t m = 0; m < num_mods; m++) {
        if (uniq_mpkg[m] == raw_pkg[i] && uniq_mdie[m] == raw_die[i] &&
            uniq_mod[m] == raw_mod[i]) {
          found = m;
          break;
        }
      }
      if (found == num_mods) {
        uniq_mpkg[num_mods] = raw_pkg[i];
        uniq_mdie[num_mods] = raw_die[i];
        uniq_mod[num_mods] = raw_mod[i];
        num_mods++;
      }
      mod_rank[i] = found;
      mod_threads[found]++;
      uint32_t c = core_rank[i];
      if (!core_seen[c]) {
        core_in_mod[c] = mod_core_cnt[found]++;
        core_seen[c] = true;
      }
      in_mod_core[i] = core_in_mod[c];
    }
    uint32_t max_mod_cores = 1u;
    for (uint32_t m = 0; m < num_mods; m++) {
      if (mod_core_cnt[m] > max_mod_cores)
        max_mod_cores = mod_core_cnt[m];
    }
    uint32_t min_shift = g_smt_shift;
    while ((1u << (min_shift - g_smt_shift)) < max_mod_cores &&
           min_shift < 8u)
      min_shift++;
    if (min_shift <= g_smt_shift)
      min_shift = g_smt_shift + 1u;
    if (vm->module_shift < min_shift)
      vm->module_shift = min_shift;
  }

  bool amd_multi_ccd = false;
  uint32_t ccx_shift = 0;
  uint32_t ccd_rank[MIME_VMM_MAX_VCPUS] = {};
  uint32_t in_ccd_core[MIME_VMM_MAX_VCPUS] = {};
  if (vendor_is_amd_like()) {
    uint32_t max_ext[4] = {};
    host_cpuid(0x80000000u, 0, max_ext);
    if (max_ext[0] >= 0x80000026u) {
      uint32_t die_shift = 0;
      for (uint32_t sub = 0; sub < 6u; sub++) {
        uint32_t h[4] = {};
        host_cpuid_pinned(allowed[0], 0x80000026u, sub, h);
        uint32_t ltype = (h[2] >> 8) & 0xFFu;
        if (!ltype)
          break;
        if (ltype == 2u) {
          ccx_shift = h[0] & 0x1Fu;
        }
        else if (ltype == 3u && !die_shift) {
          die_shift = h[0] & 0x1Fu;
        }
      }
      if (ccx_shift <= g_smt_shift && die_shift > g_smt_shift)
        ccx_shift = die_shift;
    }
    if (ccx_shift <= g_smt_shift && max_ext[0] >= 0x8000001Du) {
      for (uint32_t sub = 0; sub < 8u; sub++) {
        uint32_t h[4] = {};
        host_cpuid_pinned(allowed[0], 0x8000001Du, sub, h);
        if ((h[0] & 0x1Fu) == 0u)
          break;
        if (((h[0] >> 5) & 7u) == 3u) {
          uint32_t share = ((h[0] >> 14) & 0xFFFu) + 1u;
          uint32_t s = g_smt_shift;
          while ((1u << s) < share && s < 8u)
            s++;
          if (s > g_smt_shift)
            ccx_shift = s;
          break;
        }
      }
    }

    uint32_t raw_ccd[MIME_VMM_MAX_VCPUS] = {};
    for (uint32_t i = 0; i < n; i++) {
      uint32_t hc = allowed[i];
      if (ccx_shift > g_smt_shift) {
        uint32_t h[4] = {};
        uint32_t host_apic = 0;
        if (max_ext[0] >= 0x8000001Eu) {
          host_cpuid_pinned(hc, 0x8000001Eu, 0, h);
          host_apic = h[0];
        }
        else {
          host_cpuid_pinned(hc, 1u, 0, h);
          host_apic = h[1] >> 24;
        }
        raw_ccd[i] = host_apic >> ccx_shift;
      }
      else {
        char path[128];
        uint64_t val = 0;
        snprintf(path, sizeof(path),
                 "/sys/devices/system/cpu/cpu%u/cache/index3/id", hc);
        if (read_sysfs_u64(path, 10, &val)) {
          raw_ccd[i] = (uint32_t)val;
        }
        else {
          raw_ccd[i] = raw_cluster[i] != 0xFFFFu ? raw_cluster[i] : raw_die[i];
        }
      }
    }

    uint32_t uniq_cpkg[MIME_VMM_MAX_VCPUS] = {};
    uint32_t uniq_cdie[MIME_VMM_MAX_VCPUS] = {};
    uint32_t uniq_ccd[MIME_VMM_MAX_VCPUS] = {};
    uint32_t ccd_core_cnt[MIME_VMM_MAX_VCPUS] = {};
    uint32_t core_in_ccd[MIME_VMM_MAX_VCPUS] = {};
    bool core_seen[MIME_VMM_MAX_VCPUS] = {};
    uint32_t num_ccds = 0;
    for (uint32_t i = 0; i < n; i++) {
      uint32_t found = num_ccds;
      for (uint32_t d = 0; d < num_ccds; d++) {
        if (uniq_cpkg[d] == raw_pkg[i] && uniq_cdie[d] == raw_die[i] &&
            uniq_ccd[d] == raw_ccd[i]) {
          found = d;
          break;
        }
      }
      if (found == num_ccds) {
        uniq_cpkg[num_ccds] = raw_pkg[i];
        uniq_cdie[num_ccds] = raw_die[i];
        uniq_ccd[num_ccds] = raw_ccd[i];
        num_ccds++;
      }
      ccd_rank[i] = found;
      uint32_t c = core_rank[i];
      if (!core_seen[c]) {
        core_in_ccd[c] = ccd_core_cnt[found]++;
        core_seen[c] = true;
      }
      in_ccd_core[i] = core_in_ccd[c];
    }
    if (num_ccds > 1u) {
      uint32_t max_ccd_cores = 1u;
      for (uint32_t d = 0; d < num_ccds; d++) {
        if (ccd_core_cnt[d] > max_ccd_cores)
          max_ccd_cores = ccd_core_cnt[d];
      }
      uint32_t min_shift = g_smt_shift;
      while ((1u << (min_shift - g_smt_shift)) < max_ccd_cores &&
             min_shift < 8u)
        min_shift++;
      if (min_shift <= g_smt_shift)
        min_shift = g_smt_shift + 1u;
      if (ccx_shift < min_shift)
        ccx_shift = min_shift;
      g_amd_ccx_shift = ccx_shift;
      amd_multi_ccd = true;
    }
  }

  g_amd_pin_needed = false;
  if (vendor_is_amd_like() && n > 1u) {
    uint32_t max_ext[4] = {};
    host_cpuid(0x80000000u, 0, max_ext);
    if (max_ext[0] >= 0x8000001Du) {
      uint32_t ref_ebx = 0, ref_ecx = 0;
      bool have_ref = false;
      for (uint32_t i = 0; i < n && !g_amd_pin_needed; i++) {
        for (uint32_t sub = 0; sub < 8u; sub++) {
          uint32_t h[4] = {};
          host_cpuid_pinned(allowed[i], 0x8000001Du, sub, h);
          if ((h[0] & 0x1Fu) == 0u)
            break;
          if (((h[0] >> 5) & 7u) == 3u) {
            if (!have_ref) {
              ref_ebx = h[1];
              ref_ecx = h[2];
              have_ref = true;
            }
            else if (h[1] != ref_ebx || h[2] != ref_ecx) {
              g_amd_pin_needed = true;
            }
            break;
          }
        }
      }
    }
    if (!g_amd_pin_needed && max_ext[0] >= 0x80000026u) {
      uint32_t ref_type = 0;
      bool have_ref = false;
      for (uint32_t i = 0; i < n; i++) {
        uint32_t h[4] = {};
        host_cpuid_pinned(allowed[i], 0x80000026u, 0u, h);
        if (h[0] & (1u << 30)) {
          g_amd_pin_needed = true;
          break;
        }
        uint32_t ctype = h[1] & 0xFFFF0000u;
        if (!have_ref) {
          ref_type = ctype;
          have_ref = true;
        }
        else if (ctype != ref_type) {
          g_amd_pin_needed = true;
          break;
        }
      }
    }
  }

  uint32_t uniq_pkgs[MIME_VMM_MAX_VCPUS] = {};
  uint32_t pkg_rank[MIME_VMM_MAX_VCPUS] = {};
  uint32_t num_pkgs = 0;
  uint32_t uniq_nodes[MIME_VMM_MAX_VCPUS] = {};
  uint32_t node_rank[MIME_VMM_MAX_VCPUS] = {};
  uint32_t num_nodes = 0;
  for (uint32_t i = 0; i < n; i++) {
    uint32_t fp = num_pkgs;
    for (uint32_t p = 0; p < num_pkgs; p++) {
      if (uniq_pkgs[p] == raw_pkg[i]) {
        fp = p;
        break;
      }
    }
    if (fp == num_pkgs)
      uniq_pkgs[num_pkgs++] = raw_pkg[i];
    pkg_rank[i] = fp;

    uint32_t fn = num_nodes;
    for (uint32_t k = 0; k < num_nodes; k++) {
      if (uniq_nodes[k] == raw_node[i]) {
        fn = k;
        break;
      }
    }
    if (fn == num_nodes)
      uniq_nodes[num_nodes++] = raw_node[i];
    node_rank[i] = fn;
  }
  g_pkg_count = num_pkgs ? num_pkgs : 1u;
  g_node_count = num_nodes ? num_nodes : 1u;

  uint32_t local_apic[MIME_VMM_MAX_VCPUS] = {};
  uint32_t max_local_apic = 0;
  if (num_pkgs > 1u) {
    uint32_t pkg_core_cnt[MIME_VMM_MAX_VCPUS] = {};
    uint32_t core_in_pkg[MIME_VMM_MAX_VCPUS] = {};
    bool core_seen_pkg[MIME_VMM_MAX_VCPUS] = {};
    uint32_t pkg_mod_cnt[MIME_VMM_MAX_VCPUS] = {};
    uint32_t mod_in_pkg[MIME_VMM_MAX_VCPUS] = {};
    bool mod_seen_pkg[MIME_VMM_MAX_VCPUS] = {};
    uint32_t pkg_ccd_cnt[MIME_VMM_MAX_VCPUS] = {};
    uint32_t ccd_in_pkg[MIME_VMM_MAX_VCPUS] = {};
    bool ccd_seen_pkg[MIME_VMM_MAX_VCPUS] = {};

    for (uint32_t i = 0; i < n; i++) {
      uint32_t p = pkg_rank[i];
      uint32_t c = core_rank[i];
      if (!core_seen_pkg[c]) {
        core_in_pkg[c] = pkg_core_cnt[p]++;
        core_seen_pkg[c] = true;
      }
      if (vm->has_module_level) {
        uint32_t m = mod_rank[i];
        if (!mod_seen_pkg[m]) {
          mod_in_pkg[m] = pkg_mod_cnt[p]++;
          mod_seen_pkg[m] = true;
        }
        local_apic[i] = (mod_in_pkg[m] << vm->module_shift) |
                        (in_mod_core[i] << g_smt_shift) | thread_rank[i];
      }
      else if (amd_multi_ccd) {
        uint32_t d = ccd_rank[i];
        if (!ccd_seen_pkg[d]) {
          ccd_in_pkg[d] = pkg_ccd_cnt[p]++;
          ccd_seen_pkg[d] = true;
        }
        local_apic[i] = (ccd_in_pkg[d] << ccx_shift) |
                        (in_ccd_core[i] << g_smt_shift) | thread_rank[i];
      }
      else {
        local_apic[i] = (core_in_pkg[c] << g_smt_shift) | thread_rank[i];
      }
      if (local_apic[i] > max_local_apic)
        max_local_apic = local_apic[i];
    }
    uint32_t shift = g_smt_shift;
    if (vm->has_module_level && shift < vm->module_shift)
      shift = vm->module_shift;
    if (amd_multi_ccd && shift < ccx_shift)
      shift = ccx_shift;
    while ((1u << shift) <= max_local_apic && shift < 15u)
      shift++;
    g_pkg_shift = shift;
  }

  uint32_t max_apic = 0;
  for (uint32_t i = 0; i < n; i++) {
    MimeVcpu *vc = &vm->vcpus[i];
    vc->host_cpu = allowed[i];
    vc->core_id = core_rank[i];
    vc->package_id = pkg_rank[i];
    vc->cluster_id = raw_cluster[i];
    vc->node_id = node_rank[i];
    vc->threads_per_core = core_tpc[core_rank[i]];
    if (num_pkgs > 1u) {
      vc->apic_id = (pkg_rank[i] << g_pkg_shift) | local_apic[i];
      vc->core_id = local_apic[i] >> g_smt_shift;
      if (vm->has_module_level) {
        vc->module_threads = mod_threads[mod_rank[i]];
      }
      else if (amd_multi_ccd) {
        uint32_t ccd_thr = 0;
        for (uint32_t j = 0; j < n; j++) {
          if (ccd_rank[j] == ccd_rank[i])
            ccd_thr++;
        }
        vc->module_threads = ccd_thr ? ccd_thr : vc->threads_per_core;
      }
      else {
        uint32_t mod_cnt = 0;
        if (raw_cluster[i] != 0xFFFFu) {
          for (uint32_t j = 0; j < n; j++) {
            if (raw_pkg[j] == raw_pkg[i] && raw_cluster[j] == raw_cluster[i])
              mod_cnt++;
          }
        }
        vc->module_threads = mod_cnt ? mod_cnt : vc->threads_per_core;
      }
    }
    else if (vm->has_module_level) {
      vc->apic_id = (mod_rank[i] << vm->module_shift) |
                    (in_mod_core[i] << g_smt_shift) | thread_rank[i];
      vc->module_threads = mod_threads[mod_rank[i]];
    }
    else if (amd_multi_ccd) {
      vc->apic_id = (ccd_rank[i] << ccx_shift) |
                    (in_ccd_core[i] << g_smt_shift) | thread_rank[i];
      vc->core_id = vc->apic_id >> g_smt_shift;
      uint32_t ccd_thr = 0;
      for (uint32_t j = 0; j < n; j++) {
        if (ccd_rank[j] == ccd_rank[i])
          ccd_thr++;
      }
      vc->module_threads = ccd_thr ? ccd_thr : vc->threads_per_core;
    }
    else {
      vc->apic_id = (core_rank[i] << g_smt_shift) | thread_rank[i];
      uint32_t mod_cnt = 0;
      if (raw_cluster[i] != 0xFFFFu) {
        for (uint32_t j = 0; j < n; j++) {
          if (raw_pkg[j] == raw_pkg[i] && raw_cluster[j] == raw_cluster[i])
            mod_cnt++;
        }
      }
      vc->module_threads = mod_cnt ? mod_cnt : vc->threads_per_core;
    }
    if (vc->apic_id > max_apic)
      max_apic = vc->apic_id;
  }
  vm->max_apic_id = max_apic;

  uint32_t max_nodes_per_pkg = 1u;
  for (uint32_t p = 0; p < num_pkgs; p++) {
    uint32_t pnodes[MIME_VMM_MAX_VCPUS] = {};
    uint32_t pcnt = 0;
    for (uint32_t i = 0; i < n; i++) {
      if (pkg_rank[i] != p)
        continue;
      bool seen = false;
      for (uint32_t k = 0; k < pcnt; k++) {
        if (pnodes[k] == node_rank[i]) {
          seen = true;
          break;
        }
      }
      if (!seen)
        pnodes[pcnt++] = node_rank[i];
    }
    if (pcnt > max_nodes_per_pkg)
      max_nodes_per_pkg = pcnt;
  }
  vm->nodes_per_pkg = max_nodes_per_pkg;

  uint32_t max_pkg_logical = 0;
  uint32_t max_pkg_cores = 0;
  for (uint32_t p = 0; p < num_pkgs; p++) {
    uint32_t plog = 0;
    uint32_t pcores[MIME_VMM_MAX_VCPUS] = {};
    uint32_t pcore_cnt = 0;
    for (uint32_t i = 0; i < n; i++) {
      if (pkg_rank[i] != p)
        continue;
      plog++;
      bool seen = false;
      for (uint32_t k = 0; k < pcore_cnt; k++) {
        if (pcores[k] == core_rank[i]) {
          seen = true;
          break;
        }
      }
      if (!seen)
        pcores[pcore_cnt++] = core_rank[i];
    }
    if (plog > max_pkg_logical)
      max_pkg_logical = plog;
    if (pcore_cnt > max_pkg_cores)
      max_pkg_cores = pcore_cnt;
  }
  vm->pkg_count = g_pkg_count;
  vm->logical_per_pkg = max_pkg_logical ? max_pkg_logical : n;
  vm->cores_per_pkg = max_pkg_cores ? max_pkg_cores : g_physical_cores;

  if (num_pkgs <= 1u) {
    uint32_t shift = g_smt_shift;
    while ((1u << shift) <= max_apic && shift < 15u)
      shift++;
    g_pkg_shift = shift;
  }
}

/* kvm leaves the brand string to the machine when it has the leaves; without them the guest would read zeros. */
static void brand_leaves(void)
{
    uint32_t host[4];
    for (uint32_t leaf = 0x80000002; leaf <= 0x80000004; leaf++) {
        host_cpuid(leaf, 0, host);
        set_leaf(leaf, 0, false, host[0], host[1], host[2], host[3]);
    }
}

static void host_leaf(uint32_t host_cpu, uint32_t leaf)
{
  uint32_t host[4];
  host_cpuid_pinned(host_cpu, leaf, 0, host);
  set_leaf(leaf, 0, false, host[0], host[1], host[2], host[3]);
}

/*
 * the host's processor as kvm runs it for a guest: its vendor, family, model, brand and the features kvm passes. the
 * leaves kvm empties or fills its own way answer as the host answers them, and no hypervisor is told.
 */
static bool read_sysfs_flag(const char *path)
{
  char buf[16] = {};
  if (!read_sysfs_str(path, buf, sizeof(buf)))
    return false;
  return buf[0] == 'Y' || buf[0] == 'y' || buf[0] == '1';
}

static bool host_has_iommu(void)
{
  DIR *d = opendir("/sys/class/iommu");
  if (!d)
    return false;
  bool found = false;
  struct dirent *e;
  while ((e = readdir(d))) {
    if (e->d_name[0] != '.') {
      found = true;
      break;
    }
  }
  closedir(d);
  return found;
}

static bool host_tpm_rw_accessible(const MimeVm *vm)
{
  if (vm->tpm_fd >= 0)
    return true;
  static const char *const paths[] = {"/dev/tpmrm0", "/dev/tpm0"};
  for (size_t i = 0; i < 2; i++) {
    int fd = open(paths[i], O_RDWR | O_CLOEXEC);
    if (fd >= 0) {
      close(fd);
      return true;
    }
  }
  return false;
}

static void detect_host_vbs_policy(MimeVm *vm)
{
  mime_hv_init(vm);
  bool has_uefi = access("/sys/firmware/efi", F_OK) == 0;
  uint8_t sb = 0;
  bool has_sb = has_uefi && ((read_secure_boot(&sb) && sb == 1u) ||
                             secure_boot_forced());
  uint64_t tpm_ver = 0;
  bool has_tpm2 =
      read_sysfs_u64("/sys/class/tpm/tpm0/tpm_version_major", 10, &tpm_ver) &&
      tpm_ver >= 2u && host_tpm_rw_accessible(vm);
  vm->hv_host_iommu = host_has_iommu();
  bool has_slat = true;
  if (access("/sys/module/kvm_amd/parameters/npt", F_OK) == 0)
    has_slat = read_sysfs_flag("/sys/module/kvm_amd/parameters/npt");
  else if (access("/sys/module/kvm_intel/parameters/ept", F_OK) == 0)
    has_slat = read_sysfs_flag("/sys/module/kvm_intel/parameters/ept");
  vm->hv_host_apicv =
      read_sysfs_flag("/sys/module/kvm_amd/parameters/avic") ||
      read_sysfs_flag("/sys/module/kvm_intel/parameters/enable_apicv");
  bool has_virt = false;
  uint32_t h1[4] = {};
  host_cpuid(1u, 0, h1);
  if (h1[2] & (1u << 5))
    has_virt = true;
  uint32_t host[4] = {};
  host_cpuid(0x80000000u, 0, host);
  if (host[0] >= 0x80000001u) {
    uint32_t he1[4] = {};
    host_cpuid(0x80000001u, 0, he1);
    if (he1[2] & (1u << 2))
      has_virt = true;
  }
  vm->hv_host_virt_caps =
      (has_virt ? 1u : 0u) | ((has_virt && has_slat) ? 2u : 0u);
  if (host[0] >= 0x80000008u) {
    host_cpuid(0x80000008u, 0, host);
    vm->hv_phys_bits = (uint8_t)(host[0] & 0xFFu);
  }
  if (!vm->hv_phys_bits)
    vm->hv_phys_bits = 40u;
  vm->hv_vbs_active = has_uefi && has_sb && has_tpm2 && has_slat;
}

static void sanitize_intel_pmu_cpuid(uint32_t regs[4])
{
  uint32_t ver = regs[0] & 0xFFu;
  if (ver == 0u) {
    regs[0] = regs[1] = regs[2] = regs[3] = 0u;
    return;
  }
  if (ver > 5u)
    ver = 5u;
  uint32_t gp = (regs[0] >> 8) & 0xFFu;
  if (gp > 8u)
    gp = 8u;
  uint32_t gp_w = (regs[0] >> 16) & 0xFFu;
  if (gp && gp_w == 0u)
    gp_w = 48u;
  if (gp_w > 64u)
    gp_w = 64u;
  uint32_t ebx_len = (regs[0] >> 24) & 0xFFu;
  if (ebx_len > 8u)
    ebx_len = 8u;
  regs[0] = ver | (gp << 8) | (gp_w << 16) | (ebx_len << 24);
  if (ebx_len < 32u)
    regs[1] &= (1u << ebx_len) - 1u;

  uint32_t fixed = ver >= 2u ? (regs[3] & 0x1Fu) : 0u;
  if (fixed > 4u)
    fixed = 4u;
  uint32_t fixed_w = ver >= 2u ? ((regs[3] >> 5) & 0xFFu) : 0u;
  if (fixed && fixed_w == 0u)
    fixed_w = 48u;
  if (fixed_w > 64u)
    fixed_w = 64u;
  uint32_t any_depr = ver >= 5u ? (regs[3] & (1u << 15)) : 0u;
  regs[3] = fixed | (fixed_w << 5) | any_depr;
  if (ver >= 5u && fixed > 0u) {
    uint32_t fmask = (1u << fixed) - 1u;
    regs[2] &= fmask;
    if (!regs[2])
      regs[2] = fmask;
  }
  else {
    regs[2] = 0u;
  }
}

static void clamp_kvm_intel_pmu_cpuid(const uint32_t kvm_r[4],
                                      const uint32_t host_r[4],
                                      uint32_t out[4])
{
  uint32_t kver = kvm_r[0] & 0xFFu;
  uint32_t hver = host_r[0] & 0xFFu;
  uint32_t ver = kver < hver ? kver : hver;
  if (ver == 0u) {
    out[0] = out[1] = out[2] = out[3] = 0u;
    return;
  }
  uint32_t kgp = (kvm_r[0] >> 8) & 0xFFu;
  uint32_t hgp = (host_r[0] >> 8) & 0xFFu;
  uint32_t gp = kgp < hgp ? kgp : hgp;
  uint32_t kgpw = (kvm_r[0] >> 16) & 0xFFu;
  uint32_t hgpw = (host_r[0] >> 16) & 0xFFu;
  uint32_t gpw = (hgpw && (!kgpw || hgpw < kgpw)) ? hgpw : kgpw;
  uint32_t kelen = (kvm_r[0] >> 24) & 0xFFu;
  uint32_t helen = (host_r[0] >> 24) & 0xFFu;
  uint32_t elen = kelen < helen ? kelen : helen;
  out[0] = ver | (gp << 8) | (gpw << 16) | (elen << 24);
  uint32_t emask = elen < 32u ? ((1u << elen) - 1u) : ~0u;
  out[1] = (kvm_r[1] | host_r[1]) & emask;

  uint32_t kfx = ver >= 2u ? (kvm_r[3] & 0x1Fu) : 0u;
  uint32_t hfx = ver >= 2u ? (host_r[3] & 0x1Fu) : 0u;
  uint32_t fx = kfx < hfx ? kfx : hfx;
  uint32_t kfxw = ver >= 2u ? ((kvm_r[3] >> 5) & 0xFFu) : 0u;
  uint32_t hfxw = ver >= 2u ? ((host_r[3] >> 5) & 0xFFu) : 0u;
  uint32_t fxw = (hfxw && (!kfxw || hfxw < kfxw)) ? hfxw : kfxw;
  uint32_t any_depr = ver >= 5u ? ((kvm_r[3] | host_r[3]) & (1u << 15)) : 0u;
  out[3] = fx | (fxw << 5) | any_depr;
  if (ver >= 5u && fx > 0u) {
    uint32_t fmask = (1u << fx) - 1u;
    out[2] = (kvm_r[2] & host_r[2]) & fmask;
    if (!out[2])
      out[2] = fmask;
  }
  else {
    out[2] = 0u;
  }
}

static void sanitize_intel_arch_lbr_cpuid(uint32_t regs[4])
{
  uint32_t depths = regs[0] & 0x0Fu;
  if (!depths) {
    regs[0] = regs[1] = regs[2] = regs[3] = 0u;
    return;
  }
  regs[0] = (regs[0] & 0xC0000000u) | depths;
  regs[1] &= 0x07u;
  regs[2] &= 0x07u;
  regs[3] = 0u;
}

static uint32_t clamp_intel_cache_eax(const MimeVm *vm, uint32_t host_eax)
{
  uint32_t pkg_logical =
    vm->logical_per_pkg ? vm->logical_per_pkg : vm->vcpu_count;
  uint32_t max_cores =
    vm->cores_per_pkg ? vm->cores_per_pkg : (g_physical_cores ? g_physical_cores : 1u);
  uint32_t max_addr_ids = 1u << (g_pkg_shift < 12u ? g_pkg_shift : 11u);
  if (max_addr_ids < pkg_logical)
    max_addr_ids = pkg_logical;
  uint32_t core_shift = g_pkg_shift > g_smt_shift
                            ? g_pkg_shift - g_smt_shift
                            : 0u;
  uint32_t max_core_ids = 1u << (core_shift < 6u ? core_shift : 5u);
  if (max_core_ids < max_cores)
    max_core_ids = max_cores;
  if (max_core_ids > 64u)
    max_core_ids = 64u;

  uint32_t share = ((host_eax >> 14) & 0xFFFu) + 1u;
  uint32_t level = (host_eax >> 5) & 7u;
  if (vm->has_module_level && level == 3u &&
      share > (1u << vm->module_shift) && share < max_addr_ids)
    share = max_addr_ids;
  if (share > max_addr_ids)
    share = max_addr_ids;
  uint32_t cores = ((host_eax >> 26) & 0x3Fu) + 1u;
  if (cores > max_core_ids)
    cores = max_core_ids;
  return (host_eax & 0x3FFFu) | ((share - 1u) << 14) | ((cores - 1u) << 26);
}

static uint32_t clamp_amd_cache_eax(const MimeVm *vm, uint32_t host_eax)
{
  uint32_t pkg_logical =
    vm->logical_per_pkg ? vm->logical_per_pkg : vm->vcpu_count;
  uint32_t max_addr_ids = 1u << (g_pkg_shift < 12u ? g_pkg_shift : 11u);
  if (max_addr_ids < pkg_logical)
    max_addr_ids = pkg_logical;
  uint32_t share = ((host_eax >> 14) & 0xFFFu) + 1u;
  if (share > max_addr_ids)
    share = max_addr_ids;
  return (host_eax & ~(0xFFFu << 14)) | ((share - 1u) << 14);
}

static void detect_cpu_vendor(MimeVm *vm)
{
  const MimeHardwareProfile *model = mime_hardware_profile();
  g_vendor = mime_cpu_detect_host_vendor();
  if (model && model->cpu_vendor && model->cpu_vendor[0]) {
    MimeCpuVendor ov = mime_cpu_vendor_from_string(model->cpu_vendor);
    if (ov != MIME_CPU_VENDOR_OTHER)
      g_vendor = ov;
  }
  vm->hv_is_amd = vendor_is_amd_like();
}

static bool load_cpuid(MimeVm *vm, bool umsr_ok)
{
  free(g_cpuid);
  g_cpuid = nullptr;
  g_cpuid_room = 0;

  int n = 256;
  for (;;) {
    size_t sz = sizeof(*g_cpuid) + (size_t)n * sizeof(struct kvm_cpuid_entry2);
    g_cpuid = calloc(1, sz);
    g_cpuid->nent = (uint32_t)n;
    if (ioctl(vm->kvm_fd, KVM_GET_SUPPORTED_CPUID, g_cpuid) == 0)
      break;
    free(g_cpuid);
    g_cpuid = nullptr;
    if (errno != E2BIG || n > 4096) {
      mime_error("KVM_GET_SUPPORTED_CPUID failed: %s", strerror(errno));
      return false;
    }
    n *= 2;
  }
  g_cpuid_room = (uint32_t)n;
  g_enable_pmu = read_sysfs_flag("/sys/module/kvm/parameters/enable_pmu");
  vm->hv_host_pmu = false;
  g_intel_vmx = false;
  g_intel_waitpkg = false;
  g_intel_arch_lbr = false;
  g_intel_hybrid = false;
  g_emulate_intel_pmu = false;
  g_emulate_amd_pmu = vendor_is_amd_like() && !g_enable_pmu && umsr_ok;
  g_emulate_intel_arch_lbr = false;
  g_kvm_intel_pmu = false;
  g_kvm_arch_lbr = false;
  memset(g_kvm_cpuid_0a, 0, sizeof(g_kvm_cpuid_0a));
  memset(g_kvm_cpuid_1c, 0, sizeof(g_kvm_cpuid_1c));
  g_host_svm_enabled = false;
  uint32_t cpu0 = vm->vcpus[0].host_cpu;

  uint32_t host[4] = {};
  if (vendor_is_amd_like() && !vm->hv_vbs_active) {
    uint32_t he0[4] = {}, he1[4] = {};
    host_cpuid(0x80000000u, 0, he0);
    if (he0[0] >= 0x80000001u) {
      host_cpuid(0x80000001u, 0, he1);
      for (uint32_t j = 0; j < g_cpuid->nent; j++) {
        if (g_cpuid->entries[j].function == 0x80000001u) {
          g_host_svm_enabled =
              ((g_cpuid->entries[j].ecx & he1[2]) & (1u << 2)) != 0;
          break;
        }
      }
    }
  }
  bool kvm_has_intel_pmu = false;
  bool kvm_arch_lbr = false;
  if (vendor_is_intel_like()) {
    uint32_t h0[4] = {}, h7[4] = {};
    host_cpuid_pinned(cpu0, 0, 0, h0);
    if (g_enable_pmu) {
      for (uint32_t j = 0; j < g_cpuid->nent; j++) {
        if (g_cpuid->entries[j].function == 0xAu) {
          uint32_t eax = g_cpuid->entries[j].eax;
          kvm_has_intel_pmu =
              (eax & 0xFFu) != 0u && ((eax >> 8) & 0xFFu) != 0u;
          break;
        }
      }
    }
    if (vendor_is_intel() && h0[0] >= 7u) {
      host_cpuid_pinned(cpu0, 7, 0, h7);
      g_intel_hybrid = (h7[3] & (1u << 15)) != 0;
      g_intel_arch_lbr = (h7[3] & (1u << 19)) != 0;
      if (g_intel_arch_lbr && g_enable_pmu && kvm_has_intel_pmu) {
        for (uint32_t j = 0; j < g_cpuid->nent; j++) {
          if (g_cpuid->entries[j].function == 7u &&
              g_cpuid->entries[j].index == 0u) {
            kvm_arch_lbr = (g_cpuid->entries[j].edx & (1u << 19)) != 0;
            break;
          }
        }
      }
    }
    if ((!g_enable_pmu || !kvm_has_intel_pmu) && umsr_ok && h0[0] >= 0xAu) {
      uint32_t ha[4] = {};
      host_cpuid_pinned(cpu0, 0xAu, 0, ha);
      sanitize_intel_pmu_cpuid(ha);
      if ((ha[0] & 0xFFu) > 0u && ((ha[0] >> 8) & 0xFFu) > 0u)
        g_emulate_intel_pmu = true;
    }
    if (vendor_is_intel() && g_intel_arch_lbr && !kvm_arch_lbr && umsr_ok &&
        h0[0] >= 0x1Cu) {
      uint32_t h1c[4] = {};
      host_cpuid_pinned(cpu0, 0x1Cu, 0, h1c);
      sanitize_intel_arch_lbr_cpuid(h1c);
      if (h1c[0] & 0x0Fu)
        g_emulate_intel_arch_lbr = true;
    }
  }

  g_kvm_intel_pmu = kvm_has_intel_pmu;
  g_kvm_arch_lbr = kvm_arch_lbr;
  bool kvm_has_d1_lbr = false;
  bool kvm_has_d15 = false;
  for (uint32_t j = 0; j < g_cpuid->nent; j++) {
    const struct kvm_cpuid_entry2 *ce = &g_cpuid->entries[j];
    if (ce->function == 0xDu && ce->index == 1u)
      kvm_has_d1_lbr = (ce->ecx & (1u << 15)) != 0u;
    else if (ce->function == 0xDu && ce->index == 15u)
      kvm_has_d15 = ce->eax != 0u;
  }
  bool kvm_xsave_arch_lbr =
      vendor_is_intel() && g_kvm_arch_lbr && kvm_has_d1_lbr && kvm_has_d15;

  uint32_t out = 0;
  for (uint32_t i = 0; i < g_cpuid->nent; i++) {
    struct kvm_cpuid_entry2 *e = &g_cpuid->entries[i];
    if (e->function >= 0x40000000u && e->function < 0x50000000u)
      continue;
    if (e->function == 0xBu || e->function == 0x1Fu)
      continue;
    if (e->function == 0x8000001Fu)
      continue;
    if (!vendor_is_amd_like() &&
        (e->function == 0x8000000Au ||
         (e->function >= 0x8000001Eu && e->function <= 0x80000026u)))
      continue;
    if (vendor_is_intel_like() && e->function == 4u)
      continue;
    if (vendor_is_amd_like() && e->function == 0x8000000Au) {
      if (!g_host_svm_enabled)
        continue;
      host_cpuid(0x8000000Au, 0, host);
      e->eax = host[0];
      e->ebx = host[1];
      e->ecx = host[2];
      e->edx = host[3];
    }
    if (vendor_is_amd_like() &&
        (e->function == 0x8000001Du || e->function == 0x80000026u))
      continue;
    if (vendor_is_intel_like() && e->function == 0xAu && g_emulate_intel_pmu)
      continue;
    if (e->function == 0x12u)
      continue;
    if (e->function == 0x1Cu && (!vendor_is_intel() || !kvm_arch_lbr))
      continue;
    if (e->function == 0xDu && e->index == 15u && !kvm_xsave_arch_lbr)
      continue;
    if (e->function == 0x80000000u) {
      host_cpuid(0x80000000u, 0, host);
      e->eax = host[0];
    }
    if (e->function == 1u) {
      host_cpuid_pinned(cpu0, 1, 0, host);
      uint32_t pkg_logical =
        vm->logical_per_pkg ? vm->logical_per_pkg : vm->vcpu_count;
      uint32_t max_logical = 1u << g_pkg_shift;
      if (max_logical < pkg_logical)
        max_logical = pkg_logical;
      if (max_logical > 255u)
        max_logical = 255u;
      e->ebx = (host[1] & 0x0000FFFFu) | (max_logical << 16);
      if (!g_xapic || (host[2] & (1u << 21)))
        e->ecx |= (1u << 21);
      else
        e->ecx &= ~(1u << 21);
      if (host[2] & (1u << 24))
        e->ecx |= (1u << 24);
      else
        e->ecx &= ~(1u << 24);
      if (vm->vcpu_count > 1)
        e->edx |= (1u << 28);
      else
        e->edx &= ~(1u << 28);
      /* Hyper-V hides MONITOR/MWAIT since CPUID VM exits disarm the monitor. */
      if (!vm->hv_vbs_active && (host[2] & (1u << 3)))
        e->ecx |= (1u << 3);
      else
        e->ecx &= ~(1u << 3);
      if (g_emulate_intel_pmu && vendor_is_intel() &&
          (host[2] & (1u << 15)))
        e->ecx |= (1u << 15);
      else if (!g_enable_pmu ||
               (vendor_is_intel_like() && !kvm_has_intel_pmu))
        e->ecx &= ~(1u << 15);
      if (vendor_is_intel()) {
        e->ecx |= host[2] & ((1u << 7) | (1u << 8) | (1u << 14));
        e->edx |= host[3] &
                  ((1u << 22) | (1u << 27) | (1u << 29) | (1u << 31));
      }
      if (vm->hv_vbs_active)
        e->ecx |= (1u << 31);
      else
        e->ecx &= ~(1u << 31);
      e->ecx &= ~(1u << 5);
      g_intel_vmx = false;
    }
    if (e->function == 6u) {
      host_cpuid_pinned(cpu0, 6, 0, host);
      e->eax |= host[0] & (1u << 2);
      e->ecx |= host[2] & 1u;
      if (vendor_is_intel()) {
        uint32_t intel_eax = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 6);
        if (umsr_ok) {
          intel_eax |= (1u << 7) | (1u << 8) | (1u << 9) |
                       (1u << 10) | (1u << 11);
        }
        e->eax |= host[0] & intel_eax;
        e->ebx |= host[1] & 0xFu;
        e->ecx |= host[2] & ((1u << 0) | (1u << 3));
      }
    }
    if (e->function == 7u) {
      host_cpuid_pinned(cpu0, 7, e->index, host);
      if (e->index == 0)
        e->eax = host[0] < e->eax ? host[0] : e->eax;
      else
        e->eax &= host[0];
      e->ebx &= host[1];
      e->ecx &= host[2];
      e->edx &= host[3];
      if (e->index == 0) {
        e->ebx &= ~(1u << 2);
        e->ebx |= host[1] & ((1u << 12) | (1u << 15));
        e->ecx &= ~((1u << 5) | (1u << 30));
        g_intel_waitpkg = false;
        if (vendor_is_intel()) {
          if (g_intel_hybrid)
            e->edx |= (1u << 15);
          if (g_emulate_intel_arch_lbr)
            e->edx |= (1u << 19);
          else if (!g_enable_pmu || !kvm_arch_lbr)
            e->edx &= ~(1u << 19);
        }
      }
    }
    if (vendor_is_intel_like() && e->function == 0xAu) {
      if (!g_enable_pmu || !kvm_has_intel_pmu) {
        e->eax = 0;
        e->ebx = 0;
        e->ecx = 0;
        e->edx = 0;
      }
      else {
        g_kvm_cpuid_0a[0] = e->eax;
        g_kvm_cpuid_0a[1] = e->ebx;
        g_kvm_cpuid_0a[2] = e->ecx;
        g_kvm_cpuid_0a[3] = e->edx;
        host_cpuid_pinned(cpu0, 0xAu, 0, host);
        uint32_t clamped[4] = {};
        clamp_kvm_intel_pmu_cpuid(g_kvm_cpuid_0a, host, clamped);
        e->eax = clamped[0];
        e->ebx = clamped[1];
        e->ecx = clamped[2];
        e->edx = clamped[3];
        if ((e->eax & 0xFFu) > 0u)
          vm->hv_host_pmu = true;
      }
    }
    if (e->function == 0xDu && e->index == 1u && !kvm_xsave_arch_lbr)
      e->ecx &= ~(1u << 15);
    if (vendor_is_intel() && e->function == 0x1Cu && kvm_arch_lbr) {
      g_kvm_cpuid_1c[0] = e->eax;
      g_kvm_cpuid_1c[1] = e->ebx;
      g_kvm_cpuid_1c[2] = e->ecx;
      g_kvm_cpuid_1c[3] = e->edx;
      host_cpuid_pinned(cpu0, 0x1Cu, 0, host);
      e->eax &= host[0];
      e->ebx &= host[1];
      e->ecx &= host[2];
      e->edx &= host[3];
    }
    if (e->function == 5u) {
      if (!vm->hv_vbs_active) {
        host_cpuid_pinned(cpu0, 5u, 0, host);
        e->eax = host[0];
        e->ebx = host[1];
        e->ecx = host[2];
        e->edx = host[3];
      }
      else {
        e->eax = 0;
        e->ebx = 0;
        e->ecx = 0;
        e->edx = 0;
      }
    }
    if (e->function == 0x80000007u) {
      host_cpuid(0x80000007u, 0, host);
      if (vendor_is_amd_like()) {
        e->eax = host[0];
        e->ebx = host[1];
        e->ecx = host[2];
        e->edx = host[3];
      }
      else {
        e->ebx &= host[1];
        e->ebx &= ~(1u << 3);
        e->edx &= host[3];
        e->edx |= host[3] & (1u << 8);
      }
    }
    if (vendor_is_amd_like() &&
        (e->function == 0x80000021u || e->function == 0x80000022u)) {
      host_cpuid(e->function, 0, host);
      e->eax &= host[0];
      e->ebx &= host[1];
      e->ecx &= host[2];
      e->edx &= host[3];
      if (e->function == 0x80000021u) {
        e->eax |= host[0] & (1u << 3);
      }
      if (e->function == 0x80000022u) {
        if (!g_enable_pmu) {
          e->eax = 0;
          e->ebx = 0;
          e->ecx = 0;
          e->edx = 0;
        }
        else if (e->eax & 1u) {
          vm->hv_host_pmu = true;
        }
      }
    }
    if (e->function == 0x80000001u) {
      host_cpuid(0x80000001u, 0, host);
      e->ecx &= host[2];
      e->edx &= host[3];
      if (vendor_is_amd_like()) {
        uint32_t safe_ecx = (1u << 0) | (1u << 1) | (1u << 3) | (1u << 4) |
                            (1u << 5) | (1u << 6) | (1u << 7) | (1u << 8) |
                            (1u << 10) | (1u << 12) | (1u << 13) | (1u << 17) |
                            (1u << 22) | (1u << 24) | (1u << 26) | (1u << 28) |
                            (1u << 30);
        e->ecx |= host[2] & safe_ecx;
        if (g_mwaitx && (host[2] & (1u << 29)))
          e->ecx |= (1u << 29);
        else
          e->ecx &= ~(1u << 29);
        if (!g_host_svm_enabled)
          e->ecx &= ~(1u << 2);
        if (g_emulate_amd_pmu) {
          if (host[2] & (1u << 23)) {
            e->ecx |= (1u << 23);
            vm->hv_host_pmu = true;
          }
          else {
            e->ecx &= ~(1u << 23);
          }
        }
        else if (!g_enable_pmu) {
          e->ecx &= ~(1u << 23);
        }
        else if (e->ecx & (1u << 23)) {
          vm->hv_host_pmu = true;
        }
      }
      else {
        uint32_t amd_ecx = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) |
                           (1u << 6) | (1u << 7) | (1u << 9) | (1u << 10) |
                           (1u << 12) | (1u << 13) | (1u << 15) | (1u << 17) |
                           (1u << 19) | (1u << 22) | (1u << 23) | (1u << 24) |
                           (1u << 26) | (1u << 27) | (1u << 28) | (1u << 29) |
                           (1u << 30);
        e->ecx &= ~amd_ecx;
        e->edx &= ~((1u << 22) | (1u << 30) | (1u << 31));
      }
    }
    if (e->function == 0x80000008u) {
      host_cpuid(0x80000008u, 0, host);
      e->eax &= 0xFF00FFFFu;
      e->ebx &= host[1];
      e->edx = host[3];
      if (vendor_is_amd_like()) {
        if (umsr_ok)
          e->ebx |= host[1] & (1u << 27);
        uint32_t pkg_logical =
          vm->logical_per_pkg ? vm->logical_per_pkg : vm->vcpu_count;
        uint32_t nc = pkg_logical ? pkg_logical - 1u : 0u;
        uint32_t perf = host[2] & 0x00030000u;
        e->ecx = (nc & 0xFFu) | ((g_pkg_shift & 0xFu) << 12) | perf;
      }
      uint8_t guest_pb = (uint8_t)(e->eax & 0xFFu);
      if (guest_pb && guest_pb < vm->hv_phys_bits)
        vm->hv_phys_bits = guest_pb;
    }
    g_cpuid->entries[out++] = *e;
  }
  g_cpuid->nent = out;

  uint32_t pkg_logical =
    vm->logical_per_pkg ? vm->logical_per_pkg : vm->vcpu_count;
  uint32_t max_std[4] = {};
  host_cpuid_pinned(cpu0, 0, 0, max_std);
  if (!vm->hv_vbs_active && max_std[0] >= 5u) {
    host_cpuid_pinned(cpu0, 1u, 0, host);
    if (host[2] & (1u << 3))
      host_leaf(cpu0, 5u);
  }
  if (max_std[0] >= 0xBu) {
    set_leaf(0xB, 0, true, g_smt_shift, g_threads_per_core, (1u << 8) | 0u, 0);
    set_leaf(0xB, 1, true, g_pkg_shift, pkg_logical, (2u << 8) | 1u, 0);
    for (uint32_t s = 2u; s < 12u; s++)
      set_leaf(0xB, s, true, 0, 0, s, 0);
  }
  if (max_std[0] >= 0xFu) {
    host_cpuid_pinned(cpu0, 0xFu, 0, host);
    if (host[0] || host[1] || host[2] || host[3]) {
      set_leaf(0xFu, 0, true, host[0], host[1], host[2], host[3]);
      for (uint32_t sub = 1u; sub < 4u; sub++) {
        if (host[3] & (1u << sub)) {
          uint32_t s[4] = {};
          host_cpuid_pinned(cpu0, 0xFu, sub, s);
          set_leaf(0xFu, sub, true, s[0], s[1], s[2], s[3]);
        }
      }
    }
  }
  if (max_std[0] >= 0x10u) {
    host_cpuid_pinned(cpu0, 0x10u, 0, host);
    if (host[0] || host[1] || host[2] || host[3]) {
      set_leaf(0x10u, 0, true, host[0], host[1], host[2], host[3]);
      for (uint32_t sub = 1u; sub < 4u; sub++) {
        if (host[1] & (1u << sub)) {
          uint32_t s[4] = {};
          host_cpuid_pinned(cpu0, 0x10u, sub, s);
          set_leaf(0x10u, sub, true, s[0], s[1], s[2], s[3]);
        }
      }
    }
  }

  uint32_t max_ext[4] = {};
  host_cpuid_pinned(cpu0, 0x80000000u, 0, max_ext);
  if ((vendor_is_intel_like() || vendor_is_amd_like()) &&
      max_ext[0] >= 0x80000006u)
    host_leaf(cpu0, 0x80000006u);

  if (vendor_is_intel_like()) {
    if (vendor_is_intel() && max_std[0] >= 2u)
      host_leaf(cpu0, 2u);
    if (g_emulate_intel_pmu && max_std[0] >= 0xAu) {
      host_cpuid_pinned(cpu0, 0xAu, 0, host);
      sanitize_intel_pmu_cpuid(host);
      if ((host[0] & 0xFFu) > 0u && ((host[0] >> 8) & 0xFFu) > 0u) {
        set_leaf(0xAu, 0, false, host[0], host[1], host[2], host[3]);
        vm->hv_host_pmu = true;
      }
    }
    if (max_std[0] >= 4u) {
      for (uint32_t sub = 0; sub < 16u; sub++) {
        host_cpuid_pinned(cpu0, 4, sub, host);
        if ((host[0] & 0x1Fu) == 0) {
          set_leaf(4, sub, true, 0, 0, 0, 0);
          break;
        }
        uint32_t eax = clamp_intel_cache_eax(vm, host[0]);
        set_leaf(4, sub, true, eax, host[1], host[2], host[3]);
      }
    }
    if (max_std[0] >= 0x15u) {
      host_cpuid_pinned(cpu0, 0x15u, 0, host);
      if (host[0] || host[1] || host[2]) {
        set_leaf(0x15u, 0, false, host[0], host[1], host[2], host[3]);
      }
    }
    if (max_std[0] >= 0x16u) {
      host_cpuid_pinned(cpu0, 0x16u, 0, host);
      if (host[0] || host[1] || host[2]) {
        set_leaf(0x16u, 0, false, host[0], host[1], host[2], host[3]);
      }
    }
    if (vendor_is_intel()) {
      if (max_std[0] >= 0x1Au) {
        host_cpuid_pinned(cpu0, 0x1Au, 0, host);
        if (host[0]) {
          set_leaf(0x1Au, 0, false, host[0], host[1], host[2], host[3]);
        }
      }
      if (g_emulate_intel_arch_lbr && max_std[0] >= 0x1Cu) {
        host_cpuid_pinned(cpu0, 0x1Cu, 0, host);
        sanitize_intel_arch_lbr_cpuid(host);
        if (host[0] & 0x0Fu) {
          set_leaf(0x1Cu, 0, false, host[0], host[1], host[2], host[3]);
        }
      }
      if (max_std[0] >= 0x1Fu) {
        /* Each 0x1F subleaf holds the shift and thread count for the next
         * domain. Core type 2 targets Module when present, and Module type 3
         * targets Package. */
        bool has_mod = vm->has_module_level &&
                       vm->module_shift > g_smt_shift &&
                       vm->module_shift < g_pkg_shift;
        uint32_t s = 0;
        set_leaf(0x1Fu, s, true, g_smt_shift, g_threads_per_core,
                 (1u << 8) | s, 0);
        s++;
        if (has_mod) {
          uint32_t mthr = vm->vcpus[0].module_threads
                              ? vm->vcpus[0].module_threads
                              : g_threads_per_core;
          set_leaf(0x1Fu, s, true, vm->module_shift, mthr, (2u << 8) | s, 0);
          s++;
          set_leaf(0x1Fu, s, true, g_pkg_shift, pkg_logical, (3u << 8) | s,
                   0);
          s++;
        }
        else {
          set_leaf(0x1Fu, s, true, g_pkg_shift, pkg_logical, (2u << 8) | s,
                   0);
          s++;
        }
        for (; s < 12u; s++)
          set_leaf(0x1Fu, s, true, 0, 0, s, 0);
      }
    }
  }
  else if (vendor_is_amd_like()) {
    static const uint32_t leaves[] = {
      0x80000005u, 0x80000019u, 0x8000001Au,
      0x8000001Bu, 0x8000001Fu, 0x80000020u,
    };
    for (size_t i = 0; i < sizeof(leaves) / sizeof(leaves[0]); i++) {
      if (max_ext[0] >= leaves[i])
        host_leaf(cpu0, leaves[i]);
    }
    if (max_ext[0] >= 0x8000001Du) {
      for (uint32_t sub = 0; sub < 16u; sub++) {
        host_cpuid_pinned(cpu0, 0x8000001Du, sub, host);
        if ((host[0] & 0x1Fu) == 0u) {
          set_leaf(0x8000001Du, sub, true, 0, 0, 0, 0);
          break;
        }
        uint32_t eax = clamp_amd_cache_eax(vm, host[0]);
        set_leaf(0x8000001Du, sub, true, eax, host[1], host[2], host[3]);
      }
    }
    if (max_ext[0] >= 0x8000001Eu) {
      host_cpuid(0x8000001Eu, 0, host);
      set_leaf(0x8000001Eu, 0, false, host[0], host[1], host[2], host[3]);
    }
    if (max_ext[0] >= 0x80000023u) {
      host_cpuid(0x80000023u, 0, host);
      if (!host[0] && !host[1] && !host[2] && !host[3])
        set_leaf(0x80000023u, 0, false, 0, 0, 0, 0);
    }
    if (max_ext[0] >= 0x80000026u) {
      uint32_t s = 0;
      for (uint32_t sub = 0; sub < 6u; sub++) {
        host_cpuid_pinned(cpu0, 0x80000026u, sub, host);
        uint32_t ltype = (host[2] >> 8) & 0xFFu;
        if (!ltype)
          break;
        uint32_t hi_eax = host[0] & 0xE0000000u;
        uint32_t hi_ebx = host[1] & 0xFFFF0000u;
        if (ltype == 1u) {
          set_leaf(0x80000026u, s, true, hi_eax | (g_smt_shift & 0x1Fu),
                   hi_ebx | (g_threads_per_core & 0xFFFFu), (1u << 8) | s, 0);
          s++;
        }
        else if (ltype == 2u || ltype == 3u) {
          uint32_t shift = host[0] & 0x1Fu;
          if (ltype == 2u && g_amd_ccx_shift > shift)
            shift = g_amd_ccx_shift;
          if (shift < g_smt_shift)
            shift = g_smt_shift;
          if (shift > g_pkg_shift)
            shift = g_pkg_shift;
          uint32_t cnt = 0;
          uint32_t b0 = vm->vcpus[0].apic_id >> shift;
          for (uint32_t j = 0; j < vm->vcpu_count; j++) {
            if ((vm->vcpus[j].apic_id >> shift) == b0)
              cnt++;
          }
          if (!cnt)
            cnt = vm->vcpu_count;
          set_leaf(0x80000026u, s, true, hi_eax | (shift & 0x1Fu),
                   hi_ebx | (cnt & 0xFFFFu), (ltype << 8) | s, 0);
          s++;
        }
        else if (ltype == 4u) {
          set_leaf(0x80000026u, s, true, hi_eax | (g_pkg_shift & 0x1Fu),
                   hi_ebx | (vm->vcpu_count & 0xFFFFu), (4u << 8) | s, 0);
          s++;
        }
      }
      if (s > 0u) {
        for (; s < 8u; s++)
          set_leaf(0x80000026u, s, true, 0, 0, s, 0);
      }
    }
  }

  brand_leaves();
  uint32_t max_basic = 0;
  uint32_t max_ext_pop = 0;
  for (uint32_t i = 0; i < g_cpuid->nent; i++) {
    uint32_t fn = g_cpuid->entries[i].function;
    if (fn < 0x40000000u && fn > max_basic)
      max_basic = fn;
    else if (fn >= 0x80000000u && fn < 0x80000100u && fn > max_ext_pop)
      max_ext_pop = fn;
  }
  for (uint32_t i = 0; i < g_cpuid->nent; i++) {
    if (g_cpuid->entries[i].function == 0u && max_basic) {
      if (vendor_is_intel_like() || g_cpuid->entries[i].eax < max_basic)
        g_cpuid->entries[i].eax = max_basic;
    }
    else if (g_cpuid->entries[i].function == 0x80000000u && max_ext_pop) {
      g_cpuid->entries[i].eax = max_ext_pop;
    }
  }
  if (vm->hv_vbs_active) {
    for (uint32_t leaf = 0x40000000u; leaf <= 0x4000000Bu; leaf++) {
      uint32_t hv[4];
      mime_hv_cpuid_leaf(vm, leaf, hv);
      set_leaf(leaf, 0, false, hv[0], hv[1], hv[2], hv[3]);
    }
  }
  uint32_t front = 0;
  for (uint32_t target = 0u; target <= 1u; target++) {
    for (uint32_t i = front; i < g_cpuid->nent; i++) {
      if (g_cpuid->entries[i].function == target &&
          g_cpuid->entries[i].index == 0u) {
        if (i != front) {
          struct kvm_cpuid_entry2 tmp = g_cpuid->entries[front];
          g_cpuid->entries[front] = g_cpuid->entries[i];
          g_cpuid->entries[i] = tmp;
        }
        front++;
        break;
      }
    }
  }
  return true;
}

#ifndef KVM_CAP_X86_APIC_BUS_CYCLES_NS
#define KVM_CAP_X86_APIC_BUS_CYCLES_NS 237
#endif

static uint64_t compute_apic_hz(const MimeVm *vm)
{
  if (vendor_is_intel_like() && g_cpuid) {
    for (uint32_t i = 0; i < g_cpuid->nent; i++) {
      const struct kvm_cpuid_entry2 *e = &g_cpuid->entries[i];
      if (e->function != 0x15u || e->index != 0u) {
        continue;
      }
      if (e->ecx >= 1000000u) {
        return (uint64_t)e->ecx;
      }
      if (e->eax && e->ebx) {
        uint64_t tsc = vm->msr_cfg.nominal_mhz * 1000000ull;
        if (!tsc) {
          for (uint32_t j = 0; j < g_cpuid->nent; j++) {
            const struct kvm_cpuid_entry2 *f = &g_cpuid->entries[j];
            if (f->function == 0x16u && f->index == 0u && f->eax) {
              tsc = (uint64_t)(f->eax & 0xFFFFu) * 1000000ull;
              break;
            }
          }
        }
        if (tsc) {
          uint64_t freq =
            (uint64_t)(((__uint128_t)tsc * (uint64_t)e->eax) / e->ebx);
          if (freq >= 1000000ull && freq <= 500000000ull) {
            return freq;
          }
        }
      }
      break;
    }
  }
  return 100000000ull;
}

static bool cpuid_has(uint32_t function, int reg, int bit)
{
    for (uint32_t i = 0; i < g_cpuid->nent; i++) {
        const struct kvm_cpuid_entry2 *e = &g_cpuid->entries[i];
        if (e->function == function && e->index == 0) {
            uint32_t v = reg == 0 ? e->eax : reg == 1 ? e->ebx : reg == 2 ? e->ecx : e->edx;
            return (v >> bit) & 1;
        }
    }
    return false;
}

static void on_kick(int sig)
{
    (void)sig;
}

/* the host's interrupt reaches processor 0 at MIME_X64_IRQ_VECTOR, from an eventfd any thread can write. */
static bool create_irq(MimeVm *vm)
{
    struct kvm_irq_routing *r = calloc(1, sizeof(*r) + sizeof(struct kvm_irq_routing_entry));
    r->nr = 1;
    r->entries[0].gsi = IRQ_GSI;
    r->entries[0].type = KVM_IRQ_ROUTING_MSI;
    r->entries[0].u.msi.address_lo = 0xFEE00000u;
    r->entries[0].u.msi.data = MIME_X64_IRQ_VECTOR;
    int result = ioctl(vm->vm_fd, KVM_SET_GSI_ROUTING, r);
    free(r);
    if (result != 0) {
        mime_error("KVM_SET_GSI_ROUTING failed: %s", strerror(errno));
        return false;
    }
    vm->irq_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    struct kvm_irqfd irqfd = {.fd = (uint32_t)vm->irq_fd, .gsi = IRQ_GSI};
    if (vm->irq_fd < 0 || ioctl(vm->vm_fd, KVM_IRQFD, &irqfd) != 0) {
        mime_error("KVM_IRQFD failed: %s", strerror(errno));
        return false;
    }
    return true;
}

static uint64_t compute_pci_mmio_floor(const MimePaths *paths)
{
  uint64_t floor = 0x80000000ull;

  char path[MIME_PATH_MAX];
  mime_path_join(path, sizeof(path), paths->state, "pci.bin");
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd >= 0) {
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size > (off_t)sizeof(MimePciCapture) &&
        st.st_size < (64 << 20)) {
      MimePciCapture *cap = malloc((size_t)st.st_size);
      if (cap) {
        size_t got = 0;
        ssize_t r;
        while (got < (size_t)st.st_size &&
               (r = read(fd, (uint8_t *)cap + got,
                         (size_t)st.st_size - got)) > 0) {
          got += (size_t)r;
        }
        if (got == (size_t)st.st_size && cap->magic == MIME_PCI_MAGIC &&
            sizeof(*cap) + (size_t)cap->count * sizeof(MimePciHostFunction) ==
              got) {
          for (uint32_t i = 0; i < cap->count; i++) {
            const MimePciHostFunction *f = &cap->functions[i];
            const uint8_t *c = f->config;
            uint8_t hdr = c[0x0E] & 0x7Fu;
            uint32_t nbars = hdr == 0 ? 6u : (hdr == 1 ? 2u : 0u);
            for (uint32_t b = 0; b < nbars; b++) {
              uint32_t val = 0;
              memcpy(&val, c + 0x10 + 4 * b, sizeof(val));
              bool is_io = (val & 1u) != 0;
              bool is_64 = !is_io && (val & 6u) == 4u;
              uint64_t base = val & ~0xFull;
              if (is_64 && b + 1u < nbars) {
                uint32_t hi = 0;
                memcpy(&hi, c + 0x14 + 4 * b, sizeof(hi));
                base |= (uint64_t)hi << 32;
              }
              if (!is_io && f->sizes[b] && base >= 0x10000000ull &&
                  base < floor) {
                floor = base;
              }
              if (is_64) {
                b++;
              }
            }
            if (hdr == 1) {
              uint16_t mb = 0, ml = 0;
              memcpy(&mb, c + 0x20, sizeof(mb));
              memcpy(&ml, c + 0x22, sizeof(ml));
              uint64_t base = (uint64_t)(mb & 0xFFF0u) << 16;
              uint64_t lim = ((uint64_t)(ml & 0xFFF0u) << 16) | 0xFFFFFull;
              if (base >= 0x10000000ull && base <= lim && base < floor) {
                floor = base;
              }
              uint16_t pb = 0, pl = 0;
              memcpy(&pb, c + 0x24, sizeof(pb));
              memcpy(&pl, c + 0x26, sizeof(pl));
              uint64_t pbase = (uint64_t)(pb & 0xFFF0u) << 16;
              uint64_t plim = ((uint64_t)(pl & 0xFFF0u) << 16) | 0xFFFFFull;
              if ((c[0x24] & 0xFu) == 1u) {
                uint32_t pbu = 0, plu = 0;
                memcpy(&pbu, c + 0x28, sizeof(pbu));
                memcpy(&plu, c + 0x2C, sizeof(plu));
                pbase |= (uint64_t)pbu << 32;
                plim |= (uint64_t)plu << 32;
              }
              if (pbase >= 0x10000000ull && pbase <= plim && pbase < floor) {
                floor = pbase;
              }
            }
          }
        }
        free(cap);
      }
    }
    close(fd);
  }

  MimeFirmware *fw = nullptr;
  size_t fw_size = 0;
  if (mime_firmware_load(paths, &fw, &fw_size)) {
    const uint8_t *blob = (const uint8_t *)fw;
    for (uint32_t i = 0; i < fw->count; i++) {
      const MimeFirmwareTable *t = &fw->tables[i];
      if ((size_t)t->offset + t->length > fw_size) {
        continue;
      }
      const uint8_t *tbl = blob + t->offset;
      if (t->signature == 0x4746434Du && t->length >= 60u) {
        for (uint32_t at = 44u; at + 16u <= t->length; at += 16u) {
          uint64_t base = 0;
          memcpy(&base, tbl + at, sizeof(base));
          uint64_t start = base + ((uint64_t)tbl[at + 10u] << 20);
          if (start >= 0x10000000ull && start < floor) {
            floor = start;
          }
        }
      }
      else if (t->signature == 0x43495041u && t->length >= 44u) {
        uint32_t pos = 44u;
        while (pos + 2u <= t->length) {
          uint8_t rlen = tbl[pos + 1u];
          if (rlen < 2u || pos + rlen > t->length) {
            break;
          }
          if (tbl[pos] == 1u && rlen >= 12u) {
            uint32_t addr = 0;
            memcpy(&addr, tbl + pos + 4u, sizeof(addr));
            if (addr >= 0x10000000u && (uint64_t)addr < floor) {
              floor = addr;
            }
          }
          pos += rlen;
        }
      }
      else if (t->signature == 0x54455048u && t->length >= 52u) {
        uint64_t addr = 0;
        memcpy(&addr, tbl + 44u, sizeof(addr));
        if (addr >= 0x10000000ull && addr < floor) {
          floor = addr;
        }
      }
      else if (t->signature == 0x324D5054u && t->length >= 48u) {
        uint64_t ca = 0;
        memcpy(&ca, tbl + 40u, sizeof(ca));
        uint64_t base = ca & ~0xFFFull;
        if (base >= 0x10000000ull && base < floor) {
          floor = base;
        }
      }
    }
    free(fw);
  }

  floor &= ~0x7FFFFFull;
  if (floor < 0x10000000ull) {
    floor = 0x10000000ull;
  }
  return floor;
}

bool mime_vm_create(MimeVm *vm, const MimePaths *paths, uint64_t ram_size,
                    int tpm_fd)
{
    memset(vm, 0, sizeof(*vm));
    vm->paths = paths;
    vm->tpm_fd = tpm_fd;
    uint64_t phys_ram = ram_size;
    /*
     * guest frames are anonymous MAP_NORESERVE memory swapped by the host, so size the slot to hold physical RAM plus
     * host swap and the dynamic page files pagefile.c can add, while reporting phys_ram as installed memory.
     */
    uint64_t swap_cap = host_swap_size() / 2 + MIME_MAX(phys_ram * 3 / 2, 2ull << 30);
    ram_size = MIME_ALIGN_DOWN(MIME_MIN(phys_ram + swap_cap + (swap_cap >> 5), MIME_VMM_MAX_RAM), 2ull << 20);
    if (ram_size < phys_ram)
        ram_size = phys_ram;
    vm->ram_size = ram_size;
    vm->phys_ram_size = phys_ram;
    vm->pci_mmio_floor = compute_pci_mmio_floor(paths);
    vm->low_base_phys = 0x1000ull;
    vm->low_base_size = 0x9E000ull;
    vm->acpi_reclaim_size = 0x400000ull;
    vm->acpi_reclaim_base = vm->pci_mmio_floor - vm->acpi_reclaim_size;
    vm->low_ram_base = 0x100000ull;
    vm->low_ram_size = vm->acpi_reclaim_base - vm->low_ram_base;
    vm->vcpu_count = host_cpu_count();
    vm->kvm_fd = vm->vm_fd = vm->irq_fd = -1;
    vm->next_slot = SLOT_FIRST_WINDOW;
    pthread_mutex_init(&vm->lock, nullptr);
    pthread_cond_init(&vm->vcpu_cond, nullptr);
    pthread_mutex_init(&vm->fs_lock, nullptr);
    pthread_mutex_init(&vm->window_lock, nullptr);

    vm->kvm_fd = open("/dev/kvm", O_RDWR | O_CLOEXEC);
    if (vm->kvm_fd < 0) {
        mime_error("cannot open /dev/kvm: %s; is kvm enabled and are you in the kvm group?", strerror(errno));
        return false;
    }
    if (ioctl(vm->kvm_fd, KVM_GET_API_VERSION, 0) != KVM_API_VERSION) {
        mime_error("unsupported kvm api version");
        return false;
    }
    g_vcpu_mmap_size = ioctl(vm->kvm_fd, KVM_GET_VCPU_MMAP_SIZE, 0);
    vm->vm_fd = ioctl(vm->kvm_fd, KVM_CREATE_VM, 0);
    if (vm->vm_fd < 0 || g_vcpu_mmap_size <= 0) {
        mime_error("KVM_CREATE_VM failed: %s", strerror(errno));
        return false;
    }
    int max_vcpus = ioctl(vm->kvm_fd, KVM_CHECK_EXTENSION, KVM_CAP_MAX_VCPUS);
    if (max_vcpus > 0 && vm->vcpu_count > (uint32_t)max_vcpus)
        vm->vcpu_count = (uint32_t)max_vcpus;
    int sync_caps = ioctl(vm->kvm_fd, KVM_CHECK_EXTENSION, KVM_CAP_SYNC_REGS);
    if (!sync_caps) {
      mime_error("kvm lacks KVM_CAP_SYNC_REGS");
      return false;
    }
#ifdef KVM_SYNC_X86_SREGS
    vm->sync_sregs = (sync_caps & KVM_SYNC_X86_SREGS) != 0;
#endif
    /* intel needs these pages for its real mode emulation, unused by a guest starting in long mode. */
    ioctl(vm->vm_fd, KVM_SET_TSS_ADDR, 0xFFFBD000ul);
    uint64_t identity = 0xFFFBC000ull;
    ioctl(vm->vm_fd, KVM_SET_IDENTITY_MAP_ADDR, &identity);
    struct kvm_enable_cap split = {.cap = KVM_CAP_SPLIT_IRQCHIP, .args = {IRQ_GSI}};
    if (ioctl(vm->vm_fd, KVM_ENABLE_CAP, &split) != 0) {
        mime_error("kvm cannot keep the local apics in the kernel: %s", strerror(errno));
        return false;
    }
    detect_cpu_vendor(vm);
    struct kvm_enable_cap triple = {.cap = KVM_CAP_X86_TRIPLE_FAULT_EVENT};
    int triple_event = ioctl(vm->vm_fd, KVM_ENABLE_CAP, &triple) == 0;
#ifdef KVM_CAP_DISABLE_QUIRKS2
    int quirks = ioctl(vm->vm_fd, KVM_CHECK_EXTENSION, KVM_CAP_DISABLE_QUIRKS2);
    if (quirks > 0) {
      uint64_t want = 0;
#ifdef KVM_X86_QUIRK_FIX_HYPERCALL_INSN
      want |= (uint64_t)KVM_X86_QUIRK_FIX_HYPERCALL_INSN;
#endif
#ifdef KVM_X86_QUIRK_MWAIT_NEVER_UD_FAULTS
      want |= (uint64_t)KVM_X86_QUIRK_MWAIT_NEVER_UD_FAULTS;
#endif
#ifdef KVM_X86_QUIRK_CD_NW_CLEARED
      want |= (uint64_t)KVM_X86_QUIRK_CD_NW_CLEARED;
#endif
#ifdef KVM_X86_QUIRK_OUT_7E_INC_RIP
      want |= (uint64_t)KVM_X86_QUIRK_OUT_7E_INC_RIP;
#endif
#ifdef KVM_X86_QUIRK_MISC_ENABLE_NO_MWAIT
      if (vendor_is_intel_like())
        want |= (uint64_t)KVM_X86_QUIRK_MISC_ENABLE_NO_MWAIT;
#endif
      uint64_t mask = (uint64_t)(unsigned int)quirks & want;
      if (mask) {
        struct kvm_enable_cap dq = {
          .cap = KVM_CAP_DISABLE_QUIRKS2,
          .args = {mask},
        };
        if (ioctl(vm->vm_fd, KVM_ENABLE_CAP, &dq) != 0)
          mime_warn("KVM_CAP_DISABLE_QUIRKS2 failed: %s", strerror(errno));
      }
    }
#endif
    bool umsr_ok = false;
#ifdef KVM_CAP_X86_USER_SPACE_MSR
    struct kvm_enable_cap umsr = {
      .cap = KVM_CAP_X86_USER_SPACE_MSR,
      .args = {KVM_MSR_EXIT_REASON_UNKNOWN | KVM_MSR_EXIT_REASON_INVAL |
               KVM_MSR_EXIT_REASON_FILTER},
    };
    umsr_ok = ioctl(vm->vm_fd, KVM_ENABLE_CAP, &umsr) == 0;
#endif
    if (!triple_event)
        mime_error("kvm cannot report the state of a triple fault: %s", strerror(errno));
    compute_guest_topology(vm);
    g_xapic = host_wants_xapic(vm->max_apic_id);
    g_mwaitx = guest_runs_mwaitx(vm);
    detect_host_vbs_policy(vm);
    if (!umsr_ok && vm->hv_vbs_active) {
      mime_warn("disabling Hyper-V VBS without KVM userspace MSR support");
      vm->hv_vbs_active = false;
    }
#ifdef KVM_CAP_EXIT_HYPERCALL
    int hc_mask = ioctl(vm->vm_fd, KVM_CHECK_EXTENSION,
                        KVM_CAP_EXIT_HYPERCALL);
    if (hc_mask > 0) {
      struct kvm_enable_cap hc_cap = {
        .cap = KVM_CAP_EXIT_HYPERCALL,
        .args = {(uint64_t)(unsigned int)hc_mask},
      };
      if (ioctl(vm->vm_fd, KVM_ENABLE_CAP, &hc_cap) != 0)
        mime_warn("KVM_CAP_EXIT_HYPERCALL failed: %s", strerror(errno));
    }
#endif
#if defined(KVM_CAP_XEN_HVM) && defined(KVM_XEN_HVM_CONFIG) && \
    defined(KVM_XEN_HVM_CONFIG_INTERCEPT_HCALL)
    int xen_caps = ioctl(vm->vm_fd, KVM_CHECK_EXTENSION, KVM_CAP_XEN_HVM);
    if (xen_caps > 0 &&
        ((unsigned int)xen_caps & KVM_XEN_HVM_CONFIG_INTERCEPT_HCALL)) {
      struct kvm_xen_hvm_config xcfg = {
        .flags = KVM_XEN_HVM_CONFIG_INTERCEPT_HCALL,
        .msr = 0x40000FFFu,
      };
      if (ioctl(vm->vm_fd, KVM_XEN_HVM_CONFIG, &xcfg) != 0)
        mime_warn("KVM_XEN_HVM_CONFIG failed: %s", strerror(errno));
    }
#endif
#if defined(KVM_CAP_TSC_CONTROL) && defined(KVM_SET_TSC_KHZ)
    if (ioctl(vm->vm_fd, KVM_CHECK_EXTENSION, KVM_CAP_TSC_CONTROL) > 0) {
      const char *env_tsc = getenv("MIME_TSC_KHZ");
      if (env_tsc && *env_tsc && strcmp(env_tsc, "native") != 0 &&
          strcmp(env_tsc, "0") != 0) {
        char *end = nullptr;
        unsigned long parsed = strtoul(env_tsc, &end, 10);
        if (!*end && parsed >= 500000ul && parsed <= 10000000ul)
          vm->tsc_target_khz = (uint32_t)parsed;
        else
          mime_warn("MIME_TSC_KHZ=%s is not 500000 to 10000000, ignored",
                    env_tsc);
      }
    }
#endif
#ifdef KVM_CAP_XSAVE2
    int xsz = ioctl(vm->vm_fd, KVM_CHECK_EXTENSION, KVM_CAP_XSAVE2);
    if (xsz > (int)sizeof(struct kvm_xsave))
      g_xsave_size = (size_t)xsz;
#endif
    if (!load_cpuid(vm, umsr_ok))
        return false;
    bool kvm_has_pmu =
        g_enable_pmu && (vendor_is_intel_like() ? g_kvm_intel_pmu : true);
    if (!mime_msr_init_vm(vm, g_cpuid, phys_ram, umsr_ok, g_enable_pmu,
                          kvm_has_pmu, g_emulate_intel_pmu, g_intel_vmx,
                          g_intel_waitpkg, g_intel_arch_lbr,
                          g_emulate_intel_arch_lbr, g_host_svm_enabled,
                          false)) {
      mime_warn("x86 msr subsystem initialization failed");
    }
    g_apic_hz = 1000000000ull;
    if (ioctl(vm->vm_fd, KVM_CHECK_EXTENSION,
              KVM_CAP_X86_APIC_BUS_CYCLES_NS) > 0) {
      uint64_t apic_hz = compute_apic_hz(vm);
      uint64_t cycle_ns =
        apic_hz ? (1000000000ull + apic_hz / 2ull) / apic_hz : 10ull;
      if (!cycle_ns)
        cycle_ns = 1ull;
      struct kvm_enable_cap apic_cap = {
        .cap = KVM_CAP_X86_APIC_BUS_CYCLES_NS,
        .args = {cycle_ns},
      };
      if (ioctl(vm->vm_fd, KVM_ENABLE_CAP, &apic_cap) != 0) {
        mime_warn("KVM_CAP_X86_APIC_BUS_CYCLES_NS failed: %s",
                  strerror(errno));
      }
      else {
        g_apic_hz = apic_hz ? apic_hz : (1000000000ull / cycle_ns);
      }
    }
    if (!cpuid_has(0x80000001, 3, 26)) {
        mime_error("the processor has no 1 GiB pages, which the guest's file windows need");
        return false;
    }

    /*
     * reserves uncommitted RAM aligned to 2 MiB, using huge pages where available so guest blocks align with host
     * pages.
     */
    uint64_t align = 2ull << 20;
    uint8_t *raw = mmap(nullptr, ram_size + align, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw == MAP_FAILED) {
        mime_error("cannot reserve %llu bytes of guest memory", (unsigned long long)ram_size);
        return false;
    }
    vm->ram = (uint8_t *)MIME_ALIGN_UP((uintptr_t)raw, (uintptr_t)align);
    if (vm->ram != raw)
        munmap(raw, (size_t)(vm->ram - raw));
    munmap(vm->ram + ram_size, (size_t)(raw + align - vm->ram));
    /* When THP is already [always], MADV_HUGEPAGE adds synchronous compaction
     * stalls under defrag=[madvise] without granting extra huge pages. */
    vm->huge_pages = thp_enabled_always()
      ? true
      : (madvise(vm->ram, ram_size, MADV_HUGEPAGE) == 0);
    /* guest memory stays out of core dumps, a crash would otherwise write gigabytes. */
    madvise(vm->ram, ram_size, MADV_DONTDUMP);
    if (!set_slot(vm, SLOT_RAM, MIME_RAM_BASE, ram_size, vm->ram, false))
        return false;

    /* the system files, read only, straight from the executable's pages in the page cache. */
    if (((uintptr_t)mime_rom & 0xFFF) || !set_slot(vm, SLOT_ROM, MIME_ROM_BASE, MIME_ALIGN_UP(mime_rom_size(), 0x1000),
                                                   (void *)mime_rom, true)) {
        mime_error("cannot map the system files");
        return false;
    }
    if (!create_irq(vm))
        return false;

    vm->low_base_slot = mmap(nullptr, (size_t)vm->low_base_size,
                             PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
                             -1, 0);
    if (vm->low_base_slot != MAP_FAILED) {
      madvise(vm->low_base_slot, (size_t)vm->low_base_size, MADV_DONTDUMP);
      if (!set_slot(vm, SLOT_LOW_BASE, vm->low_base_phys, vm->low_base_size,
                    vm->low_base_slot, false)) {
        munmap(vm->low_base_slot, (size_t)vm->low_base_size);
        vm->low_base_slot = nullptr;
      }
    }
    else {
      vm->low_base_slot = nullptr;
    }

    vm->low_ram_slot = mmap(nullptr, (size_t)vm->low_ram_size,
                            PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
                            -1, 0);
    if (vm->low_ram_slot != MAP_FAILED) {
      madvise(vm->low_ram_slot, (size_t)vm->low_ram_size, MADV_DONTDUMP);
      if (!set_slot(vm, SLOT_LOW_RAM, vm->low_ram_base, vm->low_ram_size,
                    vm->low_ram_slot, false)) {
        munmap(vm->low_ram_slot, (size_t)vm->low_ram_size);
        vm->low_ram_slot = nullptr;
      }
    }
    else {
      vm->low_ram_slot = nullptr;
    }

    vm->acpi_reclaim_slot = mmap(nullptr, (size_t)vm->acpi_reclaim_size,
                                 PROT_READ | PROT_WRITE,
                                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
                                 -1, 0);
    if (vm->acpi_reclaim_slot != MAP_FAILED) {
      madvise(vm->acpi_reclaim_slot, (size_t)vm->acpi_reclaim_size,
              MADV_DONTDUMP);
      if (!set_slot(vm, SLOT_ACPI_RECLAIM, vm->acpi_reclaim_base,
                    vm->acpi_reclaim_size, vm->acpi_reclaim_slot, false)) {
        munmap(vm->acpi_reclaim_slot, (size_t)vm->acpi_reclaim_size);
        vm->acpi_reclaim_slot = nullptr;
      }
    }
    else {
      vm->acpi_reclaim_slot = nullptr;
    }

    struct sigaction sa = {.sa_handler = on_kick};
    sigemptyset(&sa.sa_mask);
    sigaction(KICK_SIGNAL, &sa, nullptr);

  if (!mime_vm_init_boot(vm))
    return false;
  vm->low_bda_slot = mmap(nullptr, 0x1000, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (vm->low_bda_slot != MAP_FAILED) {
    uint8_t *bda = vm->low_bda_slot;
    uint16_t ebda_seg = 0x9FC0u;
    uint16_t equip = 0x0026u;
    uint16_t base_kb = 640u;
    uint16_t cols = 80u;
    uint16_t page_sz = 0x1000u;
    uint16_t crtc = 0x03D4u;
    uint16_t char_h = 16u;
    memcpy(bda + 0x40Eu, &ebda_seg, sizeof(ebda_seg));
    memcpy(bda + 0x410u, &equip, sizeof(equip));
    memcpy(bda + 0x413u, &base_kb, sizeof(base_kb));
    bda[0x449u] = 0x03u;
    memcpy(bda + 0x44Au, &cols, sizeof(cols));
    memcpy(bda + 0x44Cu, &page_sz, sizeof(page_sz));
    memcpy(bda + 0x463u, &crtc, sizeof(crtc));
    bda[0x475u] = 1u;
    bda[0x484u] = 24u;
    memcpy(bda + 0x485u, &char_h, sizeof(char_h));
    bda[0x496u] = 0x10u;
    madvise(vm->low_bda_slot, 0x1000, MADV_DONTDUMP);
    if (!set_slot(vm, SLOT_LOW_BDA, 0x0ull, 0x1000ull, vm->low_bda_slot,
                  true)) {
      munmap(vm->low_bda_slot, 0x1000);
      vm->low_bda_slot = nullptr;
    }
  }
  else {
    vm->low_bda_slot = nullptr;
  }
  if (!mime_pci_init(vm)) {
    return false;
  }
  mime_vm_publish_acpi_reclaim(vm);
  if (vm->bios_rom_ready) {
    vm->bios_rom_slot = mmap(nullptr, sizeof(vm->bios_rom),
                             PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (vm->bios_rom_slot != MAP_FAILED) {
      memcpy(vm->bios_rom_slot, vm->bios_rom, sizeof(vm->bios_rom));
      madvise(vm->bios_rom_slot, sizeof(vm->bios_rom), MADV_DONTDUMP);
      if (!set_slot(vm, SLOT_BIOS_ROM, 0xE0000ull, sizeof(vm->bios_rom),
                    vm->bios_rom_slot, true)) {
        munmap(vm->bios_rom_slot, sizeof(vm->bios_rom));
        vm->bios_rom_slot = nullptr;
      }
    }
    else {
      vm->bios_rom_slot = nullptr;
    }
  }
    vm->boot->irq_intid = MIME_X64_IRQ_VECTOR;
    vm->boot->memory_block_shift = transparent_huge_pages(vm) ? 21 : 12;
    vm->boot->swap_size = host_swap_size();
    vm->boot->phys_ram_size = phys_ram;
    vm->boot->vbs_enabled = vm->hv_vbs_active ? 1u : 0u;
    vm->boot->hvci_enabled = vm->hv_vbs_active ? 1u : 0u;
    vm->boot->host_apicv = vm->hv_host_apicv ? 1u : 0u;
    vm->boot->apic_hz = g_apic_hz;
    vm->boot->cpu_package_count = g_pkg_count ? g_pkg_count : 1u;
    vm->boot->cpu_node_count = g_node_count ? g_node_count : 1u;
    for (uint32_t i = 0; i < vm->vcpu_count && i < 64u; i++) {
      vm->boot->cpu_package[i] = (uint8_t)vm->vcpus[i].package_id;
      vm->boot->cpu_node[i] = (uint8_t)vm->vcpus[i].node_id;
    }
    fill_cpu_ranks(vm);
    if (vm->hv_vbs_active) {
      vm->boot->host_virt_caps = vm->hv_host_virt_caps;
    }
    else {
      uint8_t caps = 0;
      if (vendor_is_amd_like() && g_host_svm_enabled &&
          cpuid_has(0x80000001u, 2, 2)) {
        caps |= 1u;
        if (cpuid_has(0x8000000Au, 3, 0))
          caps |= 2u;
      }
      else if (vendor_is_intel_like() && g_intel_vmx &&
               cpuid_has(1u, 2, 5)) {
        caps |= 1u;
        if (vm->hv_host_virt_caps & 2u)
          caps |= 2u;
      }
      vm->boot->host_virt_caps = caps;
    }
    pthread_mutex_init(&vm->exec_trap_lock, nullptr);
    pthread_cond_init(&vm->exec_trap_cond, nullptr);
    return true;
}

static int exec_trap_find_page(const MimeVm *vm, uint64_t gpa)
{
  uint64_t page = gpa & ~0xFFFull;
  uint32_t lo = 0;
  uint32_t hi = vm->exec_trap_page_count;
  while (lo < hi) {
    uint32_t mid = lo + ((hi - lo) >> 1);
    if (vm->exec_trap_gpa[mid] < page)
      lo = mid + 1u;
    else
      hi = mid;
  }
  if (lo < vm->exec_trap_page_count && vm->exec_trap_gpa[lo] == page)
    return (int)lo;
  return -1;
}

bool mime_vm_is_exec_trap_gpa(MimeVm *vm, uint64_t gpa, uint64_t len)
{
  if (!len || !__atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE))
    return false;
  uint64_t end = gpa + len;
  if (end < gpa)
    return false;
  uint64_t first = gpa & ~0xFFFull;
  uint64_t last = (end - 1ull) & ~0xFFFull;
  for (uint32_t i = 0; i < vm->exec_trap_page_count; i++) {
    uint64_t p = vm->exec_trap_gpa[i];
    if (p >= first && p <= last)
      return true;
    if (p > last)
      break;
  }
  return false;
}

const uint8_t *mime_vm_exec_trap_shadow(MimeVm *vm, uint64_t gpa, uint64_t len)
{
  if (!len || !vm->exec_trap_shadow ||
      !__atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE))
    return nullptr;
  uint64_t off = gpa & 0xFFFull;
  if (len > MIME_PAGE_SIZE - off)
    return nullptr;
  int idx = exec_trap_find_page(vm, gpa);
  if (idx < 0)
    return nullptr;
  return vm->exec_trap_shadow + (size_t)idx * MIME_PAGE_SIZE + off;
}

static bool exec_trap_is_canonical(uint64_t val)
{
  return ((int64_t)(val << 16) >> 16) == (int64_t)val;
}

static bool trap_park_other_vcpus(MimeVm *vm, uint32_t self_index);
static void trap_unpark_other_vcpus(MimeVm *vm);

static bool hv_gpa_in_ram(const MimeVm *vm, uint64_t gpa)
{
  if ((gpa & 0xFFFull) != 0 || gpa < MIME_RAM_BASE)
    return false;
  uint64_t off = gpa - MIME_RAM_BASE;
  return off <= vm->ram_size && MIME_PAGE_SIZE <= vm->ram_size - off;
}

static bool hv_is_hypercall_gpa(const MimeVm *vm, uint64_t gpa)
{
  if (!__atomic_load_n(&vm->hv_hypercall_trap_active, __ATOMIC_ACQUIRE))
    return false;
  uint64_t hc = __atomic_load_n(&vm->hv_hypercall_gpa, __ATOMIC_ACQUIRE);
  return hc != 0 && (gpa & ~0xFFFull) == hc;
}

static bool exec_trap_add_gpa(MimeVm *vm, uint64_t *sorted, uint32_t *count,
                              uint64_t gpa)
{
  if (!hv_gpa_in_ram(vm, gpa))
    return false;
  if (hv_is_hypercall_gpa(vm, gpa))
    return false;
  for (uint32_t j = 0; j < *count; j++) {
    if (sorted[j] == gpa)
      return true;
  }
  if (*count >= MIME_EXEC_TRAP_MAX_PAGES)
    return false;
  sorted[(*count)++] = gpa;
  return true;
}

bool mime_vm_exec_trap_install(MimeVm *vm, uint64_t cfg_gpa, uint64_t cfg_len)
{
  if (cfg_len < sizeof(MimeExecTrapConfig))
    return false;
  const MimeExecTrapConfig *src =
      mime_vm_phys(vm, cfg_gpa, sizeof(MimeExecTrapConfig));
  if (!src)
    return false;
  MimeExecTrapConfig cfg = *src;
  bool msr_only = (cfg.page_count == 0 && cfg.entry_count == 0 &&
                   vm->lstar_msr_virt && cfg.lstar_va && cfg.cstar_va);
  if (!msr_only) {
    /* the exec trap is the default; MIME_IDT_EXEC_TRAP=0 selects the kvas
       trampolines for a comparison. */
    const char *idt_trap = getenv("MIME_IDT_EXEC_TRAP");
    if (idt_trap && idt_trap[0] == '0')
      return false;
    if (!cfg.page_count || cfg.page_count > MIME_EXEC_TRAP_MAX_PAGES ||
        !cfg.entry_count || cfg.entry_count > MIME_EXEC_TRAP_MAX_ENTRIES)
      return false;
  }
  if ((cfg.lstar_va != 0) != (cfg.lstar_target != 0) ||
      (cfg.cstar_va != 0) != (cfg.cstar_target != 0))
    return false;
  if (cfg.lstar_va && (!exec_trap_is_canonical(cfg.lstar_va) ||
                       !exec_trap_is_canonical(cfg.lstar_target)))
    return false;
  if (cfg.cstar_va && (!exec_trap_is_canonical(cfg.cstar_va) ||
                       !exec_trap_is_canonical(cfg.cstar_target)))
    return false;

  pthread_mutex_lock(&vm->hv_lock);
  if (!trap_park_other_vcpus(vm, UINT32_MAX)) {
    pthread_mutex_unlock(&vm->hv_lock);
    return false;
  }
  if (__atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE)) {
    trap_unpark_other_vcpus(vm);
    pthread_mutex_unlock(&vm->hv_lock);
    return false;
  }

  if (msr_only) {
    vm->exec_trap_page_count = 0;
    vm->exec_trap_entry_count = 0;
    vm->exec_trap_shadow = nullptr;
    vm->exec_trap_va_min = ~0ull;
    vm->exec_trap_va_max = 0;
    vm->exec_trap_lstar_va = cfg.lstar_va;
    vm->exec_trap_lstar_target = cfg.lstar_target;
    vm->exec_trap_cstar_va = cfg.cstar_va;
    vm->exec_trap_cstar_target = cfg.cstar_target;
    __atomic_store_n(&vm->exec_trap_active, true, __ATOMIC_RELEASE);
    trap_unpark_other_vcpus(vm);
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  }

  uint64_t sorted[MIME_EXEC_TRAP_MAX_PAGES];
  uint32_t n = 0;
  for (uint32_t i = 0; i < cfg.page_count; i++) {
    if (!exec_trap_add_gpa(vm, sorted, &n, cfg.pages_gpa[i])) {
      trap_unpark_other_vcpus(vm);
      pthread_mutex_unlock(&vm->hv_lock);
      return false;
    }
  }
  if (!vm->lstar_msr_virt) {
    if (cfg.lstar_page_gpa &&
        !exec_trap_add_gpa(vm, sorted, &n, cfg.lstar_page_gpa)) {
      trap_unpark_other_vcpus(vm);
      pthread_mutex_unlock(&vm->hv_lock);
      return false;
    }
    if (cfg.cstar_page_gpa &&
        !exec_trap_add_gpa(vm, sorted, &n, cfg.cstar_page_gpa)) {
      trap_unpark_other_vcpus(vm);
      pthread_mutex_unlock(&vm->hv_lock);
      return false;
    }
  }
  for (uint32_t i = 1; i < n; i++) {
    uint64_t key = sorted[i];
    uint32_t j = i;
    while (j > 0 && sorted[j - 1u] > key) {
      sorted[j] = sorted[j - 1u];
      j--;
    }
    sorted[j] = key;
  }

  uint8_t *shadow = malloc((size_t)n * MIME_PAGE_SIZE);
  if (!shadow) {
    trap_unpark_other_vcpus(vm);
    pthread_mutex_unlock(&vm->hv_lock);
    return false;
  }
  for (uint32_t i = 0; i < n; i++) {
    memcpy(shadow + (size_t)i * MIME_PAGE_SIZE,
           vm->ram + (sorted[i] - MIME_RAM_BASE), MIME_PAGE_SIZE);
  }

  memset(vm->exec_trap_hash, 0, sizeof(vm->exec_trap_hash));
  uint64_t va_min = ~0ull;
  uint64_t va_max = 0;
  for (uint32_t i = 0; i < cfg.entry_count; i++) {
    uint64_t gva = cfg.entries[i].guest_va;
    uint64_t tva = cfg.entries[i].target_va;
    if (!gva || !tva) {
      free(shadow);
      trap_unpark_other_vcpus(vm);
      pthread_mutex_unlock(&vm->hv_lock);
      return false;
    }
    vm->exec_trap_entries[i] = cfg.entries[i];
    if (gva < va_min)
      va_min = gva;
    if (gva > va_max)
      va_max = gva;
    uint32_t slot =
        (uint32_t)(((gva ^ (gva >> 13)) * 0x9E3779B97F4A7C15ull) >> 54) &
        1023u;
    bool placed = false;
    for (uint32_t p = 0; p < 1024u; p++) {
      uint32_t idx = (slot + p) & 1023u;
      if (!vm->exec_trap_hash[idx]) {
        vm->exec_trap_hash[idx] = (uint16_t)(i + 1u);
        placed = true;
        break;
      }
      if (vm->exec_trap_entries[vm->exec_trap_hash[idx] - 1u].guest_va ==
          gva) {
        vm->exec_trap_entries[vm->exec_trap_hash[idx] - 1u].target_va = tva;
        placed = true;
        break;
      }
    }
    if (!placed) {
      free(shadow);
      trap_unpark_other_vcpus(vm);
      pthread_mutex_unlock(&vm->hv_lock);
      return false;
    }
  }

  __atomic_store_n(&vm->exec_trap_page_count, n, __ATOMIC_RELEASE);
  memcpy(vm->exec_trap_gpa, sorted, (size_t)n * sizeof(sorted[0]));
  vm->exec_trap_shadow = shadow;
  vm->exec_trap_va_min = va_min;
  vm->exec_trap_va_max = va_max;
  vm->exec_trap_entry_count = cfg.entry_count;
  vm->exec_trap_lstar_va = vm->lstar_msr_virt ? cfg.lstar_va : 0;
  vm->exec_trap_lstar_target = vm->lstar_msr_virt ? cfg.lstar_target : 0;
  vm->exec_trap_cstar_va = vm->lstar_msr_virt ? cfg.cstar_va : 0;
  vm->exec_trap_cstar_target = vm->lstar_msr_virt ? cfg.cstar_target : 0;
  __atomic_store_n(&vm->exec_trap_active, true, __ATOMIC_RELEASE);

  for (uint32_t i = 0; i < n; i++) {
    if (mprotect(vm->ram + (sorted[i] - MIME_RAM_BASE), MIME_PAGE_SIZE,
                 PROT_NONE) != 0) {
      for (uint32_t j = 0; j < i; j++) {
        mprotect(vm->ram + (sorted[j] - MIME_RAM_BASE), MIME_PAGE_SIZE,
                 PROT_READ | PROT_WRITE);
      }
      __atomic_store_n(&vm->exec_trap_active, false, __ATOMIC_RELEASE);
      vm->exec_trap_page_count = 0;
      vm->exec_trap_entry_count = 0;
      vm->exec_trap_lstar_va = 0;
      vm->exec_trap_lstar_target = 0;
      vm->exec_trap_cstar_va = 0;
      vm->exec_trap_cstar_target = 0;
      vm->exec_trap_shadow = nullptr;
      free(shadow);
      trap_unpark_other_vcpus(vm);
      pthread_mutex_unlock(&vm->hv_lock);
      return false;
    }
  }

  trap_unpark_other_vcpus(vm);
  pthread_mutex_unlock(&vm->hv_lock);
  return true;
}

bool mime_vm_hv_hypercall_transition(MimeVm *vm, uint64_t new_gpa,
                                     uint64_t old_gpa, bool old_vtl_protected)
{
  if (!vm || !vm->ram)
    return false;
  if (new_gpa && !hv_gpa_in_ram(vm, new_gpa))
    return false;
  if (old_gpa && !hv_gpa_in_ram(vm, old_gpa))
    return false;

  bool parked = trap_park_other_vcpus(vm, UINT32_MAX);
  if (!parked) {
    if (new_gpa || !vm->stopping)
      return false;
    pthread_mutex_lock(&vm->exec_trap_lock);
    for (uint32_t i = 0; i < vm->vcpu_count; i++) {
      if (__atomic_load_n(&vm->vcpus[i].running, __ATOMIC_SEQ_CST)) {
        pthread_mutex_unlock(&vm->exec_trap_lock);
        return false;
      }
    }
  }

  if (new_gpa && __atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE) &&
      exec_trap_find_page(vm, new_gpa) >= 0) {
    if (parked)
      trap_unpark_other_vcpus(vm);
    else
      pthread_mutex_unlock(&vm->exec_trap_lock);
    return false;
  }

  if (old_gpa && old_gpa != new_gpa) {
    int prot = old_vtl_protected ? PROT_READ : (PROT_READ | PROT_WRITE);
    if (mprotect(vm->ram + (old_gpa - MIME_RAM_BASE), MIME_PAGE_SIZE, prot) !=
        0) {
      if (parked)
        trap_unpark_other_vcpus(vm);
      else
        pthread_mutex_unlock(&vm->exec_trap_lock);
      return false;
    }
  }
  if (new_gpa) {
    if (mprotect(vm->ram + (new_gpa - MIME_RAM_BASE), MIME_PAGE_SIZE,
                 PROT_NONE) != 0) {
      if (old_gpa && old_gpa != new_gpa) {
        mprotect(vm->ram + (old_gpa - MIME_RAM_BASE), MIME_PAGE_SIZE,
                 PROT_NONE);
      }
      if (parked)
        trap_unpark_other_vcpus(vm);
      else
        pthread_mutex_unlock(&vm->exec_trap_lock);
      return false;
    }
  }

  __atomic_store_n(&vm->hv_hypercall_gpa, new_gpa, __ATOMIC_RELEASE);
  __atomic_store_n(&vm->hv_hypercall_trap_active, new_gpa != 0,
                   __ATOMIC_RELEASE);

  if (parked)
    trap_unpark_other_vcpus(vm);
  else
    pthread_mutex_unlock(&vm->exec_trap_lock);
  return true;
}

bool mime_vm_vtl_protect(MimeVm *vm, uint64_t gpa, uint64_t len, bool writable)
{
  if (!len || (gpa & 0xFFFull) || (len & 0xFFFull))
    return false;
  if (gpa < MIME_RAM_BASE || gpa + len < gpa ||
      gpa + len > MIME_RAM_BASE + vm->ram_size)
    return false;
  uint64_t hc_gpa = __atomic_load_n(&vm->hv_hypercall_trap_active,
                                    __ATOMIC_ACQUIRE)
                        ? __atomic_load_n(&vm->hv_hypercall_gpa,
                                          __ATOMIC_ACQUIRE)
                        : 0;
  bool has_hc = hc_gpa && hc_gpa >= gpa && hc_gpa < gpa + len;
  if (mime_vm_is_exec_trap_gpa(vm, gpa, len) || has_hc) {
    uint64_t off = 0;
    int prot = writable ? (PROT_READ | PROT_WRITE) : PROT_READ;
    while (off < len) {
      uint64_t p = gpa + off;
      if (!mime_vm_is_exec_trap_gpa(vm, p, MIME_PAGE_SIZE) &&
          (!has_hc || p != hc_gpa)) {
        if (mprotect(vm->ram + (p - MIME_RAM_BASE), MIME_PAGE_SIZE, prot) != 0)
          return false;
      }
      off += MIME_PAGE_SIZE;
    }
    return true;
  }
  void *host = vm->ram + (gpa - MIME_RAM_BASE);
  int prot = writable ? (PROT_READ | PROT_WRITE) : PROT_READ;
  return mprotect(host, (size_t)len, prot) == 0;
}

bool mime_vcpu_get_cr3(MimeVcpu *vcpu, uint64_t *cr3_out)
{
  struct kvm_sregs sregs;
  if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) != 0)
    return false;
  *cr3_out = sregs.cr3;
  return true;
}

/*
 * returns unused guest pages to the host. no host thread may retain them; GPU and audio close before freeing. KVM
 * drops mappings through the MMU notifier, and subsequent reads return zeros until written.
 */
void mime_vm_discard(MimeVm *vm, uint64_t pa, uint64_t len)
{
  if (mime_hv_is_gpa_protected(vm, pa, len))
    return;
  if (mime_vm_is_exec_trap_gpa(vm, pa, len))
    return;
  if (madvise(vm->ram + (pa - MIME_RAM_BASE), len, MADV_DONTNEED) != 0)
    mime_error("cannot discard guest memory at 0x%llx",
               (unsigned long long)pa);
}

void mime_vm_advise(MimeVm *vm, uint64_t pa, uint64_t len, uint32_t advice)
{
  uint64_t start = MIME_ALIGN_DOWN(pa, (uint64_t)MIME_HOST_PAGE);
  uint64_t end = MIME_ALIGN_UP(pa + len, (uint64_t)MIME_HOST_PAGE);
  uint8_t *host = vm->ram + (start - MIME_RAM_BASE);
  if (advice == MIME_MEM_SPARSE) {
    /* A single metadata access should not commit an entire huge page. */
    madvise(host, end - start, MADV_NOHUGEPAGE);
  }
#ifdef MADV_POPULATE_WRITE
  else if (advice == MIME_MEM_BULK_WRITE && start == pa && end == pa + len &&
           len && len <= (512u << 10)) {
    /* Populate writable pages first. A read fault can install a shared zero
     * page that faults again when the guest writes the upload. */
    if (madvise(host, len, MADV_POPULATE_WRITE) == 0)
      mime_kvm_prefault(vm, pa, len);
  }
#endif
}

void mime_vm_raise_irq(MimeVm *vm, uint32_t bits)
{
    __atomic_fetch_or(&vm->shared->irq_pending, bits, __ATOMIC_SEQ_CST);
    uint64_t one = 1;
    if (write(vm->irq_fd, &one, sizeof(one)) < 0 && errno != EAGAIN)
        mime_error("cannot raise the guest interrupt: %s", strerror(errno));
}

void mime_vm_shutdown(MimeVm *vm)
{
    /*
     * closes channels left open at power-off before driver teardown; otherwise driver threads may remain blocked on
     * GPU work and crash during process destruction.
     */
    mime_audio_close_all();
    mime_camera_close_all();
    mime_codec_close_all();
    mime_vk_close_all();
    mime_gpu_close_all();
}

void mime_vm_destroy(MimeVm *vm)
{
    for (uint32_t i = 0; i < vm->vcpu_count; i++) {
        if (vm->vcpus[i].thread)
            pthread_join(vm->vcpus[i].thread, nullptr);
    }
    mime_fs_close_all(vm);
    mime_net_close_all();
    for (uint32_t i = 0; i < vm->vcpu_count; i++) {
        if (vm->vcpus[i].run)
            munmap(vm->vcpus[i].run, (size_t)g_vcpu_mmap_size);
        if (vm->vcpus[i].fd > 0)
            close(vm->vcpus[i].fd);
    }
    pthread_mutex_lock(&g_prefault_lock);
    if (g_prefault_fd >= 0) {
      close(g_prefault_fd);
      g_prefault_fd = -1;
    }
    pthread_mutex_unlock(&g_prefault_lock);
    if (vm->irq_fd >= 0)
        close(vm->irq_fd);
    if (vm->vm_fd >= 0)
        close(vm->vm_fd);
    if (vm->kvm_fd >= 0)
        close(vm->kvm_fd);
    mime_hv_destroy(vm);
    if (__atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE)) {
      for (uint32_t i = 0; i < vm->exec_trap_page_count; i++) {
        mprotect(vm->ram + (vm->exec_trap_gpa[i] - MIME_RAM_BASE),
                 MIME_PAGE_SIZE, PROT_READ | PROT_WRITE);
      }
      __atomic_store_n(&vm->exec_trap_active, false, __ATOMIC_RELEASE);
      free(vm->exec_trap_shadow);
      vm->exec_trap_shadow = nullptr;
      vm->exec_trap_page_count = 0;
    }
    pthread_cond_destroy(&vm->exec_trap_cond);
    pthread_mutex_destroy(&vm->exec_trap_lock);
    if (vm->bios_rom_slot && vm->bios_rom_slot != MAP_FAILED) {
      munmap(vm->bios_rom_slot, sizeof(vm->bios_rom));
      vm->bios_rom_slot = nullptr;
    }
    if (vm->low_bda_slot && vm->low_bda_slot != MAP_FAILED) {
      munmap(vm->low_bda_slot, 0x1000);
      vm->low_bda_slot = nullptr;
    }
    if (vm->low_base_slot && vm->low_base_slot != MAP_FAILED) {
      munmap(vm->low_base_slot, (size_t)vm->low_base_size);
      vm->low_base_slot = nullptr;
    }
    if (vm->low_ram_slot && vm->low_ram_slot != MAP_FAILED) {
      munmap(vm->low_ram_slot, (size_t)vm->low_ram_size);
      vm->low_ram_slot = nullptr;
    }
    if (vm->acpi_reclaim_slot && vm->acpi_reclaim_slot != MAP_FAILED) {
      munmap(vm->acpi_reclaim_slot, (size_t)vm->acpi_reclaim_size);
      vm->acpi_reclaim_slot = nullptr;
    }
    if (vm->ram)
        munmap(vm->ram, vm->ram_size);
    mime_pci_destroy(vm);
}

/* ------------------------------------------------------------------ vcpus */

static void dump_state(MimeVcpu *vcpu, const char *why);

void mime_vcpu_kick(MimeVcpu *vcpu)
{
    if (vcpu->run)
        __atomic_store_n(&vcpu->run->immediate_exit, 1, __ATOMIC_SEQ_CST);
    if (vcpu->thread)
        pthread_kill(vcpu->thread, KICK_SIGNAL);
}

struct MimeWake {
    int fd;
    uint16_t port;
    uint32_t number;
};

MimeWake *mime_wake_create_port(MimeVm *vm, uint16_t port, uint32_t number)
{
    (void)vm;
    MimeWake *wake = calloc(1, sizeof(*wake));
    if (!wake)
        return nullptr;
    wake->port = port;
    wake->number = number;
    wake->fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (wake->fd < 0) {
        free(wake);
        return nullptr;
    }
    return wake;
}

MimeWake *mime_wake_create(MimeVm *vm, uint32_t number)
{
    return mime_wake_create_port(vm, MIME_VK_KICK_PORT, number);
}

void mime_wake_destroy(MimeVm *vm, MimeWake *wake)
{
    (void)vm;
    if (!wake)
        return;
    close(wake->fd);
    free(wake);
}

void mime_wake_signal(MimeWake *wake)
{
    uint64_t one = 1;
    /* a full counter is a wake that is already there. */
    if (write(wake->fd, &one, sizeof(one)) < 0 && errno != EAGAIN)
        mime_warn("a wake is lost: %s", strerror(errno));
}

bool mime_wake_wait(MimeWake *wake, uint32_t milliseconds)
{
    struct pollfd wait = {.fd = wake->fd, .events = POLLIN};
    uint64_t count;
    return poll(&wait, 1, (int)milliseconds) > 0 && read(wake->fd, &count, sizeof(count)) == sizeof(count);
}

void mime_vcpu_request_dump(MimeVm *vm)
{
    g_dump_requested = true;
    for (uint32_t i = 0; i < vm->vcpu_count; i++)
        mime_vcpu_kick(&vm->vcpus[i]);
}

static void set_segment(struct kvm_segment *s, uint16_t selector, uint8_t type, bool code)
{
    memset(s, 0, sizeof(*s));
    s->base = 0;
    s->limit = 0xFFFFFFFF;
    s->selector = selector;
    s->type = type;
    s->present = 1;
    s->s = 1;
    s->g = 1;
    s->l = code;
    s->db = !code;
}

#if defined(KVM_SET_TSC_KHZ) && defined(KVM_GET_TSC_KHZ)
/* the first vcpu decides for all: the machine has one counter frequency. */
static bool scale_vcpu_tsc(MimeVcpu *vcpu, int host_khz)
{
  MimeVm *vm = vcpu->vm;
  bool ok = true;
  pthread_mutex_lock(&vm->lock);
  uint32_t target = vm->tsc_target_khz;
  if (target) {
    bool set = host_khz > 0 && (uint32_t)host_khz > target &&
               ioctl(vcpu->fd, KVM_SET_TSC_KHZ, (unsigned long)target) == 0;
    if (vm->tsc_scaled) {
      ok = set;
      if (!ok)
        mime_error("vcpu %u cannot run its counter at %u kHz", vcpu->index,
                   target);
    }
    else if (set) {
      __atomic_store_n(&vm->tsc_hz, (uint64_t)target * 1000ull,
                       __ATOMIC_RELEASE);
      __atomic_store_n(&vm->tsc_scaled, true, __ATOMIC_RELEASE);
    }
    else {
      vm->tsc_target_khz = 0;
      mime_warn("the counter stays at %d kHz, KVM cannot slow it to %u kHz",
                host_khz, target);
    }
  }
  pthread_mutex_unlock(&vm->lock);
  return ok;
}
#endif

/* leaf 0x15 may leave the crystal out, which then is one of a few. */
static uint64_t tsc_crystal_hz(const MimeVm *vm,
                               const struct kvm_cpuid_entry2 *e)
{
  static const uint32_t known[] = {19200000u, 24000000u, 25000000u, 38400000u};
  if (e->ecx)
    return e->ecx;
  uint64_t host_hz = __atomic_load_n(&vm->host_tsc_hz, __ATOMIC_ACQUIRE);
  if (!host_hz)
    host_hz = vm->msr_cfg.nominal_mhz * 1000000ull;
  uint64_t hz = (uint64_t)((__uint128_t)host_hz * e->eax / e->ebx);
  for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
    uint64_t diff = hz > known[i] ? hz - known[i] : known[i] - hz;
    if (diff < known[i] / 100u)
      return known[i];
  }
  hz -= hz % 1000ull;
  return hz ? hz : 24000000ull;
}

static bool setup_vcpu(MimeVcpu *vcpu)
{
    MimeVm *vm = vcpu->vm;
    uint32_t tpc = vcpu->threads_per_core ? vcpu->threads_per_core : 1u;
    uint32_t pkg_cnt = 0;
    for (uint32_t j = 0; j < vm->vcpu_count; j++) {
      if (vm->vcpus[j].package_id == vcpu->package_id)
        pkg_cnt++;
    }
    if (!pkg_cnt)
      pkg_cnt = vm->vcpu_count;
    struct kvm_cpuid2 *cpuid = calloc(1, sizeof(*cpuid) + g_cpuid->nent * sizeof(struct kvm_cpuid_entry2));
    memcpy(cpuid, g_cpuid, sizeof(*cpuid) + g_cpuid->nent * sizeof(struct kvm_cpuid_entry2));
    for (uint32_t i = 0; i < cpuid->nent; i++) {
      struct kvm_cpuid_entry2 *e = &cpuid->entries[i];
      if (e->function == 1)
        e->ebx = (e->ebx & 0x00FFFFFFu) | ((vcpu->apic_id & 0xFFu) << 24);
      if (e->function == 0xB || e->function == 0x1F) {
        e->edx = vcpu->apic_id;
        uint32_t ltype = (e->ecx >> 8) & 0xFFu;
        if (e->index == 0) {
          e->eax = g_smt_shift;
          e->ebx = tpc;
        }
        else if (e->function == 0x1F && ltype == 2u &&
                 vm->has_module_level && vm->module_shift > g_smt_shift &&
                 vm->module_shift < g_pkg_shift) {
          e->ebx = vcpu->module_threads ? vcpu->module_threads : tpc;
        }
        else if (ltype != 0u) {
          e->ebx = pkg_cnt;
        }
      }
      if (vendor_is_intel_like() && e->function == 4u) {
        uint32_t h4[4] = {};
        host_cpuid_pinned(vcpu->host_cpu, 4u, e->index, h4);
        if ((h4[0] & 0x1Fu) == 0u) {
          e->eax = e->ebx = e->ecx = e->edx = 0;
        }
        else {
          e->eax = clamp_intel_cache_eax(vm, h4[0]);
          e->ebx = h4[1];
          e->ecx = h4[2];
          e->edx = h4[3];
        }
      }
      if (e->function == 0x80000005u || e->function == 0x80000006u) {
        uint32_t legacy[4] = {};
        host_cpuid_pinned(vcpu->host_cpu, e->function, 0, legacy);
        e->eax = legacy[0];
        e->ebx = legacy[1];
        e->ecx = legacy[2];
        e->edx = legacy[3];
      }
      if (vendor_is_intel_like() && e->function == 0xAu) {
        if (g_emulate_intel_pmu) {
          uint32_t ha[4] = {};
          host_cpuid_pinned(vcpu->host_cpu, 0xAu, 0, ha);
          sanitize_intel_pmu_cpuid(ha);
          if ((ha[0] & 0xFFu) > 0u && ((ha[0] >> 8) & 0xFFu) > 0u) {
            e->eax = ha[0];
            e->ebx = ha[1];
            e->ecx = ha[2];
            e->edx = ha[3];
          }
        }
        else if (g_enable_pmu && g_kvm_intel_pmu &&
                 (g_kvm_cpuid_0a[0] & 0xFFu) > 0u) {
          uint32_t ha[4] = {};
          uint32_t clamped[4] = {};
          host_cpuid_pinned(vcpu->host_cpu, 0xAu, 0, ha);
          clamp_kvm_intel_pmu_cpuid(g_kvm_cpuid_0a, ha, clamped);
          e->eax = clamped[0];
          e->ebx = clamped[1];
          e->ecx = clamped[2];
          e->edx = clamped[3];
        }
      }
      if (vendor_is_intel() && e->function == 0x1Au) {
        uint32_t h1a[4] = {};
        host_cpuid_pinned(vcpu->host_cpu, 0x1Au, 0, h1a);
        if (h1a[0]) {
          e->eax = h1a[0];
          e->ebx = h1a[1];
          e->ecx = h1a[2];
          e->edx = h1a[3];
        }
      }
      if (vendor_is_intel() && e->function == 0x1Cu) {
        if (g_emulate_intel_arch_lbr) {
          uint32_t h1c[4] = {};
          host_cpuid_pinned(vcpu->host_cpu, 0x1Cu, 0, h1c);
          sanitize_intel_arch_lbr_cpuid(h1c);
          if (h1c[0] & 0x0Fu) {
            e->eax = h1c[0];
            e->ebx = h1c[1];
            e->ecx = h1c[2];
            e->edx = h1c[3];
          }
        }
        else if (g_kvm_arch_lbr) {
          uint32_t h1c[4] = {};
          host_cpuid_pinned(vcpu->host_cpu, 0x1Cu, 0, h1c);
          e->eax = g_kvm_cpuid_1c[0] & h1c[0];
          e->ebx = g_kvm_cpuid_1c[1] & h1c[1];
          e->ecx = g_kvm_cpuid_1c[2] & h1c[2];
          e->edx = g_kvm_cpuid_1c[3] & h1c[3];
        }
      }
      if (vendor_is_amd_like() && e->function == 0x8000001Du) {
        uint32_t h1d[4] = {};
        host_cpuid_pinned(vcpu->host_cpu, 0x8000001Du, e->index, h1d);
        if ((h1d[0] & 0x1Fu) == 0u) {
          e->eax = e->ebx = e->ecx = e->edx = 0;
        }
        else {
          e->eax = clamp_amd_cache_eax(vm, h1d[0]);
          e->ebx = h1d[1];
          e->ecx = h1d[2];
          e->edx = h1d[3];
        }
      }
      if (vendor_is_amd_like() && e->function == 0x8000001Eu) {
        uint32_t npp = vm->nodes_per_pkg ? vm->nodes_per_pkg - 1u : 0u;
        e->eax = vcpu->apic_id;
        e->ebx = (((tpc - 1u) & 0xFFu) << 8) | (vcpu->core_id & 0xFFu);
        e->ecx = ((npp & 0x7u) << 8) | (vcpu->node_id & 0xFFu);
        e->edx = 0;
      }
      if (vendor_is_amd_like() && e->function == 0x80000026u) {
        uint32_t ltype = (e->ecx >> 8) & 0xFFu;
        e->edx = vcpu->apic_id;
        if (ltype != 0u) {
          uint32_t h26[4] = {};
          host_cpuid_pinned(vcpu->host_cpu, 0x80000026u, e->index, h26);
          bool match = ((h26[2] >> 8) & 0xFFu) == ltype;
          uint32_t hi_eax = (match ? h26[0] : e->eax) & 0xE0000000u;
          uint32_t hi_ebx = (match ? h26[1] : e->ebx) & 0xFFFF0000u;
          if (ltype == 1u) {
            e->eax = hi_eax | (g_smt_shift & 0x1Fu);
            e->ebx = hi_ebx | (tpc & 0xFFFFu);
          }
          else if (ltype == 2u || ltype == 3u) {
            uint32_t shift = (match ? h26[0] : e->eax) & 0x1Fu;
            if (ltype == 2u && g_amd_ccx_shift > shift)
              shift = g_amd_ccx_shift;
            if (shift < g_smt_shift)
              shift = g_smt_shift;
            if (shift > g_pkg_shift)
              shift = g_pkg_shift;
            uint32_t cnt = 0;
            uint32_t bucket = vcpu->apic_id >> shift;
            for (uint32_t j = 0; j < vm->vcpu_count; j++) {
              if ((vm->vcpus[j].apic_id >> shift) == bucket)
                cnt++;
            }
            if (!cnt)
              cnt = vm->vcpu_count;
            e->eax = hi_eax | (shift & 0x1Fu);
            e->ebx = hi_ebx | (cnt & 0xFFFFu);
          }
          else if (ltype == 4u) {
            e->eax = hi_eax | (g_pkg_shift & 0x1Fu);
            e->ebx = hi_ebx | (pkg_cnt & 0xFFFFu);
          }
        }
      }
      if (vm->hv_vbs_active && e->function == 0x40000002u) {
        uint32_t hv[4];
        mime_hv_cpuid_leaf(vm, 0x40000002u, hv);
        e->eax = hv[0];
        e->ebx = hv[1];
        e->ecx = hv[2];
        e->edx = hv[3];
      }
    }
#if defined(KVM_SET_TSC_KHZ) && defined(KVM_GET_TSC_KHZ)
    int cur_khz = ioctl(vcpu->fd, KVM_GET_TSC_KHZ, 0);
    if (cur_khz > 0) {
      uint64_t host_hz = (uint64_t)cur_khz * 1000ull;
      uint64_t zero = 0;
      __atomic_compare_exchange_n(&vm->host_tsc_hz, &zero, host_hz, false,
                                  __ATOMIC_RELEASE, __ATOMIC_ACQUIRE);
    }
    if (!scale_vcpu_tsc(vcpu, cur_khz)) {
      free(cpuid);
      return false;
    }
#endif
    if (__atomic_load_n(&vm->tsc_scaled, __ATOMIC_ACQUIRE)) {
      uint64_t target_hz = (uint64_t)vm->tsc_target_khz * 1000ull;
      uint32_t target_mhz = vm->tsc_target_khz / 1000u;
      if (!target_mhz)
        target_mhz = 1u;
      if (target_mhz > 0xFFFFu)
        target_mhz = 0xFFFFu;
      for (uint32_t i = 0; i < cpuid->nent; i++) {
        struct kvm_cpuid_entry2 *e = &cpuid->entries[i];
        if (e->function == 0x15u && e->index == 0u && e->eax && e->ebx) {
          uint64_t crystal = tsc_crystal_hz(vm, e);
          uint64_t a = target_hz;
          uint64_t b = crystal;
          while (b) {
            uint64_t t = a % b;
            a = b;
            b = t;
          }
          uint64_t num = target_hz / a;
          uint64_t den = crystal / a;
          while (num > 0xFFFFFFFFull || den > 0xFFFFFFFFull) {
            num >>= 1;
            den >>= 1;
          }
          if (num && den) {
            e->eax = (uint32_t)den;
            e->ebx = (uint32_t)num;
          }
        }
        else if (e->function == 0x16u && e->index == 0u && e->eax) {
          uint32_t orig_max = e->ebx & 0xFFFFu;
          e->eax = target_mhz;
          e->ebx = orig_max < target_mhz ? target_mhz : orig_max;
          uint32_t bus = e->ecx & 0xFFFFu;
          if (bus > target_mhz)
            e->ecx = target_mhz < 100u ? target_mhz : 100u;
        }
      }
    }
#ifdef KVM_CAP_ENFORCE_PV_FEATURE_CPUID
    struct kvm_enable_cap enforce = {
      .cap = KVM_CAP_ENFORCE_PV_FEATURE_CPUID,
      .args = {1},
    };
    if (ioctl(vcpu->fd, KVM_ENABLE_CAP, &enforce) != 0) {
      mime_warn("vcpu %u: KVM_CAP_ENFORCE_PV_FEATURE_CPUID failed: %s",
                vcpu->index, strerror(errno));
    }
#endif
    int r = ioctl(vcpu->fd, KVM_SET_CPUID2, cpuid);
    if (r != 0) {
        free(cpuid);
        mime_error("KVM_SET_CPUID2 failed: %s", strerror(errno));
        return false;
    }

    if (vm->hv_vbs_active) {
      alignas(struct kvm_msrs) uint8_t inv_buf[sizeof(struct kvm_msrs) +
                                               sizeof(struct kvm_msr_entry)];
      memset(inv_buf, 0, sizeof(inv_buf));
      struct kvm_msrs *inv_msr = (struct kvm_msrs *)inv_buf;
      inv_msr->nmsrs = 1;
      inv_msr->entries[0].index = MIME_HV_MSR_TSC_INVARIANT_CONTROL;
      inv_msr->entries[0].data = vm->hv_tsc_invariant_ctl;
      (void)ioctl(vcpu->fd, KVM_SET_MSRS, inv_msr);
    }

    struct kvm_sregs sregs;
    if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) != 0) {
        free(cpuid);
        return false;
    }
    set_segment(&sregs.cs, 0x10, 0xB, true);
    set_segment(&sregs.ds, 0x18, 0x3, false);
    sregs.es = sregs.ss = sregs.fs = sregs.gs = sregs.ds;
    memset(&sregs.tr, 0, sizeof(sregs.tr));
    sregs.tr.selector = 0x40;
    sregs.tr.limit = 0x67;
    sregs.tr.type = 0xB;
    sregs.tr.present = 1;
    memset(&sregs.ldt, 0, sizeof(sregs.ldt));
    sregs.ldt.type = 0x2;
    sregs.ldt.unusable = 1;
    sregs.gdt.base = 0;
    sregs.gdt.limit = 0;
    sregs.idt.base = 0;
    sregs.idt.limit = 0;
    sregs.cr0 = CR0_PE | CR0_MP | CR0_ET | CR0_NE | CR0_WP | CR0_PG;
    sregs.cr3 = vm->boot->ttbr1_phys;
    sregs.cr4 = CR4_PAE | CR4_OSFXSR | CR4_OSXMMEXCPT;
    sregs.efer = EFER_SCE | EFER_LME | EFER_LMA | EFER_NXE;
    /* the local apic is handed over enabled, in x2apic mode unless the host runs xapic mode without exits. */
    sregs.apic_base |= 1ull << 11;
    if (!g_xapic)
        sregs.apic_base |= 1ull << 10;
    if (ioctl(vcpu->fd, KVM_SET_SREGS, &sregs) != 0) {
        free(cpuid);
        mime_error("KVM_SET_SREGS failed: %s", strerror(errno));
        return false;
    }

    bool msr_ok = mime_msr_init_vcpu(vcpu, cpuid);
    free(cpuid);
    return msr_ok;
}

static void set_entry_regs(MimeVcpu *vcpu, uint64_t pc, uint64_t arg, uint64_t sp)
{
    struct kvm_regs *regs = &vcpu->run->s.regs.regs;
    memset(regs, 0, sizeof(*regs));
    regs->rip = pc;
    regs->rsp = sp;
    regs->rcx = arg;
    regs->rflags = 0x2;
    vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
}

static void dispatch_hv_call(MimeVcpu *vcpu, uint32_t kind)
{
  struct kvm_run *run = vcpu->run;
  if (!vcpu->vm->hv_vbs_active)
    return;
  struct kvm_regs *r = &run->s.regs.regs;
  uint64_t control = r->rcx;
  if (kind == 1u)
    control = MIME_HV_CALL_VTL_CALL | MIME_HV_FAST;
  else if (kind == 2u)
    control = MIME_HV_CALL_VTL_RETURN | MIME_HV_FAST;

  uint64_t rdx_val = r->rdx;
  uint64_t r8_val = r->r8;
  uint64_t rax_out = 0;
  bool xmm_dirty = false;
  if (kind == 0u && (control & MIME_HV_FAST)) {
    uint8_t *xbuf = calloc(1, g_xsave_size);
    uint8_t xmm[6][16] = {};
    bool have_xsave = false;
    if (xbuf) {
#ifdef KVM_GET_XSAVE2
      have_xsave = ioctl(vcpu->fd, KVM_GET_XSAVE2, xbuf) == 0;
#endif
      if (!have_xsave)
        have_xsave = ioctl(vcpu->fd, KVM_GET_XSAVE, xbuf) == 0;
      if (have_xsave)
        memcpy(xmm, xbuf + 160, sizeof(xmm));
    }
    mime_hv_dispatch_x64(vcpu, control, &rdx_val, &r8_val,
                         have_xsave ? xmm : nullptr, &xmm_dirty, &rax_out);
    if (have_xsave && xmm_dirty) {
      memcpy(xbuf + 160, xmm, sizeof(xmm));
      uint64_t xbv = 0;
      memcpy(&xbv, xbuf + 512, sizeof(xbv));
      xbv |= 2ull;
      memcpy(xbuf + 512, &xbv, sizeof(xbv));
      ioctl(vcpu->fd, KVM_SET_XSAVE, xbuf);
    }
    free(xbuf);
  }
  else {
    mime_hv_dispatch_x64(vcpu, control, &rdx_val, &r8_val, nullptr,
                         &xmm_dirty, &rax_out);
  }
  r->rax = rax_out;
  r->rdx = rdx_val;
  r->r8 = r8_val;
  run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
}

static void handle_hv_io(MimeVcpu *vcpu)
{
  uint32_t kind = 0u;
  if (vcpu->run->io.size == 2)
    kind = 1u;
  else if (vcpu->run->io.size == 4)
    kind = 2u;
  dispatch_hv_call(vcpu, kind);
}

static const uint8_t *kvm_phys_read(MimeVm *vm, uint64_t gpa, size_t len)
{
  if (!len)
    return nullptr;
  if (__atomic_load_n(&vm->hv_hypercall_trap_active, __ATOMIC_ACQUIRE)) {
    uint64_t hc = __atomic_load_n(&vm->hv_hypercall_gpa, __ATOMIC_ACQUIRE);
    uint64_t end = gpa + len;
    if (hc && end >= gpa) {
      uint64_t first = gpa & ~0xFFFull;
      uint64_t last = (end - 1ull) & ~0xFFFull;
      if (hc >= first && hc <= last) {
        const uint8_t *shadow =
            __atomic_load_n(&vm->hv_hypercall_shadow, __ATOMIC_ACQUIRE);
        uint64_t off = gpa & 0xFFFull;
        if (first != last || !shadow || len > MIME_PAGE_SIZE - off)
          return nullptr;
        return shadow + off;
      }
    }
  }
  return mime_vm_phys(vm, gpa, len);
}

static bool kvm_va_to_gpa(MimeVm *vm, uint64_t cr3, uint64_t va,
                          uint64_t *gpa_out)
{
  uint64_t table = cr3 & 0x000FFFFFFFFFF000ull;
  for (int level = 0; level < 4; level++) {
    int shift = 39 - 9 * level;
    uint64_t pte_gpa = table + ((va >> shift) & 0x1FFull) * 8ull;
    const uint64_t *entry = (const uint64_t *)kvm_phys_read(vm, pte_gpa, 8);
    if (!entry || !(*entry & 1ull))
      return false;
    if (level == 3 || ((level == 1 || level == 2) && (*entry & (1ull << 7)))) {
      uint64_t mask = (1ull << shift) - 1ull;
      *gpa_out = (*entry & 0x000FFFFFFFFFF000ull & ~mask) | (va & mask);
      return true;
    }
    table = *entry & 0x000FFFFFFFFFF000ull;
  }
  return false;
}

static bool kvm_va_to_gpa_ex(MimeVm *vm, const struct kvm_sregs *sregs,
                             uint64_t va, bool write, uint64_t *gpa_out)
{
  uint64_t table = sregs->cr3 & 0x000FFFFFFFFFF000ull;
  bool can_write = true;
  bool can_user = true;
  bool cpl3 = (sregs->cs.selector & 3u) == 3u;
  bool wp = (sregs->cr0 & (1ull << 16)) != 0;
  for (int level = 0; level < 4; level++) {
    int shift = 39 - 9 * level;
    uint64_t pte_gpa = table + ((va >> shift) & 0x1FFull) * 8ull;
    const uint64_t *entry = (const uint64_t *)kvm_phys_read(vm, pte_gpa, 8);
    if (!entry || !(*entry & 1ull))
      return false;
    can_write &= ((*entry & (1ull << 1)) != 0);
    can_user &= ((*entry & (1ull << 2)) != 0);
    if (level == 3 || ((level == 1 || level == 2) && (*entry & (1ull << 7)))) {
      if (cpl3 && !can_user)
        return false;
      if (write && (cpl3 || wp) && !can_write)
        return false;
      uint64_t mask = (1ull << shift) - 1ull;
      *gpa_out = (*entry & 0x000FFFFFFFFFF000ull & ~mask) | (va & mask);
      return true;
    }
    table = *entry & 0x000FFFFFFFFFF000ull;
  }
  return false;
}

static bool kvm_read_guest_u64_ex(MimeVm *vm, uint64_t cr3, uint64_t va,
                                  uint64_t *out, uint64_t *fault_va_out)
{
  uint8_t bytes[8] = {};
  for (uint64_t off = 0; off < sizeof(bytes); off++) {
    uint64_t gpa = 0;
    if (!kvm_va_to_gpa(vm, cr3, va + off, &gpa)) {
      if (fault_va_out)
        *fault_va_out = va + off;
      return false;
    }
    const uint8_t *p = kvm_phys_read(vm, gpa, 1);
    if (!p) {
      if (fault_va_out)
        *fault_va_out = va + off;
      return false;
    }
    bytes[off] = *p;
  }
  memcpy(out, bytes, sizeof(*out));
  return true;
}

static bool kvm_read_guest_u64(MimeVm *vm, uint64_t cr3, uint64_t va,
                               uint64_t *out)
{
  return kvm_read_guest_u64_ex(vm, cr3, va, out, nullptr);
}

bool mime_vcpu_vtl_call_allowed(MimeVcpu *vcpu)
{
  MimeVm *vm = vcpu->vm;
  uint64_t hv_gpa = __atomic_load_n(&vm->hv_hypercall_gpa, __ATOMIC_ACQUIRE);
  if (!hv_gpa || !vm->hv_kernel_text_start ||
      vm->hv_kernel_text_end <= vm->hv_kernel_text_start)
    return false;
  struct kvm_sregs sregs = {};
  if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) != 0)
    return false;
  if ((sregs.cs.selector & 3u) != 0u)
    return false;
  bool from_trap =
      __atomic_load_n(&vm->hv_hypercall_trap_active, __ATOMIC_ACQUIRE);
  if (!from_trap &&
      (vcpu->run->exit_reason != KVM_EXIT_IO || vcpu->run->io.size != 2u))
    return false;
  uint64_t rip = vcpu->run->s.regs.regs.rip;
  uint64_t rip_gpa = 0;
  uint64_t want = hv_gpa + MIME_HV_VTL_CALL_OFFSET;
  if (!kvm_va_to_gpa(vm, sregs.cr3, rip, &rip_gpa))
    return false;
  bool rip_ok =
      from_trap ? (rip_gpa == want || rip_gpa == want + 5ull)
                : (rip_gpa == want ||
                   (vcpu->run->exit_reason == KVM_EXIT_IO &&
                    rip_gpa == want + 3ull));
  if (!rip_ok)
    return false;
  uint64_t ret_va = 0;
  if (!kvm_read_guest_u64(vm, sregs.cr3, vcpu->run->s.regs.regs.rsp, &ret_va))
    return false;
  if (ret_va < vm->hv_kernel_text_start || ret_va >= vm->hv_kernel_text_end)
    return false;
  uint64_t ret_gpa = 0;
  if (!kvm_va_to_gpa(vm, sregs.cr3, ret_va, &ret_gpa))
    return false;
  if (vm->hv_kernel_text_phys_start) {
    uint64_t expect = vm->hv_kernel_text_phys_start +
                      (ret_va - vm->hv_kernel_text_start);
    if (ret_gpa != expect)
      return false;
  }
  if (__atomic_load_n(&vm->hv_kernel_text_locked, __ATOMIC_ACQUIRE) &&
      !mime_hv_is_gpa_protected(vm, ret_gpa, 1))
    return false;
  return true;
}

static uint64_t kvm_gpr_value(const struct kvm_regs *r, uint32_t reg)
{
  switch (reg & 15u) {
  case 0: return r->rax;
  case 1: return r->rcx;
  case 2: return r->rdx;
  case 3: return r->rbx;
  case 4: return r->rsp;
  case 5: return r->rbp;
  case 6: return r->rsi;
  case 7: return r->rdi;
  case 8: return r->r8;
  case 9: return r->r9;
  case 10: return r->r10;
  case 11: return r->r11;
  case 12: return r->r12;
  case 13: return r->r13;
  case 14: return r->r14;
  default: return r->r15;
  }
}

static int64_t evex_disp8_scale(uint8_t op, uint8_t e2, uint8_t e3)
{
  uint8_t pp = e2 & 3u;
  if (op == 0x7Eu || op == 0xD6u)
    return (e2 & 0x80u) ? 8 : 4;
  if (op == 0x11u && (pp == 2u || pp == 3u))
    return pp == 2u ? 4 : 8;
  uint32_t ll = (e3 >> 5) & 3u;
  return (int64_t)(16u << (ll < 3u ? ll : 0u));
}

static bool decode_hvci_fault_va(MimeVm *vm, const struct kvm_sregs *sregs,
                                 const struct kvm_regs *r, uint64_t *va_out)
{
  uint8_t code[15] = {};
  size_t len = 0;
  while (len < sizeof(code)) {
    uint64_t gpa = 0;
    if (!kvm_va_to_gpa(vm, sregs->cr3, r->rip + len, &gpa))
      break;
    const uint8_t *p = kvm_phys_read(vm, gpa, 1);
    if (!p)
      break;
    code[len++] = *p;
  }
  if (!len)
    return false;
  size_t i = 0;
  uint8_t rex = 0;
  bool op66 = false;
  bool addr32 = false;
  uint64_t seg_base = 0;
  while (i < len) {
    uint8_t b = code[i];
    if (b == 0x64) {
      seg_base = sregs->fs.base;
      i++;
      continue;
    }
    if (b == 0x65) {
      seg_base = sregs->gs.base;
      i++;
      continue;
    }
    if (b == 0x67) {
      addr32 = true;
      i++;
      continue;
    }
    if (b == 0x26 || b == 0x2E || b == 0x36 || b == 0x3E ||
        b == 0xF0 || b == 0xF2 || b == 0xF3) {
      i++;
      continue;
    }
    if (b == 0x66) {
      op66 = true;
      i++;
      continue;
    }
    if ((b & 0xF0u) == 0x40u) {
      rex = b;
      i++;
      continue;
    }
    break;
  }
  if (i >= len)
    return false;
  uint8_t op = code[i++];
  if (op == 0xA4 || op == 0xA5 || op == 0xAA || op == 0xAB) {
    *va_out = addr32 ? (uint32_t)r->rdi : r->rdi;
    return true;
  }
  if ((op >= 0x50 && op <= 0x57) || op == 0x68 || op == 0x6A || op == 0xE8) {
    *va_out = r->rsp - 8ull;
    return true;
  }
  if (op == 0xA2 || op == 0xA3) {
    if (i + 8 > len)
      return false;
    uint64_t moffs = 0;
    memcpy(&moffs, code + i, 8);
    *va_out = seg_base + moffs;
    return true;
  }
  bool two_byte = false;
  bool is_evex = false;
  uint8_t evex_e2 = 0;
  uint8_t evex_e3 = 0;
  uint32_t rex_b = rex & 1u;
  uint32_t rex_x = (rex >> 1) & 1u;
  if (!rex && op == 0xC5) {
    if (i + 2 > len)
      return false;
    i++;
    op = code[i++];
    two_byte = true;
    rex_b = 0;
    rex_x = 0;
  }
  else if (!rex && op == 0xC4) {
    if (i + 3 > len)
      return false;
    uint8_t v1 = code[i++];
    i++;
    op = code[i++];
    two_byte = true;
    rex_x = ((~v1) >> 6) & 1u;
    rex_b = ((~v1) >> 5) & 1u;
  }
  else if (!rex && op == 0x62) {
    if (i + 4 > len)
      return false;
    uint8_t e1 = code[i++];
    evex_e2 = code[i++];
    evex_e3 = code[i++];
    op = code[i++];
    two_byte = true;
    is_evex = true;
    rex_x = ((~e1) >> 6) & 1u;
    rex_b = ((~e1) >> 5) & 1u;
  }
  else if (op == 0x0F) {
    two_byte = true;
    if (i >= len)
      return false;
    op = code[i++];
    if ((op == 0x38 || op == 0x3A) && i < len)
      op = code[i++];
  }
  if (i >= len)
    return false;
  uint8_t modrm = code[i++];
  uint8_t mod = (modrm >> 6) & 3u;
  uint8_t rm = modrm & 7u;
  uint8_t reg_op = (modrm >> 3) & 7u;
  if (mod == 3u)
    return false;
  uint64_t addr = 0;
  bool rip_rel = false;
  int64_t disp = 0;
  if (rm == 4u) {
    if (i >= len)
      return false;
    uint8_t sib = code[i++];
    uint32_t scale = 1u << ((sib >> 6) & 3u);
    uint32_t idx = ((sib >> 3) & 7u) | (rex_x << 3);
    uint32_t base = (sib & 7u) | (rex_b << 3);
    if (mod == 0u && (sib & 7u) == 5u) {
      if (i + 4 > len)
        return false;
      int32_t d32 = 0;
      memcpy(&d32, code + i, 4);
      i += 4;
      addr = (uint64_t)(int64_t)d32;
    }
    else {
      addr = kvm_gpr_value(r, base);
    }
    if (idx != 4u)
      addr += kvm_gpr_value(r, idx) * scale;
  }
  else if (mod == 0u && rm == 5u) {
    if (i + 4 > len)
      return false;
    int32_t d32 = 0;
    memcpy(&d32, code + i, 4);
    i += 4;
    disp = d32;
    rip_rel = true;
  }
  else {
    addr = kvm_gpr_value(r, rm | (rex_b << 3));
  }
  if (mod == 1u) {
    if (i >= len)
      return false;
    int64_t d8 = (int8_t)code[i++];
    if (is_evex)
      d8 *= evex_disp8_scale(op, evex_e2, evex_e3);
    disp = d8;
  }
  else if (mod == 2u) {
    if (i + 4 > len)
      return false;
    int32_t d32 = 0;
    memcpy(&d32, code + i, 4);
    i += 4;
    disp = d32;
  }
  if (rip_rel) {
    size_t imm = 0;
    if (!two_byte) {
      if (op == 0xC6 || op == 0x80 || op == 0x83 ||
          (op == 0xF6 && reg_op == 0u))
        imm = 1;
      else if (op == 0xC7 || op == 0x81 || (op == 0xF7 && reg_op == 0u))
        imm = op66 && !(rex & 8u) ? 2 : 4;
    }
    uint64_t eff = r->rip + i + imm + (uint64_t)disp;
    *va_out = seg_base + (addr32 ? (uint32_t)eff : eff);
    return true;
  }
  uint64_t eff = addr + (uint64_t)disp;
  *va_out = seg_base + (addr32 ? (uint32_t)eff : eff);
  return true;
}

static bool hvci_gpa_matches(MimeVm *vm, uint64_t gpa, uint64_t hint_gpa)
{
  if (hint_gpa)
    return (gpa & ~0xFFFull) == (hint_gpa & ~0xFFFull);
  return mime_hv_is_gpa_protected(vm, gpa, 1);
}

static __u64 *kvm_gpr_ptr(struct kvm_regs *r, uint32_t reg)
{
  switch (reg & 15u) {
  case 0: return &r->rax;
  case 1: return &r->rcx;
  case 2: return &r->rdx;
  case 3: return &r->rbx;
  case 4: return &r->rsp;
  case 5: return &r->rbp;
  case 6: return &r->rsi;
  case 7: return &r->rdi;
  case 8: return &r->r8;
  case 9: return &r->r9;
  case 10: return &r->r10;
  case 11: return &r->r11;
  case 12: return &r->r12;
  case 13: return &r->r13;
  case 14: return &r->r14;
  default: return &r->r15;
  }
}

static inline uint64_t exec_trap_lookup(const MimeVm *vm, uint64_t rip)
{
  if (rip < vm->exec_trap_va_min || rip > vm->exec_trap_va_max)
    return 0;
  uint32_t slot =
      (uint32_t)(((rip ^ (rip >> 13)) * 0x9E3779B97F4A7C15ull) >> 54) & 1023u;
  for (uint32_t probe = 0; probe < 1024u; probe++) {
    uint16_t idx = vm->exec_trap_hash[(slot + probe) & 1023u];
    if (!idx)
      return 0;
    const MimeExecTrapEntry *e = &vm->exec_trap_entries[idx - 1u];
    if (e->guest_va == rip)
      return e->target_va;
  }
  return 0;
}

static bool shadow_page_matches(const MimeVm *vm, uint64_t shadow_gpa,
                                uint64_t gpa)
{
  if (shadow_gpa)
    return (gpa & ~0xFFFull) == shadow_gpa;
  return exec_trap_find_page(vm, gpa) >= 0;
}

static const uint8_t *shadow_phys_read(MimeVm *vm, uint64_t shadow_gpa,
                                       const uint8_t *shadow_page,
                                       uint64_t gpa, size_t len)
{
  if (!len)
    return nullptr;
  if (shadow_gpa && (gpa & ~0xFFFull) == shadow_gpa) {
    uint64_t off = gpa & 0xFFFull;
    if (!shadow_page || len > MIME_PAGE_SIZE - off)
      return nullptr;
    return shadow_page + off;
  }
  return kvm_phys_read(vm, gpa, len);
}

static bool shadow_read_guest_va(MimeVm *vm, uint64_t cr3, uint64_t va,
                                 uint8_t *out, size_t len, uint64_t shadow_gpa,
                                 const uint8_t *shadow_page)
{
  size_t done = 0;
  while (done < len) {
    uint64_t cur = va + done;
    uint64_t gpa = 0;
    if (!kvm_va_to_gpa(vm, cr3, cur, &gpa))
      return false;
    size_t chunk = (size_t)(MIME_PAGE_SIZE - (cur & (MIME_PAGE_SIZE - 1u)));
    if (chunk > len - done)
      chunk = len - done;
    const uint8_t *src =
        shadow_phys_read(vm, shadow_gpa, shadow_page, gpa, chunk);
    if (!src)
      return false;
    memcpy(out + done, src, chunk);
    done += chunk;
  }
  return true;
}

static bool inject_exception(MimeVcpu *vcpu, uint8_t nr, bool has_err,
                             uint32_t err)
{
  struct kvm_vcpu_events ev = {};
  if (ioctl(vcpu->fd, KVM_GET_VCPU_EVENTS, &ev) != 0)
    return false;
  ev.exception.injected = 1;
  ev.exception.nr = nr;
  ev.exception.has_error_code = has_err ? 1 : 0;
  ev.exception.error_code = has_err ? err : 0;
  return ioctl(vcpu->fd, KVM_SET_VCPU_EVENTS, &ev) == 0;
}

static bool exec_trap_inject_write_pf(MimeVcpu *vcpu, struct kvm_sregs *sregs,
                                      uint64_t fault_va)
{
  sregs->cr2 = fault_va;
  if (ioctl(vcpu->fd, KVM_SET_SREGS, sregs) != 0)
    return false;
  uint32_t err = 0x3u | ((sregs->cs.selector & 3u) ? 0x4u : 0u);
  return inject_exception(vcpu, 14u, true, err);
}

static uint64_t shadow_eflags_parity(uint64_t v)
{
  return (__builtin_popcount((unsigned)(v & 0xFFu)) & 1) == 0 ? 0x004ull
                                                              : 0ull;
}

static uint64_t shadow_eflags_sub(uint64_t rflags, uint64_t a, uint64_t b,
                                  size_t sz)
{
  uint64_t mask = (sz == 8u) ? ~0ull : ((1ull << (sz * 8u)) - 1ull);
  uint64_t sign = 1ull << (sz * 8u - 1u);
  a &= mask;
  b &= mask;
  uint64_t res = (a - b) & mask;
  uint64_t f = rflags & ~0x8D5ull;
  if (a < b)
    f |= 0x001ull;
  f |= shadow_eflags_parity(res);
  if ((a ^ b ^ res) & 0x10ull)
    f |= 0x010ull;
  if (res == 0ull)
    f |= 0x040ull;
  if (res & sign)
    f |= 0x080ull;
  if (((a ^ b) & (a ^ res)) & sign)
    f |= 0x800ull;
  return f;
}

static uint64_t shadow_eflags_test(uint64_t rflags, uint64_t a, uint64_t b,
                                   size_t sz)
{
  uint64_t mask = (sz == 8u) ? ~0ull : ((1ull << (sz * 8u)) - 1ull);
  uint64_t sign = 1ull << (sz * 8u - 1u);
  uint64_t res = (a & b) & mask;
  uint64_t f = rflags & ~0x8D5ull;
  f |= shadow_eflags_parity(res);
  if (res == 0ull)
    f |= 0x040ull;
  if (res & sign)
    f |= 0x080ull;
  return f;
}

static bool shadow_write_xmm(MimeVcpu *vcpu, uint32_t reg,
                             const uint8_t val[16])
{
  if (reg >= 16u || g_xsave_size < 520u)
    return false;
  uint8_t *xbuf = calloc(1, g_xsave_size);
  if (!xbuf)
    return false;
  bool have_xsave = false;
#ifdef KVM_GET_XSAVE2
  have_xsave = ioctl(vcpu->fd, KVM_GET_XSAVE2, xbuf) == 0;
#endif
  if (!have_xsave)
    have_xsave = ioctl(vcpu->fd, KVM_GET_XSAVE, xbuf) == 0;
  bool ok = false;
  if (have_xsave) {
    uint64_t xbv = 0;
    memcpy(&xbv, xbuf + 512u, sizeof(xbv));
    if (!(xbv & 2ull))
      memset(xbuf + 160u, 0, 256u);
    memcpy(xbuf + 160u + (size_t)reg * 16u, val, 16u);
    xbv |= 2ull;
    memcpy(xbuf + 512u, &xbv, sizeof(xbv));
    ok = ioctl(vcpu->fd, KVM_SET_XSAVE, xbuf) == 0;
  }
  free(xbuf);
  return ok;
}

static bool shadow_write_vex(MimeVcpu *vcpu, uint32_t reg, const uint8_t *val,
                             size_t sz)
{
  if (reg >= 16u || (sz != 16u && sz != 32u) || g_xsave_size < 832u)
    return false;
#ifdef KVM_GET_XCRS
  struct kvm_xcrs xcrs = {};
  if (ioctl(vcpu->fd, KVM_GET_XCRS, &xcrs) != 0)
    return false;
  uint64_t xcr0 = 0;
  bool found_xcr0 = false;
  for (uint32_t k = 0; k < xcrs.nr_xcrs && k < KVM_MAX_XCRS; k++) {
    if (xcrs.xcrs[k].xcr == 0u) {
      xcr0 = xcrs.xcrs[k].value;
      found_xcr0 = true;
      break;
    }
  }
  if (!found_xcr0 || (xcr0 & 0x6ull) != 0x6ull)
    return false;
#else
  return false;
#endif
  uint8_t *xbuf = calloc(1, g_xsave_size);
  if (!xbuf)
    return false;
  bool have_xsave = false;
#ifdef KVM_GET_XSAVE2
  have_xsave = ioctl(vcpu->fd, KVM_GET_XSAVE2, xbuf) == 0;
#endif
  if (!have_xsave)
    have_xsave = ioctl(vcpu->fd, KVM_GET_XSAVE, xbuf) == 0;
  bool ok = false;
  if (have_xsave) {
    uint64_t xbv = 0;
    uint64_t xcomp = 0;
    memcpy(&xbv, xbuf + 512u, sizeof(xbv));
    memcpy(&xcomp, xbuf + 520u, sizeof(xcomp));
    if ((xcomp & (1ull << 63)) == 0ull) {
      bool zmm_ok = true;
      if (xbv & (1ull << 6)) {
        uint32_t zoff = 0;
        uint32_t zsz = 0;
        for (uint32_t j = 0; g_cpuid && j < g_cpuid->nent; j++) {
          const struct kvm_cpuid_entry2 *ce = &g_cpuid->entries[j];
          if (ce->function == 0xDu && ce->index == 6u) {
            zoff = ce->ebx;
            zsz = ce->eax;
            break;
          }
        }
        if (zoff && zsz >= 512u && (size_t)zoff + 512u <= g_xsave_size)
          memset(xbuf + zoff + (size_t)reg * 32u, 0, 32u);
        else
          zmm_ok = false;
      }
      if (zmm_ok) {
        if (!(xbv & 2ull))
          memset(xbuf + 160u, 0, 256u);
        memcpy(xbuf + 160u + (size_t)reg * 16u, val, 16u);
        xbv |= 2ull;
        if (sz == 32u) {
          if (!(xbv & 4ull))
            memset(xbuf + 576u, 0, 256u);
          memcpy(xbuf + 576u + (size_t)reg * 16u, val + 16u, 16u);
          xbv |= 4ull;
        }
        else if (xbv & 4ull) {
          memset(xbuf + 576u + (size_t)reg * 16u, 0, 16u);
        }
        memcpy(xbuf + 512u, &xbv, sizeof(xbv));
        ok = ioctl(vcpu->fd, KVM_SET_XSAVE, xbuf) == 0;
      }
    }
  }
  free(xbuf);
  return ok;
}

static bool emulate_shadow_read(MimeVcpu *vcpu, const struct kvm_sregs *sregs,
                                struct kvm_regs *r, uint64_t shadow_gpa,
                                const uint8_t *shadow_page,
                                uint64_t *fault_va_out, bool *is_write_out)
{
  MimeVm *vm = vcpu->vm;
  uint8_t code[15] = {};
  size_t len = 0;
  while (len < sizeof(code)) {
    uint64_t gpa = 0;
    if (!kvm_va_to_gpa(vm, sregs->cr3, r->rip + len, &gpa))
      break;
    const uint8_t *p = kvm_phys_read(vm, gpa, 1);
    if (!p)
      break;
    code[len++] = *p;
  }
  if (!len)
    return false;

  size_t i = 0;
  uint8_t rex = 0;
  bool op66 = false;
  bool addr32 = false;
  bool rep_f3 = false;
  bool rep_f2 = false;
  bool lock_f0 = false;
  uint64_t seg_base = 0;
  while (i < len) {
    uint8_t b = code[i];
    if (b == 0x64) {
      seg_base = sregs->fs.base;
      i++;
      continue;
    }
    if (b == 0x65) {
      seg_base = sregs->gs.base;
      i++;
      continue;
    }
    if (b == 0x67) {
      addr32 = true;
      i++;
      continue;
    }
    if (b == 0x26 || b == 0x2E || b == 0x36 || b == 0x3E) {
      i++;
      continue;
    }
    if (b == 0xF0) {
      lock_f0 = true;
      i++;
      continue;
    }
    if (b == 0xF2) {
      rep_f2 = true;
      i++;
      continue;
    }
    if (b == 0xF3) {
      rep_f3 = true;
      i++;
      continue;
    }
    if (b == 0x66) {
      op66 = true;
      i++;
      continue;
    }
    if ((b & 0xF0u) == 0x40u) {
      rex = b;
      i++;
      continue;
    }
    break;
  }
  if (lock_f0 || i >= len)
    return false;

  uint8_t op = code[i++];
  if (op == 0xA4 || op == 0xA5) {
    uint64_t src_off = addr32 ? (uint32_t)r->rsi : r->rsi;
    uint64_t dst_off = addr32 ? (uint32_t)r->rdi : r->rdi;
    uint64_t src_va = seg_base + src_off;
    uint64_t dst_va = dst_off;
    uint64_t dst_gpa = 0;
    if (kvm_va_to_gpa(vm, sregs->cr3, dst_va, &dst_gpa) &&
        (shadow_page_matches(vm, shadow_gpa, dst_gpa) ||
         hv_is_hypercall_gpa(vm, dst_gpa) ||
         mime_vm_is_exec_trap_gpa(vm, dst_gpa, 1) ||
         mime_hv_is_gpa_protected(vm, dst_gpa, 1))) {
      *fault_va_out = dst_va;
      *is_write_out = true;
      return false;
    }
    *fault_va_out = src_va;
    *is_write_out = false;
    if (r->rflags & 0x400ull)
      return false;
    size_t elem = (op == 0xA4) ? 1u : (rex & 8u) ? 8u : op66 ? 2u : 4u;
    uint64_t count = rep_f3 ? (addr32 ? (uint32_t)r->rcx : r->rcx) : 1ull;
    if (rep_f3 && count == 0) {
      r->rip += i;
      return true;
    }
    uint64_t src_gpa = 0;
    if (!kvm_va_to_gpa_ex(vm, sregs, src_va, false, &src_gpa) ||
        !kvm_va_to_gpa_ex(vm, sregs, dst_va, true, &dst_gpa))
      return false;
    if (!shadow_page_matches(vm, shadow_gpa, src_gpa))
      return false;
    size_t src_rem = MIME_PAGE_SIZE - (size_t)(src_va & (MIME_PAGE_SIZE - 1u));
    size_t dst_rem = MIME_PAGE_SIZE - (size_t)(dst_va & (MIME_PAGE_SIZE - 1u));
    size_t max_bytes = src_rem < dst_rem ? src_rem : dst_rem;
    if (max_bytes < elem)
      return false;
    uint64_t n = max_bytes / elem;
    if (n > count)
      n = count;
    size_t bytes = (size_t)(n * elem);
    if (mime_hv_is_gpa_protected(vm, dst_gpa, bytes)) {
      *fault_va_out = dst_va;
      *is_write_out = true;
      return false;
    }
    const uint8_t *sp =
        shadow_phys_read(vm, shadow_gpa, shadow_page, src_gpa, bytes);
    uint8_t *dp = mime_vm_phys_write(vm, dst_gpa, bytes);
    if (!sp || !dp)
      return false;
    memcpy(dp, sp, bytes);
    if (addr32) {
      r->rsi = (uint32_t)(src_off + bytes);
      r->rdi = (uint32_t)(dst_off + bytes);
      if (rep_f3) {
        uint32_t rem = (uint32_t)(count - n);
        r->rcx = rem;
        if (rem == 0)
          r->rip += i;
      }
      else {
        r->rip += i;
      }
    }
    else {
      r->rsi += bytes;
      r->rdi += bytes;
      if (rep_f3) {
        r->rcx -= n;
        if (r->rcx == 0)
          r->rip += i;
      }
      else {
        r->rip += i;
      }
    }
    return true;
  }

  if (op == 0xA6 || op == 0xA7) {
    uint64_t src_off = addr32 ? (uint32_t)r->rsi : r->rsi;
    uint64_t dst_off = addr32 ? (uint32_t)r->rdi : r->rdi;
    uint64_t src_va = seg_base + src_off;
    uint64_t dst_va = dst_off;
    *fault_va_out = src_va;
    *is_write_out = false;
    if (r->rflags & 0x400ull)
      return false;
    size_t elem = (op == 0xA6) ? 1u : (rex & 8u) ? 8u : op66 ? 2u : 4u;
    bool has_rep = rep_f3 || rep_f2;
    uint64_t count = has_rep ? (addr32 ? (uint32_t)r->rcx : r->rcx) : 1ull;
    if (has_rep && count == 0) {
      r->rip += i;
      return true;
    }
    uint64_t src_gpa = 0;
    uint64_t dst_gpa = 0;
    if (!kvm_va_to_gpa_ex(vm, sregs, src_va, false, &src_gpa) ||
        !kvm_va_to_gpa_ex(vm, sregs, dst_va, false, &dst_gpa))
      return false;
    bool src_hit = shadow_page_matches(vm, shadow_gpa, src_gpa);
    bool dst_hit = shadow_page_matches(vm, shadow_gpa, dst_gpa);
    if (!src_hit && !dst_hit)
      return false;
    if (!src_hit)
      *fault_va_out = dst_va;
    size_t src_rem = MIME_PAGE_SIZE - (size_t)(src_va & (MIME_PAGE_SIZE - 1u));
    size_t dst_rem = MIME_PAGE_SIZE - (size_t)(dst_va & (MIME_PAGE_SIZE - 1u));
    size_t max_bytes = src_rem < dst_rem ? src_rem : dst_rem;
    if (max_bytes < elem)
      return false;
    uint64_t n = max_bytes / elem;
    if (n > count)
      n = count;
    size_t bytes = (size_t)(n * elem);
    const uint8_t *sp =
        shadow_phys_read(vm, shadow_gpa, shadow_page, src_gpa, bytes);
    const uint8_t *dp =
        shadow_phys_read(vm, shadow_gpa, shadow_page, dst_gpa, bytes);
    if (!sp || !dp)
      return false;
    uint64_t done = 0;
    bool stopped = false;
    for (uint64_t k = 0; k < n; k++) {
      uint64_t sv = 0;
      uint64_t dv = 0;
      memcpy(&sv, sp + k * elem, elem);
      memcpy(&dv, dp + k * elem, elem);
      r->rflags = shadow_eflags_sub(r->rflags, sv, dv, elem);
      done = k + 1u;
      if (rep_f3 && sv != dv) {
        stopped = true;
        break;
      }
      if (rep_f2 && sv == dv) {
        stopped = true;
        break;
      }
    }
    size_t adv = (size_t)(done * elem);
    if (addr32) {
      r->rsi = (uint32_t)(src_off + adv);
      r->rdi = (uint32_t)(dst_off + adv);
      if (has_rep) {
        uint32_t rem = (uint32_t)(count - done);
        r->rcx = rem;
        if (rem == 0 || stopped)
          r->rip += i;
      }
      else {
        r->rip += i;
      }
    }
    else {
      r->rsi += adv;
      r->rdi += adv;
      if (has_rep) {
        r->rcx -= done;
        if (r->rcx == 0 || stopped)
          r->rip += i;
      }
      else {
        r->rip += i;
      }
    }
    return true;
  }

  if (op == 0xAC || op == 0xAD) {
    uint64_t src_off = addr32 ? (uint32_t)r->rsi : r->rsi;
    uint64_t src_va = seg_base + src_off;
    *fault_va_out = src_va;
    *is_write_out = false;
    size_t elem = (op == 0xAC) ? 1u : (rex & 8u) ? 8u : op66 ? 2u : 4u;
    if (rep_f3) {
      uint64_t count = addr32 ? (uint32_t)r->rcx : r->rcx;
      if (count == 0ull) {
        r->rip += i;
        return true;
      }
      if (r->rflags & 0x400ull)
        return false;
      uint64_t src_gpa = 0;
      if (!kvm_va_to_gpa_ex(vm, sregs, src_va, false, &src_gpa))
        return false;
      if (!shadow_page_matches(vm, shadow_gpa, src_gpa))
        return false;
      size_t src_rem =
          MIME_PAGE_SIZE - (size_t)(src_va & (MIME_PAGE_SIZE - 1u));
      if (src_rem < elem)
        return false;
      uint64_t n = src_rem / elem;
      if (n > count)
        n = count;
      size_t bytes = (size_t)(n * elem);
      const uint8_t *sp =
          shadow_phys_read(vm, shadow_gpa, shadow_page, src_gpa, bytes);
      if (!sp)
        return false;
      const uint8_t *last = sp + (n - 1u) * elem;
      if (elem == 1u) {
        r->rax = (r->rax & ~0xFFull) | last[0];
      }
      else if (elem == 2u) {
        uint16_t v16 = 0;
        memcpy(&v16, last, 2u);
        r->rax = (r->rax & ~0xFFFFull) | v16;
      }
      else if (elem == 4u) {
        uint32_t v32 = 0;
        memcpy(&v32, last, 4u);
        r->rax = v32;
      }
      else {
        uint64_t v64 = 0;
        memcpy(&v64, last, 8u);
        r->rax = v64;
      }
      if (addr32) {
        r->rsi = (uint32_t)(src_off + bytes);
        uint32_t rem = (uint32_t)(count - n);
        r->rcx = rem;
        if (rem == 0u)
          r->rip += i;
      }
      else {
        r->rsi += bytes;
        r->rcx -= n;
        if (r->rcx == 0ull)
          r->rip += i;
      }
      return true;
    }
    uint64_t src_gpa = 0;
    uint64_t src_gpa_end = 0;
    if (!kvm_va_to_gpa_ex(vm, sregs, src_va, false, &src_gpa) ||
        !kvm_va_to_gpa_ex(vm, sregs, src_va + elem - 1u, false, &src_gpa_end))
      return false;
    if (!shadow_page_matches(vm, shadow_gpa, src_gpa) &&
        !shadow_page_matches(vm, shadow_gpa, src_gpa_end))
      return false;
    uint8_t buf[8] = {};
    if (!shadow_read_guest_va(vm, sregs->cr3, src_va, buf, elem, shadow_gpa,
                              shadow_page))
      return false;
    if (elem == 1u) {
      r->rax = (r->rax & ~0xFFull) | buf[0];
    }
    else if (elem == 2u) {
      uint16_t v16 = 0;
      memcpy(&v16, buf, 2u);
      r->rax = (r->rax & ~0xFFFFull) | v16;
    }
    else if (elem == 4u) {
      uint32_t v32 = 0;
      memcpy(&v32, buf, 4u);
      r->rax = v32;
    }
    else {
      uint64_t v64 = 0;
      memcpy(&v64, buf, 8u);
      r->rax = v64;
    }
    uint64_t next_off =
        (r->rflags & 0x400ull) ? (src_off - elem) : (src_off + elem);
    r->rsi = addr32 ? (uint32_t)next_off : next_off;
    r->rip += i;
    return true;
  }

  bool is_vex = false;
  uint8_t vex_map = 0;
  uint8_t vex_vvvv = 0;
  uint8_t vex_l = 0;
  uint8_t vex_pp = 0;
  if (op == 0xC5 || op == 0xC4) {
    if (rex || op66 || rep_f2 || rep_f3)
      return false;
    if (op == 0xC5) {
      if (i + 2u > len)
        return false;
      uint8_t b1 = code[i++];
      uint8_t vr = (uint8_t)((~b1 >> 7) & 1u);
      vex_map = 1u;
      vex_vvvv = (uint8_t)((~b1 >> 3) & 0xFu);
      vex_l = (uint8_t)((b1 >> 2) & 1u);
      vex_pp = (uint8_t)(b1 & 3u);
      rex = (uint8_t)(vr << 2);
    }
    else {
      if (i + 3u > len)
        return false;
      uint8_t b1 = code[i++];
      uint8_t b2 = code[i++];
      uint8_t vr = (uint8_t)((~b1 >> 7) & 1u);
      uint8_t vx = (uint8_t)((~b1 >> 6) & 1u);
      uint8_t vb = (uint8_t)((~b1 >> 5) & 1u);
      vex_map = (uint8_t)(b1 & 0x1Fu);
      vex_vvvv = (uint8_t)((~b2 >> 3) & 0xFu);
      vex_l = (uint8_t)((b2 >> 2) & 1u);
      vex_pp = (uint8_t)(b2 & 3u);
      rex = (uint8_t)((vr << 2) | (vx << 1) | vb);
    }
    op = code[i++];
    is_vex = true;
  }

  bool two_byte = false;
  if (!is_vex && op == 0x0F) {
    two_byte = true;
    if (i >= len)
      return false;
    op = code[i++];
  }

  enum {
    SHADOW_OP_NONE = 0,
    SHADOW_OP_LOAD,
    SHADOW_OP_CMP_MR,
    SHADOW_OP_CMP_RM,
    SHADOW_OP_CMP_MI,
    SHADOW_OP_TEST_MR,
    SHADOW_OP_TEST_MI,
    SHADOW_OP_SSE_LOAD,
    SHADOW_OP_AVX_LOAD,
  };
  int kind = SHADOW_OP_NONE;
  size_t load_sz = 0;
  size_t imm_sz = 0;
  bool imm_sext = false;
  bool sign_ext = false;
  bool dst_16 = false;
  bool sse_aligned = false;
  bool dst_64 = !is_vex && (rex & 8u) != 0;
  if (is_vex) {
    if (vex_map == 1u && vex_vvvv == 0u) {
      if (op == 0x6F && vex_pp == 2u) {
        kind = SHADOW_OP_AVX_LOAD;
        load_sz = vex_l ? 32u : 16u;
      }
      else if (op == 0x6F && vex_pp == 1u) {
        kind = SHADOW_OP_AVX_LOAD;
        load_sz = vex_l ? 32u : 16u;
        sse_aligned = true;
      }
      else if (op == 0x10 && (vex_pp == 0u || vex_pp == 1u)) {
        kind = SHADOW_OP_AVX_LOAD;
        load_sz = vex_l ? 32u : 16u;
      }
      else if (op == 0x28 && (vex_pp == 0u || vex_pp == 1u)) {
        kind = SHADOW_OP_AVX_LOAD;
        load_sz = vex_l ? 32u : 16u;
        sse_aligned = true;
      }
      else if (op == 0xF0 && vex_pp == 3u) {
        kind = SHADOW_OP_AVX_LOAD;
        load_sz = vex_l ? 32u : 16u;
      }
    }
  }
  else if (!two_byte) {
    if (op == 0x8A) {
      kind = SHADOW_OP_LOAD;
      load_sz = 1u;
    }
    else if (op == 0x8B) {
      kind = SHADOW_OP_LOAD;
      load_sz = dst_64 ? 8u : op66 ? 2u : 4u;
      dst_16 = !dst_64 && op66;
    }
    else if (op == 0x63 && dst_64) {
      kind = SHADOW_OP_LOAD;
      load_sz = 4u;
      sign_ext = true;
    }
    else if (op == 0x38) {
      kind = SHADOW_OP_CMP_MR;
      load_sz = 1u;
    }
    else if (op == 0x39) {
      kind = SHADOW_OP_CMP_MR;
      load_sz = dst_64 ? 8u : op66 ? 2u : 4u;
    }
    else if (op == 0x3A) {
      kind = SHADOW_OP_CMP_RM;
      load_sz = 1u;
    }
    else if (op == 0x3B) {
      kind = SHADOW_OP_CMP_RM;
      load_sz = dst_64 ? 8u : op66 ? 2u : 4u;
    }
    else if (op == 0x84) {
      kind = SHADOW_OP_TEST_MR;
      load_sz = 1u;
    }
    else if (op == 0x85) {
      kind = SHADOW_OP_TEST_MR;
      load_sz = dst_64 ? 8u : op66 ? 2u : 4u;
    }
    else if (op == 0x80) {
      kind = SHADOW_OP_CMP_MI;
      load_sz = 1u;
      imm_sz = 1u;
    }
    else if (op == 0x81) {
      kind = SHADOW_OP_CMP_MI;
      load_sz = dst_64 ? 8u : op66 ? 2u : 4u;
      imm_sz = (!dst_64 && op66) ? 2u : 4u;
      imm_sext = true;
    }
    else if (op == 0x83) {
      kind = SHADOW_OP_CMP_MI;
      load_sz = dst_64 ? 8u : op66 ? 2u : 4u;
      imm_sz = 1u;
      imm_sext = true;
    }
    else if (op == 0xF6) {
      kind = SHADOW_OP_TEST_MI;
      load_sz = 1u;
      imm_sz = 1u;
    }
    else if (op == 0xF7) {
      kind = SHADOW_OP_TEST_MI;
      load_sz = dst_64 ? 8u : op66 ? 2u : 4u;
      imm_sz = (!dst_64 && op66) ? 2u : 4u;
      imm_sext = true;
    }
  }
  else {
    if (op == 0xB6) {
      kind = SHADOW_OP_LOAD;
      load_sz = 1u;
      dst_16 = !dst_64 && op66;
    }
    else if (op == 0xB7) {
      kind = SHADOW_OP_LOAD;
      load_sz = 2u;
      dst_16 = !dst_64 && op66;
    }
    else if (op == 0xBE) {
      kind = SHADOW_OP_LOAD;
      load_sz = 1u;
      sign_ext = true;
      dst_16 = !dst_64 && op66;
    }
    else if (op == 0xBF) {
      kind = SHADOW_OP_LOAD;
      load_sz = 2u;
      sign_ext = true;
      dst_16 = !dst_64 && op66;
    }
    else if (op == 0x10) {
      kind = SHADOW_OP_SSE_LOAD;
      if (rep_f3 && !rep_f2)
        load_sz = 4u;
      else if (rep_f2 && !rep_f3)
        load_sz = 8u;
      else if (!rep_f3 && !rep_f2)
        load_sz = 16u;
      else
        kind = SHADOW_OP_NONE;
    }
    else if (op == 0x28 && !rep_f3 && !rep_f2) {
      kind = SHADOW_OP_SSE_LOAD;
      load_sz = 16u;
      sse_aligned = true;
    }
    else if (op == 0x6F) {
      if (rep_f3 && !rep_f2) {
        kind = SHADOW_OP_SSE_LOAD;
        load_sz = 16u;
      }
      else if (op66 && !rep_f3 && !rep_f2) {
        kind = SHADOW_OP_SSE_LOAD;
        load_sz = 16u;
        sse_aligned = true;
      }
    }
    else if (op == 0x6E && op66 && !rep_f3 && !rep_f2) {
      kind = SHADOW_OP_SSE_LOAD;
      load_sz = dst_64 ? 8u : 4u;
    }
    else if (op == 0x7E && rep_f3 && !rep_f2) {
      kind = SHADOW_OP_SSE_LOAD;
      load_sz = 8u;
    }
    else if (op == 0xF0 && rep_f2 && !rep_f3) {
      kind = SHADOW_OP_SSE_LOAD;
      load_sz = 16u;
    }
  }
  if (kind == SHADOW_OP_NONE || i >= len)
    return false;

  uint8_t modrm = code[i++];
  uint8_t mod = (modrm >> 6) & 3u;
  uint8_t rm = modrm & 7u;
  uint8_t modrm_reg = (modrm >> 3) & 7u;
  uint32_t reg = modrm_reg | (((rex >> 2) & 1u) << 3);
  if (mod == 3u)
    return false;
  if (kind == SHADOW_OP_CMP_MI && modrm_reg != 7u)
    return false;
  if (kind == SHADOW_OP_TEST_MI && modrm_reg != 0u && modrm_reg != 1u)
    return false;
  if (kind == SHADOW_OP_LOAD && op == 0x8A && !two_byte && !rex && reg >= 4u)
    return false;

  uint32_t rex_b = rex & 1u;
  uint32_t rex_x = (rex >> 1) & 1u;
  uint64_t addr = 0;
  bool rip_rel = false;
  int64_t disp = 0;
  if (rm == 4u) {
    if (i >= len)
      return false;
    uint8_t sib = code[i++];
    uint32_t scale = 1u << ((sib >> 6) & 3u);
    uint32_t idx = ((sib >> 3) & 7u) | (rex_x << 3);
    uint32_t base = (sib & 7u) | (rex_b << 3);
    if (mod == 0u && (sib & 7u) == 5u) {
      if (i + 4 > len)
        return false;
      int32_t d32 = 0;
      memcpy(&d32, code + i, 4);
      i += 4;
      addr = (uint64_t)(int64_t)d32;
    }
    else {
      addr = kvm_gpr_value(r, base);
    }
    if (idx != 4u)
      addr += kvm_gpr_value(r, idx) * scale;
  }
  else if (mod == 0u && rm == 5u) {
    if (i + 4 > len)
      return false;
    int32_t d32 = 0;
    memcpy(&d32, code + i, 4);
    i += 4;
    disp = d32;
    rip_rel = true;
  }
  else {
    addr = kvm_gpr_value(r, rm | (rex_b << 3));
  }
  if (mod == 1u) {
    if (i >= len)
      return false;
    disp = (int8_t)code[i++];
  }
  else if (mod == 2u) {
    if (i + 4 > len)
      return false;
    int32_t d32 = 0;
    memcpy(&d32, code + i, 4);
    i += 4;
    disp = d32;
  }

  uint64_t imm_val = 0;
  if (imm_sz) {
    if (i + imm_sz > len)
      return false;
    if (imm_sz == 1u) {
      imm_val = imm_sext ? (uint64_t)(int64_t)(int8_t)code[i] : code[i];
    }
    else if (imm_sz == 2u) {
      uint16_t u16 = 0;
      memcpy(&u16, code + i, 2u);
      imm_val = imm_sext ? (uint64_t)(int64_t)(int16_t)u16 : u16;
    }
    else {
      uint32_t u32 = 0;
      memcpy(&u32, code + i, 4u);
      imm_val = imm_sext ? (uint64_t)(int64_t)(int32_t)u32 : u32;
    }
    i += imm_sz;
  }

  uint64_t eff = rip_rel ? r->rip + i + (uint64_t)disp : addr + (uint64_t)disp;
  uint64_t va = seg_base + (addr32 ? (uint32_t)eff : eff);
  *fault_va_out = va;
  *is_write_out = false;
  uint64_t gpa = 0;
  uint64_t gpa_end = 0;
  if (!kvm_va_to_gpa_ex(vm, sregs, va, false, &gpa) ||
      !kvm_va_to_gpa_ex(vm, sregs, va + load_sz - 1u, false, &gpa_end))
    return false;
  if (!shadow_page_matches(vm, shadow_gpa, gpa) &&
      !shadow_page_matches(vm, shadow_gpa, gpa_end))
    return false;

  if (kind == SHADOW_OP_AVX_LOAD) {
    if ((sregs->cr0 & ((1ull << 2) | (1ull << 3))) ||
        !(sregs->cr4 & CR4_OSFXSR) || !(sregs->cr4 & (1ull << 18)))
      return false;
    if (sse_aligned && (va & (uint64_t)(load_sz - 1u)) != 0ull)
      return false;
    uint8_t vec[32] = {};
    if (!shadow_read_guest_va(vm, sregs->cr3, va, vec, load_sz, shadow_gpa,
                              shadow_page))
      return false;
    if (!shadow_write_vex(vcpu, reg, vec, load_sz))
      return false;
    r->rip += i;
    return true;
  }

  if (kind == SHADOW_OP_SSE_LOAD) {
    if ((sregs->cr0 & ((1ull << 2) | (1ull << 3))) ||
        !(sregs->cr4 & CR4_OSFXSR))
      return false;
    if (sse_aligned && (va & 15ull) != 0ull)
      return false;
    uint8_t xmm[16] = {};
    if (!shadow_read_guest_va(vm, sregs->cr3, va, xmm, load_sz, shadow_gpa,
                              shadow_page))
      return false;
    if (!shadow_write_xmm(vcpu, reg, xmm))
      return false;
    r->rip += i;
    return true;
  }

  uint8_t buf[8] = {};
  if (!shadow_read_guest_va(vm, sregs->cr3, va, buf, load_sz, shadow_gpa,
                            shadow_page))
    return false;
  uint64_t val = 0;
  memcpy(&val, buf, load_sz);

  if (kind == SHADOW_OP_LOAD) {
    __u64 *dst = kvm_gpr_ptr(r, reg);
    if (op == 0x8A && !two_byte) {
      *dst = (*dst & ~0xFFull) | (val & 0xFFull);
    }
    else if (dst_16) {
      uint16_t v16 = sign_ext ? (uint16_t)(int16_t)(int8_t)val : (uint16_t)val;
      *dst = (*dst & ~0xFFFFull) | v16;
    }
    else if (sign_ext) {
      if (load_sz == 1u)
        val = (uint64_t)(int64_t)(int8_t)val;
      else if (load_sz == 2u)
        val = (uint64_t)(int64_t)(int16_t)val;
      else
        val = (uint64_t)(int64_t)(int32_t)val;
      *dst = dst_64 ? val : (uint64_t)(uint32_t)val;
    }
    else {
      *dst = dst_64 ? val : (uint64_t)(uint32_t)val;
    }
  }
  else {
    uint64_t rval = 0;
    if (kind == SHADOW_OP_CMP_MR || kind == SHADOW_OP_CMP_RM ||
        kind == SHADOW_OP_TEST_MR) {
      rval = (load_sz == 1u && !rex && reg >= 4u)
                 ? ((*kvm_gpr_ptr(r, reg - 4u) >> 8) & 0xFFull)
                 : *kvm_gpr_ptr(r, reg);
    }
    if (kind == SHADOW_OP_CMP_MR)
      r->rflags = shadow_eflags_sub(r->rflags, val, rval, load_sz);
    else if (kind == SHADOW_OP_CMP_RM)
      r->rflags = shadow_eflags_sub(r->rflags, rval, val, load_sz);
    else if (kind == SHADOW_OP_CMP_MI)
      r->rflags = shadow_eflags_sub(r->rflags, val, imm_val, load_sz);
    else if (kind == SHADOW_OP_TEST_MR)
      r->rflags = shadow_eflags_test(r->rflags, val, rval, load_sz);
    else
      r->rflags = shadow_eflags_test(r->rflags, val, imm_val, load_sz);
  }
  r->rip += i;
  return true;
}

static bool handle_io(MimeVcpu *vcpu);

static bool guest_translate(MimeVm *vm, uint64_t cr3, uint64_t va, uint64_t *pa);

#if defined(KVM_EXIT_HYPERCALL) || \
    (defined(KVM_EXIT_XEN) && defined(KVM_EXIT_XEN_HCALL))
static bool vcpu_rip_in_hv_page(MimeVcpu *vcpu, uint64_t rip)
{
  MimeVm *vm = vcpu->vm;
  uint64_t hv_gpa = __atomic_load_n(&vm->hv_hypercall_gpa, __ATOMIC_ACQUIRE);
  if (!hv_gpa)
    return false;
  uint64_t cr3 = vm->sync_sregs ? vcpu->run->s.regs.sregs.cr3 : 0;
  if (!cr3) {
    struct kvm_sregs sr;
    if (ioctl(vcpu->fd, KVM_GET_SREGS, &sr) != 0)
      return false;
    cr3 = sr.cr3;
  }
  uint64_t rip_pa = 0;
  return guest_translate(vm, cr3, rip, &rip_pa) &&
         (rip_pa & ~0xFFFull) == hv_gpa;
}
#endif

#ifdef KVM_EXIT_HYPERCALL
static bool vcpu_is_cpl0(MimeVcpu *vcpu)
{
#ifdef KVM_SYNC_X86_SREGS
  if (vcpu->run->kvm_valid_regs & KVM_SYNC_X86_SREGS) {
    return (vcpu->run->s.regs.sregs.cs.selector & 3u) == 0u;
  }
#endif
  struct kvm_sregs sregs = {};
  if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) != 0) {
    return false;
  }
  return (sregs.cs.selector & 3u) == 0u;
}

static void handle_hypercall_exit(MimeVcpu *vcpu)
{
  MimeVm *vm = vcpu->vm;
  bool hv_enabled = false;
  if (vm->hv_vbs_active) {
    pthread_mutex_lock(&vm->hv_lock);
    hv_enabled = (vm->hv_hypercall_msr & 1ull) != 0;
    pthread_mutex_unlock(&vm->hv_lock);
  }
  bool allow_hv = vm->hv_vbs_active &&
                  vcpu_is_cpl0(vcpu) &&
                  hv_enabled &&
                  vcpu_rip_in_hv_page(vcpu, vcpu->run->s.regs.regs.rip);
  if (!allow_hv) {
    uint64_t fallback = vm->hv_vbs_active
      ? (uint64_t)MIME_HV_INVALID_HYPERCALL_CODE
      : (uint64_t)-1000ll;
    struct kvm_regs saved_regs = vcpu->run->s.regs.regs;
    if (saved_regs.rflags & 0x100ull) {
      vcpu->run->s.regs.regs.rflags &= ~0x100ull;
      vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
    }
    vcpu->run->hypercall.ret = saved_regs.rax;
    __atomic_store_n(&vcpu->run->immediate_exit, 1, __ATOMIC_SEQ_CST);
    int r = ioctl(vcpu->fd, KVM_RUN, 0);
    int run_errno = errno;
    __atomic_store_n(&vcpu->run->immediate_exit, 0, __ATOMIC_SEQ_CST);
    if (r < 0 && run_errno != EINTR && run_errno != EAGAIN) {
      vcpu->run->s.regs.regs = saved_regs;
      vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
      vcpu->run->hypercall.ret = fallback;
      return;
    }
    vcpu->run->s.regs.regs = saved_regs;
    vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
    if (!inject_exception(vcpu, 6u, false, 0u)) {
      vcpu->run->s.regs.regs.rax = fallback;
      vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
    }
    return;
  }
  dispatch_hv_call(vcpu, 0u);
  vcpu->run->hypercall.ret = vcpu->run->s.regs.regs.rax;
}
#endif

#if defined(KVM_EXIT_XEN) && defined(KVM_EXIT_XEN_HCALL)
static void handle_xen_hcall_exit(MimeVcpu *vcpu)
{
  MimeVm *vm = vcpu->vm;
  bool hv_enabled = false;
  if (vm->hv_vbs_active) {
    pthread_mutex_lock(&vm->hv_lock);
    hv_enabled = (vm->hv_hypercall_msr & 1ull) != 0;
    pthread_mutex_unlock(&vm->hv_lock);
  }
  bool allow_hv = vm->hv_vbs_active &&
                  vcpu->run->xen.u.hcall.cpl == 0u &&
                  hv_enabled &&
                  vcpu_rip_in_hv_page(vcpu, vcpu->run->s.regs.regs.rip);
  if (!allow_hv) {
    uint64_t fallback = vm->hv_vbs_active
      ? (uint64_t)MIME_HV_INVALID_HYPERCALL_CODE
      : (uint64_t)-1000ll;
    struct kvm_regs saved_regs = vcpu->run->s.regs.regs;
    if (saved_regs.rflags & 0x100ull) {
      vcpu->run->s.regs.regs.rflags &= ~0x100ull;
      vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
    }
    vcpu->run->xen.u.hcall.result = saved_regs.rax;
    __atomic_store_n(&vcpu->run->immediate_exit, 1, __ATOMIC_SEQ_CST);
    int r = ioctl(vcpu->fd, KVM_RUN, 0);
    int run_errno = errno;
    __atomic_store_n(&vcpu->run->immediate_exit, 0, __ATOMIC_SEQ_CST);
    if (r < 0 && run_errno != EINTR && run_errno != EAGAIN) {
      vcpu->run->s.regs.regs = saved_regs;
      vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
      vcpu->run->xen.u.hcall.result = fallback;
      return;
    }
    vcpu->run->s.regs.regs = saved_regs;
    vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
    if (!inject_exception(vcpu, 6u, false, 0u)) {
      vcpu->run->s.regs.regs.rax = fallback;
      vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
    }
    return;
  }
  dispatch_hv_call(vcpu, 0u);
  vcpu->run->xen.u.hcall.result = vcpu->run->s.regs.regs.rax;
}
#endif

static void handle_mmio(MimeVcpu *vcpu)
{
  MimeVm *vm = vcpu->vm;
  if (mime_pci_mmio(vm, vcpu->run->mmio.phys_addr, vcpu->run->mmio.len,
                    vcpu->run->mmio.is_write, vcpu->run->mmio.data))
    return;
  if (mime_tpm_mmio(vm, vcpu->run->mmio.phys_addr, vcpu->run->mmio.len,
                    vcpu->run->mmio.is_write, vcpu->run->mmio.data))
    return;
  if (mime_platform_mmio(vm, vcpu->run->mmio.phys_addr, vcpu->run->mmio.len,
                         vcpu->run->mmio.is_write, vcpu->run->mmio.data))
    return;
  if (!vcpu->run->mmio.is_write)
    memset(vcpu->run->mmio.data, 0xFF, sizeof(vcpu->run->mmio.data));
}

static void dispatch_step_exit(MimeVcpu *vcpu, uint32_t exit_reason)
{
  switch (exit_reason) {
    case KVM_EXIT_IO:
      handle_io(vcpu);
      break;
    case KVM_EXIT_MMIO:
      handle_mmio(vcpu);
      break;
#ifdef KVM_EXIT_X86_RDMSR
    case KVM_EXIT_X86_RDMSR:
      mime_msr_handle(vcpu, false);
      break;
    case KVM_EXIT_X86_WRMSR:
      mime_msr_handle(vcpu, true);
      break;
#endif
#ifdef KVM_EXIT_HYPERCALL
    case KVM_EXIT_HYPERCALL:
      handle_hypercall_exit(vcpu);
      break;
#endif
#if defined(KVM_EXIT_XEN) && defined(KVM_EXIT_XEN_HCALL)
    case KVM_EXIT_XEN:
      if (vcpu->run->xen.type == KVM_EXIT_XEN_HCALL)
        handle_xen_hcall_exit(vcpu);
      break;
#endif
    default:
      break;
  }
}

static bool trap_park_other_vcpus(MimeVm *vm, uint32_t self_index)
{
  pthread_mutex_lock(&vm->exec_trap_lock);
  while (__atomic_load_n(&vm->exec_trap_park_req, __ATOMIC_ACQUIRE) &&
         !vm->stopping)
    pthread_cond_wait(&vm->exec_trap_cond, &vm->exec_trap_lock);
  if (vm->stopping) {
    pthread_mutex_unlock(&vm->exec_trap_lock);
    return false;
  }
  __atomic_store_n(&vm->exec_trap_park_req, 1u, __ATOMIC_SEQ_CST);
  for (;;) {
    bool any_running = false;
    for (uint32_t i = 0; i < vm->vcpu_count; i++) {
      if (i == self_index)
        continue;
      if (__atomic_load_n(&vm->vcpus[i].running, __ATOMIC_SEQ_CST)) {
        any_running = true;
        mime_vcpu_kick(&vm->vcpus[i]);
      }
    }
    if (!any_running || vm->stopping)
      break;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += 500000;
    if (ts.tv_nsec >= 1000000000) {
      ts.tv_sec++;
      ts.tv_nsec -= 1000000000;
    }
    pthread_cond_timedwait(&vm->exec_trap_cond, &vm->exec_trap_lock, &ts);
  }
  if (vm->stopping) {
    __atomic_store_n(&vm->exec_trap_park_req, 0u, __ATOMIC_SEQ_CST);
    pthread_cond_broadcast(&vm->exec_trap_cond);
    pthread_mutex_unlock(&vm->exec_trap_lock);
    return false;
  }
  return true;
}

static void trap_unpark_other_vcpus(MimeVm *vm)
{
  __atomic_store_n(&vm->exec_trap_park_req, 0u, __ATOMIC_SEQ_CST);
  pthread_cond_broadcast(&vm->exec_trap_cond);
  pthread_mutex_unlock(&vm->exec_trap_lock);
}

static bool handle_exec_trap_data_fault(MimeVcpu *vcpu, uint64_t hint_gpa)
{
  MimeVm *vm = vcpu->vm;
  if (!__atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE) ||
      !vm->exec_trap_page_count)
    return false;
  if (hint_gpa && exec_trap_find_page(vm, hint_gpa) < 0)
    return false;

  struct kvm_sregs sregs = {};
  if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) != 0)
    return false;
  struct kvm_regs regs = vcpu->run->s.regs.regs;

  uint64_t rip_gpa = 0;
  if (kvm_va_to_gpa(vm, sregs.cr3, regs.rip, &rip_gpa)) {
    if (__atomic_load_n(&vm->hv_hypercall_trap_active, __ATOMIC_ACQUIRE) &&
        (rip_gpa & ~0xFFFull) ==
            __atomic_load_n(&vm->hv_hypercall_gpa, __ATOMIC_ACQUIRE))
      return false;
    if (exec_trap_find_page(vm, rip_gpa) >= 0) {
      mime_error("vcpu %u: unregistered exec trap at rip=%#llx gpa=%#llx",
                 vcpu->index, (unsigned long long)regs.rip,
                 (unsigned long long)rip_gpa);
      return false;
    }
  }

  uint64_t fault_va = 0;
  bool is_write = false;
  if (emulate_shadow_read(vcpu, &sregs, &regs, 0, nullptr, &fault_va,
                          &is_write)) {
    vcpu->run->s.regs.regs = regs;
    vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
    return true;
  }
  if (is_write && fault_va)
    return exec_trap_inject_write_pf(vcpu, &sregs, fault_va);

  uint64_t fault_gpa = 0;
  bool found = false;
  bool exact_va = false;
  if (fault_va && kvm_va_to_gpa(vm, sregs.cr3, fault_va, &fault_gpa)) {
    if (hv_is_hypercall_gpa(vm, fault_gpa))
      return false;
    if (exec_trap_find_page(vm, fault_gpa) >= 0) {
      found = true;
      exact_va = true;
    }
  }
  if (!found && decode_hvci_fault_va(vm, &sregs, &regs, &fault_va) &&
      kvm_va_to_gpa(vm, sregs.cr3, fault_va, &fault_gpa)) {
    if (hv_is_hypercall_gpa(vm, fault_gpa))
      return false;
    if (exec_trap_find_page(vm, fault_gpa) >= 0) {
      found = true;
      exact_va = true;
    }
  }
  if (!found && hint_gpa && exec_trap_find_page(vm, hint_gpa) >= 0) {
    fault_gpa = hint_gpa & ~0xFFFull;
    found = true;
  }
  if (!found) {
    for (uint32_t g = 0; g < 16u; g++) {
      uint64_t cand = kvm_gpr_value(&regs, g);
      uint64_t gpa = 0;
      if (cand >= 0x1000ull && cand != regs.rip &&
          kvm_va_to_gpa(vm, sregs.cr3, cand, &gpa) &&
          exec_trap_find_page(vm, gpa) >= 0) {
        fault_va = cand;
        fault_gpa = gpa;
        found = true;
        break;
      }
    }
  }
  if (!found)
    return false;

  uint64_t unprot_gpas[MIME_EXEC_TRAP_MAX_PAGES];
  uint32_t unprot_count = 0;
  uint64_t base_page = fault_gpa & ~0xFFFull;
  if (!exact_va) {
    for (uint32_t i = 0; i < vm->exec_trap_page_count; i++)
      unprot_gpas[unprot_count++] = vm->exec_trap_gpa[i];
  }
  else {
    unprot_gpas[unprot_count++] = base_page;
    if ((fault_va & 0xFFFull) >= 0xFC0u) {
      uint64_t next_gpa = 0;
      if (kvm_va_to_gpa(vm, sregs.cr3, (fault_va & ~0xFFFull) + MIME_PAGE_SIZE,
                        &next_gpa) &&
          exec_trap_find_page(vm, next_gpa) >= 0 &&
          (next_gpa & ~0xFFFull) != base_page) {
        unprot_gpas[unprot_count++] = next_gpa & ~0xFFFull;
      }
    }
  }

  if (!trap_park_other_vcpus(vm, vcpu->index))
    return false;

  for (uint32_t i = 0; i < unprot_count; i++) {
    mprotect(vm->ram + (unprot_gpas[i] - MIME_RAM_BASE), MIME_PAGE_SIZE,
             PROT_READ);
  }

  struct kvm_debugregs saved_dregs = {};
  bool have_dregs = ioctl(vcpu->fd, KVM_GET_DEBUGREGS, &saved_dregs) == 0;
  uint64_t saved_if = vcpu->run->s.regs.regs.rflags & 0x200ull;
  if (saved_if) {
    vcpu->run->s.regs.regs.rflags &= ~0x200ull;
    vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
  }
  struct kvm_guest_debug dbg = {
    .control = KVM_GUESTDBG_ENABLE | KVM_GUESTDBG_SINGLESTEP,
  };
  ioctl(vcpu->fd, KVM_SET_GUEST_DEBUG, &dbg);

  bool write_faulted = false;
  uint64_t write_gpa = fault_gpa;
  uint32_t step_exit = 0;
  bool have_step_exit = false;
  for (uint32_t tries = 0; tries < 8u && !vm->stopping; tries++) {
    __atomic_store_n(&vcpu->run->immediate_exit, 0, __ATOMIC_SEQ_CST);
    int r = ioctl(vcpu->fd, KVM_RUN, 0);
    if (r < 0 && (errno == EINTR || errno == EAGAIN))
      continue;
    if (r < 0 && errno == EFAULT) {
      if (vcpu->run->exit_reason == KVM_EXIT_MEMORY_FAULT) {
        uint64_t step_gpa = vcpu->run->memory_fault.gpa;
        uint64_t step_page = step_gpa & ~0xFFFull;
        if (exec_trap_find_page(vm, step_page) >= 0) {
          bool already = false;
          for (uint32_t i = 0; i < unprot_count; i++) {
            if (unprot_gpas[i] == step_page) {
              already = true;
              break;
            }
          }
          if (!already && unprot_count < MIME_EXEC_TRAP_MAX_PAGES) {
            mprotect(vm->ram + (step_page - MIME_RAM_BASE), MIME_PAGE_SIZE,
                     PROT_READ);
            unprot_gpas[unprot_count++] = step_page;
            continue;
          }
        }
        write_gpa = step_gpa;
      }
      write_faulted = true;
      break;
    }
    if (r == 0) {
      if (vcpu->run->exit_reason == KVM_EXIT_INTR)
        continue;
      step_exit = vcpu->run->exit_reason;
      have_step_exit = true;
    }
    break;
  }

  dbg.control = 0;
  ioctl(vcpu->fd, KVM_SET_GUEST_DEBUG, &dbg);
  if (have_dregs)
    ioctl(vcpu->fd, KVM_SET_DEBUGREGS, &saved_dregs);
  if (saved_if) {
    vcpu->run->s.regs.regs.rflags |= 0x200ull;
    vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
  }

  for (uint32_t i = 0; i < unprot_count; i++) {
    mprotect(vm->ram + (unprot_gpas[i] - MIME_RAM_BASE), MIME_PAGE_SIZE,
             PROT_NONE);
  }

  trap_unpark_other_vcpus(vm);

  if (have_step_exit)
    dispatch_step_exit(vcpu, step_exit);

  uint64_t target = exec_trap_lookup(vm, vcpu->run->s.regs.regs.rip);
  if (target) {
    vcpu->run->s.regs.regs.rip = target;
    vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
  }
  if (write_faulted) {
    if (!fault_va)
      fault_va = (vm->physmap_base ? vm->physmap_base : MIME_KVA_PHYSMAP) +
                 write_gpa;
    return exec_trap_inject_write_pf(vcpu, &sregs, fault_va);
  }
  return true;
}

static bool handle_hv_hypercall_fault(MimeVcpu *vcpu, uint64_t hint_gpa)
{
  MimeVm *vm = vcpu->vm;
  if (!__atomic_load_n(&vm->hv_hypercall_trap_active, __ATOMIC_ACQUIRE))
    return false;
  uint64_t hv_gpa = __atomic_load_n(&vm->hv_hypercall_gpa, __ATOMIC_ACQUIRE);
  if (!hv_gpa)
    return false;
  if (hint_gpa && (hint_gpa & ~0xFFFull) != hv_gpa)
    return false;

  struct kvm_sregs sregs = {};
  if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) != 0)
    return false;
  struct kvm_regs regs = vcpu->run->s.regs.regs;

  uint64_t rip_gpa = 0;
  if (kvm_va_to_gpa(vm, sregs.cr3, regs.rip, &rip_gpa) &&
      (rip_gpa & ~0xFFFull) == hv_gpa) {
    if ((sregs.cs.selector & 3u) != 0u)
      return inject_exception(vcpu, 13u, true, 0u);
    uint64_t off = rip_gpa - hv_gpa;
    bool is_call = false;
    bool is_ret = false;
    uint32_t kind = 0u;
    if (off == 0ull) {
      is_call = true;
      kind = 0u;
    }
    else if (off == MIME_HV_VTL_CALL_OFFSET ||
             off == MIME_HV_VTL_CALL_OFFSET + 5u) {
      is_call = true;
      kind = 1u;
    }
    else if (off == MIME_HV_VTL_RETURN_OFFSET ||
             off == MIME_HV_VTL_RETURN_OFFSET + 5u) {
      is_call = true;
      kind = 2u;
    }
    else if (off == 3ull || off == MIME_HV_VTL_CALL_OFFSET + 8u ||
             off == MIME_HV_VTL_RETURN_OFFSET + 8u) {
      is_ret = true;
    }

    if (is_call || is_ret) {
      if (regs.rsp + 7ull < regs.rsp || !exec_trap_is_canonical(regs.rsp) ||
          !exec_trap_is_canonical(regs.rsp + 7ull))
        return inject_exception(vcpu, 12u, true, 0u);
      uint64_t ret_va = 0;
      uint64_t pf_va = regs.rsp;
      if (!kvm_read_guest_u64_ex(vm, sregs.cr3, regs.rsp, &ret_va, &pf_va)) {
        sregs.cr2 = pf_va;
        if (ioctl(vcpu->fd, KVM_SET_SREGS, &sregs) != 0)
          return false;
        return inject_exception(vcpu, 14u, true, 0u);
      }
      if (!exec_trap_is_canonical(ret_va))
        return inject_exception(vcpu, 13u, true, 0u);
      if (is_call)
        dispatch_hv_call(vcpu, kind);
      vcpu->run->s.regs.regs.rip = ret_va;
      vcpu->run->s.regs.regs.rsp += 8ull;
      vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
      return true;
    }

    const uint8_t *shadow =
        __atomic_load_n(&vm->hv_hypercall_shadow, __ATOMIC_ACQUIRE);
    if (!shadow || shadow[off] == 0xCCu) {
      vcpu->run->s.regs.regs.rip += 1ull;
      vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
      return inject_exception(vcpu, 3u, false, 0u);
    }
    return inject_exception(vcpu, 6u, false, 0u);
  }

  uint64_t fault_va = 0;
  bool is_write = false;
  const uint8_t *shadow =
      __atomic_load_n(&vm->hv_hypercall_shadow, __ATOMIC_ACQUIRE);
  if (emulate_shadow_read(vcpu, &sregs, &regs, hv_gpa, shadow, &fault_va,
                          &is_write)) {
    vcpu->run->s.regs.regs = regs;
    vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
    return true;
  }
  if (is_write && fault_va)
    return exec_trap_inject_write_pf(vcpu, &sregs, fault_va);

  uint64_t fault_gpa = 0;
  bool found = false;
  if (fault_va && kvm_va_to_gpa(vm, sregs.cr3, fault_va, &fault_gpa) &&
      (fault_gpa & ~0xFFFull) == hv_gpa) {
    found = true;
  }
  if (!found && decode_hvci_fault_va(vm, &sregs, &regs, &fault_va) &&
      kvm_va_to_gpa(vm, sregs.cr3, fault_va, &fault_gpa) &&
      (fault_gpa & ~0xFFFull) == hv_gpa) {
    found = true;
  }
  if (!found && hint_gpa && (hint_gpa & ~0xFFFull) == hv_gpa) {
    fault_gpa = hint_gpa;
    found = true;
  }
  if (!found) {
    for (uint32_t g = 0; g < 16u; g++) {
      uint64_t cand = kvm_gpr_value(&regs, g);
      uint64_t gpa = 0;
      if (cand >= 0x1000ull && cand != regs.rip &&
          kvm_va_to_gpa(vm, sregs.cr3, cand, &gpa) &&
          (gpa & ~0xFFFull) == hv_gpa) {
        fault_va = cand;
        fault_gpa = gpa;
        found = true;
        break;
      }
    }
  }
  if (!found)
    return false;

  if (!trap_park_other_vcpus(vm, vcpu->index))
    return false;

  if (!__atomic_load_n(&vm->hv_hypercall_trap_active, __ATOMIC_ACQUIRE) ||
      __atomic_load_n(&vm->hv_hypercall_gpa, __ATOMIC_ACQUIRE) != hv_gpa) {
    trap_unpark_other_vcpus(vm);
    return true;
  }

  mprotect(vm->ram + (hv_gpa - MIME_RAM_BASE), MIME_PAGE_SIZE, PROT_READ);

  struct kvm_debugregs saved_dregs = {};
  bool have_dregs = ioctl(vcpu->fd, KVM_GET_DEBUGREGS, &saved_dregs) == 0;
  uint64_t saved_if = vcpu->run->s.regs.regs.rflags & 0x200ull;
  if (saved_if) {
    vcpu->run->s.regs.regs.rflags &= ~0x200ull;
    vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
  }
  struct kvm_guest_debug dbg = {
    .control = KVM_GUESTDBG_ENABLE | KVM_GUESTDBG_SINGLESTEP,
  };
  ioctl(vcpu->fd, KVM_SET_GUEST_DEBUG, &dbg);

  uint64_t extra_unprot[MIME_EXEC_TRAP_MAX_PAGES];
  uint32_t extra_unprot_count = 0;
  bool write_faulted = false;
  bool have_write_gpa = false;
  uint64_t write_gpa = fault_gpa;
  uint64_t write_fault_va = 0;
  uint32_t step_exit = 0;
  bool have_step_exit = false;
  for (uint32_t tries = 0; tries < 8u && !vm->stopping; tries++) {
    __atomic_store_n(&vcpu->run->immediate_exit, 0, __ATOMIC_SEQ_CST);
    int r = ioctl(vcpu->fd, KVM_RUN, 0);
    int step_errno = errno;
    if (r < 0 && (step_errno == EINTR || step_errno == EAGAIN))
      continue;
    if (r < 0 && step_errno == EFAULT) {
      if (vcpu->run->exit_reason == KVM_EXIT_MEMORY_FAULT) {
        uint64_t step_gpa = vcpu->run->memory_fault.gpa;
        uint64_t step_page = step_gpa & ~0xFFFull;
        if (__atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE) &&
            exec_trap_find_page(vm, step_page) >= 0) {
          bool already = false;
          for (uint32_t i = 0; i < extra_unprot_count; i++) {
            if (extra_unprot[i] == step_page) {
              already = true;
              break;
            }
          }
          if (!already && extra_unprot_count < MIME_EXEC_TRAP_MAX_PAGES) {
            mprotect(vm->ram + (step_page - MIME_RAM_BASE), MIME_PAGE_SIZE,
                     PROT_READ);
            extra_unprot[extra_unprot_count++] = step_page;
            continue;
          }
        }
        write_gpa = step_gpa;
        have_write_gpa = true;
      }
      write_faulted = true;
      break;
    }
    if (r == 0) {
      if (vcpu->run->exit_reason == KVM_EXIT_INTR)
        continue;
      step_exit = vcpu->run->exit_reason;
      have_step_exit = true;
    }
    break;
  }

  dbg.control = 0;
  ioctl(vcpu->fd, KVM_SET_GUEST_DEBUG, &dbg);
  if (have_dregs)
    ioctl(vcpu->fd, KVM_SET_DEBUGREGS, &saved_dregs);
  if (saved_if) {
    vcpu->run->s.regs.regs.rflags |= 0x200ull;
    vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
  }

  for (uint32_t i = 0; i < extra_unprot_count; i++) {
    mprotect(vm->ram + (extra_unprot[i] - MIME_RAM_BASE), MIME_PAGE_SIZE,
             PROT_NONE);
  }
  if (__atomic_load_n(&vm->hv_hypercall_trap_active, __ATOMIC_ACQUIRE) &&
      __atomic_load_n(&vm->hv_hypercall_gpa, __ATOMIC_ACQUIRE) == hv_gpa) {
    mprotect(vm->ram + (hv_gpa - MIME_RAM_BASE), MIME_PAGE_SIZE, PROT_NONE);
  }
  trap_unpark_other_vcpus(vm);

  if (have_step_exit)
    dispatch_step_exit(vcpu, step_exit);

  if (__atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE)) {
    uint64_t target = exec_trap_lookup(vm, vcpu->run->s.regs.regs.rip);
    if (target) {
      vcpu->run->s.regs.regs.rip = target;
      vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
    }
  }
  if (write_faulted) {
    struct kvm_regs step_regs = vcpu->run->s.regs.regs;
    uint64_t dec_va = 0;
    uint64_t dec_gpa = 0;
    if (decode_hvci_fault_va(vm, &sregs, &step_regs, &dec_va) &&
        kvm_va_to_gpa(vm, sregs.cr3, dec_va, &dec_gpa) &&
        (!have_write_gpa ||
         (dec_gpa & ~0xFFFull) == (write_gpa & ~0xFFFull))) {
      write_fault_va = dec_va;
    }
    else if (fault_va &&
             (!have_write_gpa ||
              (write_gpa & ~0xFFFull) == (fault_gpa & ~0xFFFull))) {
      write_fault_va = fault_va;
    }
    else {
      write_fault_va =
        (vm->physmap_base ? vm->physmap_base : MIME_KVA_PHYSMAP) + write_gpa;
    }
    return exec_trap_inject_write_pf(vcpu, &sregs, write_fault_va);
  }
  return true;
}

static bool handle_hvci_write_fault(MimeVcpu *vcpu, uint64_t hint_gpa)
{
  MimeVm *vm = vcpu->vm;
  if (!vm->hv_vbs_active || (!vm->hv_hypercall_gpa && !vm->hv_prot_count))
    return false;
  if (hint_gpa && !mime_hv_is_gpa_protected(vm, hint_gpa, 1))
    return false;
  struct kvm_sregs sregs = {};
  struct kvm_regs regs = {};
  if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) != 0 ||
      ioctl(vcpu->fd, KVM_GET_REGS, &regs) != 0)
    return false;
  uint64_t fault_va = 0;
  uint64_t fault_gpa = 0;
  bool found = false;
  if (decode_hvci_fault_va(vm, &sregs, &regs, &fault_va) &&
      kvm_va_to_gpa(vm, sregs.cr3, fault_va, &fault_gpa) &&
      hvci_gpa_matches(vm, fault_gpa, hint_gpa))
    found = true;
  if (!found && hint_gpa) {
    for (uint32_t g = 0; g < 16; g++) {
      uint64_t cand = kvm_gpr_value(&regs, g);
      uint64_t gpa = 0;
      if (cand >= 0x1000ull && cand != regs.rip &&
          kvm_va_to_gpa(vm, sregs.cr3, cand, &gpa) &&
          (gpa & ~0xFFFull) == (hint_gpa & ~0xFFFull)) {
        fault_va = cand;
        found = true;
        break;
      }
    }
    if (!found) {
      fault_va =
        (vm->physmap_base ? vm->physmap_base : MIME_KVA_PHYSMAP) + hint_gpa;
      found = true;
    }
  }
  if (!found)
    return false;
  sregs.cr2 = fault_va;
  if (ioctl(vcpu->fd, KVM_SET_SREGS, &sregs) != 0)
    return false;
  struct kvm_vcpu_events ev = {};
  if (ioctl(vcpu->fd, KVM_GET_VCPU_EVENTS, &ev) != 0)
    return false;
  ev.exception.injected = 1;
  ev.exception.nr = 14;
  ev.exception.has_error_code = 1;
  ev.exception.error_code = 0x3u | ((sregs.cs.selector & 3u) ? 0x4u : 0u);
  return ioctl(vcpu->fd, KVM_SET_VCPU_EVENTS, &ev) == 0;
}

static bool vmm_io_caller_allowed(MimeVcpu *vcpu)
{
  MimeVm *vm = vcpu->vm;
  uint64_t start = vm->kernel_text_start;
  uint64_t end = vm->kernel_text_end;
  if (!start || end <= start)
    return false;
  uint64_t rip = vcpu->run->s.regs.regs.rip;
  if (rip < start || rip > end)
    return false;
#ifdef KVM_SYNC_X86_SREGS
  if (vcpu->run->kvm_valid_regs & KVM_SYNC_X86_SREGS)
    return (vcpu->run->s.regs.sregs.cs.selector & 3u) == 0u;
#endif
  struct kvm_sregs sregs = {};
  if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) != 0)
    return false;
  return (sregs.cs.selector & 3u) == 0u;
}

static bool handle_io(MimeVcpu *vcpu)
{
  struct kvm_run *run = vcpu->run;
  bool write = run->io.direction == KVM_EXIT_IO_OUT;
  if (write && run->io.port == MIME_HV_PORT &&
      !__atomic_load_n(&vcpu->vm->hv_hypercall_trap_active,
                       __ATOMIC_ACQUIRE) &&
      vmm_io_caller_allowed(vcpu)) {
    handle_hv_io(vcpu);
    return true;
  }
  if (write && run->io.port == MIME_HC_PORT && vmm_io_caller_allowed(vcpu)) {
    struct kvm_regs *r = &run->s.regs.regs;
    uint64_t regs[8] = {
      r->rax, r->rdi, r->rsi, r->rdx, r->r10, r->r8, r->r9, 0,
    };
    mime_hcall_dispatch(vcpu, regs);
    r->rax = regs[0];
    r->rdx = regs[1];
    run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
    return true;
  }
  uint8_t *data = (uint8_t *)run + run->io.data_offset;
  if (write && run->io.port == MIME_VK_KICK_PORT && run->io.size == 4 &&
      vmm_io_caller_allowed(vcpu)) {
    uint32_t connection;
    memcpy(&connection, data, sizeof(connection));
    mime_vk_kick(connection);
    return true;
  }
  if (write && run->io.port == MIME_GPU_KICK_PORT && run->io.size == 4 &&
      vmm_io_caller_allowed(vcpu)) {
    uint32_t channel;
    memcpy(&channel, data, sizeof(channel));
    mime_gpu_kick(channel);
    return true;
  }
  for (uint32_t i = 0; i < run->io.count; i++, data += run->io.size) {
    if (mime_platform_io(vcpu->vm, run->io.port, run->io.size, write, data))
      continue;
    if (!mime_pci_io(vcpu->vm, run->io.port, run->io.size, write, data) &&
        !write)
      memset(data, 0xFF, run->io.size);
  }
  return true;
}

/*
 * a thread takes the affinity of the one that starts it, so the threads the host starts for a call of the guest
 * would all share the processor of the vcpu that made the call.
 */
static void keep_threads_free(void)
{
  cpu_set_t all;
  pthread_attr_t attr;
  if (sched_getaffinity(0, sizeof(all), &all) || pthread_attr_init(&attr))
    return;
  if (!pthread_attr_setaffinity_np(&attr, sizeof(all), &all))
    pthread_setattr_default_np(&attr);
  pthread_attr_destroy(&attr);
}

static void *vcpu_main(void *arg)
{
    MimeVcpu *vcpu = arg;
    MimeVm *vm = vcpu->vm;
    mime_set_thread_name("mime-vcpu");
    if (vcpus_pinned(vm) && vcpu->host_cpu < (uint32_t)CPU_SETSIZE) {
        cpu_set_t pin;
        CPU_ZERO(&pin);
        CPU_SET((int)vcpu->host_cpu, &pin);
        sched_setaffinity(0, sizeof(pin), &pin);
    }

    vcpu->fd = ioctl(vm->vm_fd, KVM_CREATE_VCPU, (unsigned long)vcpu->apic_id);
    if (vcpu->fd < 0) {
        mime_error("KVM_CREATE_VCPU failed: %s", strerror(errno));
        mime_vm_request_stop(vm, 1);
        return nullptr;
    }
    vcpu->run = mmap(nullptr, (size_t)g_vcpu_mmap_size, PROT_READ | PROT_WRITE, MAP_SHARED, vcpu->fd, 0);
    if (vcpu->run == MAP_FAILED || !setup_vcpu(vcpu)) {
        vcpu->run = nullptr;
        mime_error("cannot set up vcpu %u", vcpu->index);
        mime_vm_request_stop(vm, 1);
        return nullptr;
    }
#ifdef KVM_SYNC_X86_SREGS
    vcpu->run->kvm_valid_regs =
        KVM_SYNC_X86_REGS | (vm->sync_sregs ? KVM_SYNC_X86_SREGS : 0u);
#else
    vcpu->run->kvm_valid_regs = KVM_SYNC_X86_REGS;
#endif
    /* KVM holds processors other than the first for an init and startup ipi pair; the guest starts them by hypercall. */
    struct kvm_mp_state runnable = {KVM_MP_STATE_RUNNABLE};
    if (ioctl(vcpu->fd, KVM_SET_MP_STATE, &runnable) != 0)
        mime_warn("vcpu %u stays halted: %s", vcpu->index, strerror(errno));
    if (vcpu->index == 0) {
        int khz = ioctl(vcpu->fd, KVM_GET_TSC_KHZ, 0);
        vm->tsc_hz = khz > 0 ? (uint64_t)khz * 1000 : 0;
        if (!__atomic_load_n(&vm->host_tsc_hz, __ATOMIC_ACQUIRE) &&
            vm->tsc_hz) {
          __atomic_store_n(&vm->host_tsc_hz, vm->tsc_hz, __ATOMIC_RELEASE);
        }
        vm->boot->timer_frequency = vm->tsc_hz;
        vm->boot->idle_mwaitx = g_mwaitx;
        vm->boot->idle_mwait = g_mwait_enabled && !g_mwaitx;
        struct timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        vm->boot->boot_filetime = mime_unix_to_filetime(now);
        struct timespec mono_now;
        uint64_t boot_tsc = 0;
        uint64_t host_boot_tsc = 0;
        bool got_boot_tsc = false;
        bool scaled = __atomic_load_n(&vm->tsc_scaled, __ATOMIC_ACQUIRE);
        if (scaled) {
          alignas(struct kvm_msrs) uint8_t tbuf[sizeof(struct kvm_msrs) +
                                                sizeof(struct kvm_msr_entry)];
          memset(tbuf, 0, sizeof(tbuf));
          struct kvm_msrs *tmsr = (struct kvm_msrs *)tbuf;
          tmsr->nmsrs = 1;
          tmsr->entries[0].index = 0x10u;
          host_boot_tsc = __rdtsc();
          if (ioctl(vcpu->fd, KVM_GET_MSRS, tmsr) == 1) {
            boot_tsc = tmsr->entries[0].data;
            got_boot_tsc = true;
            /* KVM sampled the guest counter inside the ioctl. */
            host_boot_tsc += (__rdtsc() - host_boot_tsc) / 2ull;
          }
          clock_gettime(CLOCK_MONOTONIC, &mono_now);
        }
        else {
          host_boot_tsc = __rdtsc();
          clock_gettime(CLOCK_MONOTONIC, &mono_now);
        }
        vm->hv_boot_host_tsc = host_boot_tsc;
        vm->hv_boot_ns = (uint64_t)mono_now.tv_sec * 1000000000ull +
                         (uint64_t)mono_now.tv_nsec;
        vm->boot->boot_counter = got_boot_tsc ? boot_tsc : host_boot_tsc;
        if (scaled && vm->tsc_hz) {
          uint64_t mhz64 = vm->tsc_hz / 1000000ull;
          uint16_t speed_mhz = mhz64 > 0xFFFFull ? 0xFFFFu : (uint16_t)mhz64;
          if (speed_mhz) {
            if (vm->boot->firmware_size >= sizeof(MimeFirmware)) {
              uint8_t *fw_ram = vm->ram + MIME_LAYOUT_FIRMWARE;
              MimeFirmware *fw = (MimeFirmware *)fw_ram;
              if (fw->magic == MIME_FIRMWARE_MAGIC &&
                  fw->smbios_length > sizeof(MimeFirmwareSmbios) &&
                  (uint64_t)fw->smbios_offset + fw->smbios_length <=
                      vm->boot->firmware_size) {
                MimeFirmwareSmbios *sh =
                    (MimeFirmwareSmbios *)(fw_ram + fw->smbios_offset);
                uint32_t dlen =
                    fw->smbios_length - (uint32_t)sizeof(MimeFirmwareSmbios);
                if (sh->length && sh->length < dlen)
                  dlen = sh->length;
                mime_firmware_patch_smbios_speed(
                    fw_ram + fw->smbios_offset + sizeof(MimeFirmwareSmbios),
                    dlen, speed_mhz);
              }
            }
            if (vm->acpi_smbios_phys && vm->acpi_smbios_size) {
              uint8_t *dmi = mime_vm_phys(vm, vm->acpi_smbios_phys,
                                          vm->acpi_smbios_size);
              if (dmi) {
                mime_firmware_patch_smbios_speed(dmi, vm->acpi_smbios_size,
                                                 speed_mhz);
              }
            }
            if (vm->bios_rom_ready && vm->acpi_smbios_phys > 0xFFFFFFFFull &&
                vm->acpi_smbios_size && vm->acpi_smbios_size <= 0xE000u) {
              mime_firmware_patch_smbios_speed(vm->bios_rom + 0x11000u,
                                               vm->acpi_smbios_size,
                                               speed_mhz);
            }
          }
        }
    }
    /* the boot CPU waits for all vCPUs to exist; secondary CPUs wait for the guest to start them. */
    pthread_mutex_lock(&vm->lock);
    vm->vcpus_created++;
    pthread_cond_broadcast(&vm->vcpu_cond);
    while (!vm->stopping && (vcpu->index == 0 ? vm->vcpus_created < vm->vcpu_count : !vcpu->started))
        pthread_cond_wait(&vm->vcpu_cond, &vm->lock);
    pthread_mutex_unlock(&vm->lock);
    if (vcpu->index == 0) {
        uint64_t pmap = vm->physmap_base ? vm->physmap_base : MIME_KVA_PHYSMAP;
        set_entry_regs(vcpu, vm->kernel_entry,
                       pmap + MIME_RAM_BASE + MIME_LAYOUT_BOOT_INFO,
                       vm->boot_stack_top);
    }
    else
        set_entry_regs(vcpu, vcpu->start_pc, vcpu->start_x0, vcpu->start_sp);

    while (!vm->stopping) {
      for (;;) {
        if (__atomic_load_n(&vm->exec_trap_park_req, __ATOMIC_ACQUIRE)) {
          pthread_mutex_lock(&vm->exec_trap_lock);
          while (__atomic_load_n(&vm->exec_trap_park_req, __ATOMIC_ACQUIRE) &&
                 !vm->stopping)
            pthread_cond_wait(&vm->exec_trap_cond, &vm->exec_trap_lock);
          pthread_mutex_unlock(&vm->exec_trap_lock);
          if (vm->stopping)
            break;
        }
        __atomic_store_n(&vcpu->running, true, __ATOMIC_SEQ_CST);
        if (!__atomic_load_n(&vm->exec_trap_park_req, __ATOMIC_SEQ_CST))
          break;
        __atomic_store_n(&vcpu->running, false, __ATOMIC_SEQ_CST);
        pthread_mutex_lock(&vm->exec_trap_lock);
        pthread_cond_broadcast(&vm->exec_trap_cond);
        pthread_mutex_unlock(&vm->exec_trap_lock);
      }
      if (vm->stopping)
        break;
      uint64_t enter_ns = 0;
      if (vm->hv_vbs_active) {
        enter_ns = mime_now_ns();
        __atomic_store_n(&vcpu->hv_vp_entry_ns, enter_ns, __ATOMIC_RELEASE);
      }
      int r = ioctl(vcpu->fd, KVM_RUN, 0);
      int run_errno = errno;
      if (vm->hv_vbs_active) {
        __atomic_store_n(&vcpu->hv_vp_entry_ns, 0, __ATOMIC_RELEASE);
        if (r != 0 || vcpu->run->exit_reason != KVM_EXIT_HLT) {
          uint64_t now_ns = mime_now_ns();
          if (now_ns > enter_ns) {
            __atomic_fetch_add(&vcpu->hv_vp_runtime_ns, now_ns - enter_ns,
                               __ATOMIC_RELAXED);
          }
        }
      }
      __atomic_store_n(&vcpu->running, false, __ATOMIC_SEQ_CST);
      if (__atomic_load_n(&vm->exec_trap_park_req, __ATOMIC_SEQ_CST)) {
        pthread_mutex_lock(&vm->exec_trap_lock);
        pthread_cond_broadcast(&vm->exec_trap_cond);
        pthread_mutex_unlock(&vm->exec_trap_lock);
      }
      if (r != 0) {
        if (run_errno == EINTR || run_errno == EAGAIN) {
          __atomic_store_n(&vcpu->run->immediate_exit, 0, __ATOMIC_SEQ_CST);
          if (g_dump_requested) {
            dump_state(vcpu, "state dump requested");
            if (vcpu->index + 1 == vm->vcpu_count)
              g_dump_requested = false;
          }
          continue;
        }
        if (run_errno == EFAULT) {
          uint64_t hint = vcpu->run->exit_reason == KVM_EXIT_MEMORY_FAULT
                              ? vcpu->run->memory_fault.gpa
                              : 0;
          if (__atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE)) {
            uint64_t target =
                exec_trap_lookup(vm, vcpu->run->s.regs.regs.rip);
            if (target) {
              vcpu->run->s.regs.regs.rip = target;
              vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
              continue;
            }
            if (handle_exec_trap_data_fault(vcpu, hint))
              continue;
          }
          if (__atomic_load_n(&vm->hv_hypercall_trap_active,
                              __ATOMIC_ACQUIRE) &&
              handle_hv_hypercall_fault(vcpu, hint))
            continue;
        }
        if (run_errno == EFAULT &&
            vcpu->run->exit_reason == KVM_EXIT_MEMORY_FAULT) {
          uint64_t gpa = vcpu->run->memory_fault.gpa;
          if (mime_hv_is_gpa_protected(vm, gpa, 1) &&
              handle_hvci_write_fault(vcpu, gpa))
            continue;
          if (gpa >= MIME_WINDOW_BASE &&
              gpa - MIME_WINDOW_BASE < MIME_WINDOW_SIZE &&
              vm->window_host &&
              mime_window_bus_fault(vm->window_host +
                                    (gpa - MIME_WINDOW_BASE))) {
            mime_warn("vcpu %u: window page at %#llx gone, zeroed",
                      vcpu->index, (unsigned long long)gpa);
            continue;
          }
          mime_error("KVM_RUN failed: no memory behind %#llx "
                     "(%llu bytes, flags %#llx)",
                     (unsigned long long)gpa,
                     (unsigned long long)vcpu->run->memory_fault.size,
                     (unsigned long long)vcpu->run->memory_fault.flags);
        }
        else if (run_errno == EFAULT && handle_hvci_write_fault(vcpu, 0)) {
          continue;
        }
        else {
          mime_error("KVM_RUN failed: %s (exit reason %u)",
                     strerror(run_errno), vcpu->run->exit_reason);
        }
        dump_state(vcpu, "KVM_RUN failed");
        mime_vm_request_stop(vm, 1);
        break;
      }
        switch (vcpu->run->exit_reason) {
        case KVM_EXIT_IO:
            handle_io(vcpu);
            break;
        case KVM_EXIT_INTR:
        case KVM_EXIT_HLT:
            break;
        case KVM_EXIT_MMIO:
          handle_mmio(vcpu);
          break;
#ifdef KVM_EXIT_X86_RDMSR
        case KVM_EXIT_X86_RDMSR:
          mime_msr_handle(vcpu, false);
          break;
        case KVM_EXIT_X86_WRMSR:
          mime_msr_handle(vcpu, true);
          break;
#endif
#ifdef KVM_EXIT_HYPERCALL
        case KVM_EXIT_HYPERCALL:
          handle_hypercall_exit(vcpu);
          break;
#endif
#if defined(KVM_EXIT_XEN) && defined(KVM_EXIT_XEN_HCALL)
        case KVM_EXIT_XEN:
          if (vcpu->run->xen.type == KVM_EXIT_XEN_HCALL)
            handle_xen_hcall_exit(vcpu);
          break;
#endif
        case KVM_EXIT_TRIPLE_FAULT:
        case KVM_EXIT_SHUTDOWN: {
            dump_state(vcpu, "guest triple fault");
            mime_daemon_guest_halted(vm, 3);
            mime_vm_request_stop(vm, 3);
            break;
        }
        case KVM_EXIT_FAIL_ENTRY:
            mime_error("vcpu %u entry failed, reason %#llx", vcpu->index,
                       (unsigned long long)vcpu->run->fail_entry.hardware_entry_failure_reason);
            mime_vm_request_stop(vm, 1);
            break;
        case KVM_EXIT_INTERNAL_ERROR:
            dump_state(vcpu, "kvm internal error");
            mime_error("  suberror %u", vcpu->run->internal.suberror);
            mime_vm_request_stop(vm, 1);
            break;
        default:
            mime_error("unexpected vcpu exit reason %u", vcpu->run->exit_reason);
            mime_vm_request_stop(vm, 1);
            break;
        }
    }
    return nullptr;
}

bool mime_vcpu_start_secondary(MimeVm *vm, uint32_t index, uint64_t pc, uint64_t x0, uint64_t sp)
{
    if (index == 0 || index >= vm->vcpu_count)
        return false;
    MimeVcpu *vcpu = &vm->vcpus[index];
    pthread_mutex_lock(&vm->lock);
    bool ok = !vcpu->started;
    if (ok) {
        vcpu->start_pc = pc;
        vcpu->start_x0 = x0;
        vcpu->start_sp = sp;
        vcpu->started = true;
        pthread_cond_broadcast(&vm->vcpu_cond);
    }
    pthread_mutex_unlock(&vm->lock);
    return ok;
}

bool mime_vcpu_start(MimeVcpu *vcpu)
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 8u << 20);
    int r = pthread_create(&vcpu->thread, &attr, vcpu_main, vcpu);
    pthread_attr_destroy(&attr);
    return r == 0;
}

void mime_kvm_prefault_open(MimeVm *vm)
{
  if (ioctl(vm->vm_fd, KVM_CHECK_EXTENSION, KVM_CAP_PRE_FAULT_MEMORY) <= 0)
    return;
  uint32_t id = vm->max_apic_id + 1u;
  if (id < vm->vcpu_count)
    id = vm->vcpu_count;
  pthread_mutex_lock(&g_prefault_lock);
  g_prefault_fd = ioctl(vm->vm_fd, KVM_CREATE_VCPU, (unsigned long)id);
  pthread_mutex_unlock(&g_prefault_lock);
}

/* maps [gpa, gpa + size) into the tables of the guest. false when KVM cannot. */
bool mime_kvm_prefault(MimeVm *vm, uint64_t gpa, uint64_t size)
{
    (void)vm;
    if (g_prefault_fd < 0)
        return false;
    while (size) {
        uint64_t step = size > (8ull << 20) ? (8ull << 20) : size;
        struct kvm_pre_fault_memory range = {.gpa = gpa, .size = step};
        pthread_mutex_lock(&g_prefault_lock);
        while (range.size) {
            if (ioctl(g_prefault_fd, KVM_PRE_FAULT_MEMORY, &range) != 0 && errno != EINTR && errno != EAGAIN) {
                pthread_mutex_unlock(&g_prefault_lock);
                return false;
            }
        }
        pthread_mutex_unlock(&g_prefault_lock);
        gpa += step;
        size -= step;
    }
    return true;
}

bool mime_vm_start(MimeVm *vm)
{
    mime_vm_record_kernel_text(vm);
    mime_kvm_prefault_open(vm);
    keep_threads_free();
    for (uint32_t i = 0; i < vm->vcpu_count; i++) {
        vm->vcpus[i].vm = vm;
        vm->vcpus[i].index = i;
        if (!mime_vcpu_start(&vm->vcpus[i]))
            return false;
    }
    return true;
}

/* ------------------------------------------------------------------ dumps */

/* walks the guest page tables of cr3; returns false for unmapped addresses. */
static bool guest_translate(MimeVm *vm, uint64_t cr3, uint64_t va, uint64_t *pa)
{
    uint64_t table = cr3 & 0x000FFFFFFFFFF000ull;
    for (int level = 0; level < 4; level++) {
        int shift = 39 - 9 * level;
        uint64_t *t = mime_vm_phys(vm, table, 4096);
        if (!t)
            return false;
        uint64_t e = t[(va >> shift) & 0x1FF];
        if (!(e & 1))
            return false;
        if (level == 3 || (level > 0 && (e & 0x80))) {
            uint64_t mask = (1ull << shift) - 1;
            *pa = (e & 0x000FFFFFFFFFF000ull & ~mask) | (va & mask);
            return true;
        }
        table = e & 0x000FFFFFFFFFF000ull;
    }
    return false;
}

static bool guest_read64(MimeVm *vm, uint64_t cr3, uint64_t va, uint64_t *value)
{
    uint64_t pa;
    if ((va & 7) || !guest_translate(vm, cr3, va, &pa))
        return false;
    uint64_t *p = mime_vm_phys(vm, pa, 8);
    if (!p)
        return false;
    *value = *p;
    return true;
}

static void dump_state(MimeVcpu *vcpu, const char *why)
{
    MimeVm *vm = vcpu->vm;
    struct kvm_regs regs;
    struct kvm_sregs sregs;
    if (ioctl(vcpu->fd, KVM_GET_REGS, &regs) != 0 || ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) != 0) {
        mime_error("vcpu %u: %s, registers unavailable", vcpu->index, why);
        return;
    }
    mime_error("vcpu %u: %s", vcpu->index, why);
    mime_error("  rip %#llx rsp %#llx rflags %#llx cs %#x cr2 %#llx cr3 %#llx cr8 %#llx", (unsigned long long)regs.rip,
               (unsigned long long)regs.rsp, (unsigned long long)regs.rflags, sregs.cs.selector,
               (unsigned long long)sregs.cr2, (unsigned long long)sregs.cr3, (unsigned long long)sregs.cr8);
    mime_error("  rax %016llx rbx %016llx rcx %016llx rdx %016llx", (unsigned long long)regs.rax,
               (unsigned long long)regs.rbx, (unsigned long long)regs.rcx, (unsigned long long)regs.rdx);
    mime_error("  rsi %016llx rdi %016llx rbp %016llx r8  %016llx", (unsigned long long)regs.rsi,
               (unsigned long long)regs.rdi, (unsigned long long)regs.rbp, (unsigned long long)regs.r8);
    mime_error("  r9  %016llx r10 %016llx r11 %016llx r12 %016llx", (unsigned long long)regs.r9,
               (unsigned long long)regs.r10, (unsigned long long)regs.r11, (unsigned long long)regs.r12);
    mime_error("  r13 %016llx r14 %016llx r15 %016llx", (unsigned long long)regs.r13,
               (unsigned long long)regs.r14, (unsigned long long)regs.r15);
    /* the return addresses on the stack that point into the kernel, as the frame pointer is often omitted. */
    uint64_t sp = regs.rsp;
    int shown = 0;
    for (int i = 0; i < 512 && shown < 24; i++) {
        uint64_t v;
        if (!guest_read64(vm, sregs.cr3, sp + (uint64_t)i * 8, &v))
            break;
        if (v >= MIME_KVA_KERNEL && v < MIME_KVA_KERNEL + 0x800000000ull) {
            mime_error("  stack +%#x: %#llx", i * 8, (unsigned long long)v);
            shown++;
        }
    }
}
