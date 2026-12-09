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
static struct kvm_cpuid2 *g_cpuid;
static uint32_t g_cpuid_room;
static bool g_intel;
static bool g_xapic;
static bool g_mwaitx;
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

static void read_nvme_hwmon(const char *sysdir, MimeBootDrive *out)
{
    char devdir[PATH_MAX + 32];
    snprintf(devdir, sizeof(devdir), "%s/device", sysdir);
    DIR *d = opendir(devdir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (strncmp(e->d_name, "hwmon", 5) != 0)
            continue;
        char tp[PATH_MAX + 320];
        uint64_t v = 0;
        snprintf(tp, sizeof(tp), "%s/%s/temp1_input", devdir, e->d_name);
        if (!read_sysfs_u64(tp, 10, &v) || !v)
            continue;
        out->temp_kelvin = millicelsius_to_kelvin(v);
        snprintf(tp, sizeof(tp), "%s/%s/temp1_max", devdir, e->d_name);
        if (read_sysfs_u64(tp, 10, &v))
            out->wctemp_kelvin = millicelsius_to_kelvin(v);
        snprintf(tp, sizeof(tp), "%s/%s/temp1_crit", devdir, e->d_name);
        if (read_sysfs_u64(tp, 10, &v))
            out->cctemp_kelvin = millicelsius_to_kelvin(v);
        snprintf(tp, sizeof(tp), "%s/%s/temp1_alarm", devdir, e->d_name);
        if (read_sysfs_u64(tp, 10, &v))
            out->temp_alarm = v ? 1 : 0;
        snprintf(tp, sizeof(tp), "%s/%s/temp2_input", devdir, e->d_name);
        if (read_sysfs_u64(tp, 10, &v))
            out->temp_sensor1_kelvin = millicelsius_to_kelvin(v);
        snprintf(tp, sizeof(tp), "%s/%s/temp3_input", devdir, e->d_name);
        if (read_sysfs_u64(tp, 10, &v))
            out->temp_sensor2_kelvin = millicelsius_to_kelvin(v);
        break;
    }
    closedir(d);
}

static bool fill_drive_from_sysdir(const char *sysdir, MimeBootDrive *out)
{
    char p[PATH_MAX + 64];
    snprintf(p, sizeof(p), "%s/device/model", sysdir);
    if (!read_sysfs_str(p, out->model, sizeof(out->model)))
        return false;
    snprintf(p, sizeof(p), "%s/device/serial", sysdir);
    read_sysfs_str(p, out->serial, sizeof(out->serial));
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
    out->is_nvme = (access(p, F_OK) == 0 || strncmp(base, "nvme", 4) == 0) ? 1 : 0;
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
    if (read_sysfs_str(p, eui_buf, sizeof(eui_buf)) && parse_eui(eui_buf, out->eui))
        out->has_eui = 1;
    read_nvme_hwmon(sysdir, out);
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

void mime_host_drive_info(const char *path, MimeBootDrive *out)
{
    memset(out, 0, sizeof(*out));
    dev_t root_dev = 0;
    if (mount_source_dev("/", &root_dev) && find_dev_uuid(root_dev, out->host_part_uuid))
        out->has_host_part_uuid = 1;
    char sysdir[PATH_MAX] = {};
    struct stat st;
    if (path && stat(path, &st) == 0) {
        dev_t dev = st.st_dev;
        if (major(dev) == 0)
            mount_source_dev(path, &dev);
        if (major(dev) != 0) {
            if (find_dev_uuid(dev, out->part_uuid))
                out->has_part_uuid = 1;
            if (resolve_whole_disk(dev, sysdir, sizeof(sysdir)) && fill_drive_from_sysdir(sysdir, out))
                return;
        }
    }
    DIR *d = opendir("/sys/block");
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || strncmp(e->d_name, "loop", 4) == 0 || strncmp(e->d_name, "zram", 4) == 0 ||
            strncmp(e->d_name, "dm-", 3) == 0)
            continue;
        char blk[PATH_MAX];
        snprintf(blk, sizeof(blk), "/sys/block/%s", e->d_name);
        if (realpath(blk, sysdir) && fill_drive_from_sysdir(sysdir, out))
            break;
    }
    closedir(d);
}

void mime_host_sb_vars(uint8_t *ram, uint64_t ram_base, MimeBootEfiVar out[4])
{
    memset(out, 0, 4 * sizeof(*out));
    static const char *const paths[4] = {
        "/sys/firmware/efi/efivars/PK-8be4df61-93ca-11d2-aa0d-00e098032b8c",
        "/sys/firmware/efi/efivars/KEK-8be4df61-93ca-11d2-aa0d-00e098032b8c",
        "/sys/firmware/efi/efivars/db-d719b2cb-3d3a-4596-a3bc-dad00e67656f",
        "/sys/firmware/efi/efivars/dbx-d719b2cb-3d3a-4596-a3bc-dad00e67656f",
    };
    uint64_t at = 0;
    for (int i = 0; i < 4; i++) {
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
    if (!boot->host_uefi)
        return;
    static const struct {
        const char *path;
        uint8_t bit;
    } vars[5] = {
        {"/sys/firmware/efi/efivars/SecureBoot-8be4df61-93ca-11d2-aa0d-00e098032b8c", 1u << 0},
        {"/sys/firmware/efi/efivars/SetupMode-8be4df61-93ca-11d2-aa0d-00e098032b8c", 1u << 1},
        {"/sys/firmware/efi/efivars/AuditMode-8be4df61-93ca-11d2-aa0d-00e098032b8c", 1u << 2},
        {"/sys/firmware/efi/efivars/DeployedMode-8be4df61-93ca-11d2-aa0d-00e098032b8c", 1u << 3},
        {"/sys/firmware/efi/efivars/VendorKeys-8be4df61-93ca-11d2-aa0d-00e098032b8c", 1u << 4},
    };
    uint8_t *dst[5] = {
        &boot->sb_enabled, &boot->sb_setup_mode, &boot->sb_audit_mode, &boot->sb_deployed_mode, &boot->sb_vendor_keys,
    };
    for (int i = 0; i < 5; i++) {
        uint8_t v = 0;
        if (read_efivar_u8(vars[i].path, &v)) {
            *dst[i] = v;
            boot->sb_flags |= vars[i].bit;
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
static bool guest_runs_mwaitx(MimeVm *vm)
{
    uint32_t host[4];
    host_cpuid(0x80000000, 0, host);
    if (host[0] < 0x80000001)
        return false;
    host_cpuid(0x80000001, 0, host);
    if (!(host[2] & (1u << 29)))
        return false;
    int exits = ioctl(vm->vm_fd, KVM_CHECK_EXTENSION, KVM_CAP_X86_DISABLE_EXITS);
    if (exits <= 0 || !(exits & KVM_X86_DISABLE_EXITS_MWAIT))
        return false;
    struct kvm_enable_cap cap = {.cap = KVM_CAP_X86_DISABLE_EXITS, .args = {KVM_X86_DISABLE_EXITS_MWAIT}};
    return ioctl(vm->vm_fd, KVM_ENABLE_CAP, &cap) == 0;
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
    bool intel = !model || !model->cpu_vendor || !strcmp(model->cpu_vendor, "GenuineIntel");
    g_intel = intel;
    uint32_t host[4];
    uint32_t out = 0;
    for (uint32_t i = 0; i < g_cpuid->nent; i++) {
        struct kvm_cpuid_entry2 *e = &g_cpuid->entries[i];
        /* kvm's own leaves go, and with them the hypervisor bit of leaf 1: the host shows neither. */
        if (e->function >= 0x40000000 && e->function < 0x40010000)
            continue;
        /* an intel processor has no amd-only leaves; neither exposes nested svm (kvm's 0x8000000a leaks NASID=8). */
        if (e->function == 0x8000000A || (intel && (e->function >= 0x8000001E && e->function <= 0x80000022)))
            continue;
        if (e->function == 0x80000000) {
            host_cpuid(0x80000000, 0, host);
            e->eax = host[0];
        }
        if (e->function == 1) {
            host_cpuid(1, 0, host);
            e->ecx &= ~(1u << 31);
            e->ecx |= (1u << 21); /* x2apic. */
            if (host[2] & (1u << 24))
                e->ecx |= (1u << 24); /* TSC deadline on CPUs that have it. */
            else
                e->ecx &= ~(1u << 24);
            /* a multi-thread package keeps HTT and MONITOR as the host processor reports them; kvm's supported set
               clears both, which leaves an impossible single-thread multi-core cpu otherwise. */
            e->edx |= host[3] & (1u << 28);
            e->ecx |= host[2] & (1u << 3);
        }
        if (e->function == 6) {
            /* kvm clears Hardware Coordination Feedback (APERF/MPERF) even when the host processor supports it. */
            host_cpuid(6, 0, host);
            e->ecx |= host[2] & 1u;
        }
        if (e->function == 7) {
            /* kvm emulates features of its own, umip on this processor: the guest has none the host lacks. */
            host_cpuid(7, e->index, host);
            e->ebx &= host[1];
            e->ecx &= host[2];
            e->edx &= host[3];
        }
        if (e->function == 5 || (intel && (e->function == 0x15 || e->function == 0x16))) {
            /* the monitor, TSC and frequency leaves, which the host answers and kvm zeros here. */
            host_cpuid(e->function, 0, host);
            e->eax = host[0];
            e->ebx = host[1];
            e->ecx = host[2];
            e->edx = host[3];
        }
        if (e->function == 0x80000007) {
            /* every vcpu runs on the host's invariant tsc with no offset. */
            host_cpuid(0x80000007, 0, host);
            e->edx |= host[3] & (1u << 8);
        }
        if (!intel && e->function == 0x80000021) {
            host_cpuid(0x80000021, 0, host);
            e->eax &= host[0];
            e->ebx &= host[1];
            e->ecx &= host[2];
            e->edx &= host[3];
        }
        if (e->function == 0x80000001) {
            if (intel) {
                e->ecx &= ~((1u << 6) | (1u << 7) | (1u << 22)); /* sse4a, misalignsse, topology extensions. */
                e->edx &= ~((1u << 22) | (1u << 30) | (1u << 31)); /* mmxext, 3dnowext, 3dnow. */
            }
            e->ecx &= ~(1u << 2); /* svm: no nested hypervisor, keeps leaf 0x8000000a clear. */
        }
        if (e->function == 0x80000008) {
            /* kvm fills GuestPhysAddrSize (bits 23:16) and speculation flags the host lacks. */
            host_cpuid(0x80000008, 0, host);
            e->eax &= 0xFF00FFFF;
            e->ebx &= host[1];
        }
        g_cpuid->entries[out++] = *e;
    }
    g_cpuid->nent = out;
    /* kvm leaves the topology leaves empty. copy the host's 0xB, 0x1F (V2 topology), and 0x1A (hybrid) on Intel,
       and 0xB + 0x8000001E (SMT ThreadsPerCore) on AMD so guest topology matches real silicon. */
    uint32_t max_std[4] = {};
    host_cpuid(0, 0, max_std);
    if (max_std[0] >= 0xB) {
        for (uint32_t level = 0; level < 4; level++) {
            host_cpuid(0xB, level, host);
            if (!(host[1] & 0xFFFF))
                break;
            set_leaf(0xB, level, true, host[0], host[1], host[2], 0);
        }
    }
    if (intel) {
        if (max_std[0] >= 0x1A) {
            host_cpuid(0x1A, 0, host);
            if (host[0])
                set_leaf(0x1A, 0, false, host[0], host[1], host[2], host[3]);
        }
        if (max_std[0] >= 0x1F) {
            for (uint32_t level = 0; level < 6; level++) {
                host_cpuid(0x1F, level, host);
                set_leaf(0x1F, level, true, host[0], host[1], host[2], 0);
                if (!((host[2] >> 8) & 0xFF))
                    break;
            }
        }
    } else {
        uint32_t max_ext[4] = {};
        host_cpuid(0x80000000, 0, max_ext);
        if (max_ext[0] >= 0x8000001E) {
            host_cpuid(0x8000001E, 0, host);
            set_leaf(0x8000001E, 0, false, host[0], host[1], host[2], host[3]);
        }
    }
    brand_leaves();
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
#ifdef KVM_X86_SET_MSR_FILTER
    /*
     * No paravirtual hypervisor is advertised in CPUID, so Hyper-V (0x40000000..0x400001ff) and KVM
     * (0x4b564d00..0x4b564d0f, 0x11..0x12) synthetic MSRs must fault with #GP(0) just like on bare metal.
     */
    static uint8_t msr_deny_bitmap[0x200 / 8];
    struct kvm_msr_filter msr_filter = {
        .flags = KVM_MSR_FILTER_DEFAULT_ALLOW,
        .ranges = {
            {.flags = KVM_MSR_FILTER_READ | KVM_MSR_FILTER_WRITE,
             .nmsrs = 0x200,
             .base = 0x40000000u,
             .bitmap = msr_deny_bitmap},
            {.flags = KVM_MSR_FILTER_READ | KVM_MSR_FILTER_WRITE,
             .nmsrs = 0x10,
             .base = 0x4b564d00u,
             .bitmap = msr_deny_bitmap},
            {.flags = KVM_MSR_FILTER_READ | KVM_MSR_FILTER_WRITE,
             .nmsrs = 2,
             .base = 0x11u,
             .bitmap = msr_deny_bitmap},
        },
    };
    if (ioctl(vm->vm_fd, KVM_X86_SET_MSR_FILTER, &msr_filter) != 0)
        mime_warn("KVM_X86_SET_MSR_FILTER failed: %s", strerror(errno));
#endif
    if (!triple_event)
        mime_error("kvm cannot report the state of a triple fault: %s", strerror(errno));
    g_xapic = host_wants_xapic(vm->vcpu_count);
    g_mwaitx = guest_runs_mwaitx(vm);
    if (!load_cpuid(vm))
        return false;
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
    vm->huge_pages = madvise(vm->ram, ram_size, MADV_HUGEPAGE) == 0;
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
    return true;
}

/*
 * returns unused guest pages to the host. no host thread may retain them; GPU and audio close before freeing. KVM
 * drops mappings through the MMU notifier, and subsequent reads return zeros until written.
 */
void mime_vm_discard(MimeVm *vm, uint64_t pa, uint64_t len)
{
    if (madvise(vm->ram + (pa - MIME_RAM_BASE), len, MADV_DONTNEED) != 0)
        mime_error("cannot discard guest memory at 0x%llx", (unsigned long long)pa);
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

/* long mode with paging on the kernel's tables, as the loader built them. */
static bool setup_vcpu(MimeVcpu *vcpu)
{
    MimeVm *vm = vcpu->vm;
    struct kvm_cpuid2 *cpuid = calloc(1, sizeof(*cpuid) + g_cpuid->nent * sizeof(struct kvm_cpuid_entry2));
    memcpy(cpuid, g_cpuid, sizeof(*cpuid) + g_cpuid->nent * sizeof(struct kvm_cpuid_entry2));
    for (uint32_t i = 0; i < cpuid->nent; i++) {
        struct kvm_cpuid_entry2 *e = &cpuid->entries[i];
        if (e->function == 1)
            e->ebx = (e->ebx & 0x00FFFFFF) | vcpu->index << 24;
        if (e->function == 0xB || e->function == 0x1F)
            e->edx = vcpu->index;
        /* preserve real AMD ThreadsPerCore (ebx[15:8]) and compute core id from it. */
        if (e->function == 0x8000001E) {
            uint32_t tpc = ((e->ebx >> 8) & 0xFFu) + 1u;
            e->eax = vcpu->index;
            e->ebx = (e->ebx & 0xFF00u) | ((vcpu->index / tpc) & 0xFFu);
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
    struct kvm_msrs *msrs = calloc(1, sizeof(*msrs) + 3 * sizeof(struct kvm_msr_entry));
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
    if (g_intel) {
        /* vmx enabled outside smx and locked, as a real intel machine has it: windows reads it back as
           virtualization firmware enabled. */
        msrs->entries[msrs->nmsrs].index = 0x3A;
        msrs->entries[msrs->nmsrs++].data = 5;
    }
    if (mime_host_microcode()) {
        /* the microcode revision is the host's own. */
        msrs->entries[msrs->nmsrs].index = 0x8B;
        msrs->entries[msrs->nmsrs++].data = mime_host_microcode();
    }
    if (msrs->nmsrs)
        ioctl(vcpu->fd, KVM_SET_MSRS, msrs);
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

static bool handle_io(MimeVcpu *vcpu)
{
    struct kvm_run *run = vcpu->run;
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
        /* a string instruction moves count elements through the one port. */
        for (uint32_t i = 0; i < run->io.count; i++, data += run->io.size)
            if (!mime_pci_io(vcpu->vm, run->io.port, run->io.size, write, data) && !write)
                memset(data, 0xFF, run->io.size); /* other ports have nothing behind them: reads see all ones. */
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

    vcpu->fd = ioctl(vm->vm_fd, KVM_CREATE_VCPU, (unsigned long)vcpu->index);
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
        int r = ioctl(vcpu->fd, KVM_RUN, 0);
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
            if (errno == EFAULT && vcpu->run->exit_reason == KVM_EXIT_MEMORY_FAULT) {
                /* a file-window backing file was truncated, leaving no page at the guest address. */
                uint64_t gpa = vcpu->run->memory_fault.gpa;
                if (gpa >= MIME_WINDOW_BASE && gpa - MIME_WINDOW_BASE < MIME_WINDOW_SIZE && vm->window_host &&
                    mime_window_bus_fault(vm->window_host + (gpa - MIME_WINDOW_BASE))) {
                    mime_warn("vcpu %u: the page of a window at %#llx was gone, replaced by zeros", vcpu->index,
                              (unsigned long long)gpa);
                    continue;
                }
                mime_error("KVM_RUN failed: no memory behind %#llx (%llu bytes, flags %#llx)", (unsigned long long)gpa,
                           (unsigned long long)vcpu->run->memory_fault.size,
                           (unsigned long long)vcpu->run->memory_fault.flags);
            } else {
                mime_error("KVM_RUN failed: %s (exit reason %u)", strerror(errno), vcpu->run->exit_reason);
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
            if (mime_pci_mmio(vm, vcpu->run->mmio.phys_addr, vcpu->run->mmio.len, vcpu->run->mmio.is_write,
                              vcpu->run->mmio.data))
                break;
            if (!vcpu->run->mmio.is_write)
                memset(vcpu->run->mmio.data, 0xFF, sizeof(vcpu->run->mmio.data));
            break;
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
    g_prefault_fd = ioctl(vm->vm_fd, KVM_CREATE_VCPU, (unsigned long)vm->vcpu_count);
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
        if (v >= MIME_KVA_KERNEL && v < MIME_KVA_KERNEL + 0x100000000ull) {
            mime_error("  stack +%#x: %#llx", i * 8, (unsigned long long)v);
            shown++;
        }
    }
}
