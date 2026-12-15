/*
 * x64 KVM backend with split irqchip. local APICs, timers, IPIs and HLT never leave the kernel. host interrupts use
 * an irqfd routed as MSI; port-write hypercalls exchange registers through kvm_run.
 */
#include "../vmm/vmm.h"
#include "../codec.h"
#include "../vmm/pci.h"

#include "../rom.h"
#include "../audio/audio.h"
#include "../camera/camera.h"
#include "../gpu/gpu.h"
#include "../identity.h"
#include "../microcode.h"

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
#define MSR_IA32_TSC 0x10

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
    SLOT_FIRST_WINDOW = 2,
};

static int g_vcpu_mmap_size;
static size_t g_xsave_size = sizeof(struct kvm_xsave);
static struct kvm_cpuid2 *g_cpuid;
static uint32_t g_cpuid_room;
static bool g_intel;
static bool g_intel_vmx;
static bool g_intel_waitpkg;
static bool g_intel_arch_lbr;
static bool g_enable_pmu;
static bool g_hw_lbr;
static bool g_has_arch_caps;
static bool g_has_aperf_mperf;
static bool g_xapic;
static bool g_mwaitx;
static bool g_mwait_enabled;
static bool g_host_svm_enabled;
static uint32_t g_threads_per_core = 1;
static uint32_t g_smt_shift;
static uint32_t g_pkg_shift;
static uint64_t g_arch_caps;
static uint64_t g_mtrr_cap = 0x0508ull;
static volatile bool g_dump_requested;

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
    return 0x0E;
  if (strstr(sysdir, "/scsi") || strstr(sysdir, "/target"))
    return 0x01;
  return 0x0B;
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
    snprintf(p, sizeof(p), "%s/device/device/vendor", sysdir);
    if (read_sysfs_u64(p, 16, &val))
      out->vendor_id = (uint16_t)val;
    snprintf(p, sizeof(p), "%s/device/device/subsystem_vendor", sysdir);
    if (read_sysfs_u64(p, 16, &val))
      out->subsystem_vendor_id = (uint16_t)val;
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
  out->bus_type = 0x0E;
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

static bool read_efivar_u8(const char *path, uint8_t *out)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    uint8_t buf[5];
    ssize_t n = read(fd, buf, sizeof(buf));
    close(fd);
    if (n < 5)
        return false;
    *out = buf[4];
    return true;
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
        "/sys/firmware/efi/efivars/"
        "SecureBoot-8be4df61-93ca-11d2-aa0d-00e098032b8c",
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
      if (read_efivar_u8(vars[i].path, &v)) {
        *dst[i] = v;
        boot->sb_flags |= vars[i].bit;
      }
    }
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
    DIR *ps = opendir("/sys/class/power_supply");
    if (ps) {
        struct dirent *e;
        bool saw_ac = false, ac_on = false;
        while ((e = readdir(ps))) {
            if (e->d_name[0] == '.')
                continue;
            char p[PATH_MAX], type[32] = {};
            snprintf(p, sizeof(p), "/sys/class/power_supply/%s/type", e->d_name);
            if (!read_sysfs_str(p, type, sizeof(type)))
                continue;
            if (strcmp(type, "Mains") == 0) {
                uint64_t on = 0;
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/online", e->d_name);
                if (read_sysfs_u64(p, 10, &on)) {
                    saw_ac = true;
                    if (on)
                        ac_on = true;
                }
            } else if (strcmp(type, "Battery") == 0 && !boot->host_battery_present) {
                uint64_t pres = 1;
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/present", e->d_name);
                read_sysfs_u64(p, 10, &pres);
                if (!pres)
                    continue;
                boot->host_battery_present = 1;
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
                } else if (v) {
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
                if (read_sysfs_u64(p, 10, &p_now))
                    boot->host_battery_rate_mw = (uint32_t)(p_now / 1000ull);
                char st[32] = {};
                snprintf(p, sizeof(p), "/sys/class/power_supply/%s/status", e->d_name);
                if (read_sysfs_str(p, st, sizeof(st)) && strcmp(st, "Charging") == 0)
                    boot->host_battery_charging = 1;
            }
        }
        if (saw_ac)
            boot->host_ac_online = ac_on ? 1 : 0;
        closedir(ps);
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

static void set_leaf(uint32_t function, uint32_t index, bool indexed, uint32_t eax, uint32_t ebx, uint32_t ecx,
                     uint32_t edx)
{
    struct kvm_cpuid_entry2 *e = nullptr;
    for (uint32_t i = 0; i < g_cpuid->nent && !e; i++)
        if (g_cpuid->entries[i].function == function && g_cpuid->entries[i].index == index)
            e = &g_cpuid->entries[i];
    if (!e) {
        if (g_cpuid->nent >= g_cpuid_room)
            return;
        e = &g_cpuid->entries[g_cpuid->nent++];
    }
    *e = (struct kvm_cpuid_entry2){.function = function, .index = index,
                                   .flags = indexed ? KVM_CPUID_FLAG_SIGNIFCANT_INDEX : 0,
                                   .eax = eax, .ebx = ebx, .ecx = ecx, .edx = edx};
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
static bool host_wants_xapic(uint32_t vcpu_count)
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
    return (host[3] & (1u << 13)) && !(host[3] & (1u << 18)) && vcpu_count <= 255;
}

/*
 * mwait run by the guest itself: an idle processor that waits in it is woken by a write of another one with no
 * exit on either side, where a halt costs both an exit and the wait for a thread of the host. only mwaitx ends
 * such a wait by a timer of its own, so the guest is told of that one alone. it must be asked for before the
 * first vcpu exists.
 */
static bool enable_mwait_noexit(MimeVm *vm)
{
  int exits = ioctl(vm->vm_fd, KVM_CHECK_EXTENSION, KVM_CAP_X86_DISABLE_EXITS);
  if (exits <= 0 || !(exits & KVM_X86_DISABLE_EXITS_MWAIT))
    return false;
  uint64_t mask = KVM_X86_DISABLE_EXITS_MWAIT;
  long online = sysconf(_SC_NPROCESSORS_ONLN);
  const char *pin_env = getenv("MIME_PIN_VCPUS");
  bool dedicated = (pin_env && pin_env[0] == '1') ||
                   (online > 0 && vm->vcpu_count < (uint32_t)online);
  if ((exits & KVM_X86_DISABLE_EXITS_PAUSE) && dedicated)
    mask |= KVM_X86_DISABLE_EXITS_PAUSE;
  struct kvm_enable_cap cap = {
    .cap = KVM_CAP_X86_DISABLE_EXITS,
    .args = {mask},
  };
  return ioctl(vm->vm_fd, KVM_ENABLE_CAP, &cap) == 0;
}

static bool guest_runs_mwaitx(MimeVm *vm)
{
  uint32_t host[4];
  host_cpuid(0x80000000, 0, host);
  if (host[0] >= 0x80000001) {
    host_cpuid(0x80000001, 0, host);
    if (host[2] & (1u << 29)) {
      g_mwait_enabled = enable_mwait_noexit(vm);
      return g_mwait_enabled;
    }
  }
  host_cpuid(1, 0, host);
  if (host[2] & (1u << 3))
    g_mwait_enabled = enable_mwait_noexit(vm);
  return false;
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

  uint32_t raw_pkg[MIME_VMM_MAX_VCPUS] = {};
  uint32_t raw_die[MIME_VMM_MAX_VCPUS] = {};
  uint32_t raw_core[MIME_VMM_MAX_VCPUS] = {};
  uint32_t raw_cluster[MIME_VMM_MAX_VCPUS] = {};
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
  g_smt_shift = 0;
  while ((1u << g_smt_shift) < max_tpc && g_smt_shift < 4u)
    g_smt_shift++;

  uint32_t max_apic = 0;
  uint32_t uniq_nodes[MIME_VMM_MAX_VCPUS] = {};
  uint32_t node_count = 0;
  for (uint32_t i = 0; i < n; i++) {
    MimeVcpu *vc = &vm->vcpus[i];
    vc->host_cpu = allowed[i];
    vc->core_id = raw_core[i];
    vc->package_id = raw_pkg[i];
    vc->cluster_id = raw_cluster[i];
    vc->node_id = raw_node[i];
    vc->threads_per_core = core_tpc[core_rank[i]];
    vc->apic_id = (core_rank[i] << g_smt_shift) | thread_rank[i];
    if (vc->apic_id > max_apic)
      max_apic = vc->apic_id;
    uint32_t mod_cnt = 0;
    if (raw_cluster[i] != 0xFFFFu) {
      for (uint32_t j = 0; j < n; j++) {
        if (raw_pkg[j] == raw_pkg[i] && raw_cluster[j] == raw_cluster[i])
          mod_cnt++;
      }
    }
    vc->module_threads = mod_cnt ? mod_cnt : vc->threads_per_core;
    bool seen_node = false;
    for (uint32_t k = 0; k < node_count; k++) {
      if (uniq_nodes[k] == raw_node[i]) {
        seen_node = true;
        break;
      }
    }
    if (!seen_node)
      uniq_nodes[node_count++] = raw_node[i];
  }
  vm->max_apic_id = max_apic;
  vm->nodes_per_pkg = node_count ? node_count : 1u;

  uint32_t shift = g_smt_shift;
  while ((1u << shift) <= max_apic && shift < 8u)
    shift++;
  g_pkg_shift = shift;

  vm->has_module_level = false;
  vm->module_shift = 0;
  uint32_t max_std[4] = {};
  host_cpuid(0, 0, max_std);
  if (max_std[0] >= 0x1Fu) {
    uint32_t core_shift = 0;
    for (uint32_t sub = 0; sub < 6u; sub++) {
      uint32_t h[4] = {};
      host_cpuid_pinned(allowed[0], 0x1Fu, sub, h);
      uint32_t ltype = (h[2] >> 8) & 0xFFu;
      if (!ltype)
        break;
      if (ltype == 2u) {
        core_shift = h[0] & 0x1Fu;
      }
      else if (ltype == 3u) {
        vm->has_module_level = true;
        vm->module_shift = core_shift;
        break;
      }
    }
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

static void detect_host_vbs_policy(MimeVm *vm)
{
  mime_hv_init(vm);
  bool has_uefi = access("/sys/firmware/efi", F_OK) == 0;
  uint64_t tpm_ver = 0;
  bool has_tpm2 =
      read_sysfs_u64("/sys/class/tpm/tpm0/tpm_version_major", 10, &tpm_ver) &&
      tpm_ver >= 2u;
  vm->hv_host_iommu = host_has_iommu();
  bool has_slat = true;
  if (access("/sys/module/kvm_amd/parameters/npt", F_OK) == 0)
    has_slat = read_sysfs_flag("/sys/module/kvm_amd/parameters/npt");
  else if (access("/sys/module/kvm_intel/parameters/ept", F_OK) == 0)
    has_slat = read_sysfs_flag("/sys/module/kvm_intel/parameters/ept");
  vm->hv_host_apicv =
      read_sysfs_flag("/sys/module/kvm_amd/parameters/avic") ||
      read_sysfs_flag("/sys/module/kvm_intel/parameters/enable_apicv");
  uint32_t host[4] = {};
  host_cpuid(0x80000000u, 0, host);
  if (host[0] >= 0x80000008u) {
    host_cpuid(0x80000008u, 0, host);
    vm->hv_phys_bits = (uint8_t)(host[0] & 0xFFu);
  }
  if (!vm->hv_phys_bits)
    vm->hv_phys_bits = 40u;
  vm->hv_vbs_active = has_uefi && has_tpm2 && has_slat;
}

static bool load_cpuid(MimeVm *vm)
{
    int n = 256;
    for (;;) {
        g_cpuid = calloc(1, sizeof(*g_cpuid) + (size_t)n * sizeof(struct kvm_cpuid_entry2));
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
    const MimeHardwareProfile *model = mime_hardware_profile();
    bool intel = !model || !model->cpu_vendor ||
                 !strcmp(model->cpu_vendor, "GenuineIntel");
    g_intel = intel;
    compute_guest_topology(vm);
    g_enable_pmu = read_sysfs_flag("/sys/module/kvm/parameters/enable_pmu");
    vm->hv_host_pmu = false;
    g_intel_waitpkg = false;
    g_intel_arch_lbr = false;
    g_host_svm_enabled = false;
    uint32_t host[4] = {};
    if (!intel && !vm->hv_vbs_active) {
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
    if (intel && g_enable_pmu) {
      uint32_t h0[4] = {}, h7[4] = {};
      host_cpuid(0, 0, h0);
      if (h0[0] >= 7u) {
        host_cpuid(7, 0, h7);
        for (uint32_t j = 0; j < g_cpuid->nent; j++) {
          if (g_cpuid->entries[j].function == 7u &&
              g_cpuid->entries[j].index == 0u) {
            g_intel_arch_lbr =
                ((g_cpuid->entries[j].edx & h7[3]) & (1u << 19)) != 0;
            break;
          }
        }
      }
    }
    uint32_t top_std = 0;
    uint32_t out = 0;
    for (uint32_t i = 0; i < g_cpuid->nent; i++) {
        struct kvm_cpuid_entry2 *e = &g_cpuid->entries[i];
        if (e->function >= 0x40000000 && e->function < 0x40010000)
          continue;
        if (intel && (e->function == 4 || e->function == 0x8000000A ||
                      (e->function >= 0x8000001E &&
                       e->function <= 0x80000026)))
          continue;
        if (!intel && e->function == 0x8000000A) {
          if (!g_host_svm_enabled)
            continue;
          host_cpuid(0x8000000Au, 0, host);
          e->eax = host[0];
          e->ebx = host[1];
          e->ecx = host[2];
          e->edx = host[3];
        }
        if (!intel && e->function == 0x80000026u)
          continue;
        if (intel && e->function == 0x1Cu && !g_intel_arch_lbr)
          continue;
        if (e->function == 0x80000000) {
          host_cpuid(0x80000000, 0, host);
          e->eax = host[0];
        }
        if (e->function == 1) {
          host_cpuid(1, 0, host);
          uint32_t max_logical = 1u << g_pkg_shift;
          if (max_logical < vm->vcpu_count)
            max_logical = vm->vcpu_count;
          if (max_logical > 255u)
            max_logical = 255u;
          e->ebx = (host[1] & 0x0000FFFFu) | (max_logical << 16);
          if (!g_xapic)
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
          if (g_mwait_enabled && (host[2] & (1u << 3)))
            e->ecx |= (1u << 3);
          else
            e->ecx &= ~(1u << 3);
          if (vm->hv_vbs_active) {
            e->ecx |= (1u << 31);
            e->ecx &= ~(1u << 5);
            g_intel_vmx = false;
          }
          else {
            e->ecx &= ~(1u << 31);
            g_intel_vmx = intel && (e->ecx & (1u << 5)) != 0 &&
                          (host[2] & (1u << 5)) != 0;
            if (!g_intel_vmx)
              e->ecx &= ~(1u << 5);
          }
        }
        if (e->function == 6) {
          host_cpuid(6, 0, host);
          e->eax |= host[0] & (1u << 2);
          e->ecx |= host[2] & 1u;
        }
        if (e->function == 7) {
          host_cpuid(7, e->index, host);
          if (e->index == 0)
            e->eax = host[0] < e->eax ? host[0] : e->eax;
          e->ebx &= host[1];
          e->ecx &= host[2];
          e->edx &= host[3];
          if (e->index == 0) {
            /* rdt: e->ebx |= host[1] & ((1u << 12) | (1u << 15)); */
            g_intel_waitpkg = intel && (e->ecx & (1u << 5)) != 0;
            if (intel && !g_enable_pmu)
              e->edx &= ~(1u << 19);
          }
        }
        if (intel && e->function == 0xAu) {
          if (!g_enable_pmu) {
            e->eax = 0;
            e->ebx = 0;
            e->ecx = 0;
            e->edx = 0;
          }
          else {
            if ((e->eax & 0xFFu) > 0u)
              vm->hv_host_pmu = true;
            if (top_std < 0xAu)
              top_std = 0xAu;
          }
        }
        if (intel && e->function == 0x1Cu && g_intel_arch_lbr) {
          host_cpuid(0x1Cu, 0, host);
          e->eax &= host[0];
          e->ebx &= host[1];
          e->ecx &= host[2];
          e->edx &= host[3];
          if (top_std < 0x1Cu)
            top_std = 0x1Cu;
        }
        if (e->function == 5) {
          if (g_mwait_enabled) {
            host_cpuid(5, 0, host);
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
        if (e->function == 0x80000007) {
          host_cpuid(0x80000007, 0, host);
          if (!intel) {
            e->ebx = host[1];
            e->edx = host[3];
          }
          else {
            e->edx |= host[3] & (1u << 8);
          }
        }
        if (!intel && e->function == 0x8000001Du && (e->eax & 0x1Fu) != 0) {
          uint32_t share = ((e->eax >> 14) & 0xFFFu) + 1u;
          if (share > vm->vcpu_count)
            share = vm->vcpu_count;
          e->eax = (e->eax & ~(0xFFFu << 14)) | ((share - 1u) << 14);
        }
        if (!intel && (e->function == 0x80000021u ||
                       e->function == 0x80000022u)) {
          host_cpuid(e->function, 0, host);
          if (e->function == 0x80000021u) {
            e->eax = host[0];
            e->ebx = host[1];
            e->ecx = host[2];
            e->edx = host[3];
          }
          else {
            e->eax &= host[0];
            e->ebx &= host[1];
            e->ecx &= host[2];
            e->edx &= host[3];
          }
          if (e->function == 0x80000022u) {
            if (!g_enable_pmu)
              e->eax &= ~1u;
            else if (e->eax & 1u)
              vm->hv_host_pmu = true;
          }
        }
        if (e->function == 0x80000001) {
          host_cpuid(0x80000001, 0, host);
          e->ecx &= host[2];
          e->edx &= host[3];
          if (intel) {
            e->ecx &= ~((1u << 2) | (1u << 6) | (1u << 7) | (1u << 22));
            e->edx &= ~((1u << 22) | (1u << 30) | (1u << 31));
          }
          else {
            e->ecx |= host[2] & ~((1u << 2) | (1u << 23) | (1u << 29));
            if (g_mwaitx && (host[2] & (1u << 29)))
              e->ecx |= (1u << 29);
            if (!g_host_svm_enabled)
              e->ecx &= ~(1u << 2);
            if (!g_enable_pmu)
              e->ecx &= ~(1u << 23);
            else if (e->ecx & (1u << 23))
              vm->hv_host_pmu = true;
          }
        }
        if (e->function == 0x80000008) {
          host_cpuid(0x80000008, 0, host);
          e->eax &= 0xFF00FFFF;
          e->ebx &= host[1];
          e->edx = host[3];
          if (!intel) {
            uint32_t nc = vm->vcpu_count ? vm->vcpu_count - 1u : 0u;
            uint32_t perf = host[2] & 0x00030000u;
            e->ecx = (nc & 0xFFu) | ((g_pkg_shift & 0xFu) << 12) | perf;
          }
        }
        g_cpuid->entries[out++] = *e;
    }
    g_cpuid->nent = out;
    uint32_t max_std[4] = {};
    host_cpuid(0, 0, max_std);
    if (max_std[0] >= 0xB) {
      set_leaf(0xB, 0, true, g_smt_shift, g_threads_per_core,
               (1u << 8) | 0u, 0);
      set_leaf(0xB, 1, true, g_pkg_shift, vm->vcpu_count, (2u << 8) | 1u, 0);
      set_leaf(0xB, 2, true, 0, 0, 2u, 0);
      if (top_std < 0xB)
        top_std = 0xB;
    }
    if (0 && max_std[0] >= 0xF) {
      host_cpuid(0xF, 0, host);
      if (host[0] || host[1] || host[2] || host[3]) {
        set_leaf(0xF, 0, true, host[0], host[1], host[2], host[3]);
        for (uint32_t sub = 1; sub < 32; sub++) {
          if (host[3] & (1u << sub)) {
            uint32_t subh[4] = {};
            host_cpuid(0xF, sub, subh);
            set_leaf(0xF, sub, true, subh[0], subh[1], subh[2], subh[3]);
          }
        }
        if (top_std < 0xF)
          top_std = 0xF;
      }
    }
    if (0 && max_std[0] >= 0x10) {
      host_cpuid(0x10, 0, host);
      if (host[0] || host[1] || host[2] || host[3]) {
        set_leaf(0x10, 0, true, host[0], host[1], host[2], host[3]);
        for (uint32_t sub = 1; sub < 32; sub++) {
          if (host[1] & (1u << sub)) {
            uint32_t subh[4] = {};
            host_cpuid(0x10, sub, subh);
            set_leaf(0x10, sub, true, subh[0], subh[1], subh[2], subh[3]);
          }
        }
        if (top_std < 0x10)
          top_std = 0x10;
      }
    }
    if (intel) {
      if (max_std[0] >= 4) {
        uint32_t tpc = g_threads_per_core ? g_threads_per_core : 1u;
        uint32_t max_cores = vm->vcpu_count / tpc;
        if (!max_cores)
          max_cores = 1;
        for (uint32_t sub = 0; sub < 16; sub++) {
          host_cpuid_pinned(vm->vcpus[0].host_cpu, 4, sub, host);
          if ((host[0] & 0x1Fu) == 0) {
            set_leaf(4, sub, true, 0, 0, 0, 0);
            break;
          }
          uint32_t share = ((host[0] >> 14) & 0xFFFu) + 1u;
          if (share > vm->vcpu_count)
            share = vm->vcpu_count;
          uint32_t cores = ((host[0] >> 26) & 0x3Fu) + 1u;
          if (cores > max_cores)
            cores = max_cores;
          uint32_t eax = (host[0] & 0x3FFFu) | ((share - 1u) << 14) |
                         ((cores - 1u) << 26);
          set_leaf(4, sub, true, eax, host[1], host[2], host[3]);
        }
      }
      if (max_std[0] >= 0x15) {
        host_cpuid(0x15, 0, host);
        if (host[0] || host[1] || host[2]) {
          set_leaf(0x15, 0, false, host[0], host[1], host[2], host[3]);
          if (top_std < 0x15)
            top_std = 0x15;
        }
      }
      if (max_std[0] >= 0x16) {
        host_cpuid(0x16, 0, host);
        if (host[0] || host[1] || host[2]) {
          set_leaf(0x16, 0, false, host[0], host[1], host[2], host[3]);
          if (top_std < 0x16)
            top_std = 0x16;
        }
      }
      if (max_std[0] >= 0x1A) {
        host_cpuid_pinned(vm->vcpus[0].host_cpu, 0x1A, 0, host);
        if (host[0]) {
          set_leaf(0x1A, 0, false, host[0], host[1], host[2], host[3]);
          if (top_std < 0x1A)
            top_std = 0x1A;
        }
      }
      if (max_std[0] >= 0x1F) {
        bool has_mod = vm->has_module_level &&
                       vm->module_shift > g_smt_shift &&
                       vm->module_shift < g_pkg_shift;
        uint32_t s = 0;
        set_leaf(0x1F, s, true, g_smt_shift, g_threads_per_core,
                 (1u << 8) | s, 0);
        s++;
        if (has_mod) {
          uint32_t mthr = vm->vcpus[0].module_threads
                              ? vm->vcpus[0].module_threads
                              : g_threads_per_core;
          set_leaf(0x1F, s, true, vm->module_shift, mthr, (2u << 8) | s, 0);
          s++;
          set_leaf(0x1F, s, true, g_pkg_shift, vm->vcpu_count, (3u << 8) | s,
                   0);
          s++;
        }
        else {
          set_leaf(0x1F, s, true, g_pkg_shift, vm->vcpu_count, (2u << 8) | s,
                   0);
          s++;
        }
        set_leaf(0x1F, s, true, 0, 0, s, 0);
        if (top_std < 0x1F)
          top_std = 0x1F;
      }
    }
    else {
      uint32_t max_ext[4] = {};
      host_cpuid(0x80000000, 0, max_ext);
      static const uint32_t amd_ext_leaves[] = {
        0x8000001Bu, 0x8000001Fu, 0x80000020u,
      };
      for (uint32_t k = 0; k < 0; k++) {
        uint32_t leaf = amd_ext_leaves[k];
        if (max_ext[0] >= leaf) {
          host_cpuid(leaf, 0, host);
          if (host[0] || host[1] || host[2] || host[3])
            set_leaf(leaf, 0, false, host[0], host[1], host[2], host[3]);
        }
      }
      if (max_ext[0] >= 0x8000001E) {
        host_cpuid(0x8000001E, 0, host);
        set_leaf(0x8000001E, 0, false, host[0], host[1], host[2], host[3]);
      }
      if (max_ext[0] >= 0x80000026u) {
        host_cpuid(0x80000026u, 0, host);
        if (host[1] & 0xFFFFu) {
          uint32_t s = 0;
          set_leaf(0x80000026u, s, true, g_smt_shift, g_threads_per_core,
                   (1u << 8) | s, 0);
          s++;
          set_leaf(0x80000026u, s, true, g_pkg_shift, vm->vcpu_count,
                   (4u << 8) | s, 0);
          s++;
          set_leaf(0x80000026u, s, true, 0, 0, s, 0);
        }
      }
    }
    if (top_std) {
        for (uint32_t i = 0; i < g_cpuid->nent; i++) {
            if (g_cpuid->entries[i].function == 0 &&
                g_cpuid->entries[i].eax < top_std) {
                g_cpuid->entries[i].eax = top_std;
                break;
            }
        }
    }
    brand_leaves();
    if (vm->hv_vbs_active) {
      for (uint32_t leaf = 0x40000000u; leaf <= 0x4000000Bu; leaf++) {
        uint32_t hv[4];
        mime_hv_cpuid_leaf(vm, leaf, hv);
        set_leaf(leaf, 0, false, hv[0], hv[1], hv[2], hv[3]);
      }
    }
    return true;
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

bool mime_vm_create(MimeVm *vm, const MimePaths *paths, uint64_t ram_size)
{
    memset(vm, 0, sizeof(*vm));
    vm->paths = paths;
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
    if (!ioctl(vm->kvm_fd, KVM_CHECK_EXTENSION, KVM_CAP_SYNC_REGS)) {
        mime_error("kvm lacks KVM_CAP_SYNC_REGS");
        return false;
    }
    /* intel needs these pages for its real mode emulation, unused by a guest starting in long mode. */
    ioctl(vm->vm_fd, KVM_SET_TSS_ADDR, 0xFFFBD000ul);
    uint64_t identity = 0xFFFBC000ull;
    ioctl(vm->vm_fd, KVM_SET_IDENTITY_MAP_ADDR, &identity);
    struct kvm_enable_cap split = {.cap = KVM_CAP_SPLIT_IRQCHIP, .args = {IRQ_GSI}};
    if (ioctl(vm->vm_fd, KVM_ENABLE_CAP, &split) != 0) {
        mime_error("kvm cannot keep the local apics in the kernel: %s", strerror(errno));
        return false;
    }
    struct kvm_enable_cap triple = {.cap = KVM_CAP_X86_TRIPLE_FAULT_EVENT};
    int triple_event = ioctl(vm->vm_fd, KVM_ENABLE_CAP, &triple) == 0;
#if defined(KVM_CAP_DISABLE_QUIRKS2) && \
    defined(KVM_X86_QUIRK_FIX_HYPERCALL_INSN) && \
    defined(KVM_X86_QUIRK_MWAIT_NEVER_UD_FAULTS)
    int quirks = ioctl(vm->vm_fd, KVM_CHECK_EXTENSION, KVM_CAP_DISABLE_QUIRKS2);
    if (quirks > 0) {
      uint64_t mask = (uint64_t)quirks &
                      ((uint64_t)KVM_X86_QUIRK_FIX_HYPERCALL_INSN |
                       (uint64_t)KVM_X86_QUIRK_MWAIT_NEVER_UD_FAULTS);
      if (mask) {
        struct kvm_enable_cap dq = {
          .cap = KVM_CAP_DISABLE_QUIRKS2,
          .args = {mask},
        };
        ioctl(vm->vm_fd, KVM_ENABLE_CAP, &dq);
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
    g_xapic = host_wants_xapic(vm->vcpu_count);
    g_mwaitx = guest_runs_mwaitx(vm);
    detect_host_vbs_policy(vm);
#ifdef KVM_CAP_XSAVE2
    int xsz = ioctl(vm->vm_fd, KVM_CHECK_EXTENSION, KVM_CAP_XSAVE2);
    if (xsz > (int)sizeof(struct kvm_xsave))
      g_xsave_size = (size_t)xsz;
#endif
    if (!load_cpuid(vm))
        return false;
#ifdef KVM_X86_SET_MSR_FILTER
    g_has_arch_caps = cpuid_has(7, 3, 29);
    g_has_aperf_mperf = cpuid_has(6, 2, 0);
    if (g_intel) {
      uint32_t pmu_ver = 0;
      for (uint32_t i = 0; i < g_cpuid->nent; i++) {
        if (g_cpuid->entries[i].function == 0xAu &&
            g_cpuid->entries[i].index == 0u) {
          pmu_ver = g_cpuid->entries[i].eax & 0xFFu;
          break;
        }
      }
      g_hw_lbr = g_enable_pmu && (pmu_ver >= 2u || g_intel_arch_lbr);
    }
    else {
      g_hw_lbr = read_sysfs_flag("/sys/module/kvm_amd/parameters/lbrv");
    }

    static uint8_t msr_deny_bitmap[0x200 / 8];
    static uint8_t msr_lbr_ctl_bitmap[4] = {0xFEu, 0xFFu, 0xC2u, 0xFFu};
    static uint8_t msr_amd_lbr_bitmap[1] = {0x02u};
    static uint8_t msr_lbr_pair_bitmap[12] = {
      0x00u, 0x00u, 0x00u, 0x00u,
      0xFFu, 0xFFu, 0xFFu, 0xFFu,
      0x00u, 0x00u, 0x00u, 0x00u,
    };
    struct kvm_msr_filter msr_filter = {
      .flags = KVM_MSR_FILTER_DEFAULT_ALLOW,
    };
    uint32_t nr = 0;
    uint32_t rw = KVM_MSR_FILTER_READ | KVM_MSR_FILTER_WRITE;
    msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
      .flags = rw, .nmsrs = 0x200, .base = 0x40000000u,
      .bitmap = msr_deny_bitmap,
    };
    msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
      .flags = rw, .nmsrs = 0x10, .base = 0x4b564d00u,
      .bitmap = msr_deny_bitmap,
    };
    msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
      .flags = rw, .nmsrs = 2, .base = 0x11u, .bitmap = msr_deny_bitmap,
    };
    if (g_has_aperf_mperf) {
      msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
        .flags = rw, .nmsrs = 2, .base = 0xE7u, .bitmap = msr_deny_bitmap,
      };
    }
    msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
      .flags = rw, .nmsrs = 1, .base = 0xFEu, .bitmap = msr_deny_bitmap,
    };
    if (g_has_arch_caps) {
      msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
        .flags = rw, .nmsrs = 1, .base = 0x10Au, .bitmap = msr_deny_bitmap,
      };
    }
    msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
      .flags = rw, .nmsrs = 1, .base = 0x1A0u, .bitmap = msr_deny_bitmap,
    };
    msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
      .flags = rw, .nmsrs = 1, .base = 0x6E0u, .bitmap = msr_deny_bitmap,
    };
    if (!g_intel) {
      /* the amd registers this processor answers and kvm does not, or the other
         way: kvm's table is not the processor's. adjacent registers share a
         range, the handler faults the ones of the host. */
      msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
        .flags = rw, .nmsrs = 4, .base = 0xC001001Au,
        .bitmap = msr_deny_bitmap,
      };
      msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
        .flags = rw, .nmsrs = 0xAu, .base = 0xC0010114u,
        .bitmap = msr_deny_bitmap,
      };
      msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
        .flags = rw, .nmsrs = 0xDu, .base = 0xC0011020u,
        .bitmap = msr_deny_bitmap,
      };
    }
    msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
      .flags = rw, .nmsrs = 0x10, .base = 0x200u, .bitmap = msr_deny_bitmap,
    };
    msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
      .flags = rw, .nmsrs = 1, .base = 0x2FFu, .bitmap = msr_deny_bitmap,
    };

    if (g_intel_waitpkg) {
      msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
        .flags = rw, .nmsrs = 1, .base = 0xE1u, .bitmap = msr_deny_bitmap,
      };
    }
    if (!g_hw_lbr) {
      if (g_intel) {
        msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
          .flags = rw, .nmsrs = 0x20, .base = 0x1C9u,
          .bitmap = msr_lbr_ctl_bitmap,
        };
        msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
          .flags = rw, .nmsrs = 0x60, .base = 0x680u,
          .bitmap = msr_lbr_pair_bitmap,
        };
      }
      else {
        msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
          .flags = rw, .nmsrs = 6, .base = 0x1D9u,
          .bitmap = msr_amd_lbr_bitmap,
        };
      }
    }
    bool filter_lstar = false;
#ifdef KVM_EXIT_X86_RDMSR
    if (umsr_ok && nr < KVM_MSR_FILTER_MAX_RANGES) {
      msr_filter.ranges[nr++] = (struct kvm_msr_filter_range){
        .flags = rw, .nmsrs = 2, .base = 0xC0000082u,
        .bitmap = msr_deny_bitmap,
      };
      filter_lstar = true;
    }
#else
    (void)umsr_ok;
#endif
    if (ioctl(vm->vm_fd, KVM_X86_SET_MSR_FILTER, &msr_filter) != 0)
      mime_warn("KVM_X86_SET_MSR_FILTER failed: %s", strerror(errno));
    else if (filter_lstar)
      vm->lstar_msr_virt = true;
#else
    (void)umsr_ok;
#endif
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

    struct sigaction sa = {.sa_handler = on_kick};
    sigemptyset(&sa.sa_mask);
    sigaction(KICK_SIGNAL, &sa, nullptr);

    if (!mime_vm_init_boot(vm) || !mime_pci_init(vm))
        return false;
    vm->boot->irq_intid = MIME_X64_IRQ_VECTOR;
    vm->boot->memory_block_shift = transparent_huge_pages(vm) ? 21 : 12;
    vm->boot->swap_size = host_swap_size();
    vm->boot->phys_ram_size = phys_ram;
    vm->boot->vbs_enabled = vm->hv_vbs_active ? 1u : 0u;
    vm->boot->hvci_enabled = vm->hv_vbs_active ? 1u : 0u;
    vm->boot->host_apicv = vm->hv_host_apicv ? 1u : 0u;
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

static bool exec_trap_add_gpa(MimeVm *vm, uint64_t *sorted, uint32_t *count,
                              uint64_t gpa)
{
  if ((gpa & 0xFFFull) || gpa < MIME_RAM_BASE ||
      gpa + MIME_PAGE_SIZE < gpa ||
      gpa + MIME_PAGE_SIZE > MIME_RAM_BASE + vm->ram_size)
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

  pthread_mutex_lock(&vm->exec_trap_lock);
  if (__atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE)) {
    pthread_mutex_unlock(&vm->exec_trap_lock);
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
    pthread_mutex_unlock(&vm->exec_trap_lock);
    return true;
  }

  uint64_t sorted[MIME_EXEC_TRAP_MAX_PAGES];
  uint32_t n = 0;
  for (uint32_t i = 0; i < cfg.page_count; i++) {
    if (!exec_trap_add_gpa(vm, sorted, &n, cfg.pages_gpa[i])) {
      pthread_mutex_unlock(&vm->exec_trap_lock);
      return false;
    }
  }
  if (!vm->lstar_msr_virt) {
    if (cfg.lstar_page_gpa &&
        !exec_trap_add_gpa(vm, sorted, &n, cfg.lstar_page_gpa)) {
      pthread_mutex_unlock(&vm->exec_trap_lock);
      return false;
    }
    if (cfg.cstar_page_gpa &&
        !exec_trap_add_gpa(vm, sorted, &n, cfg.cstar_page_gpa)) {
      pthread_mutex_unlock(&vm->exec_trap_lock);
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
    pthread_mutex_unlock(&vm->exec_trap_lock);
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
      pthread_mutex_unlock(&vm->exec_trap_lock);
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
      if (vm->exec_trap_entries[vm->exec_trap_hash[idx] - 1u].guest_va == gva) {
        vm->exec_trap_entries[vm->exec_trap_hash[idx] - 1u].target_va = tva;
        placed = true;
        break;
      }
    }
    if (!placed) {
      free(shadow);
      pthread_mutex_unlock(&vm->exec_trap_lock);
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
      pthread_mutex_unlock(&vm->exec_trap_lock);
      return false;
    }
  }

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
  if (mime_vm_is_exec_trap_gpa(vm, gpa, len)) {
    uint64_t off = 0;
    int prot = writable ? (PROT_READ | PROT_WRITE) : PROT_READ;
    while (off < len) {
      uint64_t p = gpa + off;
      if (!mime_vm_is_exec_trap_gpa(vm, p, MIME_PAGE_SIZE)) {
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

/* sparse metadata stays in small pages: one touch would otherwise commit a whole huge page. */
void mime_vm_advise(MimeVm *vm, uint64_t pa, uint64_t len, uint32_t advice)
{
    uint64_t start = MIME_ALIGN_DOWN(pa, (uint64_t)MIME_HOST_PAGE);
    uint64_t end = MIME_ALIGN_UP(pa + len, (uint64_t)MIME_HOST_PAGE);
    if (advice == MIME_MEM_SPARSE)
        madvise(vm->ram + (start - MIME_RAM_BASE), end - start, MADV_NOHUGEPAGE);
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
    bool in_kernel;
};

MimeWake *mime_wake_create_port(MimeVm *vm, uint16_t port, uint32_t number)
{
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
    /* without it the write leaves kvm for handle_io, which wakes as well. */
    struct kvm_ioeventfd kick = {.datamatch = number, .addr = port, .len = 4, .fd = wake->fd,
                                 .flags = KVM_IOEVENTFD_FLAG_PIO | KVM_IOEVENTFD_FLAG_DATAMATCH};
    wake->in_kernel = ioctl(vm->vm_fd, KVM_IOEVENTFD, &kick) == 0;
    return wake;
}

MimeWake *mime_wake_create(MimeVm *vm, uint32_t number)
{
    return mime_wake_create_port(vm, MIME_VK_KICK_PORT, number);
}

void mime_wake_destroy(MimeVm *vm, MimeWake *wake)
{
    if (!wake)
        return;
    struct kvm_ioeventfd kick = {.datamatch = wake->number, .addr = wake->port, .len = 4, .fd = wake->fd,
                                 .flags = KVM_IOEVENTFD_FLAG_PIO | KVM_IOEVENTFD_FLAG_DATAMATCH |
                                          KVM_IOEVENTFD_FLAG_DEASSIGN};
    if (wake->in_kernel)
        ioctl(vm->vm_fd, KVM_IOEVENTFD, &kick);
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

static uint64_t derive_intel_misc_enable(void)
{
  uint32_t h0[4] = {}, h1[4] = {}, ha[4] = {};
  host_cpuid(0, 0, h0);
  host_cpuid(1, 0, h1);
  if (h0[0] >= 0xA)
    host_cpuid(0xA, 0, ha);
  uint64_t v = 1ull;
  if (h1[3] & (1u << 29))
    v |= 1ull << 3;
  if (ha[0] & 0xFFu)
    v |= 1ull << 7;
  if (!(h1[3] & (1u << 21)))
    v |= (1ull << 11) | (1ull << 12);
  if (h1[2] & (1u << 7))
    v |= 1ull << 16;
  if (g_mwait_enabled)
    v |= 1ull << 18;
  if (h1[2] & (1u << 14))
    v |= 1ull << 23;
  return v;
}

static uint64_t monotonic_ns(clockid_t clk)
{
  struct timespec ts = {};
  if (clock_gettime(clk, &ts) != 0)
    return 0;
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void refresh_vcpu_aperf_ratio(MimeVcpu *vcpu, uint64_t now_mono)
{
  uint64_t cur = 0, base = 0;
  char path[128];
  snprintf(path, sizeof(path),
           "/sys/devices/system/cpu/cpu%u/cpufreq/scaling_cur_freq",
           vcpu->host_cpu);
  read_sysfs_u64(path, 10, &cur);
  snprintf(path, sizeof(path),
           "/sys/devices/system/cpu/cpu%u/cpufreq/base_frequency",
           vcpu->host_cpu);
  if (!read_sysfs_u64(path, 10, &base) || !base) {
    snprintf(path, sizeof(path),
             "/sys/devices/system/cpu/cpu%u/cpufreq/cpuinfo_max_freq",
             vcpu->host_cpu);
    read_sysfs_u64(path, 10, &base);
  }
  uint64_t now_cpu = monotonic_ns(CLOCK_THREAD_CPUTIME_ID);
  uint64_t busy_pct = 95ull;
  if (now_mono > vcpu->msr_aperf_last_mono_ns &&
      now_cpu >= vcpu->msr_aperf_last_cpu_ns) {
    uint64_t dmono = now_mono - vcpu->msr_aperf_last_mono_ns;
    uint64_t dcpu = now_cpu - vcpu->msr_aperf_last_cpu_ns;
    busy_pct = dcpu * 100ull / dmono;
    if (busy_pct > 100ull)
      busy_pct = 100ull;
  }
  vcpu->msr_aperf_last_mono_ns = now_mono;
  vcpu->msr_aperf_last_cpu_ns = now_cpu;
  vcpu->msr_aperf_freq_ns = now_mono;
  if (cur && base) {
    if (cur * 2ull < base)
      cur = base / 2ull;
    if (cur > base + base / 2ull)
      cur = base + base / 2ull;
    vcpu->msr_aperf_cached_num = cur;
    vcpu->msr_aperf_cached_den = base;
  }
  else {
    vcpu->msr_aperf_cached_num = 50ull + (busy_pct / 2ull);
    vcpu->msr_aperf_cached_den = 100ull;
  }
}

static uint64_t advance_vcpu_aperf(MimeVcpu *vcpu, uint64_t tsc)
{
  uint64_t now_mono = monotonic_ns(CLOCK_MONOTONIC);
  if (!vcpu->msr_aperf_cached_den ||
      now_mono - vcpu->msr_aperf_freq_ns >= 50000000ull)
    refresh_vcpu_aperf_ratio(vcpu, now_mono);
  if (tsc > vcpu->msr_mperf_last_tsc) {
    uint64_t dtsc = tsc - vcpu->msr_mperf_last_tsc;
    uint64_t num =
        vcpu->msr_aperf_cached_num ? vcpu->msr_aperf_cached_num : 98ull;
    uint64_t den =
        vcpu->msr_aperf_cached_den ? vcpu->msr_aperf_cached_den : 100ull;
    vcpu->msr_aperf_accum += (uint64_t)(((__uint128_t)dtsc * num) / den);
    vcpu->msr_mperf_last_tsc = tsc;
  }
  return vcpu->msr_aperf_accum;
}

static bool setup_vcpu(MimeVcpu *vcpu)
{
    MimeVm *vm = vcpu->vm;
    uint32_t tpc = vcpu->threads_per_core ? vcpu->threads_per_core : 1u;
    uint32_t pkg_tpc = g_threads_per_core ? g_threads_per_core : 1u;
    uint32_t max_cores = vm->vcpu_count / pkg_tpc;
    if (!max_cores)
      max_cores = 1;
    struct kvm_cpuid2 *cpuid = calloc(1, sizeof(*cpuid) + g_cpuid->nent * sizeof(struct kvm_cpuid_entry2));
    memcpy(cpuid, g_cpuid, sizeof(*cpuid) + g_cpuid->nent * sizeof(struct kvm_cpuid_entry2));
    for (uint32_t i = 0; i < cpuid->nent; i++) {
      struct kvm_cpuid_entry2 *e = &cpuid->entries[i];
      if (e->function == 1)
        e->ebx = (e->ebx & 0x00FFFFFFu) | ((vcpu->apic_id & 0xFFu) << 24);
      if (e->function == 0xB || e->function == 0x1F) {
        e->edx = vcpu->apic_id;
        if (e->index == 0) {
          e->eax = g_smt_shift;
          e->ebx = tpc;
        }
        else if (e->function == 0x1F && ((e->ecx >> 8) & 0xFFu) == 2u &&
                 vm->has_module_level && vm->module_shift > g_smt_shift &&
                 vm->module_shift < g_pkg_shift) {
          e->ebx = vcpu->module_threads ? vcpu->module_threads : tpc;
        }
      }
      if (g_intel && e->function == 4u) {
        uint32_t h4[4] = {};
        host_cpuid_pinned(vcpu->host_cpu, 4u, e->index, h4);
        if ((h4[0] & 0x1Fu) == 0u) {
          e->eax = e->ebx = e->ecx = e->edx = 0;
        }
        else {
          uint32_t share = ((h4[0] >> 14) & 0xFFFu) + 1u;
          if (share > vm->vcpu_count)
            share = vm->vcpu_count;
          uint32_t cores = ((h4[0] >> 26) & 0x3Fu) + 1u;
          if (cores > max_cores)
            cores = max_cores;
          e->eax = (h4[0] & 0x3FFFu) | ((share - 1u) << 14) |
                   ((cores - 1u) << 26);
          e->ebx = h4[1];
          e->ecx = h4[2];
          e->edx = h4[3];
        }
      }
      if (g_intel && e->function == 0x1A) {
        uint32_t h1a[4] = {};
        host_cpuid_pinned(vcpu->host_cpu, 0x1A, 0, h1a);
        if (h1a[0]) {
          e->eax = h1a[0];
          e->ebx = h1a[1];
          e->ecx = h1a[2];
          e->edx = h1a[3];
        }
      }
      if (e->function == 0x8000001E) {
        uint32_t npp = vm->nodes_per_pkg ? vm->nodes_per_pkg - 1u : 0u;
        e->eax = vcpu->apic_id;
        e->ebx = (((tpc - 1u) & 0xFFu) << 8) | (vcpu->core_id & 0xFFu);
        e->ecx = ((npp & 0x7u) << 8) | (vcpu->node_id & 0xFFu);
        e->edx = 0;
      }
      if (e->function == 0x80000026u) {
        e->edx = vcpu->apic_id;
        if (((e->ecx >> 8) & 0xFFu) == 1u) {
          e->eax = g_smt_shift;
          e->ebx = tpc;
        }
      }
    }
    int r = ioctl(vcpu->fd, KVM_SET_CPUID2, cpuid);
    free(cpuid);
    if (r != 0) {
        mime_error("KVM_SET_CPUID2 failed: %s", strerror(errno));
        return false;
    }

    /*
     * the guest advertises no paravirtual hypervisor, so a hypercall from it is not ours to answer: kvm must fault a
     * vmmcall with #UD the way a bare processor would, instead of completing it as an unknown hypercall. a detector
     * that runs vmcall or vmmcall and sees it return without a fault has found a hypervisor otherwise.
     */
#ifdef KVM_CAP_ENFORCE_PV_FEATURE_CPUID
    struct kvm_enable_cap enforce = {.cap = KVM_CAP_ENFORCE_PV_FEATURE_CPUID, .args = {1}};
    ioctl(vcpu->fd, KVM_ENABLE_CAP, &enforce);
#endif

    struct kvm_sregs sregs;
    if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) != 0)
        return false;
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
        mime_error("KVM_SET_SREGS failed: %s", strerror(errno));
        return false;
    }

    /*
     * the guest's TSC runs with the host's, so both read the same clock: no offset at all. a value written
     * instead lands late by the time the write took, and kvm gives a processor written after another one was
     * made an offset of its own, so the processors of a guest read tens of microseconds apart.
     */
    struct kvm_msrs *msrs = calloc(1, sizeof(*msrs) +
                                   4 * sizeof(struct kvm_msr_entry));
    bool same_tsc = false;
#ifdef KVM_VCPU_TSC_CTRL
    uint64_t tsc_offset = 0;
    struct kvm_device_attr tsc = {.group = KVM_VCPU_TSC_CTRL, .attr = KVM_VCPU_TSC_OFFSET, .addr = (uint64_t)&tsc_offset};
    same_tsc = ioctl(vcpu->fd, KVM_SET_DEVICE_ATTR, &tsc) == 0;
#endif
    if (!same_tsc) {
        msrs->entries[msrs->nmsrs].index = MSR_IA32_TSC;
        msrs->entries[msrs->nmsrs++].data = __rdtsc();
    }
    if (mime_host_microcode()) {
      msrs->entries[msrs->nmsrs].index = 0x8B;
      msrs->entries[msrs->nmsrs++].data = mime_host_microcode();
    }
    msrs->entries[msrs->nmsrs].index = 0x277;
    msrs->entries[msrs->nmsrs++].data = 0x0007010600070106ull;
    if (msrs->nmsrs)
      ioctl(vcpu->fd, KVM_SET_MSRS, msrs);
    if (g_intel) {
      msrs->nmsrs = 1;
      msrs->entries[0].index = 0x3A;
      msrs->entries[0].data = g_intel_vmx ? 5ull : 1ull;
      ioctl(vcpu->fd, KVM_SET_MSRS, msrs);
    }
    if (vcpu->index == 0) {
      if (g_has_arch_caps) {
        msrs->nmsrs = 1;
        msrs->entries[0].index = 0x10A;
        msrs->entries[0].data = 0;
        if (ioctl(vcpu->fd, KVM_GET_MSRS, msrs) == 1)
          g_arch_caps = msrs->entries[0].data;
      }
      msrs->nmsrs = 1;
      msrs->entries[0].index = 0xFE;
      msrs->entries[0].data = 0;
      if (ioctl(vcpu->fd, KVM_GET_MSRS, msrs) == 1 && msrs->entries[0].data) {
        uint64_t cap = msrs->entries[0].data;
        if ((cap & 0xFFu) > 8u)
          cap = (cap & ~0xFFull) | 8ull;
        g_mtrr_cap = cap;
      }
    }
    vcpu->msr_debugctl = 0;
    vcpu->msr_debugctl_hw_synced = false;
    vcpu->msr_vm_cr = g_host_svm_enabled ? 0ull : 0x18ull;
    vcpu->msr_umwait_ctl = 0;
    vcpu->msr_mperf_delta = 0;
    vcpu->msr_aperf_delta = 0;
    vcpu->msr_mperf_last_tsc = __rdtsc();
    vcpu->msr_aperf_accum = vcpu->msr_mperf_last_tsc;
    vcpu->msr_aperf_last_mono_ns = monotonic_ns(CLOCK_MONOTONIC);
    vcpu->msr_aperf_last_cpu_ns = monotonic_ns(CLOCK_THREAD_CPUTIME_ID);
    vcpu->msr_aperf_cached_num = 0;
    vcpu->msr_aperf_cached_den = 0;
    vcpu->msr_aperf_freq_ns = 0;
    vcpu->msr_lbr_tos = 0;
    vcpu->msr_lbr_last_rip = 0;
    memset(vcpu->msr_lbr_from, 0, sizeof(vcpu->msr_lbr_from));
    memset(vcpu->msr_lbr_to, 0, sizeof(vcpu->msr_lbr_to));
    vcpu->msr_misc_enable = 0;
    if (g_intel) {
      msrs->nmsrs = 1;
      msrs->entries[0].index = 0x1A0;
      msrs->entries[0].data = 0;
      if (ioctl(vcpu->fd, KVM_GET_MSRS, msrs) == 1 && msrs->entries[0].data)
        vcpu->msr_misc_enable = msrs->entries[0].data;
      else
        vcpu->msr_misc_enable = derive_intel_misc_enable();
    }
    vcpu->msr_lstar = 0;
    vcpu->msr_cstar = 0;
    vcpu->msr_lstar_valid = false;
    vcpu->msr_cstar_valid = false;
    vcpu->msr_mtrr_def_type = 0xC06ull;
    msrs->nmsrs = 1;
    msrs->entries[0].index = 0x2FF;
    msrs->entries[0].data = 0;
    if (ioctl(vcpu->fd, KVM_GET_MSRS, msrs) == 1 && msrs->entries[0].data)
      vcpu->msr_mtrr_def_type = msrs->entries[0].data;
    memset(vcpu->msr_mtrr_var, 0, sizeof(vcpu->msr_mtrr_var));
    for (uint32_t m = 0; m < 16; m++) {
      msrs->nmsrs = 1;
      msrs->entries[0].index = 0x200u + m;
      msrs->entries[0].data = 0;
      if (ioctl(vcpu->fd, KVM_GET_MSRS, msrs) == 1)
        vcpu->msr_mtrr_var[m] = msrs->entries[0].data;
    }
    free(msrs);
    return true;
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

#ifdef KVM_EXIT_X86_RDMSR
static void lbr_record(MimeVcpu *vcpu)
{
  uint64_t rip = vcpu->run->s.regs.regs.rip;
  if (!rip)
    return;
  if (vcpu->msr_lbr_last_rip && vcpu->msr_lbr_last_rip != rip) {
    uint32_t tos = (uint32_t)((vcpu->msr_lbr_tos + 1u) & 31u);
    vcpu->msr_lbr_tos = tos;
    vcpu->msr_lbr_from[tos] = vcpu->msr_lbr_last_rip;
    vcpu->msr_lbr_to[tos] = rip;
  }
  vcpu->msr_lbr_last_rip = rip;
}

static bool vcpu_get_msr(MimeVcpu *vcpu, uint32_t index, uint64_t *out)
{
  _Alignas(struct kvm_msrs) uint8_t buf[sizeof(struct kvm_msrs) +
                                       sizeof(struct kvm_msr_entry)] = {};
  struct kvm_msrs *m = (struct kvm_msrs *)buf;
  m->nmsrs = 1;
  m->entries[0].index = index;
  if (ioctl(vcpu->fd, KVM_GET_MSRS, m) != 1)
    return false;
  *out = m->entries[0].data;
  return true;
}

static bool vcpu_set_msr(MimeVcpu *vcpu, uint32_t index, uint64_t val)
{
  _Alignas(struct kvm_msrs) uint8_t buf[sizeof(struct kvm_msrs) +
                                       sizeof(struct kvm_msr_entry)] = {};
  struct kvm_msrs *m = (struct kvm_msrs *)buf;
  m->nmsrs = 1;
  m->entries[0].index = index;
  m->entries[0].data = val;
  return ioctl(vcpu->fd, KVM_SET_MSRS, m) == 1;
}

static void handle_msr(MimeVcpu *vcpu, bool is_write)
{
  uint32_t idx = vcpu->run->msr.index;
  uint64_t val = vcpu->run->msr.data;
  vcpu->run->msr.error = 1;
  if (idx == 0xC0000082u || idx == 0xC0000083u) {
    bool is_lstar = (idx == 0xC0000082u);
    uint64_t *cached = is_lstar ? &vcpu->msr_lstar : &vcpu->msr_cstar;
    bool *valid = is_lstar ? &vcpu->msr_lstar_valid : &vcpu->msr_cstar_valid;
    if (is_write) {
      if (!exec_trap_is_canonical(val))
        return;
      uint64_t hw = val;
      MimeVm *vm = vcpu->vm;
      if (__atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE)) {
        uint64_t trap_va =
            is_lstar ? vm->exec_trap_lstar_va : vm->exec_trap_cstar_va;
        uint64_t trap_target =
            is_lstar ? vm->exec_trap_lstar_target : vm->exec_trap_cstar_target;
        if (trap_va && trap_target && val == trap_va)
          hw = trap_target;
      }
      if (!vcpu_set_msr(vcpu, idx, hw))
        return;
      *cached = val;
      *valid = true;
    }
    else {
      if (!*valid) {
        uint64_t hw = 0;
        if (!vcpu_get_msr(vcpu, idx, &hw))
          return;
        *cached = hw;
        *valid = true;
      }
      vcpu->run->msr.data = *cached;
    }
    vcpu->run->msr.error = 0;
    return;
  }
  if (idx >= 0x40000000u && idx <= 0x400001FFu) {
    /* without the leaf range an msr of it faults, as it does on bare metal. */
    if (!vcpu->vm->hv_vbs_active)
      return;
    if (is_write) {
      vcpu->run->msr.error = mime_hv_msr_write(vcpu, idx, val) ? 0 : 1;
    }
    else {
      uint64_t out = 0;
      if (mime_hv_msr_read(vcpu, idx, &out)) {
        vcpu->run->msr.data = out;
        vcpu->run->msr.error = 0;
      }
    }
    return;
  }
  switch (idx) {
  case 0x1D9:
    if (g_hw_lbr)
      return;
    if (is_write) {
      uint64_t allowed = 0x3ull;
      if (g_intel && cpuid_has(7, 2, 24))
        allowed |= 0x4ull;
      if (val & ~allowed)
        return;
      uint64_t hw = val & ~1ull;
      if (!vcpu_set_msr(vcpu, 0x1D9u, hw))
        return;
      uint64_t rb = 0;
      vcpu->msr_debugctl_hw_synced =
          hw != 0 && vcpu_get_msr(vcpu, 0x1D9u, &rb) && (rb & ~1ull) == hw;
      uint64_t prev = vcpu->msr_debugctl;
      if ((prev & 1ull) && !(val & 1ull))
        lbr_record(vcpu);
      vcpu->msr_debugctl = val;
      if ((val & 1ull) && !(prev & 1ull))
        vcpu->msr_lbr_last_rip = vcpu->run->s.regs.regs.rip;
      else if (!(val & 1ull))
        vcpu->msr_lbr_last_rip = 0;
    }
    else {
      if (vcpu->msr_debugctl_hw_synced) {
        uint64_t hw = 0;
        if (vcpu_get_msr(vcpu, 0x1D9u, &hw)) {
          vcpu->msr_debugctl = (vcpu->msr_debugctl & 1ull) | (hw & ~1ull);
          if ((hw & ~1ull) == 0)
            vcpu->msr_debugctl_hw_synced = false;
        }
      }
      vcpu->run->msr.data = vcpu->msr_debugctl;
    }
    vcpu->run->msr.error = 0;
    return;
  case 0xE1:
    if (!g_intel_waitpkg)
      return;
    if (is_write) {
      if (val & 0x2ull)
        return;
      vcpu->msr_umwait_ctl = val & 0xFFFFFFFFull;
    }
    else {
      vcpu->run->msr.data = vcpu->msr_umwait_ctl;
    }
    vcpu->run->msr.error = 0;
    return;
  case 0xE7:
  case 0xE8: {
    if (!g_has_aperf_mperf)
      return;
    uint64_t tsc = __rdtsc();
    uint64_t raw = idx == 0xE7 ? tsc : advance_vcpu_aperf(vcpu, tsc);
    uint64_t *delta =
        idx == 0xE7 ? &vcpu->msr_mperf_delta : &vcpu->msr_aperf_delta;
    if (is_write)
      *delta = val - raw;
    else
      vcpu->run->msr.data = raw + *delta;
    vcpu->run->msr.error = 0;
    return;
  }
  case 0x10A:
    if (!g_has_arch_caps || is_write)
      return;
    vcpu->run->msr.data = g_arch_caps;
    vcpu->run->msr.error = 0;
    return;
  case 0x1A0:
    if (!g_intel)
      return;
    if (is_write)
      vcpu->msr_misc_enable = val;
    else
      vcpu->run->msr.data = vcpu->msr_misc_enable;
    vcpu->run->msr.error = 0;
    return;
  case 0xFE:
    if (!is_write) {
      vcpu->run->msr.data = g_mtrr_cap;
      vcpu->run->msr.error = 0;
    }
    return;
  case 0x2FF:
    if (is_write)
      vcpu->msr_mtrr_def_type = val & 0xCFFull;
    else
      vcpu->run->msr.data = vcpu->msr_mtrr_def_type;
    vcpu->run->msr.error = 0;
    return;
  /*
   * the amd registers of the ranges kvm is made to fault. the host has some of
   * them and not others; a value answered where the host faults is a tell, and
   * so is a fault where it answers. 0x116 and 0x118..0x11a, 0x11b..0x11d are
   * not on this family and fall through to the fault.
   */
  case 0xC001001A:
  case 0xC001001D:
  case 0xC0010115:
  case 0xC0011020 ... 0xC001102C:
    if (g_intel || idx == 0xC001001B || idx == 0xC001001C)
      return;
    if (idx == 0xC001001A) {
      if (!is_write)
        vcpu->run->msr.data = 0x80000000ull;
    }
    else if (idx == 0xC001001D) {
      if (!is_write)
        vcpu->run->msr.data = 0x480000000ull;
    }
    else if (idx == 0xC0010115) {
      if (!is_write)
        vcpu->run->msr.data = 0;
    }
    else if (idx == 0xC0011020) {
      if (!is_write)
        vcpu->run->msr.data = 0x0004480000000000ull;
    }
    else if (idx == 0xC0011028) {
      if (!is_write)
        vcpu->run->msr.data = 0x00000200248020c0ull;
    }
    else if (idx == 0xC001102B) {
      if (!is_write)
        vcpu->run->msr.data = 0x000000002000cc15ull;
    }
    else if (!is_write) {
      vcpu->run->msr.data = 0;
    }
    vcpu->run->msr.error = 0;
    return;
  case 0xC0010114:
    if (g_intel)
      return;
    if (is_write) {
      if ((vcpu->msr_vm_cr & 0x8ull) || (val & ~0x1Full))
        return;
      vcpu->msr_vm_cr = val & 0x1Full;
    }
    else {
      vcpu->run->msr.data = vcpu->msr_vm_cr;
    }
    vcpu->run->msr.error = 0;
    return;
  case 0xC0010117:
    /* the hsave area of svm, which kvm no longer keeps once the msr is filtered. */
    if (g_intel)
      return;
    if (is_write)
      vcpu->msr_hsave_pa = val;
    else
      vcpu->run->msr.data = vcpu->msr_hsave_pa;
    vcpu->run->msr.error = 0;
    return;
  case 0xC0010116:
  case 0xC0010118:
  case 0xC0010119:
  case 0xC001011A:
  case 0xC001011B:
  case 0xC001011C:
  case 0xC001011D:
    if (g_intel)
      return;
    return;
  case 0x1C9:
    if (!g_intel)
      return;
    if (is_write) {
      vcpu->msr_lbr_tos = val & 31ull;
    }
    else {
      if (vcpu->msr_debugctl & 1ull)
        lbr_record(vcpu);
      vcpu->run->msr.data = vcpu->msr_lbr_tos & 31ull;
    }
    vcpu->run->msr.error = 0;
    return;
  case 0x1DB:
  case 0x1DC: {
    if (is_write && !g_intel)
      return;
    if ((vcpu->msr_debugctl & 1ull) && !is_write)
      lbr_record(vcpu);
    uint32_t tos = (uint32_t)(vcpu->msr_lbr_tos & 31u);
    if (is_write) {
      if (idx == 0x1DB)
        vcpu->msr_lbr_from[tos] = val;
      else
        vcpu->msr_lbr_to[tos] = val;
    }
    else {
      vcpu->run->msr.data =
          idx == 0x1DB ? vcpu->msr_lbr_from[tos] : vcpu->msr_lbr_to[tos];
    }
    vcpu->run->msr.error = 0;
    return;
  }
  case 0x1DD:
  case 0x1DE:
    if (is_write)
      return;
    {
      uint32_t tos = (uint32_t)(vcpu->msr_lbr_tos & 31u);
      vcpu->run->msr.data =
          idx == 0x1DD ? vcpu->msr_lbr_from[tos] : vcpu->msr_lbr_to[tos];
    }
    vcpu->run->msr.error = 0;
    return;
  default:
    if (idx >= 0x200u && idx < 0x200u + (uint32_t)(g_mtrr_cap & 0xFFu) * 2u) {
      uint32_t k = idx - 0x200u;
      if (is_write)
        vcpu->msr_mtrr_var[k] = val;
      else
        vcpu->run->msr.data = vcpu->msr_mtrr_var[k];
      vcpu->run->msr.error = 0;
      return;
    }
    if (g_intel && ((idx >= 0x680 && idx <= 0x69F) ||
                    (idx >= 0x6C0 && idx <= 0x6DF))) {
      bool is_from = idx <= 0x69F;
      uint32_t slot = is_from ? idx - 0x680u : idx - 0x6C0u;
      if (is_write) {
        if (is_from)
          vcpu->msr_lbr_from[slot] = val;
        else
          vcpu->msr_lbr_to[slot] = val;
      }
      else {
        if (vcpu->msr_debugctl & 1ull)
          lbr_record(vcpu);
        vcpu->run->msr.data =
            is_from ? vcpu->msr_lbr_from[slot] : vcpu->msr_lbr_to[slot];
      }
      vcpu->run->msr.error = 0;
    }
    return;
  }
}
#endif

static void handle_hv_io(MimeVcpu *vcpu)
{
  struct kvm_run *run = vcpu->run;
  if (!vcpu->vm->hv_vbs_active)
    return;
  struct kvm_regs *r = &run->s.regs.regs;
  uint64_t control = r->rcx;
  if (run->io.size == 2)
    control = MIME_HV_CALL_VTL_CALL | MIME_HV_FAST;
  else if (run->io.size == 4)
    control = MIME_HV_CALL_VTL_RETURN | MIME_HV_FAST;

  uint64_t rdx_val = r->rdx;
  uint64_t r8_val = r->r8;
  uint64_t rax_out = 0;
  bool xmm_dirty = false;
  if (run->io.size == 1 && (control & MIME_HV_FAST)) {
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

static bool kvm_va_to_gpa(MimeVm *vm, uint64_t cr3, uint64_t va,
                          uint64_t *gpa_out)
{
  uint64_t table = cr3 & 0x000FFFFFFFFFF000ull;
  for (int level = 0; level < 4; level++) {
    int shift = 39 - 9 * level;
    uint64_t *entry =
        mime_vm_phys(vm, table + ((va >> shift) & 0x1FFull) * 8ull, 8);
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
    uint64_t *entry =
        mime_vm_phys(vm, table + ((va >> shift) & 0x1FFull) * 8ull, 8);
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

static bool kvm_read_guest_u64(MimeVm *vm, uint64_t cr3, uint64_t va,
                               uint64_t *out)
{
  uint8_t bytes[8] = {};
  for (uint64_t off = 0; off < sizeof(bytes); off++) {
    uint64_t gpa = 0;
    if (!kvm_va_to_gpa(vm, cr3, va + off, &gpa))
      return false;
    uint8_t *p = mime_vm_phys(vm, gpa, 1);
    if (!p)
      return false;
    bytes[off] = *p;
  }
  memcpy(out, bytes, sizeof(*out));
  return true;
}

bool mime_vcpu_vtl_call_allowed(MimeVcpu *vcpu)
{
  MimeVm *vm = vcpu->vm;
  if (!vm->hv_hypercall_gpa || !vm->hv_kernel_text_start ||
      vm->hv_kernel_text_end <= vm->hv_kernel_text_start)
    return false;
  struct kvm_sregs sregs = {};
  if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) != 0)
    return false;
  if ((sregs.cs.selector & 3u) != 0u || vcpu->run->io.size != 2u)
    return false;
  uint64_t rip = vcpu->run->s.regs.regs.rip;
  uint64_t rip_gpa = 0;
  uint64_t want = vm->hv_hypercall_gpa + MIME_HV_VTL_CALL_OFFSET;
  if (!kvm_va_to_gpa(vm, sregs.cr3, rip, &rip_gpa) ||
      (rip_gpa != want && rip_gpa != want + 3ull))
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
    uint8_t *p = mime_vm_phys(vm, gpa, 1);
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

static bool exec_trap_read_guest_va(MimeVm *vm, uint64_t cr3, uint64_t va,
                                    uint8_t *out, size_t len)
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
    const uint8_t *src = mime_vm_phys(vm, gpa, chunk);
    if (!src)
      return false;
    memcpy(out + done, src, chunk);
    done += chunk;
  }
  return true;
}

static bool exec_trap_inject_write_pf(MimeVcpu *vcpu, struct kvm_sregs *sregs,
                                      uint64_t fault_va)
{
  sregs->cr2 = fault_va;
  if (ioctl(vcpu->fd, KVM_SET_SREGS, sregs) != 0)
    return false;
  struct kvm_vcpu_events ev = {};
  if (ioctl(vcpu->fd, KVM_GET_VCPU_EVENTS, &ev) != 0)
    return false;
  ev.exception.injected = 1;
  ev.exception.nr = 14;
  ev.exception.has_error_code = 1;
  ev.exception.error_code = 0x3u | ((sregs->cs.selector & 3u) ? 0x4u : 0u);
  return ioctl(vcpu->fd, KVM_SET_VCPU_EVENTS, &ev) == 0;
}

static bool exec_trap_emulate_read(MimeVcpu *vcpu, const struct kvm_sregs *sregs,
                                   struct kvm_regs *r, uint64_t *fault_va_out,
                                   bool *is_write_out)
{
  MimeVm *vm = vcpu->vm;
  uint8_t code[15] = {};
  size_t len = 0;
  while (len < sizeof(code)) {
    uint64_t gpa = 0;
    if (!kvm_va_to_gpa(vm, sregs->cr3, r->rip + len, &gpa))
      break;
    const uint8_t *p = mime_vm_phys(vm, gpa, 1);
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
        b == 0xF0 || b == 0xF2) {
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
  if (i >= len)
    return false;

  uint8_t op = code[i++];
  if (op == 0xA4 || op == 0xA5) {
    uint64_t src_off = addr32 ? (uint32_t)r->rsi : r->rsi;
    uint64_t dst_off = addr32 ? (uint32_t)r->rdi : r->rdi;
    uint64_t src_va = seg_base + src_off;
    uint64_t dst_va = dst_off;
    uint64_t dst_gpa = 0;
    if (kvm_va_to_gpa(vm, sregs->cr3, dst_va, &dst_gpa) &&
        (exec_trap_find_page(vm, dst_gpa) >= 0 ||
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
    const uint8_t *sp = mime_vm_phys(vm, src_gpa, bytes);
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

  bool two_byte = false;
  if (op == 0x0F) {
    two_byte = true;
    if (i >= len)
      return false;
    op = code[i++];
  }
  bool is_load = false;
  size_t load_sz = 0;
  bool sign_ext = false;
  bool dst_16 = false;
  bool dst_64 = (rex & 8u) != 0;
  if (!two_byte) {
    if (op == 0x8A) {
      is_load = true;
      load_sz = 1;
    }
    else if (op == 0x8B) {
      is_load = true;
      load_sz = dst_64 ? 8u : op66 ? 2u : 4u;
      dst_16 = !dst_64 && op66;
    }
    else if (op == 0x63 && dst_64) {
      is_load = true;
      load_sz = 4;
      sign_ext = true;
    }
  }
  else {
    if (op == 0xB6) {
      is_load = true;
      load_sz = 1;
      dst_16 = !dst_64 && op66;
    }
    else if (op == 0xB7) {
      is_load = true;
      load_sz = 2;
      dst_16 = !dst_64 && op66;
    }
    else if (op == 0xBE) {
      is_load = true;
      load_sz = 1;
      sign_ext = true;
      dst_16 = !dst_64 && op66;
    }
    else if (op == 0xBF) {
      is_load = true;
      load_sz = 2;
      sign_ext = true;
      dst_16 = !dst_64 && op66;
    }
  }
  if (!is_load || i >= len)
    return false;

  uint8_t modrm = code[i++];
  uint8_t mod = (modrm >> 6) & 3u;
  uint8_t rm = modrm & 7u;
  uint32_t reg = ((modrm >> 3) & 7u) | (((rex >> 2) & 1u) << 3);
  if (mod == 3u)
    return false;
  if (op == 0x8A && !two_byte && !rex && reg >= 4u)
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

  uint64_t eff = rip_rel ? r->rip + i + (uint64_t)disp : addr + (uint64_t)disp;
  uint64_t va = seg_base + (addr32 ? (uint32_t)eff : eff);
  *fault_va_out = va;
  *is_write_out = false;
  uint64_t gpa = 0;
  uint64_t gpa_end = 0;
  if (!kvm_va_to_gpa_ex(vm, sregs, va, false, &gpa) ||
      !kvm_va_to_gpa_ex(vm, sregs, va + load_sz - 1u, false, &gpa_end))
    return false;
  if (exec_trap_find_page(vm, gpa) < 0 && exec_trap_find_page(vm, gpa_end) < 0)
    return false;

  uint8_t buf[8] = {};
  if (!exec_trap_read_guest_va(vm, sregs->cr3, va, buf, load_sz))
    return false;
  uint64_t val = 0;
  memcpy(&val, buf, load_sz);
  __u64 *dst = kvm_gpr_ptr(r, reg);
  if (op == 0x8A && !two_byte) {
    *dst = (*dst & ~0xFFull) | (val & 0xFFull);
  }
  else if (dst_16) {
    uint16_t v16 = sign_ext ? (uint16_t)(int16_t)(int8_t)val : (uint16_t)val;
    *dst = (*dst & ~0xFFFFull) | v16;
  }
  else if (sign_ext) {
    if (load_sz == 1)
      val = (uint64_t)(int64_t)(int8_t)val;
    else if (load_sz == 2)
      val = (uint64_t)(int64_t)(int16_t)val;
    else
      val = (uint64_t)(int64_t)(int32_t)val;
    *dst = dst_64 ? val : (uint64_t)(uint32_t)val;
  }
  else {
    *dst = dst_64 ? val : (uint64_t)(uint32_t)val;
  }
  r->rip += i;
  return true;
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
  if (kvm_va_to_gpa(vm, sregs.cr3, regs.rip, &rip_gpa) &&
      exec_trap_find_page(vm, rip_gpa) >= 0) {
    mime_error("vcpu %u: unregistered exec trap at rip=%#llx gpa=%#llx",
               vcpu->index, (unsigned long long)regs.rip,
               (unsigned long long)rip_gpa);
    return false;
  }

  uint64_t fault_va = 0;
  bool is_write = false;
  if (exec_trap_emulate_read(vcpu, &sregs, &regs, &fault_va, &is_write)) {
    vcpu->run->s.regs.regs = regs;
    vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
    return true;
  }
  if (is_write && fault_va)
    return exec_trap_inject_write_pf(vcpu, &sregs, fault_va);

  uint64_t fault_gpa = 0;
  bool found = false;
  bool exact_va = false;
  if (fault_va && kvm_va_to_gpa(vm, sregs.cr3, fault_va, &fault_gpa) &&
      exec_trap_find_page(vm, fault_gpa) >= 0) {
    found = true;
    exact_va = true;
  }
  if (!found && decode_hvci_fault_va(vm, &sregs, &regs, &fault_va) &&
      kvm_va_to_gpa(vm, sregs.cr3, fault_va, &fault_gpa) &&
      exec_trap_find_page(vm, fault_gpa) >= 0) {
    found = true;
    exact_va = true;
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
      if (i == vcpu->index)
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

  __atomic_store_n(&vm->exec_trap_park_req, 0u, __ATOMIC_SEQ_CST);
  pthread_cond_broadcast(&vm->exec_trap_cond);
  pthread_mutex_unlock(&vm->exec_trap_lock);

  uint64_t target = exec_trap_lookup(vm, vcpu->run->s.regs.regs.rip);
  if (target) {
    vcpu->run->s.regs.regs.rip = target;
    vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
  }
  if (write_faulted) {
    if (!fault_va)
      fault_va = MIME_KVA_PHYSMAP + write_gpa;
    return exec_trap_inject_write_pf(vcpu, &sregs, fault_va);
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
      fault_va = MIME_KVA_PHYSMAP + hint_gpa;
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

static bool handle_io(MimeVcpu *vcpu)
{
    struct kvm_run *run = vcpu->run;
    if (run->io.direction == KVM_EXIT_IO_OUT && run->io.port == MIME_HV_PORT) {
      handle_hv_io(vcpu);
      return true;
    }
    if (run->io.direction != KVM_EXIT_IO_OUT || run->io.port != MIME_HC_PORT) {
        uint8_t *data = (uint8_t *)run + run->io.data_offset;
        /* a kick kvm did not take itself, see mime_wake_create. */
        if (run->io.direction == KVM_EXIT_IO_OUT && run->io.port == MIME_VK_KICK_PORT && run->io.size == 4) {
            uint32_t connection;
            memcpy(&connection, data, sizeof(connection));
            mime_vk_kick(connection);
            return true;
        }
        if (run->io.direction == KVM_EXIT_IO_OUT && run->io.port == MIME_GPU_KICK_PORT && run->io.size == 4) {
            uint32_t channel;
            memcpy(&channel, data, sizeof(channel));
            mime_gpu_kick(channel);
            return true;
        }
        bool write = run->io.direction == KVM_EXIT_IO_OUT;
        for (uint32_t i = 0; i < run->io.count; i++, data += run->io.size) {
          if (mime_platform_io(vcpu->vm, run->io.port, run->io.size, write,
                               data))
            continue;
          if (!mime_pci_io(vcpu->vm, run->io.port, run->io.size, write, data) &&
              !write)
            memset(data, 0xFF, run->io.size);
        }
        return true;
    }
    struct kvm_regs *r = &run->s.regs.regs;
    uint64_t regs[8] = {r->rax, r->rdi, r->rsi, r->rdx, r->r10, r->r8, r->r9, 0};
    mime_hcall_dispatch(vcpu, regs);
    r->rax = regs[0];
    r->rdx = regs[1];
    run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
    return true;
}

static void *vcpu_main(void *arg)
{
    MimeVcpu *vcpu = arg;
    MimeVm *vm = vcpu->vm;
    mime_set_thread_name("mime-vcpu");
    long online = sysconf(_SC_NPROCESSORS_ONLN);
    const char *pin_env = getenv("MIME_PIN_VCPUS");
    if (((pin_env && pin_env[0] == '1') ||
         (online > 0 && vm->vcpu_count < (uint32_t)online)) &&
        vcpu->host_cpu < (uint32_t)CPU_SETSIZE) {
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
    vcpu->run->kvm_valid_regs = KVM_SYNC_X86_REGS;
    /* KVM holds processors other than the first for an init and startup ipi pair; the guest starts them by hypercall. */
    struct kvm_mp_state runnable = {KVM_MP_STATE_RUNNABLE};
    if (ioctl(vcpu->fd, KVM_SET_MP_STATE, &runnable) != 0)
        mime_warn("vcpu %u stays halted: %s", vcpu->index, strerror(errno));
    if (vcpu->index == 0) {
        int khz = ioctl(vcpu->fd, KVM_GET_TSC_KHZ, 0);
        vm->tsc_hz = khz > 0 ? (uint64_t)khz * 1000 : 0;
        vm->boot->timer_frequency = vm->tsc_hz;
        vm->boot->idle_mwaitx = g_mwaitx;
        struct timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        vm->boot->boot_filetime = mime_unix_to_filetime(now);
        vm->boot->boot_counter = __rdtsc();
    }
    /* the boot CPU waits for all vCPUs to exist; secondary CPUs wait for the guest to start them. */
    pthread_mutex_lock(&vm->lock);
    vm->vcpus_created++;
    pthread_cond_broadcast(&vm->vcpu_cond);
    while (!vm->stopping && (vcpu->index == 0 ? vm->vcpus_created < vm->vcpu_count : !vcpu->started))
        pthread_cond_wait(&vm->vcpu_cond, &vm->lock);
    pthread_mutex_unlock(&vm->lock);
    if (vcpu->index == 0)
        set_entry_regs(vcpu, vm->kernel_entry, MIME_KVA_PHYSMAP + MIME_RAM_BASE + MIME_LAYOUT_BOOT_INFO,
                       vm->boot_stack_top);
    else
        set_entry_regs(vcpu, vcpu->start_pc, vcpu->start_x0, vcpu->start_sp);

    while (!vm->stopping) {
        bool has_traps =
            __atomic_load_n(&vm->exec_trap_page_count, __ATOMIC_RELAXED) != 0;
        if (has_traps) {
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
        }
        int r = ioctl(vcpu->fd, KVM_RUN, 0);
        if (has_traps) {
          __atomic_store_n(&vcpu->running, false, __ATOMIC_SEQ_CST);
          if (__atomic_load_n(&vm->exec_trap_park_req, __ATOMIC_SEQ_CST)) {
            pthread_mutex_lock(&vm->exec_trap_lock);
            pthread_cond_broadcast(&vm->exec_trap_cond);
            pthread_mutex_unlock(&vm->exec_trap_lock);
          }
        }
        if (r != 0) {
            if (errno == EINTR || errno == EAGAIN) {
                __atomic_store_n(&vcpu->run->immediate_exit, 0, __ATOMIC_SEQ_CST);
                if (g_dump_requested) {
                    dump_state(vcpu, "state dump requested");
                    if (vcpu->index + 1 == vm->vcpu_count)
                        g_dump_requested = false;
                }
                continue;
            }
            if (errno == EFAULT &&
                __atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE)) {
              uint64_t target =
                  exec_trap_lookup(vm, vcpu->run->s.regs.regs.rip);
              if (target) {
                vcpu->run->s.regs.regs.rip = target;
                vcpu->run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
                continue;
              }
              uint64_t hint = vcpu->run->exit_reason == KVM_EXIT_MEMORY_FAULT
                                ? vcpu->run->memory_fault.gpa
                                : 0;
              if (handle_exec_trap_data_fault(vcpu, hint))
                continue;
            }
            if (errno == EFAULT &&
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
            else if (errno == EFAULT && handle_hvci_write_fault(vcpu, 0)) {
              continue;
            }
            else {
              mime_error("KVM_RUN failed: %s (exit reason %u)",
                         strerror(errno), vcpu->run->exit_reason);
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
            if (mime_pci_mmio(vm, vcpu->run->mmio.phys_addr,
                              vcpu->run->mmio.len, vcpu->run->mmio.is_write,
                              vcpu->run->mmio.data))
              break;
            if (mime_tpm_mmio(vm, vcpu->run->mmio.phys_addr,
                              vcpu->run->mmio.len, vcpu->run->mmio.is_write,
                              vcpu->run->mmio.data))
              break;
            if (mime_platform_mmio(vm, vcpu->run->mmio.phys_addr,
                                   vcpu->run->mmio.len,
                                   vcpu->run->mmio.is_write,
                                   vcpu->run->mmio.data))
              break;
            if (!vcpu->run->mmio.is_write)
              memset(vcpu->run->mmio.data, 0xFF, sizeof(vcpu->run->mmio.data));
            break;
#ifdef KVM_EXIT_X86_RDMSR
        case KVM_EXIT_X86_RDMSR:
            handle_msr(vcpu, false);
            break;
        case KVM_EXIT_X86_WRMSR:
            handle_msr(vcpu, true);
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

/*
 * uses a vCPU that never runs for KVM prefault ioctls because running CPUs hold their ioctl context. prefaulting
 * avoids first-read exits and page-cache lookups, 3 to 4 microseconds per page; Helium startup reads 30 thousand
 * such pages.
 */
static int g_prefault_fd = -1;
static pthread_mutex_t g_prefault_lock = PTHREAD_MUTEX_INITIALIZER;

void mime_kvm_prefault_open(MimeVm *vm)
{
  if (ioctl(vm->vm_fd, KVM_CHECK_EXTENSION, KVM_CAP_PRE_FAULT_MEMORY) <= 0)
    return;
  uint32_t id = vm->max_apic_id + 1u;
  if (id < vm->vcpu_count)
    id = vm->vcpu_count;
  g_prefault_fd = ioctl(vm->vm_fd, KVM_CREATE_VCPU, (unsigned long)id);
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
    mime_error("  rip %#llx rsp %#llx rflags %#llx cs %#x cr2 %#llx cr3 %#llx", (unsigned long long)regs.rip,
               (unsigned long long)regs.rsp, (unsigned long long)regs.rflags, sregs.cs.selector,
               (unsigned long long)sregs.cr2, (unsigned long long)sregs.cr3);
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
