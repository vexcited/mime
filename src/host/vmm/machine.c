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
    if (pa < MIME_RAM_BASE)
        return nullptr;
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
extern uint32_t mime_firmware_sanitize_edid(uint8_t raw[256], size_t length);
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
  if (!drive->is_nvme || !boot->firmware_phys ||
      boot->firmware_size < sizeof(MimeFirmware))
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
    if (!pick)
      pick = e;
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

static bool hid_name_is_rejected(const char *name)
{
  static const char *const bad[] = {
    "qemu", "virtio", "vmware", "vbox", "virtualbox", "kvm", "xen",
    "hyper-v", "bochs", "linux", "evdev", "uinput", "ydotool", "xdotool",
    "wayland", "xwayland", "libinput", "synergy", "barrier", "input-leap",
    "deskflow", "sunshine", "moonlight", "parsec", "spice", "vdagent",
    "at translated", "ps/2", "i8042", "pc speaker", "power button",
    "sleep button", "video bus", "lid switch", "acpi", "virtual",
    "dummy", "fake",
  };
  if (!name || !name[0])
    return false;
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    if (hid_name_contains_ci(name, bad[i]))
      return true;
  }
  return false;
}
#endif

static void load_host_hid(MimeBootInfo *boot)
{
  memset(&boot->hid_kbd, 0, sizeof(boot->hid_kbd));
  memset(&boot->hid_mou, 0, sizeof(boot->hid_mou));
  boot->hid_kbd.bus = 0x0003u;
  boot->hid_kbd.vendor_id = 0x045Eu;
  boot->hid_kbd.product_id = 0x0750u;
  mime_strlcpy(boot->hid_kbd.name, "USB Keyboard", sizeof(boot->hid_kbd.name));
  boot->hid_mou.bus = 0x0003u;
  boot->hid_mou.vendor_id = 0x045Eu;
  boot->hid_mou.product_id = 0x00CBu;
  mime_strlcpy(boot->hid_mou.name, "USB Optical Mouse",
               sizeof(boot->hid_mou.name));
#ifdef __linux__
  DIR *dir = opendir("/sys/bus/hid/devices");
  if (!dir)
    return;
  int kbd_prio = 0, mou_prio = 0;
  struct dirent *entry;
  while ((entry = readdir(dir))) {
    unsigned int bus = 0, vid = 0, pid = 0;
    if (sscanf(entry->d_name, "%4x:%4x:%4x.", &bus, &vid, &pid) != 3)
      continue;
    if (!vid || !pid || hid_is_virtual_vid(vid))
      continue;
    if (bus != 0x0003u && bus != 0x0005u)
      continue;
    int prio = bus == 0x0003u ? 2 : 1;
    char hid_name[64] = {};
    char uevent_path[256];
    snprintf(uevent_path, sizeof(uevent_path), "/sys/bus/hid/devices/%s/uevent",
             entry->d_name);
    FILE *uf = fopen(uevent_path, "r");
    if (uf) {
      char line[256];
      while (fgets(line, sizeof(line), uf)) {
        if (strncmp(line, "HID_NAME=", 9) == 0) {
          line[strcspn(line, "\r\n")] = 0;
          mime_strlcpy(hid_name, line + 9, sizeof(hid_name));
          break;
        }
      }
      fclose(uf);
    }
    if (hid_name_is_rejected(hid_name))
      continue;
    char input_dir[256];
    snprintf(input_dir, sizeof(input_dir), "/sys/bus/hid/devices/%s/input",
             entry->d_name);
    DIR *idir = opendir(input_dir);
    if (!idir)
      continue;
    bool is_kbd = false, is_mou = false;
    struct dirent *ient;
    while ((ient = readdir(idir))) {
      if (strncmp(ient->d_name, "input", 5) != 0)
        continue;
      char cap_path[320], buf[256];
      snprintf(cap_path, sizeof(cap_path), "%s/%s/capabilities/rel", input_dir,
               ient->d_name);
      FILE *rf = fopen(cap_path, "r");
      if (rf) {
        if (fgets(buf, sizeof(buf), rf)) {
          unsigned long long rel = strtoull(buf, nullptr, 16);
          if ((rel & 0x3ull) == 0x3ull)
            is_mou = true;
        }
        fclose(rf);
      }
      snprintf(cap_path, sizeof(cap_path), "%s/%s/capabilities/key", input_dir,
               ient->d_name);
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
    if ((!is_kbd || prio <= kbd_prio) && (!is_mou || prio <= mou_prio))
      continue;
    if (is_kbd && prio > kbd_prio) {
      boot->hid_kbd.bus = (uint16_t)bus;
      boot->hid_kbd.vendor_id = (uint16_t)vid;
      boot->hid_kbd.product_id = (uint16_t)pid;
      boot->hid_kbd.present = 1;
      if (hid_name[0])
        mime_strlcpy(boot->hid_kbd.name, hid_name, sizeof(boot->hid_kbd.name));
      kbd_prio = prio;
    }
    if (is_mou && prio > mou_prio) {
      boot->hid_mou.bus = (uint16_t)bus;
      boot->hid_mou.vendor_id = (uint16_t)vid;
      boot->hid_mou.product_id = (uint16_t)pid;
      boot->hid_mou.present = 1;
      if (hid_name[0])
        mime_strlcpy(boot->hid_mou.name, hid_name, sizeof(boot->hid_mou.name));
      mou_prio = prio;
    }
  }
  closedir(dir);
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
    uint8_t raw[256] = {};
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
  for (uint32_t i = 0; i < fw->count; i++) {
    MimeFirmwareTable *t = &fw->tables[i];
    if (t->signature != 0x43495041u || t->length < 44u ||
        (size_t)t->offset + t->length > fw_size)
      continue;
    uint8_t *tbl = fw_ram + t->offset;
    uint32_t old_len = t->length;

    uint32_t *orig_uids = calloc(vcpus, sizeof(uint32_t));
    if (!orig_uids)
      return;
    uint32_t uid_count = 0;
    size_t non_cpu_bytes = 0;
    uint32_t pos = 44u;
    while (pos + 2u <= old_len) {
      uint8_t type = tbl[pos];
      uint8_t rlen = tbl[pos + 1u];
      if (rlen < 2u || pos + rlen > old_len)
        break;
      if (type == 0u && rlen >= 8u) {
        uint32_t flags = 0;
        memcpy(&flags, tbl + pos + 4u, sizeof(flags));
        if ((flags & 3u) && uid_count < vcpus)
          orig_uids[uid_count++] = tbl[pos + 2u];
      }
      else if (type == 9u && rlen >= 16u) {
        uint32_t flags = 0;
        memcpy(&flags, tbl + pos + 8u, sizeof(flags));
        if ((flags & 3u) && uid_count < vcpus) {
          uint32_t uid = 0;
          memcpy(&uid, tbl + pos + 12u, sizeof(uid));
          orig_uids[uid_count++] = uid;
        }
      }
      else {
        non_cpu_bytes += rlen;
      }
      pos += rlen;
    }

    size_t cpu_bytes = 0;
    for (uint32_t k = 0; k < vcpus; k++)
      cpu_bytes += vm->vcpus[k].apic_id < 255u ? 8u : 16u;
    size_t new_len = 44u + cpu_bytes + non_cpu_bytes;
    uint8_t *rebuilt = malloc(new_len);
    if (!rebuilt) {
      free(orig_uids);
      return;
    }
    memcpy(rebuilt, tbl, 44u);
    size_t out_pos = 44u;
    for (uint32_t k = 0; k < vcpus; k++) {
      uint32_t apic_id = vm->vcpus[k].apic_id;
      uint32_t uid = k < uid_count ? orig_uids[k] : k;
      uint32_t flags = 1u;
      if (apic_id < 255u) {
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
    free(orig_uids);
  }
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

static void init_bios_rom(MimeVm *vm, const uint8_t *fw_bytes, size_t fw_size)
{
  if (!fw_bytes || fw_size < sizeof(MimeFirmware))
    return;
  const MimeFirmware *fw = (const MimeFirmware *)fw_bytes;
  if (fw->magic != MIME_FIRMWARE_MAGIC)
    return;
  memset(vm->bios_rom, 0, sizeof(vm->bios_rom));
  char bios_date[9] = "01/01/24";

  /* ACPI 2.0 RSDP at 0x000F0000 (offset 0x10000). */
  for (uint32_t i = 0; i < fw->count; i++) {
    const MimeFirmwareTable *t = &fw->tables[i];
    if (t->signature != 0x54445358u) /* 'XSDT' */
      continue;
    if ((uint64_t)t->offset + 36u > fw_size)
      break;
    uint8_t *rsdp = vm->bios_rom + 0x10000u;
    memcpy(rsdp, "RSD PTR ", 8);
    memcpy(rsdp + 9, fw_bytes + t->offset + 10, 6);
    rsdp[15] = 2;
    uint32_t rsdp_len = 36u;
    uint64_t xsdt_pa = MIME_FIRMWARE_PHYS_BASE + t->offset;
    memcpy(rsdp + 20, &rsdp_len, sizeof(rsdp_len));
    memcpy(rsdp + 24, &xsdt_pa, sizeof(xsdt_pa));
    rsdp[8] = bios_checksum(rsdp, 20);
    rsdp[32] = bios_checksum(rsdp, 36);
    break;
  }

  /* SMBIOS 3.0 (_SM3_) at 0x000F0040 and SMBIOS 2.x (_SM_) at 0x000F0060. */
  if (fw->smbios_length > sizeof(MimeFirmwareSmbios) &&
      (uint64_t)fw->smbios_offset + fw->smbios_length <= fw_size) {
    const MimeFirmwareSmbios *hdr =
        (const MimeFirmwareSmbios *)(fw_bytes + fw->smbios_offset);
    uint32_t dmi_off = fw->smbios_offset + (uint32_t)sizeof(MimeFirmwareSmbios);
    uint32_t dmi_len = fw->smbios_length - (uint32_t)sizeof(MimeFirmwareSmbios);
    if (hdr->length && hdr->length < dmi_len)
      dmi_len = hdr->length;
    uint64_t dmi_pa = MIME_FIRMWARE_PHYS_BASE + dmi_off;
    smbios_type0_date(fw_bytes + dmi_off, dmi_len, bios_date);

    uint8_t *sm3 = vm->bios_rom + 0x10040u;
    memcpy(sm3, "_SM3_", 5);
    sm3[6] = 24;
    sm3[7] = hdr->major ? hdr->major : 3;
    sm3[8] = hdr->minor;
    sm3[9] = hdr->revision;
    sm3[10] = 1;
    memcpy(sm3 + 12, &dmi_len, sizeof(dmi_len));
    memcpy(sm3 + 16, &dmi_pa, sizeof(dmi_pa));
    sm3[5] = bios_checksum(sm3, 24);

    if (dmi_len <= 0xE000u) {
      const uint8_t *dmi = fw_bytes + dmi_off;
      memcpy(vm->bios_rom + 0x11000u, dmi, dmi_len);
      uint16_t count = 0;
      uint16_t max_sz = 0;
      uint32_t pos = 0;
      while (pos + 4 <= dmi_len) {
        uint8_t slen = dmi[pos + 1];
        if (slen < 4 || pos + slen > dmi_len)
          break;
        uint32_t end = pos + slen;
        while (end + 1 < dmi_len && !(dmi[end] == 0 && dmi[end + 1] == 0))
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
      sm2[6] = hdr->major ? hdr->major : 3;
      sm2[7] = hdr->minor;
      memcpy(sm2 + 8, &max_sz, sizeof(max_sz));
      memcpy(sm2 + 16, "_DMI_", 5);
      uint16_t tbl_len = (uint16_t)dmi_len;
      uint32_t tbl_addr = 0x000F1000u;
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
    init_bios_rom(vm, vm->ram + MIME_LAYOUT_FIRMWARE, vm->firmware_size);
#endif
    boot->firmware_phys = MIME_RAM_BASE + MIME_LAYOUT_FIRMWARE;
    boot->firmware_size = (uint32_t)vm->firmware_size;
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
