#include "firmware.h"
#include "mime_host.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FIRMWARE_ACPI_MAX 96
#define FIRMWARE_TABLE_MAX 0xE0000
#define FIRMWARE_DMI_MAX 0x8000

static bool firmware_path(const MimePaths *paths, char *out, size_t size)
{
    mime_path_join(out, size, paths->state, "firmware.bin");
    return out[0] != 0;
}

static uint8_t *firmware_alloc(void)
{
    uint8_t *blob = aligned_alloc(0x1000, MIME_FIRMWARE_MAX);
    if (blob)
        memset(blob, 0, MIME_FIRMWARE_MAX);
    return blob;
}

#ifdef __linux__

#include <dirent.h>
#include <linux/nvme_ioctl.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/stat.h>

static bool read_path(const char *path, uint8_t *out, size_t cap, size_t *length)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    /* sysfs hands a binary file out a page at a time. */
    size_t total = 0;
    ssize_t got;
    while (total < cap && (got = read(fd, out + total, cap - total)) > 0)
        total += (size_t)got;
    close(fd);
    if (!total)
        return false;
    *length = total;
    return true;
}

/* the smbios entry point carries the version windows puts in the provider's header; the dmi table follows it. */
static void take_smbios(MimeFirmware *f, uint8_t *blob, size_t cap, size_t *at)
{
    uint8_t point[0x20];
    size_t point_length = 0;
    if (!read_path("/sys/firmware/dmi/tables/smbios_entry_point", point, sizeof(point), &point_length) ||
        point_length < 0x18)
        return;
    size_t length = 0;
    if (*at + sizeof(MimeFirmwareSmbios) >= cap)
        return;
    uint8_t *header = blob + *at;
    if (!read_path("/sys/firmware/dmi/tables/DMI", header + sizeof(MimeFirmwareSmbios),
                   MIME_MIN(cap - *at - sizeof(MimeFirmwareSmbios), FIRMWARE_DMI_MAX), &length))
        return;
    bool sm3 = memcmp(point, "_SM3_", 5) == 0;
    header[0] = 0;
    header[1] = point[sm3 ? 7 : 6];
    header[2] = point[sm3 ? 8 : 7];
    header[3] = sm3 ? point[9] : (point_length > 0x1E ? point[0x1E] : 0);
    memcpy(header + 4, &(uint32_t){(uint32_t)length}, sizeof(uint32_t));
    f->smbios_offset = (uint32_t)*at;
    f->smbios_length = (uint32_t)(sizeof(MimeFirmwareSmbios) + length);
    *at += f->smbios_length;
}

static bool edid_block_valid(const uint8_t *block)
{
    uint8_t sum = 0;
    for (uint32_t i = 0; i < 128; i++)
        sum = (uint8_t)(sum + block[i]);
    return sum == 0;
}

static void take_edid(MimeFirmware *f, uint8_t *blob, size_t cap, size_t *at)
{
  if (*at + 128 > cap)
    return;
  DIR *dir = opendir("/sys/class/drm");
  if (!dir)
    return;
  MimeBootEdid found[MIME_BOOT_EDIDS];
  uint32_t count = 0;
  struct dirent *entry;
  while (count < MIME_BOOT_EDIDS && (entry = readdir(dir))) {
    if (strncmp(entry->d_name, "card", 4) != 0)
      continue;
    const char *dash = strchr(entry->d_name, '-');
    if (!dash || !dash[1])
      continue;
    char path[160], status[32] = {};
    snprintf(path, sizeof(path), "/sys/class/drm/%s/status", entry->d_name);
    size_t slen = 0;
    if (read_path(path, (uint8_t *)status, sizeof(status) - 1, &slen)) {
      status[slen] = 0;
      if (strncmp(status, "connected", 9) != 0)
        continue;
    }
    snprintf(path, sizeof(path), "/sys/class/drm/%s/edid", entry->d_name);
    uint8_t raw[256] = {};
    size_t length = 0;
    if (!read_path(path, raw, sizeof(raw), &length) || length < 128)
      continue;
    static const uint8_t head[8] = {
      0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00,
    };
    if (memcmp(raw, head, sizeof(head)) || !edid_block_valid(raw))
      continue;
    uint32_t keep = 128;
    if (length >= 256 && raw[126] >= 1 && edid_block_valid(raw + 128))
      keep = 256;
    memset(&found[count], 0, sizeof(found[count]));
    mime_strlcpy(found[count].connector, dash + 1,
                 sizeof(found[count].connector));
    found[count].size = keep;
    memcpy(found[count].data, raw, keep);
    count++;
  }
  closedir(dir);
  if (!count)
    return;
  if (*at + found[0].size > cap)
    return;
  memcpy(blob + *at, found[0].data, found[0].size);
  f->edid_offset = (uint32_t)*at;
  f->edid_length = found[0].size;
  *at += found[0].size;
  size_t list_at = (*at + 3u) & ~(size_t)3u;
  size_t list_bytes = sizeof(MimeFirmwareEdids) + count * sizeof(MimeBootEdid);
  if (list_at + list_bytes <= cap) {
    MimeFirmwareEdids *list = (MimeFirmwareEdids *)(blob + list_at);
    list->magic = MIME_FIRMWARE_EDIDS_MAGIC;
    list->count = count;
    memcpy(list->entries, found, count * sizeof(MimeBootEdid));
    *at = list_at + list_bytes;
  }
}

typedef struct AcpiCandidate {
  char name[12];
  bool dynamic;
} AcpiCandidate;

static int acpi_priority(const char *name)
{
  static const char *const core[] = {
    "FACP", "DSDT", "APIC", "MCFG", "TPM2", "DMAR", "IVRS", "FACS",
    "BGRT", "HPET", "WAET", "WPBT", "FPDT", "WSMT", "SDEV", "LPIT",
    "NHLT", "MSDM", "SRAT", "SLIT", "PPTT", "UEFI", "WDAT",
  };
  for (size_t i = 0; i < sizeof(core) / sizeof(core[0]); i++) {
    if (memcmp(name, core[i], 4) == 0)
      return (int)i;
  }
  return 100;
}

static int table_order(const void *a, const void *b)
{
  const AcpiCandidate *x = a, *y = b;
  int px = acpi_priority(x->name);
  int py = acpi_priority(y->name);
  if (px != py)
    return px - py;
  int order = strncmp(x->name, y->name, 4);
  if (order)
    return order;
  if (x->dynamic != y->dynamic)
    return x->dynamic ? 1 : -1;
  return atoi(x->name + 4) - atoi(y->name + 4);
}

static bool valid_acpi_name(const char *name)
{
  size_t n = strlen(name);
  if (n < 4 || n > 8)
    return false;
  for (size_t i = 0; i < 4; i++) {
    unsigned char c = (unsigned char)name[i];
    if (c < 0x20 || c > 0x7E || c == '/' || c == '.')
      return false;
  }
  return strspn(name + 4, "0123456789") == n - 4;
}

static void collect_acpi_dir(const char *path, bool dynamic,
                             AcpiCandidate *out, uint32_t *count,
                             uint32_t cap)
{
  DIR *dir = opendir(path);
  if (!dir)
    return;
  struct dirent *entry;
  while (*count < cap && (entry = readdir(dir))) {
    if (!valid_acpi_name(entry->d_name))
      continue;
    memset(&out[*count], 0, sizeof(out[*count]));
    mime_strlcpy(out[*count].name, entry->d_name, sizeof(out[*count].name));
    out[*count].dynamic = dynamic;
    (*count)++;
  }
  closedir(dir);
}

static void trim_sysfs_str(char *s)
{
  size_t len = strlen(s);
  while (len && (s[len - 1] == '\n' || s[len - 1] == '\r' ||
                 s[len - 1] == ' ' || s[len - 1] == '\t'))
    s[--len] = 0;
  char *p = s;
  while (*p == ' ' || *p == '\t')
    p++;
  if (p != s)
    memmove(s, p, strlen(p) + 1);
}

static void take_wbcl(MimeFirmware *f, uint8_t *blob, size_t cap, size_t *at)
{
  size_t aligned = (*at + 7u) & ~(size_t)7u;
  if (aligned >= cap)
    return;
  size_t room = MIME_MIN(cap - aligned, 0x20000u);
  size_t length = 0;
  if (!read_path("/sys/kernel/security/tpm0/binary_bios_measurements",
                 blob + aligned, room, &length))
    return;
  f->wbcl_offset = (uint32_t)aligned;
  f->wbcl_length = (uint32_t)length;
  *at = aligned + length;
}

static uint16_t le16_at(const uint8_t *p)
{
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint64_t le64_at(const uint8_t *p)
{
  uint64_t v = 0;
  memcpy(&v, p, sizeof(v));
  return v;
}

static void take_nvme_smart(MimeFirmware *f, uint8_t *blob, size_t cap,
                            size_t *at)
{
  DIR *dir = opendir("/sys/class/nvme");
  if (!dir)
    return;
  MimeFirmwareSmartEntry found[MIME_FIRMWARE_SMARTS];
  uint32_t count = 0;
  struct dirent *entry;
  while (count < MIME_FIRMWARE_SMARTS && (entry = readdir(dir))) {
    if (strncmp(entry->d_name, "nvme", 4) != 0)
      continue;
    char dev[96];
    snprintf(dev, sizeof(dev), "/dev/%s", entry->d_name);
    int fd = open(dev, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
      continue;
    uint8_t log[512] = {};
    struct nvme_admin_cmd cmd = {
      .opcode = 0x02,
      .nsid = 0xFFFFFFFFu,
      .addr = (uint64_t)(uintptr_t)log,
      .data_len = sizeof(log),
      .cdw10 = 0x02u | (127u << 16),
    };
    int r = ioctl(fd, NVME_IOCTL_ADMIN_CMD, &cmd);
    close(fd);
    if (r != 0)
      continue;
    MimeFirmwareSmartEntry *dst = &found[count];
    memset(dst, 0, sizeof(*dst));
    char spath[160];
    size_t slen = 0;
    snprintf(spath, sizeof(spath), "/sys/class/nvme/%s/serial",
             entry->d_name);
    if (read_path(spath, (uint8_t *)dst->serial, sizeof(dst->serial) - 1,
                  &slen)) {
      dst->serial[slen] = 0;
      trim_sysfs_str(dst->serial);
    }
    snprintf(spath, sizeof(spath), "/sys/class/nvme/%s/model", entry->d_name);
    if (read_path(spath, (uint8_t *)dst->model, sizeof(dst->model) - 1,
                  &slen)) {
      dst->model[slen] = 0;
      trim_sysfs_str(dst->model);
    }
    dst->valid = 1;
    dst->critical_warning = log[0];
    dst->temp_kelvin = le16_at(log + 1);
    dst->avail_spare = log[3];
    dst->avail_spare_thresh = log[4];
    dst->percentage_used = log[5];
    dst->data_units_read = le64_at(log + 32);
    dst->data_units_written = le64_at(log + 48);
    dst->host_reads = le64_at(log + 64);
    dst->host_writes = le64_at(log + 80);
    dst->power_cycles = le64_at(log + 112);
    dst->power_on_hours = le64_at(log + 128);
    dst->unsafe_shutdowns = le64_at(log + 144);
    dst->media_errors = le64_at(log + 160);
    dst->err_log_entries = le64_at(log + 176);
    for (int i = 0; i < 8; i++)
      dst->temp_sensors[i] = le16_at(log + 200 + i * 2);
    count++;
  }
  closedir(dir);
  if (!count)
    return;
  size_t aligned = (*at + 7u) & ~(size_t)7u;
  size_t bytes = sizeof(MimeFirmwareSmarts) +
                 count * sizeof(MimeFirmwareSmartEntry);
  if (aligned + bytes > cap)
    return;
  MimeFirmwareSmarts *list = (MimeFirmwareSmarts *)(blob + aligned);
  list->count = count;
  list->pad = 0;
  memcpy(list->entries, found, count * sizeof(MimeFirmwareSmartEntry));
  f->smart_offset = (uint32_t)aligned;
  f->smart_length = (uint32_t)bytes;
  *at = aligned + bytes;
}

static uint32_t read_topology_u32(const char *path, uint32_t fallback)
{
  char buf[32] = {};
  size_t len = 0;
  if (!read_path(path, (uint8_t *)buf, sizeof(buf) - 1, &len))
    return fallback;
  buf[len] = 0;
  char *end = nullptr;
  unsigned long val = strtoul(buf, &end, 10);
  if (end == buf)
    return fallback;
  return (uint32_t)val;
}

static uint32_t compute_madt_apic_ids(uint32_t out[64])
{
  cpu_set_t set;
  bool has_aff = sched_getaffinity(0, sizeof(set), &set) == 0;
  long online = sysconf(_SC_NPROCESSORS_ONLN);
  if (online < 1)
    online = 1;
  long count = has_aff ? CPU_COUNT(&set) : online;
  if (count < 1)
    count = 1;
  uint32_t n = count > 64 ? 64u : (uint32_t)count;

  uint32_t allowed[64] = {};
  uint32_t got = 0;
  if (has_aff) {
    for (int cpu = 0; cpu < CPU_SETSIZE && got < n; cpu++) {
      if (CPU_ISSET(cpu, &set))
        allowed[got++] = (uint32_t)cpu;
    }
  }
  while (got < n) {
    allowed[got] = got % (uint32_t)online;
    got++;
  }

  uint32_t raw_pkg[64] = {};
  uint32_t raw_die[64] = {};
  uint32_t raw_core[64] = {};
  for (uint32_t i = 0; i < n; i++) {
    uint32_t hc = allowed[i];
    char path[128];
    snprintf(path, sizeof(path),
             "/sys/devices/system/cpu/cpu%u/topology/physical_package_id", hc);
    raw_pkg[i] = read_topology_u32(path, 0u);
    snprintf(path, sizeof(path),
             "/sys/devices/system/cpu/cpu%u/topology/die_id", hc);
    raw_die[i] = read_topology_u32(path, 0u);
    snprintf(path, sizeof(path),
             "/sys/devices/system/cpu/cpu%u/topology/core_id", hc);
    raw_core[i] = read_topology_u32(path, i);
  }

  uint32_t core_rank[64] = {};
  uint32_t thread_rank[64] = {};
  uint32_t core_tpc[64] = {};
  uint32_t uniq_pkg[64] = {};
  uint32_t uniq_die[64] = {};
  uint32_t uniq_core[64] = {};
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
  uint32_t smt_shift = 0;
  while ((1u << smt_shift) < max_tpc && smt_shift < 4u)
    smt_shift++;
  for (uint32_t i = 0; i < n; i++)
    out[i] = (core_rank[i] << smt_shift) | thread_rank[i];
  return n;
}

static void acpi_fix_checksum(uint8_t *tbl, uint32_t len)
{
  if (len < 36)
    return;
  tbl[9] = 0;
  uint8_t sum = 0;
  for (uint32_t i = 0; i < len; i++)
    sum = (uint8_t)(sum + tbl[i]);
  tbl[9] = (uint8_t)(0 - sum);
}

static void patch_acpi_tables(MimeFirmwareTable *tables, uint8_t *blob,
                              uint32_t count)
{
  uint64_t dsdt_pa = 0, facs_pa = 0;
  for (uint32_t i = 0; i < count; i++) {
    if (tables[i].signature == 0x54445344u)
      dsdt_pa = MIME_FIRMWARE_PHYS_BASE + tables[i].offset;
    else if (tables[i].signature == 0x53434146u)
      facs_pa = MIME_FIRMWARE_PHYS_BASE + tables[i].offset;
  }
  for (uint32_t i = 0; i < count; i++) {
    uint8_t *tbl = blob + tables[i].offset;
    uint32_t len = tables[i].length;
    if (tables[i].signature == 0x50434146u && len >= 44) {
      uint32_t zero32 = 0;
      memcpy(tbl + 36, &zero32, sizeof(zero32));
      memcpy(tbl + 40, &zero32, sizeof(zero32));
      if (len >= 140)
        memcpy(tbl + 132, &facs_pa, sizeof(facs_pa));
      if (len >= 148)
        memcpy(tbl + 140, &dsdt_pa, sizeof(dsdt_pa));
      acpi_fix_checksum(tbl, len);
    }
    else if (tables[i].signature == 0x54524742u && len >= 48) {
      uint64_t zero64 = 0;
      tbl[38] &= ~1u;
      memcpy(tbl + 40, &zero64, sizeof(zero64));
      acpi_fix_checksum(tbl, len);
    }
    else if (tables[i].signature == 0x324D5054u && len >= 48) {
      uint64_t ca = 0;
      memcpy(&ca, tbl + 40, sizeof(ca));
      if (ca < 0x100000ull || ca >= MIME_RAM_BASE ||
          (ca & 0xFFFull) >= 0xF00ull) {
        uint64_t fixed = 0xFED40040ull;
        memcpy(tbl + 40, &fixed, sizeof(fixed));
        acpi_fix_checksum(tbl, len);
      }
    }
    else if (tables[i].signature == 0x43495041u && len >= 44) {
      uint32_t apic_ids[64] = {};
      uint32_t vcpu_count = compute_madt_apic_ids(apic_ids);
      uint32_t next_idx = 0;
      uint32_t pos = 44;
      while (pos + 2 <= len) {
        uint8_t type = tbl[pos];
        uint8_t rlen = tbl[pos + 1];
        if (rlen < 2 || pos + rlen > len)
          break;
        if (type == 0 && rlen >= 8) {
          uint32_t flags = 0;
          memcpy(&flags, tbl + pos + 4, sizeof(flags));
          if (flags & 3u) {
            if (next_idx < vcpu_count && apic_ids[next_idx] < 255u) {
              tbl[pos + 3] = (uint8_t)apic_ids[next_idx++];
              flags = 1u;
            }
            else {
              flags = 0u;
            }
            memcpy(tbl + pos + 4, &flags, sizeof(flags));
          }
        }
        else if (type == 9 && rlen >= 16) {
          uint32_t flags = 0;
          memcpy(&flags, tbl + pos + 8, sizeof(flags));
          if (flags & 3u) {
            if (next_idx < vcpu_count) {
              uint32_t id = apic_ids[next_idx++];
              memcpy(tbl + pos + 4, &id, sizeof(id));
              flags = 1u;
            }
            else {
              flags = 0u;
            }
            memcpy(tbl + pos + 8, &flags, sizeof(flags));
          }
        }
        pos += rlen;
      }
      acpi_fix_checksum(tbl, len);
    }
  }
}

static void append_synth_xsdt(MimeFirmware *f, MimeFirmwareTable *tables,
                              uint8_t *blob, size_t cap, size_t *at,
                              const uint8_t *ref, uint32_t entry_count)
{
  if (!ref || f->count >= FIRMWARE_ACPI_MAX)
    return;
  uint32_t ptr_count = 0;
  for (uint32_t i = 0; i < entry_count; i++) {
    uint32_t s = tables[i].signature;
    if (s == 0x54445344u || s == 0x53434146u || s == 0x54445358u ||
        s == 0x54445352u)
      continue;
    ptr_count++;
  }
  uint32_t len = 36u + ptr_count * 8u;
  if (*at + len > cap)
    return;
  uint8_t *hdr = blob + *at;
  memset(hdr, 0, len);
  memcpy(hdr, "XSDT", 4);
  memcpy(hdr + 4, &len, sizeof(len));
  hdr[8] = 1;
  memcpy(hdr + 10, ref + 10, 26);
  uint32_t pos = 36;
  for (uint32_t i = 0; i < entry_count; i++) {
    uint32_t s = tables[i].signature;
    if (s == 0x54445344u || s == 0x53434146u || s == 0x54445358u ||
        s == 0x54445352u)
      continue;
    uint64_t pa = MIME_FIRMWARE_PHYS_BASE + tables[i].offset;
    memcpy(hdr + pos, &pa, sizeof(pa));
    pos += 8;
  }
  acpi_fix_checksum(hdr, len);
  memcpy(&tables[f->count].signature, "XSDT", sizeof(uint32_t));
  tables[f->count].offset = (uint32_t)*at;
  tables[f->count].length = len;
  f->count++;
  *at += len;
}

static void take_acpi(MimeFirmware *f, uint8_t *blob, size_t cap, size_t *at,
                      size_t tables_at)
{
  MimeFirmwareTable *tables = (MimeFirmwareTable *)(blob + tables_at);
  AcpiCandidate names[FIRMWARE_ACPI_MAX * 2];
  uint32_t count = 0;
  collect_acpi_dir("/sys/firmware/acpi/tables", false, names, &count,
                   FIRMWARE_ACPI_MAX * 2);
  collect_acpi_dir("/sys/firmware/acpi/tables/dynamic", true, names, &count,
                   FIRMWARE_ACPI_MAX * 2);
  if (!count)
    return;
  qsort(names, count, sizeof(names[0]), table_order);
  bool has_xsdt = false;
  const uint8_t *oem_ref = nullptr;
  for (uint32_t i = 0; i < count && f->count < FIRMWARE_ACPI_MAX; i++) {
    if (memcmp(names[i].name, "RSDT", 4) == 0)
      continue;
    char path[96];
    snprintf(path, sizeof(path),
             names[i].dynamic ? "/sys/firmware/acpi/tables/dynamic/%s"
                              : "/sys/firmware/acpi/tables/%s",
             names[i].name);
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 4)
      continue;
    size_t want = (size_t)st.st_size;
    if (want > FIRMWARE_TABLE_MAX || *at + want > cap)
      continue;
    size_t length = 0;
    if (!read_path(path, blob + *at, want, &length) || length < 4)
      continue;
    uint32_t sig = 0;
    memcpy(&sig, blob + *at, sizeof(sig));
    tables[f->count].signature = sig;
    tables[f->count].offset = (uint32_t)*at;
    tables[f->count].length = (uint32_t)length;
    if (memcmp(blob + *at, "XSDT", 4) == 0)
      has_xsdt = true;
    if (length >= 36 && (!oem_ref || memcmp(blob + *at, "FACP", 4) == 0))
      oem_ref = blob + *at;
    f->count++;
    *at += length;
  }
  uint32_t real_count = f->count;
  patch_acpi_tables(tables, blob, real_count);
  if (!has_xsdt)
    append_synth_xsdt(f, tables, blob, cap, at, oem_ref, real_count);
}


bool mime_firmware_build(MimeFirmware **out, size_t *size)
{
    uint8_t *blob = firmware_alloc();
    if (!blob) {
        mime_error("cannot reserve memory for this machine's firmware");
        return false;
    }
    MimeFirmware *f = (MimeFirmware *)blob;
    f->magic = MIME_FIRMWARE_MAGIC;
    /* the table array is walked before its count is known, so it sits at the front. */
    size_t tables_at = sizeof(MimeFirmware);
    size_t at = tables_at + FIRMWARE_ACPI_MAX * sizeof(MimeFirmwareTable);
    take_smbios(f, blob, MIME_FIRMWARE_MAX, &at);
    take_edid(f, blob, MIME_FIRMWARE_MAX, &at);
    take_wbcl(f, blob, MIME_FIRMWARE_MAX, &at);
    take_nvme_smart(f, blob, MIME_FIRMWARE_MAX, &at);
    take_acpi(f, blob, MIME_FIRMWARE_MAX, &at, tables_at);
    /* the guest has no tables but this machine's, so there is no machine without them. a panel may have no edid. */
    const char *missing = !f->count           ? "acpi tables from /sys/firmware/acpi/tables"
                          : !f->smbios_length ? "smbios from /sys/firmware/dmi/tables"
                                              : nullptr;
    if (missing) {
        free(blob);
        mime_error("cannot read this machine's %s, so the machine does not start", missing);
        return false;
    }
    *out = f;
    *size = at;
    return true;
}

#else

bool mime_firmware_build(MimeFirmware **out, size_t *size)
{
    (void)out;
    (void)size;
    return false;
}

#endif

/* the firmware mime up read as root, handed to the machine, which runs as the user. */
bool mime_firmware_load(const MimePaths *paths, MimeFirmware **out, size_t *size)
{
    char path[MIME_PATH_MAX];
    int fd = firmware_path(paths, path, sizeof(path)) ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    if (fd < 0)
        return false;
    uint8_t *blob = firmware_alloc();
    ssize_t got = blob ? read(fd, blob, MIME_FIRMWARE_MAX) : -1;
    close(fd);
    if (got > (ssize_t)sizeof(MimeFirmware) && ((MimeFirmware *)blob)->magic == MIME_FIRMWARE_MAGIC) {
        *out = (MimeFirmware *)blob;
        *size = (size_t)got;
        return true;
    }
    free(blob);
    return false;
}

bool mime_firmware_save(const MimePaths *paths, const MimeFirmware *firmware, size_t size)
{
    char path[MIME_PATH_MAX];
    int fd = firmware_path(paths, path, sizeof(path)) ? open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600) : -1;
    bool saved = fd >= 0 && write(fd, firmware, size) == (ssize_t)size;
    if (fd >= 0)
        close(fd);
    if (!saved) {
        mime_error("cannot write this machine's firmware to %s", path);
        unlink(path);
    }
    return saved;
}
