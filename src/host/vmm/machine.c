/* shared VM code: guest memory access, boot information and event queues. */
#include "vmm.h"
#include "input_queue.h"

#include "../gpu/gpu.h"
#include "../identity.h"
#include "../locale.h"
#include "../microcode.h"
#include "../firmware.h"
#include "../rom.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

void *mime_vm_phys(MimeVm *vm, uint64_t pa, uint64_t len)
{
    if (pa < MIME_RAM_BASE)
        return nullptr;
    uint64_t off = pa - MIME_RAM_BASE;
    if (off > vm->ram_size || len > vm->ram_size - off)
        return nullptr;
    return vm->ram + off;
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
    mime_host_volume_label(boot->host_volume_label, sizeof(boot->host_volume_label));
    mime_host_drive_info(vm->paths->drive_c, &boot->drive);
    mime_host_sb_vars(vm->ram, MIME_RAM_BASE, boot->sb_vars);
    mime_host_uefi_state(boot);
#if defined(__x86_64__)
    /* an arm64 machine shows the reference machine's adreno instead. */
    boot->gpu_count = mime_vk_gpus(vm->paths, boot->gpus, MIME_BOOT_GPUS);
    boot->gpu_count = mime_host_gpu_pci(boot->gpus, boot->gpu_count);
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

/* the boot information at the start of RAM; the platform adds its timer and interrupt controller. */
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
    boot->firmware_phys = MIME_RAM_BASE + MIME_LAYOUT_FIRMWARE;
    boot->firmware_size = (uint32_t)vm->firmware_size;
    const MimeFirmware *firmware = (const MimeFirmware *)(vm->ram + MIME_LAYOUT_FIRMWARE);
    if (firmware->edid_length >= 128 && firmware->edid_length <= sizeof(boot->monitor_edid) &&
        (firmware->edid_length % 128) == 0) {
        memcpy(boot->monitor_edid, (const uint8_t *)firmware + firmware->edid_offset, firmware->edid_length);
        boot->monitor_edid_size = firmware->edid_length;
    }
#endif
    mime_strlcpy(boot->system_root, "C:\\Windows", sizeof(boot->system_root));
    char feature_cache[MIME_PATH_MAX];
    mime_path_join(feature_cache, sizeof(feature_cache), vm->paths->cache, "features");
    mime_mkdir_p(feature_cache, 0755);
    mime_paths_to_guest(vm->paths, feature_cache, boot->feature_cache, sizeof(boot->feature_cache));
    char roots[MIME_PATH_MAX];
    mime_path_join(roots, sizeof(roots), vm->paths->cache, "roots.pem");
    if (access(roots, R_OK) == 0)
        mime_paths_to_guest(vm->paths, roots, boot->auth_roots, sizeof(boot->auth_roots));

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
    return true;
}

void mime_vm_request_stop(MimeVm *vm, int exit_code)
{
    pthread_mutex_lock(&vm->lock);
    vm->stopping = true;
    vm->exit_code = exit_code;
    pthread_cond_broadcast(&vm->vcpu_cond);
    pthread_mutex_unlock(&vm->lock);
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
    bool queued = mime_input_queue_push(vm->input, MIME_VMM_INPUT_QUEUE, &vm->input_head, &vm->input_tail, ev);
    pthread_mutex_unlock(&vm->lock);
    if (queued)
        mime_vm_raise_irq(vm, MIME_IRQ_INPUT);
}
