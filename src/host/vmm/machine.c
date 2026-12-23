/* shared VM code: guest memory access, boot information and event queues. */
#include "vmm.h"
#include "input_queue.h"

#include "../gpu/gpu.h"
#include "../identity.h"
#include "../locale.h"
#include "../microcode.h"
#include "../firmware.h"
#include "../rom.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <dirent.h>
#include <fcntl.h>
#endif

void *mime_vm_phys(MimeVm *vm, uint64_t pa, uint64_t len)
{
    if (pa < MIME_RAM_BASE) {
#ifdef __linux__
      if (vm->low_base_slot && pa >= vm->low_base_phys &&
          pa - vm->low_base_phys <= vm->low_base_size &&
          len <= vm->low_base_size - (pa - vm->low_base_phys)) {
        return vm->low_base_slot + (pa - vm->low_base_phys);
      }
      if (vm->low_ram_slot && pa >= vm->low_ram_base &&
          pa - vm->low_ram_base <= vm->low_ram_size &&
          len <= vm->low_ram_size - (pa - vm->low_ram_base)) {
        return vm->low_ram_slot + (pa - vm->low_ram_base);
      }
      if (vm->acpi_reclaim_slot && pa >= vm->acpi_reclaim_base &&
          pa - vm->acpi_reclaim_base <= vm->acpi_reclaim_size &&
          len <= vm->acpi_reclaim_size - (pa - vm->acpi_reclaim_base)) {
        return vm->acpi_reclaim_slot + (pa - vm->acpi_reclaim_base);
      }
#endif
      return nullptr;
    }
    uint64_t off = pa - MIME_RAM_BASE;
    if (off > vm->ram_size || len > vm->ram_size - off)
        return nullptr;
#ifdef __linux__
    if (__atomic_load_n(&vm->hv_hypercall_trap_active, __ATOMIC_ACQUIRE)) {
      uint64_t hv_gpa =
          __atomic_load_n(&vm->hv_hypercall_gpa, __ATOMIC_ACQUIRE);
      if (hv_gpa && len && pa < hv_gpa + MIME_PAGE_SIZE && pa + len > hv_gpa) {
        uint8_t *shadow =
            __atomic_load_n(&vm->hv_hypercall_shadow, __ATOMIC_ACQUIRE);
        if (shadow && pa >= hv_gpa && pa + len <= hv_gpa + MIME_PAGE_SIZE)
          return shadow + (pa - hv_gpa);
        return nullptr;
      }
    }
    if (__atomic_load_n(&vm->exec_trap_active, __ATOMIC_ACQUIRE)) {
      const uint8_t *shadow = mime_vm_exec_trap_shadow(vm, pa, len);
      if (shadow)
        return (void *)shadow;
      if (mime_vm_is_exec_trap_gpa(vm, pa, len))
        return nullptr;
    }
#endif
    return vm->ram + off;
}

void *mime_vm_phys_write(MimeVm *vm, uint64_t pa, uint64_t len)
{
  if (mime_hv_is_gpa_protected(vm, pa, len))
    return nullptr;
#ifdef __linux__
  if (__atomic_load_n(&vm->hv_hypercall_trap_active, __ATOMIC_ACQUIRE)) {
    uint64_t hv_gpa =
        __atomic_load_n(&vm->hv_hypercall_gpa, __ATOMIC_ACQUIRE);
    if (hv_gpa && len && pa < hv_gpa + MIME_PAGE_SIZE && pa + len > hv_gpa)
      return nullptr;
  }
  if (mime_vm_is_exec_trap_gpa(vm, pa, len))
    return nullptr;
#endif
  return mime_vm_phys(vm, pa, len);
}

uint64_t mime_unix_to_filetime(struct timespec ts)
{
    return ((uint64_t)ts.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)ts.tv_nsec / 100;
}

/* parses machine.ini GUID text, such as 32C7-..., into 16 bytes in text order. */
static void parse_uuid(const char *text, uint8_t out[16])
{
    memset(out, 0, 16);
    uint32_t words[6] = {};
    if (sscanf(text, "%8x-%4x-%4x-%4x-%4x%8x", &words[0], &words[1], &words[2], &words[3], &words[4],
               &words[5]) == 6) {
        for (int i = 0; i < 4; i++)
            out[i] = (uint8_t)(words[0] >> (24 - 8 * i));
        for (int i = 0; i < 2; i++)
            out[4 + i] = (uint8_t)(words[1] >> (8 - 8 * i));
        for (int i = 0; i < 2; i++)
            out[6 + i] = (uint8_t)(words[2] >> (8 - 8 * i));
        for (int i = 0; i < 2; i++)
            out[8 + i] = (uint8_t)(words[3] >> (8 - 8 * i));
        for (int i = 0; i < 2; i++)
            out[10 + i] = (uint8_t)(words[4] >> (8 - 8 * i));
        for (int i = 0; i < 4; i++)
            out[12 + i] = (uint8_t)(words[5] >> (24 - 8 * i));
    }
}

static bool smbios_uuid_valid(const uint8_t raw[16])
{
    bool all_zero = true, all_ff = true;
    for (int i = 0; i < 16; i++) {
        if (raw[i] != 0x00)
            all_zero = false;
        if (raw[i] != 0xFF)
            all_ff = false;
    }
    return !all_zero && !all_ff;
}

static const char *smbios_str(const uint8_t *strings, const uint8_t *end, uint8_t idx)
{
    if (!idx)
        return nullptr;
    const uint8_t *p = strings;
    for (uint8_t cur = 1; p < end && *p; cur++) {
        const uint8_t *s = p;
        while (p < end && *p)
            p++;
        if (p >= end)
            return nullptr;
        if (cur == idx)
            return (const char *)s;
        p++;
    }
    return nullptr;
}

/* extracts real host Type 1 UUID (in text byte order) and serial from captured SMBIOS DMI. */
static void smbios_type1_identity(const MimeFirmware *fw, uint8_t uuid_out[16], bool *has_uuid, char *serial_out,
                                  size_t serial_size)
{
    *has_uuid = false;
    if (!fw || fw->magic != MIME_FIRMWARE_MAGIC || fw->smbios_length <= sizeof(MimeFirmwareSmbios))
        return;
    const uint8_t *raw = (const uint8_t *)fw + fw->smbios_offset;
    const MimeFirmwareSmbios *hdr = (const MimeFirmwareSmbios *)raw;
    const uint8_t *p = raw + sizeof(*hdr);
    uint32_t dmi_len = hdr->length;
    if (sizeof(*hdr) + dmi_len > fw->smbios_length)
        dmi_len = fw->smbios_length - (uint32_t)sizeof(*hdr);
    const uint8_t *end = p + dmi_len;
    while (p + 4 <= end) {
        uint8_t type = p[0], len = p[1];
        if (len < 4 || p + len > end)
            break;
        const uint8_t *strings = p + len;
        const uint8_t *next = strings;
        while (next + 1 < end && (next[0] != 0 || next[1] != 0))
            next++;
        const uint8_t *str_end = next + 1 < end ? next + 2 : end;
        if (type == 1) {
            if (len >= 24 && smbios_uuid_valid(p + 8)) {
                const uint8_t *u = p + 8;
                /* SMBIOS 2.6+ stores time_low/mid/hi little-endian; boot->system_uuid is text order. */
                uuid_out[0] = u[3];
                uuid_out[1] = u[2];
                uuid_out[2] = u[1];
                uuid_out[3] = u[0];
                uuid_out[4] = u[5];
                uuid_out[5] = u[4];
                uuid_out[6] = u[7];
                uuid_out[7] = u[6];
                memcpy(uuid_out + 8, u + 8, 8);
                *has_uuid = true;
            }
            if (len >= 8) {
                const char *ser = smbios_str(strings, str_end, p[7]);
                if (ser && ser[0])
                    mime_strlcpy(serial_out, ser, serial_size);
            }
            break;
        }
        if (type == 127)
            break;
        p = str_end;
    }
}

/*
 * the boot manager's record, state/boot-status: "pending" from the start of a boot until the guest accepts it or
 * powers off, "driver <key>" while a driver programs installed starts. a boot that a driver broke leaves its key there,
 * which goes to state/boot-blocked for the kernel to leave that driver out from then on, as startup repair disables
 * it; an update of the driver gives it another key.
 */
static void boot_record(MimeVm *vm, const char *name, char *path, size_t size)
{
    mime_path_join(path, size, vm->paths->state, name);
}

static void boot_status(MimeVm *vm)
{
    char path[MIME_PATH_MAX], blocked_path[MIME_PATH_MAX];
    boot_record(vm, "boot-status", path, sizeof(path));
    boot_record(vm, "boot-blocked", blocked_path, sizeof(blocked_path));
    size_t size = 0, blocked_size = 0;
    char *text = mime_read_file(path, &size);
    char *blocked = mime_read_file(blocked_path, &blocked_size);
    vm->boot->last_boot_failed = text && ((size >= 7 && !memcmp(text, "pending", 7)) || (size > 7 && !memcmp(text, "driver ", 7)));
    if (text && size > 7 && !memcmp(text, "driver ", 7)) {
        char *grown = realloc(blocked, blocked_size + size - 7 + 2);
        if (grown) {
            blocked = grown;
            memcpy(blocked + blocked_size, text + 7, size - 7);
            blocked_size += size - 7;
            blocked[blocked_size++] = '\n';
            mime_write_file(blocked_path, blocked, blocked_size);
        }
        /* that driver is left out now, so the boot need not lose the others. */
        vm->boot->last_boot_failed = 0;
    }
    if (blocked) {
        size_t keep = blocked_size < sizeof(vm->boot->blocked_drivers) - 1 ? blocked_size : sizeof(vm->boot->blocked_drivers) - 1;
        memcpy(vm->boot->blocked_drivers, blocked, keep);
        vm->boot->blocked_drivers[keep] = 0;
    }
    free(text);
    free(blocked);
    mime_write_file(path, "pending", 7);
}

void mime_vm_boot_status(MimeVm *vm, uint64_t what, const char *key, size_t length)
{
    char path[MIME_PATH_MAX];
    boot_record(vm, "boot-status", path, sizeof(path));
    if (what == MIME_BOOT_ACCEPTED) {
        mime_write_file(path, "accepted", 8);
    } else if (what == MIME_BOOT_DRIVER_DONE) {
        mime_write_file(path, "pending", 7);
    } else if (what == MIME_BOOT_DRIVER_START && key && length && length < 256 && !memchr(key, '\n', length)) {
        char text[264] = "driver ";
        memcpy(text + 7, key, length);
        mime_write_file(path, text, 7 + length);
    }
}

extern void mime_firmware_normalize_connector(const char *src, char *dst,
                                              size_t cap);
extern uint32_t mime_firmware_sanitize_edid(uint8_t raw[MIME_EDID_MAX],
                                            size_t length);
extern size_t mime_firmware_sanitize_wbcl(uint8_t *buf, size_t len, size_t cap);

static void apply_firmware_wbcl(MimeVm *vm)
{
  MimeBootInfo *boot = vm->boot;
  if (!boot->firmware_phys || boot->firmware_size < sizeof(MimeFirmware))
    return;
  MimeFirmware *fw = (MimeFirmware *)(vm->ram + MIME_LAYOUT_FIRMWARE);
  if (fw->magic != MIME_FIRMWARE_MAGIC || !fw->wbcl_length)
    return;
  if ((uint64_t)fw->wbcl_offset + fw->wbcl_length > boot->firmware_size)
    return;
  uint32_t keep = fw->wbcl_length;
  if (keep > MIME_LAYOUT_WBCL_MAX)
    keep = (uint32_t)MIME_LAYOUT_WBCL_MAX;
  memcpy(vm->ram + MIME_LAYOUT_WBCL, (const uint8_t *)fw + fw->wbcl_offset,
         keep);
  memset((uint8_t *)fw + fw->wbcl_offset, 0, fw->wbcl_length);
  fw->wbcl_offset = 0;
  fw->wbcl_length = 0;
  size_t clean = mime_firmware_sanitize_wbcl(vm->ram + MIME_LAYOUT_WBCL, keep,
                                             MIME_LAYOUT_WBCL_MAX);
  if (clean) {
    boot->tpm_wbcl_phys = MIME_RAM_BASE + MIME_LAYOUT_WBCL;
    boot->tpm_wbcl_size = (uint32_t)clean;
  }
}

static void apply_firmware_smart(MimeVm *vm, MimeBootDrive *drive)
{
  MimeBootInfo *boot = vm->boot;
  if (!boot->firmware_phys || boot->firmware_size < sizeof(MimeFirmware))
    return;
  const MimeFirmware *fw =
      (const MimeFirmware *)(vm->ram + MIME_LAYOUT_FIRMWARE);
  if (fw->magic != MIME_FIRMWARE_MAGIC ||
      fw->smart_length < sizeof(MimeFirmwareSmarts))
    return;
  if ((uint64_t)fw->smart_offset + fw->smart_length > boot->firmware_size)
    return;
  const MimeFirmwareSmarts *list =
      (const MimeFirmwareSmarts *)((const uint8_t *)fw + fw->smart_offset);
  uint32_t max_entries =
      (fw->smart_length - (uint32_t)sizeof(MimeFirmwareSmarts)) /
      (uint32_t)sizeof(MimeFirmwareSmartEntry);
  uint32_t count = list->count < max_entries ? list->count : max_entries;
  const MimeFirmwareSmartEntry *pick = nullptr;
  for (uint32_t i = 0; i < count; i++) {
    const MimeFirmwareSmartEntry *e = &list->entries[i];
    if (!e->valid)
      continue;
    if (drive->serial[0] && e->serial[0] &&
        strcmp(drive->serial, e->serial) == 0) {
      pick = e;
      break;
    }
    if (!pick && drive->model[0] && e->model[0] &&
        strcmp(drive->model, e->model) == 0)
      pick = e;
  }
  if (!pick && count == 1u && list->entries[0].valid &&
      (!drive->serial[0] && !drive->model[0])) {
    pick = &list->entries[0];
  }
  if (!pick)
    return;
  drive->smart_valid = 1;
  drive->smart_critical_warning = pick->critical_warning;
  drive->smart_avail_spare = pick->avail_spare;
  drive->smart_avail_spare_thresh = pick->avail_spare_thresh;
  drive->smart_percentage_used = pick->percentage_used;
  drive->smart_data_units_read = pick->data_units_read;
  drive->smart_data_units_written = pick->data_units_written;
  drive->smart_host_reads = pick->host_reads;
  drive->smart_host_writes = pick->host_writes;
  drive->smart_power_cycles = pick->power_cycles;
  drive->smart_power_on_hours = pick->power_on_hours;
  drive->smart_unsafe_shutdowns = pick->unsafe_shutdowns;
  drive->smart_media_errors = pick->media_errors;
  drive->smart_err_log_entries = pick->err_log_entries;
  drive->smart_temp_kelvin = pick->temp_kelvin;
  memcpy(drive->smart_temp_sensors, pick->temp_sensors,
         sizeof(drive->smart_temp_sensors));
  if (!drive->temp_kelvin && pick->temp_kelvin)
    drive->temp_kelvin = pick->temp_kelvin;
}

#ifdef __linux__
static bool hid_is_virtual_vid(unsigned int vid)
{
  switch (vid) {
    case 0x0000u:
    case 0x0627u:
    case 0x0E0Fu:
    case 0x15ADu:
    case 0x1AF4u:
    case 0x1D6Bu:
    case 0x80EEu:
    case 0xFFFFu:
      return true;
    default:
      return false;
  }
}

static bool hid_name_contains_ci(const char *hay, const char *needle)
{
  size_t nlen = strlen(needle);
  size_t hlen = strlen(hay);
  if (!nlen || nlen > hlen)
    return false;
  for (size_t i = 0; i + nlen <= hlen; i++) {
    size_t j = 0;
    while (j < nlen &&
           tolower((unsigned char)hay[i + j]) ==
             tolower((unsigned char)needle[j]))
      j++;
    if (j == nlen)
      return true;
  }
  return false;
}

static bool host_is_mobile_chassis(void)
{
  FILE *f = fopen("/sys/class/dmi/id/chassis_type", "r");
  if (!f) {
    return false;
  }
  unsigned int t = 0;
  bool ok = fscanf(f, "%u", &t) == 1;
  fclose(f);
  if (!ok) {
    return false;
  }
  switch (t) {
    case 8:
    case 9:
    case 10:
    case 11:
    case 14:
    case 30:
    case 31:
    case 32:
      return true;
    default:
      return false;
  }
}

static bool hid_name_is_rejected(const char *name, bool allow_i8042)
{
  static const char *const bad[] = {
    "qemu", "virtio", "vmware", "vbox", "virtualbox", "kvm", "xen",
    "hyper-v", "bochs", "linux", "evdev", "uinput", "ydotool", "xdotool",
    "wayland", "xwayland", "libinput", "synergy", "barrier", "input-leap",
    "deskflow", "sunshine", "moonlight", "parsec", "spice", "vdagent",
    "pc speaker", "power button", "sleep button", "video bus", "lid switch",
    "acpi", "virtual", "dummy", "fake",
  };
  static const char *const ps2_bad[] = {
    "at translated", "ps/2", "i8042",
  };
  if (!name || !name[0])
    return false;
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    if (hid_name_contains_ci(name, bad[i]))
      return true;
  }
  if (!allow_i8042) {
    for (size_t i = 0; i < sizeof(ps2_bad) / sizeof(ps2_bad[0]); i++) {
      if (hid_name_contains_ci(name, ps2_bad[i]))
        return true;
    }
  }
  return false;
}

static bool hid_read_trim(const char *path, char *out, size_t cap)
{
  FILE *f = fopen(path, "r");
  if (!f) {
    return false;
  }
  bool ok = fgets(out, (int)cap, f) != nullptr;
  fclose(f);
  if (!ok) {
    out[0] = 0;
    return false;
  }
  out[strcspn(out, "\r\n")] = 0;
  return out[0] != 0;
}
#endif

static void load_host_hid(MimeBootInfo *boot)
{
  memset(&boot->hid_kbd, 0, sizeof(boot->hid_kbd));
  memset(&boot->hid_mou, 0, sizeof(boot->hid_mou));
  memset(boot->hids, 0, sizeof(boot->hids));
  boot->hid_count = 0;
  boot->hid_kbd.bus = MIME_HID_BUS_USB;
  boot->hid_kbd.vendor_id = 0x045Eu;
  boot->hid_kbd.product_id = 0x0750u;
  boot->hid_kbd.flags = MIME_HID_FLAG_KEYBOARD;
  mime_strlcpy(boot->hid_kbd.name, "USB Keyboard", sizeof(boot->hid_kbd.name));
  boot->hid_mou.bus = MIME_HID_BUS_USB;
  boot->hid_mou.vendor_id = 0x045Eu;
  boot->hid_mou.product_id = 0x00CBu;
  boot->hid_mou.flags = MIME_HID_FLAG_MOUSE;
  mime_strlcpy(boot->hid_mou.name, "USB Optical Mouse",
               sizeof(boot->hid_mou.name));
#ifdef __linux__
  bool is_mobile = host_is_mobile_chassis();
  int kbd_prio = 0, mou_prio = 0;
  DIR *dir = opendir("/sys/bus/hid/devices");
  if (dir) {
    struct dirent *entry;
    while ((entry = readdir(dir))) {
      unsigned int bus = 0, vid = 0, pid = 0;
      if (sscanf(entry->d_name, "%4x:%4x:%4x.", &bus, &vid, &pid) != 3)
        continue;
      if (!vid || !pid || hid_is_virtual_vid(vid))
        continue;
      if (bus != MIME_HID_BUS_USB && bus != MIME_HID_BUS_BLUETOOTH &&
          bus != MIME_HID_BUS_I2C)
        continue;
      int prio = bus == MIME_HID_BUS_USB ? 3
                 : (bus == MIME_HID_BUS_I2C ? 2 : 1);
      char hid_name[64] = {};
      char hid_serial[32] = {};
      char uevent_path[256];
      snprintf(uevent_path, sizeof(uevent_path),
               "/sys/bus/hid/devices/%s/uevent", entry->d_name);
      FILE *uf = fopen(uevent_path, "r");
      if (uf) {
        char line[256];
        while (fgets(line, sizeof(line), uf)) {
          line[strcspn(line, "\r\n")] = 0;
          if (strncmp(line, "HID_NAME=", 9) == 0) {
            mime_strlcpy(hid_name, line + 9, sizeof(hid_name));
          }
          else if (strncmp(line, "HID_UNIQ=", 9) == 0 && line[9]) {
            mime_strlcpy(hid_serial, line + 9, sizeof(hid_serial));
          }
        }
        fclose(uf);
      }
      if (!hid_serial[0] && bus == MIME_HID_BUS_USB) {
        char spath[280];
        snprintf(spath, sizeof(spath),
                 "/sys/bus/hid/devices/%s/../../serial", entry->d_name);
        hid_read_trim(spath, hid_serial, sizeof(hid_serial));
      }
      if (hid_name_is_rejected(hid_name, false))
        continue;
      char input_dir[256];
      snprintf(input_dir, sizeof(input_dir), "/sys/bus/hid/devices/%s/input",
               entry->d_name);
      DIR *idir = opendir(input_dir);
      if (!idir)
        continue;
      bool is_kbd = false, is_mou = false, is_tpad = false;
      struct dirent *ient;
      while ((ient = readdir(idir))) {
        if (strncmp(ient->d_name, "input", 5) != 0)
          continue;
        char cap_path[320], buf[256];
        snprintf(cap_path, sizeof(cap_path), "%s/%s/capabilities/rel",
                 input_dir, ient->d_name);
        FILE *rf = fopen(cap_path, "r");
        if (rf) {
          if (fgets(buf, sizeof(buf), rf)) {
            unsigned long long rel = strtoull(buf, nullptr, 16);
            if ((rel & 0x3ull) == 0x3ull)
              is_mou = true;
          }
          fclose(rf);
        }
        snprintf(cap_path, sizeof(cap_path), "%s/%s/capabilities/abs",
                 input_dir, ient->d_name);
        FILE *af = fopen(cap_path, "r");
        if (af) {
          if (fgets(buf, sizeof(buf), af)) {
            char *last = buf;
            for (char *p = buf; *p; p++) {
              if (*p == ' ' && p[1] && p[1] != '\n')
                last = p + 1;
            }
            unsigned long long abs_bits = strtoull(last, nullptr, 16);
            if ((abs_bits & 0x3ull) == 0x3ull &&
                (bus == MIME_HID_BUS_I2C ||
                 hid_name_contains_ci(hid_name, "touchpad") ||
                 hid_name_contains_ci(hid_name, "trackpad") ||
                 hid_name_contains_ci(hid_name, "synaptics") ||
                 hid_name_contains_ci(hid_name, "elan"))) {
              is_mou = true;
              is_tpad = true;
            }
          }
          fclose(af);
        }
        snprintf(cap_path, sizeof(cap_path), "%s/%s/capabilities/key",
                 input_dir, ient->d_name);
        FILE *kf = fopen(cap_path, "r");
        if (kf) {
          if (fgets(buf, sizeof(buf), kf)) {
            char *last = buf;
            for (char *p = buf; *p; p++)
              if (*p == ' ' && p[1] && p[1] != '\n')
                last = p + 1;
            unsigned long long keys = strtoull(last, nullptr, 16);
            if ((keys & 0x7FFFFFFEull) == 0x7FFFFFFEull)
              is_kbd = true;
          }
          fclose(kf);
        }
      }
      closedir(idir);
      if (!is_kbd && !is_mou)
        continue;
      uint8_t flags = (is_kbd ? MIME_HID_FLAG_KEYBOARD : 0u) |
                      (is_mou ? MIME_HID_FLAG_MOUSE : 0u) |
                      (is_tpad ? MIME_HID_FLAG_TOUCHPAD : 0u);
      if (boot->hid_count < MIME_BOOT_HIDS) {
        MimeBootHid *dst = &boot->hids[boot->hid_count++];
        memset(dst, 0, sizeof(*dst));
        dst->bus = (uint16_t)bus;
        dst->vendor_id = (uint16_t)vid;
        dst->product_id = (uint16_t)pid;
        dst->present = 1;
        dst->flags = flags;
        if (hid_name[0])
          mime_strlcpy(dst->name, hid_name, sizeof(dst->name));
        if (hid_serial[0])
          mime_strlcpy(dst->serial, hid_serial, sizeof(dst->serial));
      }
      if (is_kbd && prio > kbd_prio) {
        boot->hid_kbd.bus = (uint16_t)bus;
        boot->hid_kbd.vendor_id = (uint16_t)vid;
        boot->hid_kbd.product_id = (uint16_t)pid;
        boot->hid_kbd.present = 1;
        boot->hid_kbd.flags = flags;
        if (hid_name[0])
          mime_strlcpy(boot->hid_kbd.name, hid_name, sizeof(boot->hid_kbd.name));
        mime_strlcpy(boot->hid_kbd.serial, hid_serial,
                     sizeof(boot->hid_kbd.serial));
        kbd_prio = prio;
      }
      if (is_mou && prio > mou_prio) {
        boot->hid_mou.bus = (uint16_t)bus;
        boot->hid_mou.vendor_id = (uint16_t)vid;
        boot->hid_mou.product_id = (uint16_t)pid;
        boot->hid_mou.present = 1;
        boot->hid_mou.flags = flags;
        if (hid_name[0])
          mime_strlcpy(boot->hid_mou.name, hid_name, sizeof(boot->hid_mou.name));
        mime_strlcpy(boot->hid_mou.serial, hid_serial,
                     sizeof(boot->hid_mou.serial));
        mou_prio = prio;
      }
    }
    closedir(dir);
  }
  if (is_mobile) {
    DIR *cdir = opendir("/sys/class/input");
    if (cdir) {
      struct dirent *ce;
      while ((ce = readdir(cdir))) {
        if (strncmp(ce->d_name, "input", 5) != 0)
          continue;
        char path[256], buf[256];
        snprintf(path, sizeof(path), "/sys/class/input/%s/id/bustype",
                 ce->d_name);
        if (!hid_read_trim(path, buf, sizeof(buf)))
          continue;
        unsigned int bus = (unsigned int)strtoul(buf, nullptr, 16);
        if (bus != MIME_HID_BUS_I8042)
          continue;
        snprintf(path, sizeof(path), "/sys/class/input/%s/capabilities/key",
                 ce->d_name);
        if (!hid_read_trim(path, buf, sizeof(buf)))
          continue;
        char *last = buf;
        for (char *p = buf; *p; p++) {
          if (*p == ' ' && p[1])
            last = p + 1;
        }
        unsigned long long keys = strtoull(last, nullptr, 16);
        if ((keys & 0x7FFFFFFEull) != 0x7FFFFFFEull)
          continue;
        char iname[64] = {};
        snprintf(path, sizeof(path), "/sys/class/input/%s/name", ce->d_name);
        hid_read_trim(path, iname, sizeof(iname));
        if (hid_name_is_rejected(iname, true))
          continue;
        unsigned int vid = 0x0001u, pid = 0x0001u;
        snprintf(path, sizeof(path), "/sys/class/input/%s/id/vendor",
                 ce->d_name);
        if (hid_read_trim(path, buf, sizeof(buf)))
          vid = (unsigned int)strtoul(buf, nullptr, 16);
        snprintf(path, sizeof(path), "/sys/class/input/%s/id/product",
                 ce->d_name);
        if (hid_read_trim(path, buf, sizeof(buf)))
          pid = (unsigned int)strtoul(buf, nullptr, 16);
        if (boot->hid_count < MIME_BOOT_HIDS) {
          MimeBootHid *dst = &boot->hids[boot->hid_count++];
          memset(dst, 0, sizeof(*dst));
          dst->bus = MIME_HID_BUS_I8042;
          dst->vendor_id = (uint16_t)vid;
          dst->product_id = (uint16_t)pid;
          dst->present = 1;
          dst->flags = MIME_HID_FLAG_KEYBOARD;
          mime_strlcpy(dst->name, iname[0] ? iname : "Standard PS/2 Keyboard",
                       sizeof(dst->name));
        }
        if (!boot->hid_kbd.present) {
          boot->hid_kbd.bus = MIME_HID_BUS_I8042;
          boot->hid_kbd.vendor_id = (uint16_t)vid;
          boot->hid_kbd.product_id = (uint16_t)pid;
          boot->hid_kbd.present = 1;
          boot->hid_kbd.flags = MIME_HID_FLAG_KEYBOARD;
          mime_strlcpy(boot->hid_kbd.name,
                       iname[0] ? iname : "Standard PS/2 Keyboard",
                       sizeof(boot->hid_kbd.name));
          boot->hid_kbd.serial[0] = 0;
        }
        break;
      }
      closedir(cdir);
    }
  }
#endif
}

static void fill_identity(MimeVm *vm)
{
    MimeBootInfo *boot = vm->boot;
    MimeIdentity id;
    mime_identity_load(vm->paths, &id);
    mime_strlcpy(boot->computer_name, id.computer_name, sizeof(boot->computer_name));
    mime_strlcpy(boot->user_name, id.user_name, sizeof(boot->user_name));
    memcpy(boot->user_sid, id.sid, sizeof(boot->user_sid));
    boot->volume_serial = id.volume_serial;
    boot->install_filetime = id.install_filetime;
    const MimeHardwareProfile *hw = mime_hardware_profile();
    mime_strlcpy(boot->cpu_name, hw->cpu_name, sizeof(boot->cpu_name));
    boot->cpu_mhz = hw->cpu_mhz;
    boot->cpu_platform = mime_host_platform();
    boot->cpu_midr = hw->cpu_midr;
    mime_strlcpy(boot->system_manufacturer, hw->manufacturer, sizeof(boot->system_manufacturer));
    mime_strlcpy(boot->system_product, hw->product, sizeof(boot->system_product));
    mime_strlcpy(boot->system_family, hw->family, sizeof(boot->system_family));
    mime_strlcpy(boot->system_sku, hw->sku, sizeof(boot->system_sku));
    mime_strlcpy(boot->bios_vendor, hw->bios_vendor, sizeof(boot->bios_vendor));
    mime_strlcpy(boot->bios_version, hw->bios_version, sizeof(boot->bios_version));
    mime_strlcpy(boot->bios_date, hw->bios_date, sizeof(boot->bios_date));
    mime_strlcpy(boot->system_serial, id.machine_serial, sizeof(boot->system_serial));
    parse_uuid(id.machine_uuid, boot->system_uuid);
#if defined(__x86_64__)
    if (boot->firmware_phys) {
        uint8_t smbios_uuid[16] = {};
        bool has_uuid = false;
        smbios_type1_identity((const MimeFirmware *)(vm->ram + MIME_LAYOUT_FIRMWARE), smbios_uuid, &has_uuid,
                              boot->system_serial, sizeof(boot->system_serial));
        if (has_uuid)
            memcpy(boot->system_uuid, smbios_uuid, 16);
    }
#endif
    mime_host_drive_info(vm->paths->drive_c, &boot->drive);
    if (!boot->drive.model[0] && !boot->drive.size_bytes)
      mime_host_drive_info(nullptr, &boot->drive);
    apply_firmware_smart(vm, &boot->drive);
    mime_host_sb_vars(vm->ram, MIME_RAM_BASE, boot->sb_vars);
    apply_firmware_wbcl(vm);
    if (!boot->tpm_wbcl_size) {
      mime_host_tpm_wbcl(vm->ram, MIME_RAM_BASE, boot);
      if (boot->tpm_wbcl_size) {
        size_t clean = mime_firmware_sanitize_wbcl(vm->ram + MIME_LAYOUT_WBCL,
                                                   boot->tpm_wbcl_size,
                                                   MIME_LAYOUT_WBCL_MAX);
        boot->tpm_wbcl_size = (uint32_t)clean;
        if (!clean)
          boot->tpm_wbcl_phys = 0;
      }
    }
    mime_host_uefi_state(boot);
    load_host_hid(boot);
#if defined(__x86_64__)
    /* an arm64 machine shows the reference machine's adreno instead. */
    boot->rom_hardware = mime_gpu_inventory(vm->paths, boot);
#endif

    /* MIME_LOCALE overrides the installation language for one run. */
    MimeLocale locale;
    const char *forced = getenv("MIME_LOCALE");
    if (!(forced && forced[0] && mime_locale_find(forced, &locale)) && !mime_locale_find(id.locale, &locale))
        mime_locale_find("en-US", &locale);
    boot->locale_lcid = locale.lcid;
    boot->ansi_code_page = locale.ansi_code_page;
    boot->oem_code_page = locale.oem_code_page;
    mime_strlcpy(boot->locale_name, locale.name, sizeof(boot->locale_name));
}

#if defined(__linux__) && defined(__x86_64__)
static size_t drm_read_file(const char *path, uint8_t *out, size_t cap) {
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return 0;
  size_t total = 0;
  ssize_t got;
  while (total < cap && (got = read(fd, out + total, cap - total)) > 0)
    total += (size_t)got;
  close(fd);
  return total;
}

static void load_host_drm_edids(MimeBootInfo *boot) {
  DIR *dir = opendir("/sys/class/drm");
  if (!dir)
    return;
  struct dirent *entry;
  while (boot->monitor_edid_count < MIME_BOOT_EDIDS &&
         (entry = readdir(dir))) {
    if (strncmp(entry->d_name, "card", 4) != 0)
      continue;
    const char *dash = strchr(entry->d_name, '-');
    if (!dash || !dash[1])
      continue;
    char path[160], status[32] = {};
    snprintf(path, sizeof(path), "/sys/class/drm/%s/status", entry->d_name);
    size_t slen = drm_read_file(path, (uint8_t *)status, sizeof(status) - 1);
    if (slen) {
      status[slen] = 0;
      if (strncmp(status, "connected", 9) != 0)
        continue;
    }
    snprintf(path, sizeof(path), "/sys/class/drm/%s/edid", entry->d_name);
    uint8_t raw[MIME_EDID_MAX] = {};
    size_t len = drm_read_file(path, raw, sizeof(raw));
    uint32_t keep = mime_firmware_sanitize_edid(raw, len);
    if (!keep)
      continue;
    MimeBootEdid *dst = &boot->monitor_edids[boot->monitor_edid_count++];
    memset(dst, 0, sizeof(*dst));
    mime_firmware_normalize_connector(dash + 1, dst->connector,
                                      sizeof(dst->connector));
    dst->size = keep;
    memcpy(dst->data, raw, keep);
  }
  closedir(dir);
  if (!boot->monitor_edid_size && boot->monitor_edid_count) {
    memcpy(boot->monitor_edid, boot->monitor_edids[0].data,
           boot->monitor_edids[0].size);
    boot->monitor_edid_size = boot->monitor_edids[0].size;
  }
}

static void madt_fix_checksum(uint8_t *tbl, uint32_t len) {
  if (len < 36u)
    return;
  tbl[9] = 0;
  uint8_t sum = 0;
  for (uint32_t i = 0; i < len; i++)
    sum = (uint8_t)(sum + tbl[i]);
  tbl[9] = (uint8_t)(0u - sum);
}

static void xsdt_repoint(MimeFirmware *fw, uint8_t *fw_ram, size_t fw_size,
                         uint64_t old_pa, uint64_t new_pa) {
  for (uint32_t i = 0; i < fw->count; i++) {
    const MimeFirmwareTable *t = &fw->tables[i];
    if (t->signature != 0x54445358u || t->length < 36u ||
        (size_t)t->offset + t->length > fw_size)
      continue;
    uint8_t *xsdt = fw_ram + t->offset;
    for (uint32_t pos = 36u; pos + 8u <= t->length; pos += 8u) {
      uint64_t pa = 0;
      memcpy(&pa, xsdt + pos, sizeof(pa));
      if (pa == old_pa)
        memcpy(xsdt + pos, &new_pa, sizeof(new_pa));
    }
    madt_fix_checksum(xsdt, t->length);
  }
}

static void read_host_apic_ids(
  const MimeVm *vm, uint32_t *host_apics, bool *have_host_apics)
{
  FILE *f = fopen("/proc/cpuinfo", "r");
  if (!f) {
    return;
  }
  char line[256];
  int cur_cpu = -1;
  bool got_apic = false;
  while (fgets(line, sizeof(line), f)) {
    unsigned val = 0;
    if (sscanf(line, "processor : %u", &val) == 1) {
      cur_cpu = (int)val;
      got_apic = false;
      continue;
    }
    if (cur_cpu < 0) {
      continue;
    }
    bool is_apic = sscanf(line, "apicid : %u", &val) == 1;
    if (!is_apic && !got_apic) {
      is_apic = sscanf(line, "initial apicid : %u", &val) == 1;
    }
    if (!is_apic) {
      continue;
    }
    got_apic = true;
    for (uint32_t k = 0; k < vm->vcpu_count; k++) {
      if (vm->vcpus[k].host_cpu == (uint32_t)cur_cpu) {
        host_apics[k] = val;
        have_host_apics[k] = true;
      }
    }
  }
  fclose(f);
}

static void patch_srat_table(const MimeVm *vm, MimeFirmware *fw,
                             uint8_t *fw_ram, size_t *fw_size_io)
{
  size_t fw_size = *fw_size_io;
  uint32_t vcpus = vm->vcpu_count;
  if (!vcpus)
    return;

  uint32_t max_node = 0;
  for (uint32_t k = 0; k < vcpus; k++) {
    if (vm->vcpus[k].node_id > max_node)
      max_node = vm->vcpus[k].node_id;
  }
  uint32_t node_count = max_node + 1u;

  for (uint32_t i = 0; i < fw->count; i++) {
    MimeFirmwareTable *t = &fw->tables[i];
    if (t->signature != 0x54415253u || t->length < 48u ||
        (size_t)t->offset + t->length > fw_size)
      continue;
    uint8_t *tbl = fw_ram + t->offset;
    uint32_t old_len = t->length;

    size_t other_bytes = 0;
    uint32_t pos = 48u;
    while (pos + 2u <= old_len) {
      uint8_t type = tbl[pos];
      uint8_t rlen = tbl[pos + 1u];
      if (rlen < 2u || pos + rlen > old_len)
        break;
      if (type != 0u && type != 1u && type != 2u)
        other_bytes += rlen;
      pos += rlen;
    }

    size_t cpu_bytes = 0;
    for (uint32_t k = 0; k < vcpus; k++)
      cpu_bytes += vm->vcpus[k].apic_id < 255u ? 16u : 24u;
    size_t mem_bytes = (size_t)node_count * 40u;
    size_t new_len = 48u + cpu_bytes + mem_bytes + other_bytes;
    uint8_t *rebuilt = calloc(1, new_len);
    if (!rebuilt)
      return;

    memcpy(rebuilt, tbl, 48u);
    size_t out_pos = 48u;
    for (uint32_t k = 0; k < vcpus; k++) {
      uint32_t apic_id = vm->vcpus[k].apic_id;
      uint32_t node = vm->vcpus[k].node_id;
      uint32_t flags = 1u;
      if (apic_id < 255u) {
        rebuilt[out_pos] = 0u;
        rebuilt[out_pos + 1u] = 16u;
        rebuilt[out_pos + 2u] = (uint8_t)(node & 0xFFu);
        rebuilt[out_pos + 3u] = (uint8_t)apic_id;
        memcpy(rebuilt + out_pos + 4u, &flags, sizeof(flags));
        rebuilt[out_pos + 9u] = (uint8_t)((node >> 8) & 0xFFu);
        rebuilt[out_pos + 10u] = (uint8_t)((node >> 16) & 0xFFu);
        rebuilt[out_pos + 11u] = (uint8_t)((node >> 24) & 0xFFu);
        out_pos += 16u;
      }
      else {
        rebuilt[out_pos] = 2u;
        rebuilt[out_pos + 1u] = 24u;
        memcpy(rebuilt + out_pos + 4u, &node, sizeof(node));
        memcpy(rebuilt + out_pos + 8u, &apic_id, sizeof(apic_id));
        memcpy(rebuilt + out_pos + 12u, &flags, sizeof(flags));
        out_pos += 24u;
      }
    }

    uint64_t total_ram = vm->phys_ram_size ? vm->phys_ram_size : vm->ram_size;
    uint64_t chunk = MIME_ALIGN_DOWN(total_ram / node_count, 2ull << 20);
    if (!chunk)
      chunk = total_ram;
    uint64_t cur_base = MIME_RAM_BASE;
    uint64_t rem = total_ram;
    for (uint32_t n = 0; n < node_count; n++) {
      uint64_t sz = (n + 1u == node_count || chunk > rem) ? rem : chunk;
      uint32_t flags = 1u;
      rebuilt[out_pos] = 1u;
      rebuilt[out_pos + 1u] = 40u;
      memcpy(rebuilt + out_pos + 2u, &n, sizeof(n));
      uint32_t blo = (uint32_t)cur_base;
      uint32_t bhi = (uint32_t)(cur_base >> 32);
      uint32_t llo = (uint32_t)sz;
      uint32_t lhi = (uint32_t)(sz >> 32);
      memcpy(rebuilt + out_pos + 8u, &blo, sizeof(blo));
      memcpy(rebuilt + out_pos + 12u, &bhi, sizeof(bhi));
      memcpy(rebuilt + out_pos + 16u, &llo, sizeof(llo));
      memcpy(rebuilt + out_pos + 20u, &lhi, sizeof(lhi));
      memcpy(rebuilt + out_pos + 28u, &flags, sizeof(flags));
      out_pos += 40u;
      cur_base += sz;
      rem -= sz;
    }

    pos = 48u;
    while (pos + 2u <= old_len) {
      uint8_t type = tbl[pos];
      uint8_t rlen = tbl[pos + 1u];
      if (rlen < 2u || pos + rlen > old_len)
        break;
      if (type != 0u && type != 1u && type != 2u) {
        memcpy(rebuilt + out_pos, tbl + pos, rlen);
        out_pos += rlen;
      }
      pos += rlen;
    }

    uint32_t final_len = (uint32_t)out_pos;
    memcpy(rebuilt + 4u, &final_len, sizeof(final_len));
    madt_fix_checksum(rebuilt, final_len);

    if (final_len <= old_len) {
      memcpy(tbl, rebuilt, final_len);
      if (final_len < old_len)
        memset(tbl + final_len, 0, old_len - final_len);
      t->length = final_len;
    }
    else {
      size_t aligned = (fw_size + 15u) & ~(size_t)15u;
      if (aligned <= MIME_FIRMWARE_MAX &&
          final_len <= MIME_FIRMWARE_MAX - aligned) {
        uint64_t old_pa = MIME_FIRMWARE_PHYS_BASE + t->offset;
        uint64_t new_pa = MIME_FIRMWARE_PHYS_BASE + aligned;
        if (aligned > fw_size)
          memset(fw_ram + fw_size, 0, aligned - fw_size);
        memcpy(fw_ram + aligned, rebuilt, final_len);
        t->offset = (uint32_t)aligned;
        t->length = final_len;
        fw_size = aligned + final_len;
        *fw_size_io = fw_size;
        xsdt_repoint(fw, fw_ram, fw_size, old_pa, new_pa);
      }
    }
    free(rebuilt);
  }
}

static void patch_smbios_tables(const MimeVm *vm, uint8_t *fw_ram,
                                size_t fw_size)
{
  if (fw_size < sizeof(MimeFirmware))
    return;
  MimeFirmware *fw = (MimeFirmware *)fw_ram;
  if (fw->magic != MIME_FIRMWARE_MAGIC ||
      fw->smbios_length <= sizeof(MimeFirmwareSmbios) ||
      (size_t)fw->smbios_offset + fw->smbios_length > fw_size)
    return;
  MimeFirmwareSmbios *hdr = (MimeFirmwareSmbios *)(fw_ram + fw->smbios_offset);
  uint8_t *dmi = fw_ram + fw->smbios_offset + sizeof(MimeFirmwareSmbios);
  uint32_t dmi_len = fw->smbios_length - (uint32_t)sizeof(MimeFirmwareSmbios);
  if (hdr->length && hdr->length < dmi_len)
    dmi_len = hdr->length;

  uint32_t vcpus = vm->vcpu_count;
  uint32_t pkg_count = 0;
  uint32_t pkg_threads[MIME_VMM_MAX_VCPUS] = {};
  uint32_t pkg_cores[MIME_VMM_MAX_VCPUS] = {};
  for (uint32_t k = 0; k < vcpus; k++) {
    uint32_t p = vm->vcpus[k].package_id;
    if (p < MIME_VMM_MAX_VCPUS) {
      if (p + 1u > pkg_count)
        pkg_count = p + 1u;
      pkg_threads[p]++;
    }
  }
  if (!pkg_count) {
    pkg_count = 1u;
    pkg_threads[0] = vcpus ? vcpus : 1u;
  }
  for (uint32_t p = 0; p < pkg_count; p++) {
    uint32_t seen[MIME_VMM_MAX_VCPUS] = {};
    uint32_t cnt = 0;
    for (uint32_t k = 0; k < vcpus; k++) {
      if (vm->vcpus[k].package_id != p)
        continue;
      uint32_t cid = vm->vcpus[k].core_id;
      bool dup = false;
      for (uint32_t j = 0; j < cnt; j++) {
        if (seen[j] == cid) {
          dup = true;
          break;
        }
      }
      if (!dup)
        seen[cnt++] = cid;
    }
    pkg_cores[p] = cnt ? cnt : (pkg_threads[p] ? pkg_threads[p] : 1u);
  }

  uint64_t phys_ram = vm->phys_ram_size ? vm->phys_ram_size : vm->ram_size;
  uint64_t guest_mib = phys_ram >> 20;
  uint64_t total_dimm_mib = 0;
  uint32_t dimm_count = 0;
  uint32_t t19_count = 0;
  uint8_t *end = dmi + dmi_len;
  uint8_t *p = dmi;
  while (p + 4 <= end) {
    uint8_t type = p[0];
    uint8_t slen = p[1];
    if (slen < 4 || p + slen > end)
      break;
    uint8_t *next = p + slen;
    while (next + 1 < end && (next[0] != 0 || next[1] != 0))
      next++;
    uint8_t *str_end = next + 1 < end ? next + 2 : end;
    if (type == 17u && slen >= 14u) {
      uint16_t sz = 0;
      memcpy(&sz, p + 12u, sizeof(sz));
      if (sz && sz != 0xFFFFu) {
        uint64_t mib = 0;
        if (sz == 0x7FFFu && slen >= 32u) {
          uint32_t ext = 0;
          memcpy(&ext, p + 28u, sizeof(ext));
          mib = ext & 0x7FFFFFFFull;
        }
        else if (sz & 0x8000u) {
          mib = (uint64_t)(sz & 0x7FFFu) >> 10;
        }
        else {
          mib = sz;
        }
        if (mib) {
          total_dimm_mib += mib;
          dimm_count++;
        }
      }
    }
    else if (type == 19u && slen >= 15u) {
      t19_count++;
    }
    if (type == 127u)
      break;
    p = str_end;
  }

  uint64_t dimm_tol = MIME_MAX(total_dimm_mib / 5ull, 512ull);
  bool preserve_dimms = total_dimm_mib > 0 &&
                        guest_mib <= total_dimm_mib + 128ull &&
                        total_dimm_mib <= guest_mib + dimm_tol;

  uint32_t t4_idx = 0;
  uint32_t t17_idx = 0;
  uint32_t t19_idx = 0;
  uint64_t rem_mib = guest_mib;
  p = dmi;
  while (p + 4 <= end) {
    uint8_t type = p[0];
    uint8_t slen = p[1];
    if (slen < 4 || p + slen > end)
      break;
    uint8_t *next = p + slen;
    while (next + 1 < end && (next[0] != 0 || next[1] != 0))
      next++;
    uint8_t *str_end = next + 1 < end ? next + 2 : end;

    if (type == 4u && slen >= 25u && (p[24] & 0x40u)) {
      if (t4_idx < pkg_count) {
        uint32_t cores = pkg_cores[t4_idx];
        uint32_t threads = pkg_threads[t4_idx];
        if (slen >= 38u) {
          p[35] = cores >= 255u ? 0xFFu : (uint8_t)cores;
          p[36] = cores >= 255u ? 0xFFu : (uint8_t)cores;
          p[37] = threads >= 255u ? 0xFFu : (uint8_t)threads;
        }
        if (slen >= 48u) {
          uint16_t c16 = (uint16_t)cores;
          uint16_t t16 = (uint16_t)threads;
          memcpy(p + 42u, &c16, sizeof(c16));
          memcpy(p + 44u, &c16, sizeof(c16));
          memcpy(p + 46u, &t16, sizeof(t16));
        }
      }
      else {
        p[24] = 0u;
        if (slen >= 38u)
          p[35] = p[36] = p[37] = 0u;
        if (slen >= 48u)
          memset(p + 42u, 0, 6u);
      }
      t4_idx++;
    }
    else if (type == 17u && slen >= 14u && dimm_count && !preserve_dimms) {
      uint16_t sz = 0;
      memcpy(&sz, p + 12u, sizeof(sz));
      if (sz && sz != 0xFFFFu) {
        uint64_t share = (t17_idx + 1u == dimm_count)
                           ? rem_mib
                           : (guest_mib / dimm_count);
        if (share > rem_mib)
          share = rem_mib;
        rem_mib -= share;
        if (share >= 0x7FFFull && slen >= 32u) {
          uint16_t mark = 0x7FFFu;
          uint32_t ext = (uint32_t)(share & 0x7FFFFFFFull);
          memcpy(p + 12u, &mark, sizeof(mark));
          memcpy(p + 28u, &ext, sizeof(ext));
        }
        else {
          uint16_t s16 = share >= 0x7FFFull ? 0x7FFEu : (uint16_t)share;
          memcpy(p + 12u, &s16, sizeof(s16));
          if (slen >= 32u) {
            uint32_t zero32 = 0;
            memcpy(p + 28u, &zero32, sizeof(zero32));
          }
        }
        t17_idx++;
      }
    }
    else if (type == 19u && slen >= 15u) {
      uint64_t rstart = 0ull;
      uint64_t rend = 0ull;
      bool valid_range = false;
      if (t19_count >= 2u && vm->acpi_reclaim_base > 0x100000ull &&
          phys_ram >= 1024ull) {
        if (t19_idx == 0u) {
          rstart = 0ull;
          rend = vm->acpi_reclaim_base - 1ull;
          valid_range = true;
        }
        else if (t19_idx == 1u) {
          rstart = MIME_RAM_BASE;
          rend = MIME_RAM_BASE + phys_ram - 1ull;
          valid_range = true;
        }
      }
      else if (t19_idx == 0u && phys_ram >= 1024ull) {
        rstart = 0ull;
        rend = phys_ram - 1ull;
        valid_range = true;
      }
      if (valid_range) {
        uint64_t start_kb = rstart >> 10;
        uint64_t end_kb = rend >> 10;
        if (start_kb <= 0xFFFFFFFFull && end_kb <= 0xFFFFFFFFull) {
          uint32_t s32 = (uint32_t)start_kb;
          uint32_t e32 = (uint32_t)end_kb;
          memcpy(p + 4u, &s32, sizeof(s32));
          memcpy(p + 8u, &e32, sizeof(e32));
          if (slen >= 31u)
            memset(p + 15u, 0, 16u);
        }
        else if (slen >= 31u) {
          uint32_t ff = 0xFFFFFFFFu;
          memcpy(p + 4u, &ff, sizeof(ff));
          memcpy(p + 8u, &ff, sizeof(ff));
          memcpy(p + 15u, &rstart, sizeof(rstart));
          memcpy(p + 23u, &rend, sizeof(rend));
        }
      }
      else {
        uint32_t zero32 = 0;
        memcpy(p + 4u, &zero32, sizeof(zero32));
        memcpy(p + 8u, &zero32, sizeof(zero32));
        if (slen >= 31u)
          memset(p + 15u, 0, 16u);
      }
      t19_idx++;
    }

    if (type == 127u)
      break;
    p = str_end;
  }
}

static void patch_madt_apic_ids(MimeVm *vm, uint8_t *fw_ram,
                                size_t *fw_size_io) {
  size_t fw_size = *fw_size_io;
  if (fw_size < sizeof(MimeFirmware))
    return;
  MimeFirmware *fw = (MimeFirmware *)fw_ram;
  if (fw->magic != MIME_FIRMWARE_MAGIC)
    return;
  size_t hdr_size = sizeof(*fw) + (size_t)fw->count * sizeof(MimeFirmwareTable);
  if (hdr_size > fw_size)
    return;
  uint32_t vcpus = vm->vcpu_count;
  if (!vcpus)
    return;

  uint32_t host_apics[MIME_VMM_MAX_VCPUS] = {};
  bool have_host_apics[MIME_VMM_MAX_VCPUS] = {};
  read_host_apic_ids(vm, host_apics, have_host_apics);

  for (uint32_t i = 0; i < fw->count; i++) {
    MimeFirmwareTable *t = &fw->tables[i];
    if (t->signature != 0x43495041u || t->length < 44u ||
        (size_t)t->offset + t->length > fw_size)
      continue;
    uint8_t *tbl = fw_ram + t->offset;
    uint32_t old_len = t->length;

    uint32_t madt_cap = 64u;
    uint32_t *madt_uids = calloc(madt_cap, sizeof(uint32_t));
    uint32_t *madt_apics = calloc(madt_cap, sizeof(uint32_t));
    if (!madt_uids || !madt_apics) {
      free(madt_uids);
      free(madt_apics);
      return;
    }
    uint32_t madt_count = 0;
    size_t non_cpu_bytes = 0;
    uint32_t pos = 44u;
    while (pos + 2u <= old_len) {
      uint8_t type = tbl[pos];
      uint8_t rlen = tbl[pos + 1u];
      if (rlen < 2u || pos + rlen > old_len)
        break;
      if ((type == 0u && rlen >= 8u) || (type == 9u && rlen >= 16u)) {
        uint32_t flags = 0;
        uint32_t old_apic = 0;
        uint32_t uid = 0;
        if (type == 0u) {
          memcpy(&flags, tbl + pos + 4u, sizeof(flags));
          uid = tbl[pos + 2u];
          old_apic = tbl[pos + 3u];
        }
        else {
          memcpy(&old_apic, tbl + pos + 4u, sizeof(old_apic));
          memcpy(&flags, tbl + pos + 8u, sizeof(flags));
          memcpy(&uid, tbl + pos + 12u, sizeof(uid));
        }
        if (flags & 3u) {
          if (madt_count == madt_cap) {
            uint32_t ncap = madt_cap * 2u;
            uint32_t *nu = realloc(madt_uids, ncap * sizeof(uint32_t));
            uint32_t *na = realloc(madt_apics, ncap * sizeof(uint32_t));
            if (!nu || !na) {
              free(nu ? nu : madt_uids);
              free(na ? na : madt_apics);
              return;
            }
            madt_uids = nu;
            madt_apics = na;
            madt_cap = ncap;
          }
          madt_uids[madt_count] = uid;
          madt_apics[madt_count] = old_apic;
          madt_count++;
        }
      }
      else {
        non_cpu_bytes += rlen;
      }
      pos += rlen;
    }

    bool *madt_used = calloc(madt_count ? madt_count : 1u, sizeof(bool));
    uint32_t vcpu_uids[MIME_VMM_MAX_VCPUS] = {};
    uint32_t vcpu_orig_apics[MIME_VMM_MAX_VCPUS] = {};
    bool vcpu_orig_valid[MIME_VMM_MAX_VCPUS] = {};
    bool vcpu_uid_set[MIME_VMM_MAX_VCPUS] = {};

    for (uint32_t k = 0; k < vcpus; k++) {
      if (!have_host_apics[k]) {
        continue;
      }
      vcpu_orig_apics[k] = host_apics[k];
      vcpu_orig_valid[k] = true;
      for (uint32_t m = 0; m < madt_count; m++) {
        if (madt_used && !madt_used[m] && madt_apics[m] == host_apics[k]) {
          vcpu_uids[k] = madt_uids[m];
          vcpu_uid_set[k] = true;
          madt_used[m] = true;
          break;
        }
      }
    }
    uint32_t next_madt = 0;
    for (uint32_t k = 0; k < vcpus; k++) {
      if (vcpu_uid_set[k]) {
        continue;
      }
      while (madt_used && next_madt < madt_count && madt_used[next_madt]) {
        next_madt++;
      }
      if (madt_used && next_madt < madt_count) {
        vcpu_uids[k] = madt_uids[next_madt];
        if (!vcpu_orig_valid[k]) {
          vcpu_orig_apics[k] = madt_apics[next_madt];
          vcpu_orig_valid[k] = true;
        }
        madt_used[next_madt] = true;
        next_madt++;
      }
      else {
        vcpu_uids[k] = k;
      }
    }
    free(madt_used);

    size_t cpu_bytes = 0;
    for (uint32_t k = 0; k < vcpus; k++) {
      cpu_bytes += (vm->vcpus[k].apic_id < 255u && vcpu_uids[k] <= 255u)
                     ? 8u
                     : 16u;
    }
    size_t new_len = 44u + cpu_bytes + non_cpu_bytes;
    uint8_t *rebuilt = malloc(new_len);
    if (!rebuilt) {
      free(madt_uids);
      free(madt_apics);
      return;
    }
    memcpy(rebuilt, tbl, 44u);
    size_t out_pos = 44u;
    for (uint32_t k = 0; k < vcpus; k++) {
      uint32_t apic_id = vm->vcpus[k].apic_id;
      uint32_t uid = vcpu_uids[k];
      uint32_t flags = 1u;
      if (apic_id < 255u && uid <= 255u) {
        rebuilt[out_pos] = 0u;
        rebuilt[out_pos + 1u] = 8u;
        rebuilt[out_pos + 2u] = (uint8_t)uid;
        rebuilt[out_pos + 3u] = (uint8_t)apic_id;
        memcpy(rebuilt + out_pos + 4u, &flags, sizeof(flags));
        out_pos += 8u;
      }
      else {
        memset(rebuilt + out_pos, 0, 16u);
        rebuilt[out_pos] = 9u;
        rebuilt[out_pos + 1u] = 16u;
        memcpy(rebuilt + out_pos + 4u, &apic_id, sizeof(apic_id));
        memcpy(rebuilt + out_pos + 8u, &flags, sizeof(flags));
        memcpy(rebuilt + out_pos + 12u, &uid, sizeof(uid));
        out_pos += 16u;
      }
    }
    pos = 44u;
    while (pos + 2u <= old_len) {
      uint8_t type = tbl[pos];
      uint8_t rlen = tbl[pos + 1u];
      if (rlen < 2u || pos + rlen > old_len)
        break;
      if (type != 0u && type != 9u) {
        memcpy(rebuilt + out_pos, tbl + pos, rlen);
        out_pos += rlen;
      }
      pos += rlen;
    }
    uint32_t final_len = (uint32_t)out_pos;
    memcpy(rebuilt + 4u, &final_len, sizeof(final_len));
    madt_fix_checksum(rebuilt, final_len);

    if (final_len <= old_len) {
      memcpy(tbl, rebuilt, final_len);
      if (final_len < old_len)
        memset(tbl + final_len, 0, old_len - final_len);
      t->length = final_len;
    }
    else {
      size_t aligned = (fw_size + 15u) & ~(size_t)15u;
      if (aligned <= MIME_FIRMWARE_MAX &&
          final_len <= MIME_FIRMWARE_MAX - aligned) {
        uint64_t old_pa = MIME_FIRMWARE_PHYS_BASE + t->offset;
        uint64_t new_pa = MIME_FIRMWARE_PHYS_BASE + aligned;
        if (aligned > fw_size)
          memset(fw_ram + fw_size, 0, aligned - fw_size);
        memcpy(fw_ram + aligned, rebuilt, final_len);
        t->offset = (uint32_t)aligned;
        t->length = final_len;
        fw_size = aligned + final_len;
        *fw_size_io = fw_size;
        xsdt_repoint(fw, fw_ram, fw_size, old_pa, new_pa);
      }
    }
    free(rebuilt);
    free(madt_uids);
    free(madt_apics);
  }
  patch_srat_table(vm, fw, fw_ram, fw_size_io);
}
#endif

static uint8_t bios_checksum(const uint8_t *p, size_t n)
{
  uint8_t sum = 0;
  for (size_t i = 0; i < n; i++)
    sum = (uint8_t)(sum + p[i]);
  return (uint8_t)(0u - sum);
}

static void smbios_type0_date(const uint8_t *dmi, uint32_t dmi_len,
                              char out[9])
{
  memcpy(out, "01/01/24", 9);
  const uint8_t *p = dmi;
  const uint8_t *end = dmi + dmi_len;
  while (p + 4 <= end) {
    uint8_t type = p[0];
    uint8_t slen = p[1];
    if (slen < 4 || p + slen > end)
      break;
    const uint8_t *strings = p + slen;
    const uint8_t *next = strings;
    while (next + 1 < end && (next[0] != 0 || next[1] != 0))
      next++;
    const uint8_t *str_end = next + 1 < end ? next + 2 : end;
    if (type == 0 && slen >= 9) {
      const char *date = smbios_str(strings, str_end, p[8]);
      unsigned int m = 0, d = 0, y = 0;
      if (date && sscanf(date, "%u/%u/%u", &m, &d, &y) == 3 &&
          m >= 1u && m <= 12u && d >= 1u && d <= 31u) {
        snprintf(out, 9, "%02u/%02u/%02u", m, d, y % 100u);
      }
      break;
    }
    if (type == 127)
      break;
    p = str_end;
  }
}

static void init_bios_rom(
  MimeVm *vm, const uint8_t *fw_bytes, size_t fw_size,
  uint64_t rsdt_pa, uint64_t xsdt_pa, const uint8_t *oem_id,
  uint64_t smbios_pa, const uint8_t *dmi_bytes, uint32_t dmi_len,
  uint8_t sm_major, uint8_t sm_minor, uint8_t sm_rev)
{
  memset(vm->bios_rom, 0, sizeof(vm->bios_rom));
  char bios_date[9] = "01/01/24";

  if (xsdt_pa || rsdt_pa) {
    uint8_t *rsdp = vm->bios_rom + 0x10000u;
    memcpy(rsdp, "RSD PTR ", 8);
    if (oem_id) {
      memcpy(rsdp + 9, oem_id, 6);
    }
    rsdp[15] = 2;
    if (rsdt_pa && rsdt_pa <= 0xFFFFFFFFull) {
      uint32_t rsdt32 = (uint32_t)rsdt_pa;
      memcpy(rsdp + 16, &rsdt32, sizeof(rsdt32));
    }
    uint32_t rsdp_len = 36u;
    memcpy(rsdp + 20, &rsdp_len, sizeof(rsdp_len));
    memcpy(rsdp + 24, &xsdt_pa, sizeof(xsdt_pa));
    rsdp[8] = bios_checksum(rsdp, 20);
    rsdp[32] = bios_checksum(rsdp, 36);
  }
  else if (fw_bytes && fw_size >= sizeof(MimeFirmware)) {
    const MimeFirmware *fw = (const MimeFirmware *)fw_bytes;
    if (fw->magic == MIME_FIRMWARE_MAGIC) {
      for (uint32_t i = 0; i < fw->count; i++) {
        const MimeFirmwareTable *t = &fw->tables[i];
        if (t->signature != 0x54445358u || (uint64_t)t->offset + 36u > fw_size)
          continue;
        uint8_t *rsdp = vm->bios_rom + 0x10000u;
        memcpy(rsdp, "RSD PTR ", 8);
        memcpy(rsdp + 9, fw_bytes + t->offset + 10, 6);
        rsdp[15] = 2;
        uint32_t rsdp_len = 36u;
        uint64_t xpa = MIME_FIRMWARE_PHYS_BASE + t->offset;
        memcpy(rsdp + 20, &rsdp_len, sizeof(rsdp_len));
        memcpy(rsdp + 24, &xpa, sizeof(xpa));
        rsdp[8] = bios_checksum(rsdp, 20);
        rsdp[32] = bios_checksum(rsdp, 36);
        break;
      }
    }
  }

  if (dmi_bytes && dmi_len) {
    smbios_type0_date(dmi_bytes, dmi_len, bios_date);
    uint8_t *sm3 = vm->bios_rom + 0x10040u;
    memcpy(sm3, "_SM3_", 5);
    sm3[6] = 24;
    sm3[7] = sm_major ? sm_major : 3;
    sm3[8] = sm_minor;
    sm3[9] = sm_rev;
    sm3[10] = 1;
    memcpy(sm3 + 12, &dmi_len, sizeof(dmi_len));
    memcpy(sm3 + 16, &smbios_pa, sizeof(smbios_pa));
    sm3[5] = bios_checksum(sm3, 24);

    if (dmi_len <= 0xFFFFu &&
        (smbios_pa <= 0xFFFFFFFFull || dmi_len <= 0xE000u)) {
      uint32_t tbl_addr = 0x000F1000u;
      if (smbios_pa && smbios_pa <= 0xFFFFFFFFull) {
        tbl_addr = (uint32_t)smbios_pa;
      }
      else {
        memcpy(vm->bios_rom + 0x11000u, dmi_bytes, dmi_len);
      }
      uint16_t count = 0;
      uint16_t max_sz = 0;
      uint32_t pos = 0;
      while (pos + 4 <= dmi_len) {
        uint8_t slen = dmi_bytes[pos + 1];
        if (slen < 4 || pos + slen > dmi_len)
          break;
        uint32_t end = pos + slen;
        while (end + 1 < dmi_len &&
               !(dmi_bytes[end] == 0 && dmi_bytes[end + 1] == 0))
          end++;
        if (end + 2 > dmi_len)
          break;
        end += 2;
        uint32_t total = end - pos;
        if (total > max_sz)
          max_sz = (uint16_t)(total > 0xFFFFu ? 0xFFFFu : total);
        count++;
        pos = end;
      }
      uint8_t *sm2 = vm->bios_rom + 0x10060u;
      memcpy(sm2, "_SM_", 4);
      sm2[5] = 0x1Fu;
      sm2[6] = sm_major ? sm_major : 3;
      sm2[7] = sm_minor;
      memcpy(sm2 + 8, &max_sz, sizeof(max_sz));
      memcpy(sm2 + 16, "_DMI_", 5);
      uint16_t tbl_len = (uint16_t)dmi_len;
      memcpy(sm2 + 22, &tbl_len, sizeof(tbl_len));
      memcpy(sm2 + 24, &tbl_addr, sizeof(tbl_addr));
      memcpy(sm2 + 28, &count, sizeof(count));
      sm2[30] = (uint8_t)(((sm2[6] & 0xFu) << 4) | (sm2[7] & 0xFu));
      sm2[21] = bios_checksum(sm2 + 16, 15);
      sm2[4] = bios_checksum(sm2, 31);
    }
  }
  static const uint8_t reset_vec[5] = {0xEA, 0x5B, 0xE0, 0x00, 0xF0};
  memcpy(vm->bios_rom + 0x1FFF0u, reset_vec, sizeof(reset_vec));
  memcpy(vm->bios_rom + 0x1FFF5u, bios_date, 8u);
  vm->bios_rom[0x1FFFDu] = 0x00u;
  vm->bios_rom[0x1FFFEu] = 0xFCu;
  vm->bios_rom[0x1FFFFu] = 0x00u;
  vm->bios_rom_ready = true;
}

void mime_vm_publish_acpi_reclaim(MimeVm *vm)
{
#if defined(__linux__) && defined(__x86_64__)
  MimeBootInfo *boot = vm->boot;
  if (!boot || !boot->firmware_phys || boot->firmware_size < sizeof(MimeFirmware))
    return;
  uint8_t *fw_ram = vm->ram + MIME_LAYOUT_FIRMWARE;
  MimeFirmware *fw = (MimeFirmware *)fw_ram;
  size_t fw_size = boot->firmware_size;
  if (fw->magic != MIME_FIRMWARE_MAGIC)
    return;

  uint8_t *reclaim = vm->acpi_reclaim_slot;
  uint64_t rbase = vm->acpi_reclaim_base;
  uint64_t rcap = vm->acpi_reclaim_size;
  if (!reclaim || !rbase || rcap < 0x10000ull ||
      rbase + rcap > 0x100000000ull) {
    const uint8_t *dmi = nullptr;
    uint32_t dmi_len = 0;
    uint64_t dmi_pa = 0;
    uint8_t maj = 3, min = 0, rev = 0;
    if (fw->smbios_length > sizeof(MimeFirmwareSmbios) &&
        (uint64_t)fw->smbios_offset + fw->smbios_length <= fw_size) {
      const MimeFirmwareSmbios *hdr =
        (const MimeFirmwareSmbios *)(fw_ram + fw->smbios_offset);
      uint32_t dmi_off =
        fw->smbios_offset + (uint32_t)sizeof(MimeFirmwareSmbios);
      dmi_len = fw->smbios_length - (uint32_t)sizeof(MimeFirmwareSmbios);
      if (hdr->length && hdr->length < dmi_len)
        dmi_len = hdr->length;
      dmi = fw_ram + dmi_off;
      dmi_pa = MIME_FIRMWARE_PHYS_BASE + dmi_off;
      maj = hdr->major;
      min = hdr->minor;
      rev = hdr->revision;
    }
    init_bios_rom(vm, fw_ram, fw_size, 0, 0, nullptr, dmi_pa, dmi, dmi_len,
                  maj, min, rev);
    return;
  }

  memset(reclaim, 0, (size_t)rcap);
  size_t at = 0;

  uint64_t table_pa[128] = {};
  uint32_t table_count = fw->count < 128u ? fw->count : 128u;
  uint64_t dsdt_pa = 0;
  uint64_t facs_pa = 0;
  const uint8_t *oem_ref = nullptr;
  int xsdt_idx = -1;

  for (uint32_t i = 0; i < table_count; i++) {
    const MimeFirmwareTable *t = &fw->tables[i];
    if ((uint64_t)t->offset + t->length > fw_size || t->length < 4u)
      continue;
    if (t->signature == 0x54445358u) {
      xsdt_idx = (int)i;
      if (t->length >= 36u)
        oem_ref = fw_ram + t->offset;
      continue;
    }
    if (t->signature == 0x54445352u)
      continue;
    size_t align = t->signature == 0x53434146u ? 64u : 16u;
    size_t aligned = (at + align - 1u) & ~(align - 1u);
    if (aligned > rcap || t->length > rcap - aligned)
      continue;
    memcpy(reclaim + aligned, fw_ram + t->offset, t->length);
    uint64_t pa = rbase + aligned;
    table_pa[i] = pa;
    if (t->signature == 0x54445344u)
      dsdt_pa = pa;
    else if (t->signature == 0x53434146u)
      facs_pa = pa;
    if (!oem_ref && t->length >= 36u)
      oem_ref = reclaim + aligned;
    at = aligned + t->length;
  }

  for (uint32_t i = 0; i < table_count; i++) {
    const MimeFirmwareTable *t = &fw->tables[i];
    if (t->signature != 0x50434146u || !table_pa[i] || t->length < 44u)
      continue;
    uint8_t *fadt = reclaim + (table_pa[i] - rbase);
    uint32_t len = t->length;
    if (facs_pa && facs_pa <= 0xFFFFFFFFull) {
      uint32_t facs32 = (uint32_t)facs_pa;
      memcpy(fadt + 36, &facs32, sizeof(facs32));
    }
    if (dsdt_pa && dsdt_pa <= 0xFFFFFFFFull) {
      uint32_t dsdt32 = (uint32_t)dsdt_pa;
      memcpy(fadt + 40, &dsdt32, sizeof(dsdt32));
    }
    if (len >= 140u)
      memcpy(fadt + 132, &facs_pa, sizeof(facs_pa));
    if (len >= 148u)
      memcpy(fadt + 140, &dsdt_pa, sizeof(dsdt_pa));
    madt_fix_checksum(fadt, len);
    memcpy(fw_ram + t->offset, fadt, len);
  }

  uint32_t ptr_count = 0;
  for (uint32_t i = 0; i < table_count; i++) {
    uint32_t s = fw->tables[i].signature;
    if (!table_pa[i] || s == 0x54445344u || s == 0x53434146u ||
        s == 0x54445358u || s == 0x54445352u)
      continue;
    ptr_count++;
  }

  uint64_t rsdt_pa = 0;
  uint32_t rsdt_len = 36u + ptr_count * 4u;
  size_t rsdt_off = (at + 15u) & ~(size_t)15u;
  if (oem_ref && rsdt_off <= rcap && rsdt_len <= rcap - rsdt_off) {
    uint8_t *rsdt = reclaim + rsdt_off;
    memset(rsdt, 0, rsdt_len);
    memcpy(rsdt, "RSDT", 4);
    memcpy(rsdt + 4, &rsdt_len, sizeof(rsdt_len));
    rsdt[8] = 1;
    memcpy(rsdt + 10, oem_ref + 10, 26);
    uint32_t pos = 36u;
    for (uint32_t i = 0; i < table_count; i++) {
      uint32_t s = fw->tables[i].signature;
      if (!table_pa[i] || s == 0x54445344u || s == 0x53434146u ||
          s == 0x54445358u || s == 0x54445352u)
        continue;
      uint32_t pa32 = (uint32_t)table_pa[i];
      memcpy(rsdt + pos, &pa32, sizeof(pa32));
      pos += 4u;
    }
    madt_fix_checksum(rsdt, rsdt_len);
    rsdt_pa = rbase + rsdt_off;
    at = rsdt_off + rsdt_len;
  }

  uint64_t xsdt_pa = 0;
  uint32_t xsdt_len = 36u + ptr_count * 8u;
  size_t xsdt_off = (at + 15u) & ~(size_t)15u;
  if (oem_ref && xsdt_off <= rcap && xsdt_len <= rcap - xsdt_off) {
    uint8_t *xsdt = reclaim + xsdt_off;
    memset(xsdt, 0, xsdt_len);
    memcpy(xsdt, "XSDT", 4);
    memcpy(xsdt + 4, &xsdt_len, sizeof(xsdt_len));
    xsdt[8] = 1;
    memcpy(xsdt + 10, oem_ref + 10, 26);
    uint32_t pos = 36u;
    for (uint32_t i = 0; i < table_count; i++) {
      uint32_t s = fw->tables[i].signature;
      if (!table_pa[i] || s == 0x54445344u || s == 0x53434146u ||
          s == 0x54445358u || s == 0x54445352u)
        continue;
      memcpy(xsdt + pos, &table_pa[i], sizeof(uint64_t));
      pos += 8u;
    }
    madt_fix_checksum(xsdt, xsdt_len);
    xsdt_pa = rbase + xsdt_off;
    at = xsdt_off + xsdt_len;

    if (xsdt_idx >= 0 && xsdt_len <= fw->tables[xsdt_idx].length) {
      uint8_t *fw_xsdt = fw_ram + fw->tables[xsdt_idx].offset;
      memcpy(fw_xsdt, xsdt, xsdt_len);
      if (xsdt_len < fw->tables[xsdt_idx].length) {
        memset(fw_xsdt + xsdt_len, 0, fw->tables[xsdt_idx].length - xsdt_len);
      }
      fw->tables[xsdt_idx].length = xsdt_len;
    }
  }

  uint64_t smbios_pa = 0;
  uint32_t dmi_len = 0;
  uint8_t sm_major = 3, sm_minor = 0, sm_rev = 0;
  const uint8_t *dmi_ptr = nullptr;
  if (fw->smbios_length > sizeof(MimeFirmwareSmbios) &&
      (uint64_t)fw->smbios_offset + fw->smbios_length <= fw_size) {
    const MimeFirmwareSmbios *hdr =
      (const MimeFirmwareSmbios *)(fw_ram + fw->smbios_offset);
    uint32_t dmi_off =
      fw->smbios_offset + (uint32_t)sizeof(MimeFirmwareSmbios);
    dmi_len = fw->smbios_length - (uint32_t)sizeof(MimeFirmwareSmbios);
    if (hdr->length && hdr->length < dmi_len)
      dmi_len = hdr->length;
    sm_major = hdr->major ? hdr->major : 3;
    sm_minor = hdr->minor;
    sm_rev = hdr->revision;
    size_t sm_off = (at + 15u) & ~(size_t)15u;
    if (dmi_len && sm_off <= rcap && dmi_len <= rcap - sm_off) {
      memcpy(reclaim + sm_off, fw_ram + dmi_off, dmi_len);
      smbios_pa = rbase + sm_off;
      dmi_ptr = reclaim + sm_off;
      at = sm_off + dmi_len;
    }
    else {
      dmi_ptr = fw_ram + dmi_off;
      smbios_pa = MIME_FIRMWARE_PHYS_BASE + dmi_off;
    }
  }

  init_bios_rom(vm, fw_ram, fw_size, rsdt_pa, xsdt_pa,
                oem_ref ? oem_ref + 10 : nullptr,
                smbios_pa, dmi_ptr, dmi_len, sm_major, sm_minor, sm_rev);
  vm->acpi_rsdp_phys = 0x000F0000ull;
  vm->acpi_smbios_phys = smbios_pa;
  vm->acpi_smbios_size = dmi_len;
  vm->acpi_smbios_major = sm_major;
  vm->acpi_smbios_minor = sm_minor;
  vm->acpi_smbios_revision = sm_rev;

  boot->low_base_phys = vm->low_base_phys;
  boot->low_base_size = vm->low_base_size;
  boot->low_ram_base = vm->low_ram_base;
  boot->low_ram_size = vm->low_ram_size;
  boot->acpi_reclaim_base = vm->acpi_reclaim_base;
  boot->acpi_reclaim_size = vm->acpi_reclaim_size;
  boot->pci_mmio_floor = vm->pci_mmio_floor;
  boot->rsdp_phys = vm->acpi_rsdp_phys;
  boot->smbios_phys = smbios_pa;
  boot->smbios_size = dmi_len;
  boot->smbios_major = sm_major;
  boot->smbios_minor = sm_minor;
  boot->smbios_revision = sm_rev;
#else
  (void)vm;
#endif
}

bool mime_vm_init_boot(MimeVm *vm)
{
    vm->shared = (MimeSharedPage *)(vm->ram + MIME_LAYOUT_SHARED);
    vm->boot = (MimeBootInfo *)(vm->ram + MIME_LAYOUT_BOOT_INFO);
    mime_memory_publish(vm);
    MimeBootInfo *boot = vm->boot;
    boot->magic = MIME_BOOT_MAGIC;
    boot->version = MIME_ABI_VERSION;
    boot->size = sizeof(MimeBootInfo);
    boot_status(vm);
    boot->ram_base = MIME_RAM_BASE;
    boot->ram_size = vm->ram_size;
    boot->shared_phys = MIME_RAM_BASE + MIME_LAYOUT_SHARED;
    boot->boot_stack_phys = MIME_RAM_BASE + MIME_LAYOUT_BOOT_STACK;
    boot->boot_stack_size = MIME_LAYOUT_BOOT_STACK_SIZE;
    boot->cpu_count = vm->vcpu_count;
    boot->rom_phys = MIME_ROM_BASE;
    boot->rom_size = mime_rom_size();
#if defined(__x86_64__)
    /* an x64 guest has the firmware of this machine and no other. an arm64 host has no acpi or smbios to read. */
    if (!mime_firmware_load(vm->paths, (MimeFirmware **)&vm->firmware, &vm->firmware_size)) {
        mime_error("the firmware of this machine was not saved, start the machine with `mime up` while mimed is running");
        return false;
    }
    /* the guest reads it through the direct map, so it lives in the ram the loader keeps free. */
    memcpy(vm->ram + MIME_LAYOUT_FIRMWARE, vm->firmware, vm->firmware_size);
    free(vm->firmware);
    vm->firmware = nullptr;
#if defined(__linux__) && defined(__x86_64__)
    patch_madt_apic_ids(vm, vm->ram + MIME_LAYOUT_FIRMWARE,
                        &vm->firmware_size);
    patch_smbios_tables(vm, vm->ram + MIME_LAYOUT_FIRMWARE, vm->firmware_size);
#endif
    boot->firmware_phys = MIME_RAM_BASE + MIME_LAYOUT_FIRMWARE;
    boot->firmware_size = (uint32_t)vm->firmware_size;
    boot->firmware_header_size = 4096u;
    MimeFirmware *firmware = (MimeFirmware *)(vm->ram + MIME_LAYOUT_FIRMWARE);
    if (firmware->edid_length >= 128 &&
        firmware->edid_length <= sizeof(boot->monitor_edid) &&
        (firmware->edid_length % 128) == 0 &&
        (uint64_t)firmware->edid_offset + firmware->edid_length <=
            boot->firmware_size) {
      memcpy(boot->monitor_edid,
             (const uint8_t *)firmware + firmware->edid_offset,
             firmware->edid_length);
      boot->monitor_edid_size = mime_firmware_sanitize_edid(
          boot->monitor_edid, firmware->edid_length);
      uint64_t list_at =
          ((uint64_t)firmware->edid_offset + firmware->edid_length + 3ull) &
          ~3ull;
      if (list_at + sizeof(MimeFirmwareEdids) <= boot->firmware_size) {
        MimeFirmwareEdids *el =
            (MimeFirmwareEdids *)((uint8_t *)firmware + list_at);
        if (el->magic == MIME_FIRMWARE_EDIDS_MAGIC && el->count > 0) {
          uint32_t n = el->count < MIME_BOOT_EDIDS ? el->count
                                                   : MIME_BOOT_EDIDS;
          uint64_t list_bytes =
              sizeof(MimeFirmwareEdids) + (uint64_t)n * sizeof(MimeBootEdid);
          if (list_at + list_bytes <= boot->firmware_size) {
            uint32_t out_n = 0;
            for (uint32_t j = 0; j < n; j++) {
              MimeBootEdid tmp = el->entries[j];
              uint32_t sz = mime_firmware_sanitize_edid(tmp.data, tmp.size);
              if (!sz)
                continue;
              tmp.size = sz;
              char norm[32] = {};
              mime_firmware_normalize_connector(tmp.connector, norm,
                                                sizeof(norm));
              mime_strlcpy(tmp.connector, norm, sizeof(tmp.connector));
              boot->monitor_edids[out_n++] = tmp;
            }
            boot->monitor_edid_count = out_n;
            memset(el, 0, (size_t)list_bytes);
          }
          else {
            memset(el, 0, sizeof(MimeFirmwareEdids));
          }
        }
      }
      memset((uint8_t *)firmware + firmware->edid_offset, 0,
             firmware->edid_length);
      firmware->edid_offset = 0;
      firmware->edid_length = 0;
    }
#ifdef __linux__
    if (!boot->monitor_edid_count)
      load_host_drm_edids(boot);
#endif
#endif
    mime_strlcpy(boot->system_root, "C:\\Windows", sizeof(boot->system_root));
    boot->feature_cache[0] = 0;
    char roots[MIME_PATH_MAX];
    mime_path_join(roots, sizeof(roots), vm->paths->cache, "roots.pem");
    if (access(roots, R_OK) == 0 &&
        !mime_paths_to_guest(vm->paths, roots, boot->auth_roots,
                             sizeof(boot->auth_roots)))
      boot->auth_roots[0] = 0;

    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    struct tm tm;
    localtime_r(&now.tv_sec, &tm);
    boot->timezone_bias = (int32_t)(-tm.tm_gmtoff / 60);
    if (mime_host_time_zone(boot->timezone_name, sizeof(boot->timezone_name))) {
        const char *key = mime_windows_time_zone(boot->timezone_name);
        if (key)
            mime_strlcpy(boot->timezone_key, key, sizeof(boot->timezone_key));
    }
    vm->boot_stack_top = MIME_KVA_PHYSMAP + boot->boot_stack_phys + MIME_LAYOUT_BOOT_STACK_SIZE;
    fill_identity(vm);
    mime_tpm_crb_init(vm);
    mime_platform_timers_init(vm);
    boot->tpm_crb_phys = vm->tpm_crb.initialized ? vm->tpm_crb.base : 0;
    boot->vbs_enabled = vm->hv_vbs_active ? 1u : 0u;
    boot->hvci_enabled = vm->hv_vbs_active ? 1u : 0u;
    boot->host_apicv = vm->hv_host_apicv ? 1u : 0u;
    return true;
}

static uint16_t pe_rd16(const uint8_t *p)
{
  uint16_t v = 0;
  memcpy(&v, p, sizeof(v));
  return v;
}

static uint32_t pe_rd32(const uint8_t *p)
{
  uint32_t v = 0;
  memcpy(&v, p, sizeof(v));
  return v;
}

void mime_vm_record_kernel_text(MimeVm *vm)
{
  vm->hv_kernel_text_start = 0;
  vm->hv_kernel_text_end = 0;
  vm->hv_kernel_text_phys_start = 0;
  vm->hv_kernel_text_phys_end = 0;
  vm->hv_kernel_text_locked = false;
  MimeBootInfo *boot = vm->boot;
  if (!boot || !boot->kernel_phys || !boot->kernel_virt ||
      boot->kernel_size < 0x100u)
    return;
  const uint8_t *img = mime_vm_phys(vm, boot->kernel_phys, boot->kernel_size);
  if (!img || img[0] != 'M' || img[1] != 'Z')
    return;
  uint32_t pe = pe_rd32(img + 0x3Cu);
  if (pe > boot->kernel_size - 24u || memcmp(img + pe, "PE\0\0", 4) != 0)
    return;
  uint16_t nsec = pe_rd16(img + pe + 6u);
  uint16_t opt_sz = pe_rd16(img + pe + 20u);
  uint64_t sec_off = (uint64_t)pe + 24u + opt_sz;
  if (sec_off > boot->kernel_size ||
      (uint64_t)nsec * 40u > boot->kernel_size - sec_off)
    return;
  uint64_t start_off = ~0ull;
  uint64_t end_off = 0;
  for (uint16_t i = 0; i < nsec; i++) {
    const uint8_t *s = img + sec_off + (uint64_t)i * 40u;
    uint32_t chars = pe_rd32(s + 36u);
    if (!(chars & 0x20000000u) || (chars & 0x82000000u))
      continue;
    uint32_t vsize = pe_rd32(s + 8u);
    uint32_t rva = pe_rd32(s + 12u);
    uint32_t rsize = pe_rd32(s + 16u);
    uint64_t sz = vsize ? vsize : rsize;
    if (!sz || (uint64_t)rva >= boot->kernel_size)
      continue;
    uint64_t s_start = MIME_ALIGN_DOWN((uint64_t)rva, MIME_PAGE_SIZE);
    uint64_t s_end = MIME_ALIGN_UP((uint64_t)rva + sz, MIME_PAGE_SIZE);
    if (s_end > boot->kernel_size)
      s_end = MIME_ALIGN_DOWN(boot->kernel_size, MIME_PAGE_SIZE);
    if (s_end <= s_start)
      continue;
    if (start_off == ~0ull) {
      start_off = s_start;
      end_off = s_end;
    }
    else if (s_start == end_off) {
      end_off = s_end;
    }
  }
  if (start_off == ~0ull || end_off <= start_off)
    return;
  vm->hv_kernel_text_start = boot->kernel_virt + start_off;
  vm->hv_kernel_text_end = boot->kernel_virt + end_off;
  vm->hv_kernel_text_phys_start = boot->kernel_phys + start_off;
  vm->hv_kernel_text_phys_end = boot->kernel_phys + end_off;
}

void mime_vm_request_stop(MimeVm *vm, int exit_code)
{
    pthread_mutex_lock(&vm->lock);
    vm->stopping = true;
    vm->exit_code = exit_code;
    pthread_cond_broadcast(&vm->vcpu_cond);
    pthread_mutex_unlock(&vm->lock);
#ifdef __linux__
    pthread_mutex_lock(&vm->exec_trap_lock);
    pthread_cond_broadcast(&vm->exec_trap_cond);
    pthread_mutex_unlock(&vm->exec_trap_lock);
#endif
    for (uint32_t i = 0; i < vm->vcpu_count; i++)
        mime_vcpu_kick(&vm->vcpus[i]);
}

void mime_vm_queue_ctrl(MimeVm *vm, const void *msg, uint32_t size)
{
    MimeCtrlNode *node = mime_xmalloc(sizeof(MimeCtrlNode) + size);
    node->next = nullptr;
    node->size = size;
    memcpy(node->data, msg, size);
    pthread_mutex_lock(&vm->lock);
    if (vm->ctrl_tail)
        vm->ctrl_tail->next = node;
    else
        vm->ctrl_head = node;
    vm->ctrl_tail = node;
    pthread_mutex_unlock(&vm->lock);
    mime_vm_raise_irq(vm, MIME_IRQ_CTRL);
}

void mime_vm_queue_input(MimeVm *vm, const MimeInputEvent *ev)
{
  pthread_mutex_lock(&vm->lock);
  bool queued = mime_input_queue_push(vm->input, MIME_VMM_INPUT_QUEUE,
                                      &vm->input_head, &vm->input_tail, ev);
  pthread_mutex_unlock(&vm->lock);
  if (queued) {
    __atomic_fetch_add(&vm->shared->input_serial, 1, __ATOMIC_RELEASE);
    mime_vm_raise_irq(vm, MIME_IRQ_INPUT);
  }
}
