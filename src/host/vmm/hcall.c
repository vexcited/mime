#include "vmm.h"
#include "../codec.h"

#include <sys/mman.h>

#include "../audio/audio.h"
#include "../camera/camera.h"
#include "../gpu/gpu.h"
#include "../ui/ui.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct LineBuffer {
    char data[4096];
    size_t len;
} LineBuffer;

extern void mime_firmware_normalize_connector(const char *src, char *dst,
                                              size_t cap);

static ssize_t tpm_execute_cmd(MimeVm *vm, const uint8_t *cmd, size_t cmd_len,
                               uint8_t *rsp, size_t rsp_cap);

static void normalize_monitor_names(MimeMonitor *dst, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    char raw[32] = {};
    uint32_t n = 0;
    while (n < 31 && dst[i].name[n]) {
      uint16_t ch = dst[i].name[n];
      raw[n++] = ch < 0x80u ? (char)ch : '?';
    }
    if (!n)
      continue;
    char norm[32] = {};
    mime_firmware_normalize_connector(raw, norm, sizeof(norm));
    memset(dst[i].name, 0, sizeof(dst[i].name));
    for (uint32_t k = 0; k < 31 && norm[k]; k++)
      dst[i].name[k] = (uint16_t)(unsigned char)norm[k];
  }
}

static LineBuffer g_guest_log;

static void guest_log(const char *text, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        char c = text[i];
        if (c == '\n' || g_guest_log.len + 1 >= sizeof(g_guest_log.data)) {
            g_guest_log.data[g_guest_log.len] = 0;
            mime_info("guest: %s", g_guest_log.data);
            g_guest_log.len = 0;
            if (c == '\n')
                continue;
        }
        if (c != '\r')
            g_guest_log.data[g_guest_log.len++] = c;
    }
}

static uint64_t filetime_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return ((uint64_t)ts.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)ts.tv_nsec / 100;
}

static uint64_t ctrl_recv(MimeVm *vm, uint64_t pa, uint64_t capacity, uint64_t *length)
{
    *length = 0;
    pthread_mutex_lock(&vm->lock);
    MimeCtrlNode *node = vm->ctrl_head;
    if (!node) {
        pthread_mutex_unlock(&vm->lock);
        return MIME_HC_STATUS_OK;
    }
    if (node->size > capacity) {
        pthread_mutex_unlock(&vm->lock);
        *length = node->size;
        return MIME_HC_STATUS_INVALID;
    }
    void *dst = mime_vm_phys_write(vm, pa, node->size);
    if (!dst) {
        pthread_mutex_unlock(&vm->lock);
        return MIME_HC_STATUS_INVALID;
    }
    memcpy(dst, node->data, node->size);
    vm->ctrl_head = node->next;
    if (!vm->ctrl_head)
        vm->ctrl_tail = nullptr;
    else
        __atomic_fetch_or(&vm->shared->irq_pending, MIME_IRQ_CTRL, __ATOMIC_SEQ_CST);
    pthread_mutex_unlock(&vm->lock);
    *length = node->size;
    free(node);
    return MIME_HC_STATUS_OK;
}

static uint64_t input_recv(MimeVm *vm, uint64_t pa, uint64_t max, uint64_t *count)
{
    *count = 0;
    if (max == 0)
        return MIME_HC_STATUS_OK;
    MimeInputEvent *dst =
        mime_vm_phys_write(vm, pa, max * sizeof(MimeInputEvent));
    if (!dst)
        return MIME_HC_STATUS_INVALID;
    pthread_mutex_lock(&vm->lock);
    while (*count < max && vm->input_tail != vm->input_head) {
        dst[*count] = vm->input[vm->input_tail];
        vm->input_tail = (vm->input_tail + 1) % MIME_VMM_INPUT_QUEUE;
        (*count)++;
    }
    if (vm->input_tail != vm->input_head)
        __atomic_fetch_or(&vm->shared->irq_pending, MIME_IRQ_INPUT, __ATOMIC_SEQ_CST);
    pthread_mutex_unlock(&vm->lock);
    return MIME_HC_STATUS_OK;
}

#define CLIP_MAX_BYTES (64u << 20)

/* the guest sends its clipboard text in chunks; the text is complete when the last chunk lands. */
static pthread_mutex_t g_clip_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *g_clip_pending;
static uint64_t g_clip_total;

static uint64_t clip_set(MimeVm *vm, uint64_t pa, uint64_t len, uint64_t offset, uint64_t total)
{
    if (total > CLIP_MAX_BYTES || (total & 1) || offset > total || len > total - offset)
        return MIME_HC_STATUS_INVALID;
    const void *src = len ? mime_vm_phys(vm, pa, len) : nullptr;
    if (len && !src)
        return MIME_HC_STATUS_INVALID;
    pthread_mutex_lock(&g_clip_lock);
    if (offset == 0) {
        free(g_clip_pending);
        g_clip_pending = malloc(total ? total : 1);
        g_clip_total = total;
    }
    uint64_t status = MIME_HC_STATUS_OK;
    if (!g_clip_pending || g_clip_total != total) {
        status = g_clip_pending ? MIME_HC_STATUS_INVALID : MIME_HC_STATUS_NO_MEMORY;
    } else {
        if (len)
            memcpy(g_clip_pending + offset, src, len);
        if (offset + len == total) {
            mime_ui_clipboard_set((const uint16_t *)g_clip_pending, (size_t)(total / 2));
            free(g_clip_pending);
            g_clip_pending = nullptr;
        }
    }
    pthread_mutex_unlock(&g_clip_lock);
    return status;
}

static uint64_t clip_get(MimeVm *vm, uint64_t pa, uint64_t capacity, uint64_t offset, uint64_t *total)
{
    *total = 0;
    if ((capacity & 1) || (offset & 1) || capacity > CLIP_MAX_BYTES)
        return MIME_HC_STATUS_INVALID;
    uint16_t *dst = nullptr;
    if (capacity) {
        dst = mime_vm_phys_write(vm, pa, capacity);
        if (!dst)
            return MIME_HC_STATUS_INVALID;
    }
    *total = mime_ui_clipboard_read(dst, (size_t)(offset / 2), (size_t)(capacity / 2)) * 2;
    return MIME_HC_STATUS_OK;
}

#define CLIP_CHUNK_MAX (1u << 20)

static uint64_t clip_fetch(MimeVm *vm, uint64_t kind, uint64_t pa, uint64_t capacity, uint64_t offset,
                           uint64_t generation, uint64_t *total)
{
    *total = 0;
    if (capacity > CLIP_CHUNK_MAX)
        return MIME_HC_STATUS_INVALID;
    void *dst = capacity ? mime_vm_phys_write(vm, pa, capacity) : nullptr;
    if (capacity && !dst)
        return MIME_HC_STATUS_INVALID;
    return mime_ui_clipboard_fetch((uint32_t)kind, (uint32_t)generation, dst, capacity, offset, total);
}

static uint64_t clip_provide(MimeVm *vm, uint64_t request, uint64_t pa, uint64_t length, uint64_t offset,
                             uint64_t total)
{
    if (length > CLIP_CHUNK_MAX)
        return MIME_HC_STATUS_INVALID;
    const void *src = length ? mime_vm_phys(vm, pa, length) : nullptr;
    if (length && !src)
        return MIME_HC_STATUS_INVALID;
    return mime_ui_clipboard_provide((uint32_t)request, src, length, offset, total);
}

static int range_order(const void *a, const void *b)
{
    uint64_t x = ((const MimeReportRun *)a)->pa, y = ((const MimeReportRun *)b)->pa;
    return x < y ? -1 : x > y;
}

#define MEM_REPORT_MAX 512

/* free guest pages the host drops, runs that touch merged so each madvise covers as much as it can. */
static uint64_t mem_report(MimeVm *vm, uint64_t pa, uint64_t count, uint64_t *released)
{
    *released = 0;
    if (!count || count > MEM_REPORT_MAX)
        return MIME_HC_STATUS_INVALID;
    const MimeReportRun *list = mime_vm_phys(vm, pa, count * sizeof(MimeReportRun));
    if (!list)
        return MIME_HC_STATUS_INVALID;
    MimeReportRun runs[MEM_REPORT_MAX];
    uint64_t n = 0;
    for (uint64_t i = 0; i < count; i++) {
        uint64_t start = MIME_ALIGN_UP(list[i].pa, (uint64_t)MIME_HOST_PAGE);
        uint64_t end = MIME_ALIGN_DOWN(list[i].pa + list[i].bytes, (uint64_t)MIME_HOST_PAGE);
        if (list[i].pa < MIME_RAM_BASE || list[i].pa + list[i].bytes < list[i].pa ||
            list[i].pa + list[i].bytes > MIME_RAM_BASE + vm->ram_size)
            return MIME_HC_STATUS_INVALID;
        if (end > start)
            runs[n++] = (MimeReportRun){start, end - start};
    }
    qsort(runs, n, sizeof(runs[0]), range_order);
    for (uint64_t i = 0; i < n;) {
      uint64_t start = runs[i].pa;
      uint64_t end = start + runs[i].bytes;
      for (i++; i < n && runs[i].pa <= end; i++)
        end = MIME_MAX(end, runs[i].pa + runs[i].bytes);
      if (mime_hv_is_gpa_protected(vm, start, end - start))
        continue;
#ifdef __linux__
      if (mime_vm_is_exec_trap_gpa(vm, start, end - start))
        continue;
#endif
      mime_vm_discard(vm, start, end - start);
      *released += end - start;
    }
    __atomic_fetch_add(&vm->memory_released, *released, __ATOMIC_RELAXED);
    /* the guest counts what it handed back as free only through what the host could grant again. */
    mime_memory_publish(vm);
    return MIME_HC_STATUS_OK;
}

void mime_hcall_dispatch(MimeVcpu *vcpu, uint64_t regs[8])
{
    MimeVm *vm = vcpu->vm;
    uint64_t nr = regs[0];
    uint64_t status = MIME_HC_STATUS_OK;
    uint64_t value = 0;

    switch (nr) {
    case MIME_HC_LOG: {
        const char *text = mime_vm_phys(vm, regs[1], regs[2]);
        if (text)
            guest_log(text, (size_t)regs[2]);
        else
            status = MIME_HC_STATUS_INVALID;
        break;
    }
    case MIME_HC_PANIC: {
        const char *text = mime_vm_phys(vm, regs[1], regs[2]);
        if (g_guest_log.len)
            guest_log("\n", 1);
        mime_error("guest kernel panic: %.*s", text ? (int)regs[2] : 7, text ? text : "unknown");
        mime_daemon_guest_halted(vm, 2);
        mime_vm_request_stop(vm, 2);
        break;
    }
    case MIME_HC_BOOT_STATUS:
        mime_vm_boot_status(vm, regs[1], regs[3] ? mime_vm_phys(vm, regs[2], regs[3]) : nullptr, regs[3]);
        break;
    case MIME_HC_HALT:
        /* a machine that powers off on its own booted well. */
        mime_vm_boot_status(vm, MIME_BOOT_ACCEPTED, nullptr, 0);
        if (regs[2]) {
            memcpy(vm->restart_by, &regs[3], 16);
            vm->restart_by[16] = 0;
            vm->restart = true;
        }
        mime_daemon_guest_halted(vm, (int)regs[1]);
        mime_vm_request_stop(vm, (int)regs[1]);
        break;
    case MIME_HC_CTRL_RECV:
        status = ctrl_recv(vm, regs[1], regs[2], &value);
        break;
    case MIME_HC_CTRL_SEND: {
        const MimeCtrlHeader *msg = mime_vm_phys(vm, regs[1], regs[2]);
        if (!msg || regs[2] < sizeof(MimeCtrlHeader) || msg->size > regs[2]) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        mime_daemon_guest_event(vm, msg);
        break;
    }
    case MIME_HC_INPUT_RECV:
        status = input_recv(vm, regs[1], regs[2], &value);
        break;
    case MIME_HC_TIME:
        value = filetime_now();
        break;
    case MIME_HC_LOCK_WAIT: {
        /* a guest processor waits for the kernel lock without taking a host core from the owner. */
        uint32_t *word = mime_vm_phys(vm, regs[1], 4);
        if (!word) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        uint32_t v = __atomic_load_n(word, __ATOMIC_ACQUIRE);
        if ((uint16_t)v != (uint16_t)regs[2])
            mime_host_wait_word(word, v, 1000000);
        break;
    }
    case MIME_HC_LOCK_WAKE: {
        uint32_t *word = mime_vm_phys(vm, regs[1], 4);
        if (word)
            mime_host_wake_word(word);
        break;
    }
    case MIME_HC_WORD_WAIT: {
        uint32_t *word = mime_vm_phys(vm, regs[1], 4);
        if (!word) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        if (__atomic_load_n(word, __ATOMIC_ACQUIRE) == (uint32_t)regs[2])
            mime_host_wait_word(word, (uint32_t)regs[2], 1000000);
        break;
    }
    case MIME_HC_WORD_WAKE: {
        uint32_t *word = mime_vm_phys(vm, regs[1], 4);
        if (word)
            mime_host_wake_word_one(word);
        break;
    }
    case MIME_HC_CPU_START:
        if (!mime_vcpu_start_secondary(vm, (uint32_t)regs[1], regs[2], regs[3], regs[4]))
            status = MIME_HC_STATUS_INVALID;
        break;
    case MIME_HC_FS_OPEN:
    case MIME_HC_FS_CLOSE:
    case MIME_HC_FS_READ:
    case MIME_HC_FS_WRITE:
    case MIME_HC_FS_QUERY:
    case MIME_HC_FS_READDIR:
    case MIME_HC_FS_SET_SIZE:
    case MIME_HC_FS_SET_BASIC:
    case MIME_HC_FS_SPARSE:
    case MIME_HC_FS_DELETE:
    case MIME_HC_FS_MAP:
    case MIME_HC_FS_UNMAP:
    case MIME_HC_FS_VOLUME_QUERY:
    case MIME_HC_FS_FLUSH:
    case MIME_HC_FS_SYNC:
    case MIME_HC_FS_GET_SD:
    case MIME_HC_FS_SET_SD:
    case MIME_HC_FS_RENAME:
    case MIME_HC_FS_LINK:
    case MIME_HC_FS_LINKS:
    case MIME_HC_FS_SET_REPARSE:
    case MIME_HC_FS_GET_REPARSE:
    case MIME_HC_FS_DELETE_REPARSE:
    case MIME_HC_FS_OBJECT_ID:
    case MIME_HC_FS_APPEND:
    case MIME_HC_GENUINE_OPEN:
    case MIME_HC_FS_DRIVES:
    case MIME_HC_FS_WARM:
    case MIME_HC_FS_WINDOW_LOST:
    case MIME_HC_FS_WATCH:
    case MIME_HC_FS_UNWATCH:
    case MIME_HC_FS_CHANGES:
        status = mime_fs_hcall(vm, nr, regs);
        value = regs[1];
        break;
    case MIME_HC_MEM_DISCARD: {
      uint64_t start = MIME_ALIGN_UP(regs[1], (uint64_t)MIME_HOST_PAGE);
      uint64_t end = MIME_ALIGN_DOWN(regs[1] + regs[2],
                                     (uint64_t)MIME_HOST_PAGE);
      if (regs[1] < MIME_RAM_BASE ||
          regs[1] + regs[2] > MIME_RAM_BASE + vm->ram_size ||
          regs[1] + regs[2] < regs[1]) {
        status = MIME_HC_STATUS_INVALID;
      }
      else if (end > start) {
        if (mime_hv_is_gpa_protected(vm, start, end - start))
          status = MIME_HC_STATUS_INVALID;
        else
          mime_vm_discard(vm, start, end - start);
      }
      break;
    }
    case MIME_HC_MEM_REPORT:
        status = mem_report(vm, regs[1], regs[2], &value);
        break;
    case MIME_HC_MEM_GRANT:
        value = mime_memory_grant(vm, regs[1]);
        break;
    case MIME_HC_MEM_ADVISE:
      if (regs[1] < MIME_RAM_BASE ||
          regs[1] + regs[2] > MIME_RAM_BASE + vm->ram_size ||
          regs[1] + regs[2] < regs[1]) {
        status = MIME_HC_STATUS_INVALID;
      }
      else if (regs[2]) {
        uint64_t start = MIME_ALIGN_DOWN(regs[1], (uint64_t)MIME_HOST_PAGE);
        uint64_t end = MIME_ALIGN_UP(regs[1] + regs[2],
                                     (uint64_t)MIME_HOST_PAGE);
        uint64_t len = end - start;
        bool blocked = mime_hv_is_gpa_protected(vm, start, len);
#ifdef __linux__
        if (!blocked && mime_vm_is_exec_trap_gpa(vm, start, len))
          blocked = true;
#endif
        if (blocked)
          status = MIME_HC_STATUS_INVALID;
        else
          mime_vm_advise(vm, regs[1], regs[2], (uint32_t)regs[3]);
      }
      break;
    case MIME_HC_WIN_CREATE:
        mime_ui_window_create((uint32_t)regs[1]);
        break;
    case MIME_HC_WIN_DESTROY:
        mime_ui_window_destroy((uint32_t)regs[1]);
        break;
    case MIME_HC_WIN_CONFIG: {
        const MimeWinConfig *cfg = mime_vm_phys(vm, regs[1], sizeof(MimeWinConfig));
        if (cfg)
            mime_ui_window_config(cfg);
        else
            status = MIME_HC_STATUS_INVALID;
        break;
    }
    case MIME_HC_WIN_PRESENT: {
        const MimeWinPresent *p = mime_vm_phys(vm, regs[1], sizeof(MimeWinPresent));
        if (!p || p->width > 16384 || p->height > 16384 || p->stride < p->width * 4) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        const void *pixels = mime_vm_phys(vm, p->surface_phys, (uint64_t)p->stride * p->height);
        if (!pixels) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        mime_ui_window_present(p->window_id, pixels, p->width, p->height, p->stride, p->dirty);
        break;
    }
    case MIME_HC_WIN_READBACK: {
        MimeWinReadback *r =
            mime_vm_phys_write(vm, regs[1], sizeof(MimeWinReadback));
        if (!r || r->capacity_width > 16384 || r->capacity_height > 16384 ||
            (r->pixels_phys && r->stride < r->capacity_width * 4)) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        uint64_t pbytes = (uint64_t)r->stride * r->capacity_height;
        void *pixels = r->pixels_phys
                           ? mime_vm_phys_write(vm, r->pixels_phys, pbytes)
                           : nullptr;
        if (r->pixels_phys && !pixels) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        if (!mime_ui_window_readback(r, pixels))
            status = MIME_HC_STATUS_NOT_FOUND;
        break;
    }
    case MIME_HC_WIN_LAYER: {
        const MimeWinLayer *layer = mime_vm_phys(vm, regs[1], sizeof(MimeWinLayer));
        if (!layer) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        mime_vk_layer(layer);
        break;
    }
    case MIME_HC_WIN_ICON: {
        const MimeWinIcon *icon = mime_vm_phys(vm, regs[1], sizeof(MimeWinIcon));
        if (!icon || icon->width > 1024 || icon->height > 1024 || icon->stride < icon->width * 4 ||
            icon->stride > 4096) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        const void *pixels = mime_vm_phys(vm, icon->pixels_phys, (uint64_t)icon->stride * icon->height);
        if (icon->width && icon->height && !pixels) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        mime_ui_window_icon(icon->window_id, pixels, icon->width, icon->height, icon->stride);
        break;
    }
    case MIME_HC_WIN_CURSOR:
        mime_ui_set_cursor((uint32_t)regs[1]);
        break;
    case MIME_HC_WIN_CURSOR_IMAGE: {
        const MimeCursorImage *image = mime_vm_phys(vm, regs[1], sizeof(*image));
        if (!image || !image->width || !image->height || image->width > 512 || image->height > 512 ||
            image->stride < image->width * 4) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        const void *pixels = mime_vm_phys(vm, image->pixels_phys, (uint64_t)image->stride * image->height);
        if (!pixels) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        mime_ui_set_cursor_image(pixels, image->width, image->height, image->stride, image->hot_x, image->hot_y,
                                 image->dpi);
        break;
    }
    case MIME_HC_PAD_RUMBLE:
        mime_ui_pad_rumble((uint32_t)regs[1], (uint16_t)regs[2], (uint16_t)regs[3]);
        break;
    case MIME_HC_GAMMA: {
        const uint16_t *ramp = regs[1] ? mime_vm_phys(vm, regs[1], 3 * 256 * sizeof(uint16_t)) : nullptr;
        if (regs[1] && !ramp) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        mime_ui_gamma(ramp);
        break;
    }
    case MIME_HC_POINTER: {
        MimeRect rect = {(int32_t)regs[3], (int32_t)regs[4], (int32_t)regs[5], (int32_t)regs[6]};
        mime_ui_pointer((uint32_t)regs[1], (uint32_t)regs[2], &rect);
        break;
    }
    case MIME_HC_BEEP:
        mime_ui_beep((uint32_t)regs[1]);
        break;
    case MIME_HC_CLIP_SET:
        status = clip_set(vm, regs[1], regs[2], regs[3], regs[4]);
        break;
    case MIME_HC_CLIP_GET:
        status = clip_get(vm, regs[1], regs[2], regs[3], &value);
        break;
    case MIME_HC_CLIP_OFFER:
        status = mime_ui_clipboard_offer((uint32_t)regs[1]);
        break;
    case MIME_HC_CLIP_FETCH:
        status = clip_fetch(vm, regs[1], regs[2], regs[3], regs[4], regs[5], &value);
        break;
    case MIME_HC_CLIP_PROVIDE:
        status = clip_provide(vm, regs[1], regs[2], regs[3], regs[4], regs[5]);
        break;
    case MIME_HC_DND_EFFECT:
        status = mime_ui_dnd_effect((uint32_t)regs[1], (uint32_t)regs[2]);
        break;
    case MIME_HC_DND_FETCH: {
        uint64_t capacity = regs[4];
        void *dst = capacity && capacity <= CLIP_CHUNK_MAX
                        ? mime_vm_phys_write(vm, regs[3], capacity)
                        : nullptr;
        if (capacity > CLIP_CHUNK_MAX || (capacity && !dst)) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        status = mime_ui_dnd_fetch((uint32_t)regs[1], (uint32_t)regs[2], dst, capacity, regs[5], &value);
        break;
    }
    case MIME_HC_DND_FINISH:
        status = mime_ui_dnd_finish((uint32_t)regs[1], (uint32_t)regs[2]);
        break;
    case MIME_HC_DND_START: {
        /* the image of the drag, if the guest has one: copied by the host before the call returns. */
        const MimeDragIcon *icon = nullptr;
        uint64_t icon_bytes = regs[5];
        if (regs[4]) {
            icon = icon_bytes >= sizeof(MimeDragIcon) &&
                           icon_bytes <= sizeof(MimeDragIcon) + (uint64_t)MIME_DRAG_ICON_MAX * MIME_DRAG_ICON_MAX * 4
                       ? mime_vm_phys(vm, regs[4], icon_bytes)
                       : nullptr;
            if (!icon) {
                status = MIME_HC_STATUS_INVALID;
                break;
            }
        }
        status = mime_ui_dnd_start((uint32_t)regs[1], (uint32_t)regs[2], icon, icon ? (size_t)icon_bytes : 0, &value);
        break;
    }
    case MIME_HC_DND_STOP:
        status = mime_ui_dnd_stop((uint32_t)regs[1]);
        break;
    case MIME_HC_IME_TEXT: {
        uint16_t *dst = regs[2] && regs[2] <= CLIP_CHUNK_MAX
                            ? mime_vm_phys_write(vm, regs[1], regs[2])
                            : nullptr;
        if (regs[2] && !dst) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        status = mime_ui_ime_text(dst, (size_t)regs[2] / 2, &value);
        break;
    }
    case MIME_HC_IME_AREA: {
        MimeRect area = {(int32_t)regs[2], (int32_t)regs[3], (int32_t)regs[4], (int32_t)regs[5]};
        status = mime_ui_ime_area((uint32_t)regs[1], &area, (int32_t)regs[6]);
        break;
    }
    case MIME_HC_IME_CONTROL:
        status = mime_ui_ime_control((uint32_t)regs[1], (uint32_t)regs[2], &value);
        break;
    case MIME_HC_TRAY: {
        const MimeTrayCommand *command = regs[2] >= sizeof(MimeTrayCommand) ? mime_vm_phys(vm, regs[1], sizeof(*command)) : nullptr;
        status = command ? mime_ui_tray(command) : MIME_HC_STATUS_INVALID;
        break;
    }
    case MIME_HC_SHELL: {
        size_t largest = sizeof(MimeShellJumpList) > sizeof(MimeShellDialog) ? sizeof(MimeShellJumpList) : sizeof(MimeShellDialog);
        if (largest < sizeof(MimeShellProtocols))
            largest = sizeof(MimeShellProtocols);
        void *command = regs[2] >= sizeof(uint32_t) && regs[2] <= largest
                            ? mime_vm_phys_write(vm, regs[1], regs[2])
                            : nullptr;
        status = command ? mime_ui_shell(command, (size_t)regs[2], &value) : MIME_HC_STATUS_INVALID;
        break;
    }
    case MIME_HC_WIN_MOVESIZE:
        status = mime_ui_window_movesize((uint32_t)regs[1], (uint32_t)regs[2]);
        break;
    case MIME_HC_MONITORS: {
        uint64_t capacity = regs[2] < MIME_MAX_MONITORS ? regs[2] : MIME_MAX_MONITORS;
        MimeMonitor *dst =
            capacity
                ? mime_vm_phys_write(vm, regs[1],
                                     capacity * sizeof(MimeMonitor))
                : nullptr;
        if (!dst) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        value = mime_ui_get_monitors(dst, (uint32_t)capacity);
        normalize_monitor_names(dst, (uint32_t)value);
        break;
    }
    case MIME_HC_GPU_OPEN:
        status = mime_gpu_open(vm, regs[1], regs[2], &value);
        break;
    case MIME_HC_GPU_BLOCK:
        status = mime_gpu_add_block(vm, regs[1], regs[2], regs[3], regs[4]);
        break;
    case MIME_HC_GPU_KICK:
        mime_gpu_kick(regs[1]);
        break;
    case MIME_HC_GPU_CLOSE:
        mime_gpu_close(regs[1]);
        break;
    case MIME_HC_VK_OPEN:
        status = mime_vk_open(vm, regs[1], regs[2], &value);
        break;
    case MIME_HC_VK_KICK:
        mime_vk_kick(regs[1]);
        break;
    case MIME_HC_VK_CLOSE:
        mime_vk_close(regs[1]);
        break;
    case MIME_HC_GFX_SHARE_FREE:
        mime_vk_share_free(regs[1]);
        break;
    case MIME_HC_AUDIO_OPEN:
        status = mime_audio_open(vm, regs[1], regs[2], (uint32_t)regs[3], regs[4], (uint32_t)regs[5], &value);
        break;
    case MIME_HC_AUDIO_START:
        status = mime_audio_start(regs[1], regs[2]);
        break;
    case MIME_HC_AUDIO_CLOSE:
        mime_audio_close(regs[1]);
        break;
    case MIME_HC_AUDIO_DEVICES:
        status = mime_audio_devices(vm, regs[1], regs[2], regs[3] != 0);
        break;
    case MIME_HC_CAMERA_LIST:
        status = mime_camera_list(vm, regs[1], regs[2], &value);
        break;
    case MIME_HC_CAMERA_FORMATS:
        status = mime_camera_formats(vm, regs[1], regs[2], regs[3], &value);
        break;
    case MIME_HC_CAMERA_OPEN:
        status = mime_camera_open(vm, regs[1], regs[2], regs[3], &value);
        break;
    case MIME_HC_CAMERA_START:
        status = mime_camera_start(regs[1], regs[2]);
        break;
    case MIME_HC_CAMERA_CLOSE:
        mime_camera_close(regs[1]);
        break;
    case MIME_HC_TPM: {
        uint64_t op = regs[1];
        if (op == MIME_TPM_OP_PRESENT) {
            value = vm->tpm_fd >= 0 ? 1 : 0;
            break;
        }
        if (op == MIME_TPM_OP_SUBMIT) {
            if (vm->tpm_fd < 0) {
                status = MIME_HC_STATUS_UNSUPPORTED;
                break;
            }
            uint64_t in_pa = regs[2], in_len = regs[3], out_pa = regs[4], out_cap = regs[5];
            if (!in_len || in_len > 4096 || !out_cap || out_cap > 4096) {
                status = MIME_HC_STATUS_INVALID;
                break;
            }
            const uint8_t *in = mime_vm_phys(vm, in_pa, (size_t)in_len);
            uint8_t *out = mime_vm_phys_write(vm, out_pa, (size_t)out_cap);
            if (!in || !out) {
                status = MIME_HC_STATUS_INVALID;
                break;
            }
            uint8_t cmd_copy[4096], rsp[4096];
            memcpy(cmd_copy, in, (size_t)in_len);
            pthread_mutex_lock(&vm->tpm_lock);
            ssize_t r = tpm_execute_cmd(vm, cmd_copy, (size_t)in_len, rsp,
                                        sizeof(rsp));
            pthread_mutex_unlock(&vm->tpm_lock);
            if (r < 10) {
                status = MIME_HC_STATUS_IO_ERROR;
                break;
            }
            if ((uint64_t)r > out_cap) {
                value = (uint64_t)r;
                status = MIME_HC_STATUS_NO_MEMORY;
                break;
            }
            memcpy(out, rsp, (size_t)r);
            value = (uint64_t)r;
            break;
        }
        status = MIME_HC_STATUS_INVALID;
        break;
    }
    case MIME_HC_CODEC:
        status = mime_codec_hcall(vm, regs, &value);
        break;
    case MIME_HC_EXEC_TRAP:
#ifdef __linux__
        status = mime_vm_exec_trap_install(vm, regs[1], regs[2])
                   ? MIME_HC_STATUS_OK
                   : MIME_HC_STATUS_INVALID;
#else
        status = MIME_HC_STATUS_UNSUPPORTED;
#endif
        break;
    case MIME_HC_CAMERA_CONTROL:
        status = mime_camera_control(vm, regs[1]);
        break;
    case MIME_HC_NET_SOCKET:
    case MIME_HC_NET_CLOSE:
    case MIME_HC_NET_BIND:
    case MIME_HC_NET_LISTEN:
    case MIME_HC_NET_CONNECT:
    case MIME_HC_NET_ACCEPT:
    case MIME_HC_NET_SEND:
    case MIME_HC_NET_RECV:
    case MIME_HC_NET_SHUTDOWN:
    case MIME_HC_NET_NAME:
    case MIME_HC_NET_OPTION:
    case MIME_HC_NET_POLL:
    case MIME_HC_NET_EVENTS:
    case MIME_HC_NET_RESOLVE:
    case MIME_HC_NET_ANSWER:
    case MIME_HC_NET_INTERFACES:
    case MIME_HC_NET_CONFIG:
    case MIME_HC_NET_IPC:
    case MIME_HC_NET_ECHO:
    case MIME_HC_NET_ECHO_REPLY:
    case MIME_HC_NET_BIND_RESULT:
        status = mime_net_hcall(vm, nr, regs);
        value = regs[1];
        break;
    default:
        mime_warn("unknown hypercall %#llx", (unsigned long long)nr);
        status = MIME_HC_STATUS_UNSUPPORTED;
        break;
    }
    regs[0] = status;
    regs[1] = value;
}

static pthread_mutex_t g_platform_lock = PTHREAD_MUTEX_INITIALIZER;

static uint16_t tpm_be16(const uint8_t *p)
{
  return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t tpm_be32(const uint8_t *p)
{
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | p[3];
}

static void tpm_put_be16(uint8_t *p, uint16_t v)
{
  p[0] = (uint8_t)(v >> 8);
  p[1] = (uint8_t)v;
}

static void tpm_put_be32(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

static uint16_t tpm_le16(const uint8_t *p)
{
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t tpm_le32(const uint8_t *p)
{
  uint32_t v = 0;
  memcpy(&v, p, sizeof(v));
  return v;
}

static uint16_t tpm_alg_digest_size(uint16_t alg)
{
  switch (alg) {
    case 0x0004u:
      return 20u;
    case 0x000Bu:
      return 32u;
    case 0x000Cu:
      return 48u;
    case 0x000Du:
      return 64u;
    case 0x0012u:
      return 32u;
    default:
      return 0u;
  }
}

static MimeTpmPcrBank *tpm_find_bank(MimeTpmPcrs *pcrs, uint16_t alg)
{
  for (uint32_t i = 0; i < pcrs->bank_count; i++) {
    if (pcrs->banks[i].alg_id == alg)
      return &pcrs->banks[i];
  }
  return nullptr;
}

static const MimeTpmPcrBank *tpm_find_bank_const(const MimeTpmPcrs *pcrs,
                                                 uint16_t alg)
{
  for (uint32_t i = 0; i < pcrs->bank_count; i++) {
    if (pcrs->banks[i].alg_id == alg)
      return &pcrs->banks[i];
  }
  return nullptr;
}

static void tpm_pcr_extend_bank(MimeTpmPcrBank *bank, uint32_t pcr,
                                const uint8_t *digest)
{
  if (!bank || pcr >= 24u || !bank->digest_size || bank->digest_size > 64u)
    return;
  uint8_t cat[128];
  memcpy(cat, bank->values[pcr], bank->digest_size);
  memcpy(cat + bank->digest_size, digest, bank->digest_size);
  mime_wbcl_hash(bank->alg_id, bank->digest_size, cat,
                 (size_t)bank->digest_size * 2u, bank->values[pcr]);
}

bool mime_wbcl_replay_pcrs(const uint8_t *wbcl, size_t wbcl_len,
                           MimeTpmPcrs *out)
{
  memset(out, 0, sizeof(*out));
  if (!wbcl || wbcl_len < 32u)
    return false;
  uint32_t first_type = tpm_le32(wbcl + 4u);
  uint32_t first_size = tpm_le32(wbcl + 28u);
  bool pcr0_extended = false;
  if (first_type == 0x00000003u && first_size >= 29u &&
      first_size <= wbcl_len - 32u &&
      memcmp(wbcl + 32u, "Spec ID Event03", 16) == 0) {
    const uint8_t *spec = wbcl + 32u;
    uint32_t num_algs = tpm_le32(spec + 24u);
    if (!num_algs || num_algs > 8u || 28u + num_algs * 4u > first_size)
      return false;
    uint16_t alg_ids[8] = {};
    uint16_t alg_sizes[8] = {};
    for (uint32_t i = 0; i < num_algs; i++) {
      alg_ids[i] = tpm_le16(spec + 28u + i * 4u);
      alg_sizes[i] = tpm_le16(spec + 30u + i * 4u);
      if (!alg_sizes[i] || alg_sizes[i] > 128u)
        return false;
      if (alg_sizes[i] <= 64u && out->bank_count < 4u &&
          !tpm_find_bank(out, alg_ids[i])) {
        MimeTpmPcrBank *b = &out->banks[out->bank_count++];
        b->alg_id = alg_ids[i];
        b->digest_size = alg_sizes[i];
        for (uint32_t p = 17u; p <= 22u; p++)
          memset(b->values[p], 0xFF, b->digest_size);
      }
    }
    size_t pos = 32u + first_size;
    while (pos + 12u <= wbcl_len) {
      uint32_t pcr = tpm_le32(wbcl + pos);
      uint32_t ev_type = tpm_le32(wbcl + pos + 4u);
      uint32_t dcount = tpm_le32(wbcl + pos + 8u);
      if (dcount > 16u)
        break;
      size_t dpos = pos + 12u;
      const uint8_t *dptrs[16] = {};
      uint16_t daids[16] = {};
      uint16_t daszs[16] = {};
      bool ok = true;
      for (uint32_t d = 0; d < dcount; d++) {
        if (2u > wbcl_len - dpos) {
          ok = false;
          break;
        }
        uint16_t aid = tpm_le16(wbcl + dpos);
        uint16_t asz = 0;
        for (uint32_t k = 0; k < num_algs; k++) {
          if (alg_ids[k] == aid) {
            asz = alg_sizes[k];
            break;
          }
        }
        if (!asz)
          asz = tpm_alg_digest_size(aid);
        if (!asz || (size_t)(2u + asz) > wbcl_len - dpos) {
          ok = false;
          break;
        }
        daids[d] = aid;
        daszs[d] = asz;
        dptrs[d] = wbcl + dpos + 2u;
        dpos += 2u + asz;
      }
      if (!ok || 4u > wbcl_len - dpos)
        break;
      uint32_t ev_size = tpm_le32(wbcl + dpos);
      if (ev_size > wbcl_len - (dpos + 4u))
        break;
      const uint8_t *ev = wbcl + dpos + 4u;
      if (ev_type == 0x00000003u) {
        if (pcr == 0u && !pcr0_extended && ev_size >= 17u &&
            memcmp(ev, "StartupLocality", 16) == 0) {
          for (uint32_t bi = 0; bi < out->bank_count; bi++) {
            uint16_t ds = out->banks[bi].digest_size;
            if (ds)
              out->banks[bi].values[0][ds - 1u] = ev[16];
          }
        }
      }
      else if (pcr < 24u) {
        if (pcr == 0u)
          pcr0_extended = true;
        for (uint32_t d = 0; d < dcount; d++) {
          MimeTpmPcrBank *b = tpm_find_bank(out, daids[d]);
          if (b && b->digest_size == daszs[d])
            tpm_pcr_extend_bank(b, pcr, dptrs[d]);
        }
        out->update_counter++;
      }
      pos = dpos + 4u + ev_size;
    }
    out->valid = out->bank_count > 0u;
    return out->valid;
  }

  MimeTpmPcrBank *b = &out->banks[0];
  b->alg_id = 0x0004u;
  b->digest_size = 20u;
  for (uint32_t p = 17u; p <= 22u; p++)
    memset(b->values[p], 0xFF, 20u);
  out->bank_count = 1u;
  size_t pos = 0;
  while (pos + 32u <= wbcl_len) {
    uint32_t pcr = tpm_le32(wbcl + pos);
    uint32_t ev_type = tpm_le32(wbcl + pos + 4u);
    uint32_t ev_size = tpm_le32(wbcl + pos + 28u);
    if (ev_size > wbcl_len - (pos + 32u))
      break;
    if (ev_type != 0x00000003u && pcr < 24u) {
      tpm_pcr_extend_bank(b, pcr, wbcl + pos + 8u);
      out->update_counter++;
    }
    pos += 32u + ev_size;
  }
  out->valid = true;
  return true;
}

static void tpm_patch_pcr_read(const MimeTpmPcrs *pcrs, uint8_t *rsp,
                               size_t rsp_len)
{
  if (!pcrs->valid || rsp_len < 22u)
    return;
  if (tpm_be32(rsp + 6u) != 0u)
    return;
  uint32_t sel_count = tpm_be32(rsp + 14u);
  if (sel_count > 16u)
    return;
  struct {
    uint16_t alg;
    uint8_t len;
    uint8_t bits[4];
  } sels[16] = {};
  size_t pos = 18u;
  for (uint32_t i = 0; i < sel_count; i++) {
    if (pos + 3u > rsp_len)
      return;
    sels[i].alg = tpm_be16(rsp + pos);
    sels[i].len = rsp[pos + 2u];
    pos += 3u;
    if (sels[i].len > 4u || pos + sels[i].len > rsp_len)
      return;
    memcpy(sels[i].bits, rsp + pos, sels[i].len);
    pos += sels[i].len;
  }
  if (pos + 4u > rsp_len)
    return;
  uint32_t val_count = tpm_be32(rsp + pos);
  pos += 4u;
  uint32_t vidx = 0;
  for (uint32_t i = 0; i < sel_count; i++) {
    const MimeTpmPcrBank *b = tpm_find_bank_const(pcrs, sels[i].alg);
    for (uint32_t byte_i = 0; byte_i < sels[i].len; byte_i++) {
      for (uint32_t bit = 0; bit < 8u; bit++) {
        if (!(sels[i].bits[byte_i] & (1u << bit)))
          continue;
        if (vidx >= val_count || pos + 2u > rsp_len)
          return;
        uint16_t dlen = tpm_be16(rsp + pos);
        pos += 2u;
        if (pos + dlen > rsp_len)
          return;
        uint32_t pcr = byte_i * 8u + bit;
        if (b && pcr < 24u && dlen == b->digest_size)
          memcpy(rsp + pos, b->values[pcr], dlen);
        pos += dlen;
        vidx++;
      }
    }
  }
}

static ssize_t tpm_synth_pcr_read(const MimeTpmPcrs *pcrs, const uint8_t *cmd,
                                  size_t cmd_len, uint8_t *rsp,
                                  size_t rsp_cap)
{
  if (!pcrs->valid || cmd_len < 14u || rsp_cap < 26u)
    return -1;
  uint32_t sel_count = tpm_be32(cmd + 10u);
  if (sel_count > 16u)
    return -1;
  struct {
    uint16_t alg;
    uint8_t len;
    uint8_t bits[4];
  } sels[16] = {};
  size_t cpos = 14u;
  for (uint32_t i = 0; i < sel_count; i++) {
    if (cpos + 3u > cmd_len)
      return -1;
    sels[i].alg = tpm_be16(cmd + cpos);
    sels[i].len = cmd[cpos + 2u];
    cpos += 3u;
    if (sels[i].len > 4u || cpos + sels[i].len > cmd_len)
      return -1;
    memcpy(sels[i].bits, cmd + cpos, sels[i].len);
    cpos += sels[i].len;
  }
  uint8_t out_bits[16][4] = {};
  uint32_t val_count = 0;
  for (uint32_t i = 0; i < sel_count; i++) {
    const MimeTpmPcrBank *b = tpm_find_bank_const(pcrs, sels[i].alg);
    if (!b)
      continue;
    for (uint32_t byte_i = 0; byte_i < sels[i].len; byte_i++) {
      for (uint32_t bit = 0; bit < 8u; bit++) {
        uint32_t pcr = byte_i * 8u + bit;
        if ((sels[i].bits[byte_i] & (1u << bit)) && pcr < 24u &&
            val_count < 8u) {
          out_bits[i][byte_i] |= (uint8_t)(1u << bit);
          val_count++;
        }
      }
    }
  }
  size_t pos = 10u;
  tpm_put_be16(rsp + 0u, 0x8001u);
  tpm_put_be32(rsp + 6u, 0u);
  tpm_put_be32(rsp + pos, pcrs->update_counter);
  pos += 4u;
  tpm_put_be32(rsp + pos, sel_count);
  pos += 4u;
  for (uint32_t i = 0; i < sel_count; i++) {
    if (pos + 3u + sels[i].len > rsp_cap)
      return -1;
    tpm_put_be16(rsp + pos, sels[i].alg);
    rsp[pos + 2u] = sels[i].len;
    memcpy(rsp + pos + 3u, out_bits[i], sels[i].len);
    pos += 3u + sels[i].len;
  }
  if (pos + 4u > rsp_cap)
    return -1;
  tpm_put_be32(rsp + pos, val_count);
  pos += 4u;
  for (uint32_t i = 0; i < sel_count; i++) {
    const MimeTpmPcrBank *b = tpm_find_bank_const(pcrs, sels[i].alg);
    if (!b)
      continue;
    for (uint32_t byte_i = 0; byte_i < sels[i].len; byte_i++) {
      for (uint32_t bit = 0; bit < 8u; bit++) {
        uint32_t pcr = byte_i * 8u + bit;
        if (!(out_bits[i][byte_i] & (1u << bit)))
          continue;
        if (pos + 2u + b->digest_size > rsp_cap)
          return -1;
        tpm_put_be16(rsp + pos, b->digest_size);
        memcpy(rsp + pos + 2u, b->values[pcr], b->digest_size);
        pos += 2u + b->digest_size;
      }
    }
  }
  tpm_put_be32(rsp + 2u, (uint32_t)pos);
  return (ssize_t)pos;
}

static void tpm_track_pcr_update(MimeTpmPcrs *pcrs, const uint8_t *cmd,
                                 size_t cmd_len)
{
  if (!pcrs->valid || cmd_len < 14u)
    return;
  uint16_t tag = tpm_be16(cmd);
  uint32_t cc = tpm_be32(cmd + 6u);
  uint32_t pcr = tpm_be32(cmd + 10u);
  if (pcr >= 24u)
    return;
  if (cc == 0x0000013Du) {
    for (uint32_t i = 0; i < pcrs->bank_count; i++)
      memset(pcrs->banks[i].values[pcr], 0, pcrs->banks[i].digest_size);
    pcrs->update_counter++;
    return;
  }
  if (cc != 0x00000182u)
    return;
  size_t pos = 14u;
  if (tag == 0x8002u) {
    if (pos + 4u > cmd_len)
      return;
    uint32_t auth_sz = tpm_be32(cmd + pos);
    pos += 4u;
    if (auth_sz > cmd_len - pos)
      return;
    pos += auth_sz;
  }
  if (pos + 4u > cmd_len)
    return;
  uint32_t count = tpm_be32(cmd + pos);
  pos += 4u;
  if (count > 16u)
    return;
  for (uint32_t i = 0; i < count; i++) {
    if (pos + 2u > cmd_len)
      return;
    uint16_t alg = tpm_be16(cmd + pos);
    pos += 2u;
    uint16_t dsz = tpm_alg_digest_size(alg);
    if (!dsz || pos + dsz > cmd_len)
      return;
    MimeTpmPcrBank *b = tpm_find_bank(pcrs, alg);
    if (b && b->digest_size == dsz)
      tpm_pcr_extend_bank(b, pcr, cmd + pos);
    pos += dsz;
  }
  pcrs->update_counter++;
}

static ssize_t tpm_execute_cmd(MimeVm *vm, const uint8_t *cmd, size_t cmd_len,
                               uint8_t *rsp, size_t rsp_cap)
{
  if (cmd_len < 10u)
    return -1;
  uint32_t cc = tpm_be32(cmd + 6u);
  ssize_t r = -1;
  if (vm->tpm_fd >= 0) {
    ssize_t w = write(vm->tpm_fd, cmd, cmd_len);
    if (w == (ssize_t)cmd_len)
      r = read(vm->tpm_fd, rsp, rsp_cap);
  }
  else if (cc == 0x0000017Eu && vm->tpm_pcrs.valid) {
    return tpm_synth_pcr_read(&vm->tpm_pcrs, cmd, cmd_len, rsp, rsp_cap);
  }
  if (r >= 10 && tpm_be32(rsp + 6u) == 0u) {
    if (cc == 0x0000017Eu)
      tpm_patch_pcr_read(&vm->tpm_pcrs, rsp, (size_t)r);
    else if (cc == 0x00000182u || cc == 0x0000013Du)
      tpm_track_pcr_update(&vm->tpm_pcrs, cmd, cmd_len);
  }
  return r;
}

static uint16_t tpm_vendor_vid(const uint8_t mfg[4]) {
  if (memcmp(mfg, "AMD ", 4) == 0)
    return 0x1022u;
  if (memcmp(mfg, "INTC", 4) == 0)
    return 0x8086u;
  if (memcmp(mfg, "IFX ", 4) == 0)
    return 0x15D1u;
  if (memcmp(mfg, "STM ", 4) == 0)
    return 0x104Au;
  if (memcmp(mfg, "NTC ", 4) == 0 || memcmp(mfg, "NTZ ", 4) == 0 ||
      memcmp(mfg, "WEC ", 4) == 0)
    return 0x1050u;
  if (memcmp(mfg, "BRCM", 4) == 0 || memcmp(mfg, "SNS ", 4) == 0)
    return 0x14E4u;
  if (memcmp(mfg, "QCOM", 4) == 0)
    return 0x5143u;
  if (memcmp(mfg, "ATML", 4) == 0)
    return 0x1114u;
  if (memcmp(mfg, "GOOG", 4) == 0)
    return 0x1AE0u;
  return (uint16_t)((uint16_t)mfg[0] << 8 | mfg[1]);
}

enum {
  TIS_STATE_IDLE = 0,
  TIS_STATE_READY = 1,
  TIS_STATE_RECEPTION = 2,
  TIS_STATE_COMPLETION = 3,
};

typedef struct TpmTisState {
  const MimeVm *owner;
  bool active;
  uint8_t access;
  uint8_t rid;
  uint8_t int_vector;
  uint32_t int_enable;
  uint32_t int_status;
  uint32_t intf_cap;
  uint32_t intf_id;
  uint32_t did_vid;
  uint32_t state;
  uint32_t tx_len;
  uint32_t rx_len;
  uint32_t rx_pos;
  uint8_t tx_buf[4096];
  uint8_t rx_buf[4096];
} TpmTisState;

static TpmTisState g_tpm_tis;

static uint16_t tpm_fallback_vid(void) {
#if defined(__x86_64__)
  uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
  __asm__ volatile("cpuid"
                   : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                   : "a"(0u), "c"(0u));
  if (ebx == 0x68747541u)
    return 0x1022u;
#endif
  return 0x8086u;
}

static void acpi_table_checksum(uint8_t *tbl, uint32_t len)
{
  if (len < 36)
    return;
  tbl[9] = 0;
  uint8_t sum = 0;
  for (uint32_t i = 0; i < len; i++)
    sum = (uint8_t)(sum + tbl[i]);
  tbl[9] = (uint8_t)(0 - sum);
}

static bool tpm_get_prop(MimeVm *vm, uint32_t prop, uint8_t out[4])
{
  uint8_t cmd[22] = {
    0x80, 0x01, 0, 0, 0, 22, 0, 0, 0x01, 0x7A,
    0, 0, 0, 6,
    (uint8_t)(prop >> 24), (uint8_t)(prop >> 16),
    (uint8_t)(prop >> 8), (uint8_t)prop,
    0, 0, 0, 1,
  };
  uint8_t rsp[128];
  pthread_mutex_lock(&vm->tpm_lock);
  ssize_t w = write(vm->tpm_fd, cmd, sizeof(cmd));
  ssize_t r = (w == (ssize_t)sizeof(cmd)) ? read(vm->tpm_fd, rsp, sizeof(rsp))
                                          : -1;
  pthread_mutex_unlock(&vm->tpm_lock);
  if (r < 27 || rsp[6] || rsp[7] || rsp[8] || rsp[9])
    return false;
  memcpy(out, rsp + 23, 4);
  return true;
}

void mime_tpm_crb_init(MimeVm *vm) {
  MimeTpmCrb *crb = &vm->tpm_crb;
  memset(crb, 0, sizeof(*crb));
  memset(&vm->tpm_pcrs, 0, sizeof(vm->tpm_pcrs));
  memset(&g_tpm_tis, 0, sizeof(g_tpm_tis));
  if (vm->boot && vm->boot->tpm_wbcl_phys && vm->boot->tpm_wbcl_size &&
      vm->boot->tpm_wbcl_size <= MIME_LAYOUT_WBCL_MAX) {
    mime_wbcl_replay_pcrs(vm->ram + MIME_LAYOUT_WBCL, vm->boot->tpm_wbcl_size,
                          &vm->tpm_pcrs);
  }
  crb->base = 0xFED40000ull;
  crb->ctrl_area = 0xFED40040ull;
  bool has_acpi = false;
  uint32_t start_method = 0;
  uint64_t acpi_ca = 0;
  uint8_t *acpi_tbl = nullptr;
  uint32_t acpi_len = 0;
  if (vm->boot && vm->boot->firmware_phys &&
      vm->boot->firmware_size >= sizeof(MimeFirmware)) {
    MimeFirmware *fw = (MimeFirmware *)(vm->ram + MIME_LAYOUT_FIRMWARE);
    if (fw->magic == MIME_FIRMWARE_MAGIC) {
      for (uint32_t i = 0; i < fw->count; i++) {
        const MimeFirmwareTable *t = &fw->tables[i];
        if (t->signature != 0x324D5054u || t->length < 52 ||
            (uint64_t)t->offset + t->length > vm->boot->firmware_size)
          continue;
        acpi_tbl = (uint8_t *)fw + t->offset;
        acpi_len = t->length;
        memcpy(&acpi_ca, acpi_tbl + 40, sizeof(acpi_ca));
        memcpy(&start_method, acpi_tbl + 48, sizeof(start_method));
        has_acpi = true;
        break;
      }
    }
  }
  if (vm->tpm_fd < 0 && !has_acpi)
    return;
  bool is_tis = has_acpi
                    ? (start_method == 6u)
                    : (vm->boot && vm->boot->host_tpm_interface == 1u);
  if (has_acpi && vm->boot)
    vm->boot->host_tpm_interface = is_tis ? 1u : 2u;
  if (is_tis) {
    crb->base = 0xFED40000ull;
    crb->ctrl_area = 0xFED40000ull;
  }
  else if (has_acpi) {
    if (acpi_ca >= 0x100000ull && acpi_ca < MIME_RAM_BASE &&
        (acpi_ca & 0xFFFull) < 0xF00ull) {
      crb->ctrl_area = acpi_ca;
      crb->base = acpi_ca & ~0xFFFull;
    }
    else {
      uint64_t fixed = 0xFED40040ull;
      memcpy(acpi_tbl + 40, &fixed, sizeof(fixed));
      acpi_table_checksum(acpi_tbl, acpi_len);
    }
  }
  uint16_t vid = 0u;
  uint16_t did = 0x0001u;
  if (vm->tpm_fd >= 0) {
    uint8_t prop[4];
    if (tpm_get_prop(vm, 0x00000105u, prop))
      vid = tpm_vendor_vid(prop);
    if (tpm_get_prop(vm, 0x0000010Au, prop)) {
      uint16_t vdid = (uint16_t)((uint16_t)prop[2] << 8 | prop[3]);
      if (vdid)
        did = vdid;
    }
  }
  if (!vid)
    vid = tpm_fallback_vid();
  crb->intf_id = is_tis ? 0x00002100u : 0x00005911u;
  crb->intf_id_hi = ((uint32_t)did << 16) | (uint32_t)vid;
  crb->active_loc = 0u;
  crb->loc_state = 0x83u;
  crb->loc_sts[0] = 0x01u;
  crb->ctrl_sts = 0x02u;
  crb->cmd_size = sizeof(crb->data);
  crb->cmd_addr = crb->ctrl_area + 0x40ull;
  crb->rsp_size = sizeof(crb->data);
  crb->rsp_addr = crb->ctrl_area + 0x40ull;
  crb->initialized = true;
  if (is_tis) {
    g_tpm_tis.owner = vm;
    g_tpm_tis.active = true;
    g_tpm_tis.access = 0x81u;
    g_tpm_tis.rid = 0x01u;
    g_tpm_tis.intf_cap = 0x30000514u;
    g_tpm_tis.intf_id = 0x00002100u;
    g_tpm_tis.did_vid = crb->intf_id_hi;
    g_tpm_tis.state = TIS_STATE_IDLE;
  }
}

static bool crb_loc_active(const MimeTpmCrb *crb, uint32_t loc)
{
  return (crb->loc_state & 0x02u) != 0 && loc == crb->active_loc;
}

static void crb_set_loc_addrs(MimeTpmCrb *crb, uint32_t loc)
{
  uint64_t buf_addr =
      (loc == 0u && (crb->ctrl_area & 0xFFFull) != 0x40ull)
          ? crb->ctrl_area + 0x40ull
          : crb->base + (uint64_t)loc * 0x1000ull + 0x80ull;
  crb->cmd_addr = buf_addr;
  crb->rsp_addr = buf_addr;
}

static uint32_t crb_read32(const MimeTpmCrb *crb, uint32_t loc, uint32_t reg)
{
  switch (reg) {
    case 0x00:
      return crb->loc_state;
    case 0x0C:
      return loc < 5u ? crb->loc_sts[loc] : 0u;
    case 0x30:
      return crb->intf_id;
    case 0x34:
      return crb->intf_id_hi;
    default:
      break;
  }
  if (!crb_loc_active(crb, loc))
    return 0u;
  switch (reg) {
    case 0x44:
      return crb->ctrl_sts;
    case 0x48:
      return crb->ctrl_cancel;
    case 0x4C:
      return crb->ctrl_start;
    case 0x50:
      return crb->int_enable;
    case 0x54:
      return crb->int_sts;
    case 0x58:
      return crb->cmd_size;
    case 0x5C:
      return (uint32_t)crb->cmd_addr;
    case 0x60:
      return (uint32_t)(crb->cmd_addr >> 32);
    case 0x64:
      return crb->rsp_size;
    case 0x68:
      return (uint32_t)crb->rsp_addr;
    case 0x6C:
      return (uint32_t)(crb->rsp_addr >> 32);
    default:
      return 0u;
  }
}

static bool crb_data_offset(const MimeTpmCrb *crb, uint64_t addr, size_t len,
                            size_t *off_out) {
  if (len > sizeof(crb->data))
    return false;
  uint64_t loc_off = (uint64_t)crb->active_loc * 0x1000ull;
  uint64_t bases[5] = {
    crb->base + loc_off + 0x80ull,
    crb->base + 0x80ull,
    (crb->ctrl_area & 0xFFFull) != 0x40ull ? crb->ctrl_area + 0x40ull : 0ull,
    crb->base != 0xFED40000ull ? 0xFED40080ull + loc_off : 0ull,
    crb->base != 0xFED40000ull ? 0xFED40080ull : 0ull,
  };
  for (int i = 0; i < 5; i++) {
    if (!bases[i])
      continue;
    if (addr >= bases[i] && addr - bases[i] <= sizeof(crb->data) - len) {
      *off_out = (size_t)(addr - bases[i]);
      return true;
    }
  }
  return false;
}

static bool crb_buf_read(MimeVm *vm, const MimeTpmCrb *crb, uint64_t addr,
                         uint8_t *out, size_t len) {
  size_t off = 0;
  if (crb_data_offset(crb, addr, len, &off)) {
    memcpy(out, crb->data + off, len);
    return true;
  }
  const void *src = mime_vm_phys(vm, addr, len);
  if (!src)
    return false;
  memcpy(out, src, len);
  return true;
}

static bool crb_buf_write(MimeVm *vm, MimeTpmCrb *crb, uint64_t addr,
                          const uint8_t *src, size_t len) {
  size_t off = 0;
  if (crb_data_offset(crb, addr, len, &off)) {
    memcpy(crb->data + off, src, len);
    return true;
  }
  void *dst = mime_vm_phys_write(vm, addr, len);
  if (!dst)
    return false;
  memcpy(dst, src, len);
  return true;
}

static void crb_submit(MimeVm *vm, MimeTpmCrb *crb) {
  static const uint8_t fail[10] = {
    0x80, 0x01, 0, 0, 0, 10, 0, 0, 0x01, 0x01,
  };
  uint8_t cmd[4096], rsp[4096];
  size_t cmd_cap = crb->cmd_size ? crb->cmd_size : sizeof(crb->data);
  if (cmd_cap > sizeof(cmd))
    cmd_cap = sizeof(cmd);
  size_t rsp_cap = crb->rsp_size ? crb->rsp_size : sizeof(crb->data);
  if (rsp_cap > sizeof(rsp))
    rsp_cap = sizeof(rsp);
  ssize_t r = -1;
  uint8_t hdr[10];
  if (cmd_cap >= 10 && crb_buf_read(vm, crb, crb->cmd_addr, hdr, sizeof(hdr))) {
    uint32_t cmd_len = ((uint32_t)hdr[2] << 24) | ((uint32_t)hdr[3] << 16) |
                       ((uint32_t)hdr[4] << 8) | hdr[5];
    if (cmd_len >= 10 && cmd_len <= cmd_cap &&
        crb_buf_read(vm, crb, crb->cmd_addr, cmd, cmd_len)) {
      r = tpm_execute_cmd(vm, cmd, cmd_len, rsp, sizeof(rsp));
    }
  }
  if (r >= 10 && (size_t)r <= rsp_cap)
    crb_buf_write(vm, crb, crb->rsp_addr, rsp, (size_t)r);
  else if (rsp_cap >= sizeof(fail))
    crb_buf_write(vm, crb, crb->rsp_addr, fail, sizeof(fail));
  crb->ctrl_start = 0;
  crb->int_sts |= 0x01u;
}

static void crb_write32(MimeVm *vm, MimeTpmCrb *crb, uint32_t loc,
                        uint32_t reg, uint32_t val)
{
  if (reg == 0x08u && loc < 5u) {
    if (val & 1u) {
      if (!(crb->loc_state & 0x02u) || crb->active_loc == loc) {
        crb->active_loc = loc;
        crb->loc_state = 0x83u | ((loc & 7u) << 2);
        memset(crb->loc_sts, 0, sizeof(crb->loc_sts));
        crb->loc_sts[loc] = 0x01u;
        crb_set_loc_addrs(crb, loc);
        crb->int_sts |= 0x04u;
      }
    }
    if (val & 2u) {
      if ((crb->loc_state & 0x02u) && crb->active_loc == loc) {
        crb->loc_state = 0x81u;
        crb->loc_sts[loc] &= ~0x01u;
        crb->int_sts |= 0x04u;
      }
    }
    if (val & 4u) {
      if (!(crb->loc_state & 0x02u) || loc > crb->active_loc) {
        if (crb->loc_state & 0x02u)
          crb->loc_sts[crb->active_loc] = 0x02u;
        crb->active_loc = loc;
        crb->loc_state = 0x83u | ((loc & 7u) << 2);
        crb->loc_sts[loc] = 0x01u;
        crb_set_loc_addrs(crb, loc);
        crb->int_sts |= 0x04u;
      }
    }
    return;
  }
  if (!crb_loc_active(crb, loc))
    return;
  switch (reg) {
    case 0x40:
      if (val & 1u) {
        crb->ctrl_sts &= ~0x02u;
        crb->int_sts |= 0x80u;
      }
      if (val & 2u)
        crb->ctrl_sts |= 0x02u;
      break;
    case 0x48:
      crb->ctrl_cancel = val;
      if (val & 1u)
        crb->ctrl_start = 0;
      break;
    case 0x4C:
      if (val & 1u) {
        crb->ctrl_start = 1;
        crb->int_sts &= ~0x01u;
        crb_submit(vm, crb);
      }
      break;
    case 0x50:
      crb->int_enable = val;
      break;
    case 0x54:
      crb->int_sts &= ~val;
      break;
    case 0x58:
      crb->cmd_size = val;
      break;
    case 0x5C:
      crb->cmd_addr = (crb->cmd_addr & 0xFFFFFFFF00000000ull) | val;
      break;
    case 0x60:
      crb->cmd_addr = (crb->cmd_addr & 0xFFFFFFFFull) | ((uint64_t)val << 32);
      break;
    case 0x64:
      crb->rsp_size = val;
      break;
    case 0x68:
      crb->rsp_addr = (crb->rsp_addr & 0xFFFFFFFF00000000ull) | val;
      break;
    case 0x6C:
      crb->rsp_addr = (crb->rsp_addr & 0xFFFFFFFFull) | ((uint64_t)val << 32);
      break;
    default:
      break;
  }
}

static uint32_t tis_sts_value(const TpmTisState *tis) {
  uint8_t low = 0x04u;
  uint16_t burst = 0;
  if (tis->access & 0x20u) {
    low |= 0x80u;
    switch (tis->state) {
      case TIS_STATE_READY:
        low |= 0x40u;
        burst = (uint16_t)sizeof(tis->tx_buf);
        break;
      case TIS_STATE_RECEPTION: {
        uint32_t rem = (uint32_t)sizeof(tis->tx_buf) - tis->tx_len;
        burst = (uint16_t)(rem > 0xFFFFu ? 0xFFFFu : rem);
        bool more = true;
        if (tis->tx_len >= 6u) {
          uint32_t exp = ((uint32_t)tis->tx_buf[2] << 24) |
                         ((uint32_t)tis->tx_buf[3] << 16) |
                         ((uint32_t)tis->tx_buf[4] << 8) | tis->tx_buf[5];
          if (exp >= 10u && tis->tx_len >= exp)
            more = false;
        }
        if (more)
          low |= 0x08u;
        break;
      }
      case TIS_STATE_COMPLETION:
        if (tis->rx_pos < tis->rx_len) {
          low |= 0x10u;
          burst = (uint16_t)(tis->rx_len - tis->rx_pos);
        }
        break;
      default:
        burst = (uint16_t)sizeof(tis->tx_buf);
        break;
    }
  }
  return 0x04000000u | ((uint32_t)burst << 8) | low;
}

static void tis_submit(MimeVm *vm, TpmTisState *tis) {
  static const uint8_t fail[10] = {
    0x80, 0x01, 0, 0, 0, 10, 0, 0, 0x01, 0x01,
  };
  ssize_t r = -1;
  if (tis->tx_len >= 10u) {
    uint32_t cmd_len = ((uint32_t)tis->tx_buf[2] << 24) |
                       ((uint32_t)tis->tx_buf[3] << 16) |
                       ((uint32_t)tis->tx_buf[4] << 8) | tis->tx_buf[5];
    if (cmd_len >= 10u && cmd_len <= tis->tx_len &&
        cmd_len <= sizeof(tis->tx_buf)) {
      r = tpm_execute_cmd(vm, tis->tx_buf, cmd_len, tis->rx_buf,
                          sizeof(tis->rx_buf));
    }
  }
  if (r >= 10 && (size_t)r <= sizeof(tis->rx_buf)) {
    tis->rx_len = (uint32_t)r;
  }
  else {
    memcpy(tis->rx_buf, fail, sizeof(fail));
    tis->rx_len = (uint32_t)sizeof(fail);
  }
  tis->rx_pos = 0;
  tis->tx_len = 0;
  tis->state = TIS_STATE_COMPLETION;
}

static uint32_t tis_read_reg32(const TpmTisState *tis, uint32_t reg) {
  switch (reg) {
    case 0x000u:
      return tis->access;
    case 0x008u:
      return tis->int_enable;
    case 0x00Cu:
      return tis->int_vector;
    case 0x010u:
      return tis->int_status;
    case 0x014u:
      return tis->intf_cap;
    case 0x018u:
      return tis_sts_value(tis);
    case 0x030u:
      return tis->intf_id;
    case 0xF00u:
      return tis->did_vid;
    case 0xF04u:
      return tis->rid;
    default:
      return 0u;
  }
}

static void tis_write_byte(MimeVm *vm, TpmTisState *tis, uint32_t p,
                           uint8_t val) {
  if (p == 0x000u) {
    if (val & 0x20u) {
      tis->access &= ~0x20u;
      tis->state = TIS_STATE_IDLE;
      tis->tx_len = 0;
      tis->rx_len = 0;
      tis->rx_pos = 0;
    }
    if (val & 0x10u)
      tis->access &= ~0x10u;
    if (val & 0x0Au) {
      tis->access |= 0x20u;
      tis->state = TIS_STATE_IDLE;
    }
    tis->access |= 0x81u;
  }
  else if (p >= 0x008u && p < 0x00Cu) {
    uint32_t shift = (p - 0x008u) * 8u;
    tis->int_enable = (tis->int_enable & ~(0xFFu << shift)) |
                      ((uint32_t)val << shift);
  }
  else if (p == 0x00Cu) {
    tis->int_vector = val & 0x0Fu;
  }
  else if (p >= 0x010u && p < 0x014u) {
    uint32_t shift = (p - 0x010u) * 8u;
    tis->int_status &= ~((uint32_t)val << shift);
  }
  else if (p == 0x018u && (tis->access & 0x20u)) {
    if (val & 0x40u) {
      tis->state = TIS_STATE_READY;
      tis->tx_len = 0;
      tis->rx_len = 0;
      tis->rx_pos = 0;
    }
    else if (val & 0x20u) {
      if (tis->state == TIS_STATE_RECEPTION)
        tis_submit(vm, tis);
    }
    else if (val & 0x02u) {
      if (tis->state == TIS_STATE_COMPLETION)
        tis->rx_pos = 0;
    }
  }
  else if (p == 0x01Bu && (tis->access & 0x20u)) {
    if (val & 0x01u) {
      tis->state = TIS_STATE_READY;
      tis->tx_len = 0;
      tis->rx_len = 0;
      tis->rx_pos = 0;
    }
  }
}

static bool tis_mmio(MimeVm *vm, TpmTisState *tis, uint64_t off, uint32_t len,
                     bool is_write, uint8_t *data) {
  if (off >= 0x1000ull) {
    if (!is_write) {
      memset(data, 0, len);
      uint32_t lo = (uint32_t)(off & 0xFFFull);
      uint32_t reg = lo & ~3u;
      uint32_t v = 0;
      if (reg == 0x000u)
        v = 0x81u;
      else if (reg == 0x014u)
        v = tis->intf_cap;
      else if (reg == 0x030u)
        v = tis->intf_id;
      else if (reg == 0xF00u)
        v = tis->did_vid;
      else if (reg == 0xF04u)
        v = tis->rid;
      for (uint32_t i = 0; i < len; i++) {
        uint32_t p = (lo + i) & 0xFFFu;
        if ((p & ~3u) == reg)
          data[i] = (uint8_t)(v >> ((p & 3u) * 8u));
      }
    }
    return true;
  }
  bool is_fifo = (off >= 0x24ull && off <= 0x27ull) ||
                 (off >= 0x80ull && off <= 0x83ull);
  if (is_fifo) {
    if (is_write) {
      if ((tis->access & 0x20u) &&
          (tis->state == TIS_STATE_READY ||
           tis->state == TIS_STATE_RECEPTION)) {
        tis->state = TIS_STATE_RECEPTION;
        uint32_t room = (uint32_t)sizeof(tis->tx_buf) - tis->tx_len;
        uint32_t take = len < room ? len : room;
        if (take) {
          memcpy(tis->tx_buf + tis->tx_len, data, take);
          tis->tx_len += take;
        }
      }
    }
    else {
      memset(data, 0, len);
      if ((tis->access & 0x20u) && tis->state == TIS_STATE_COMPLETION &&
          tis->rx_pos < tis->rx_len) {
        uint32_t avail = tis->rx_len - tis->rx_pos;
        uint32_t take = len < avail ? len : avail;
        memcpy(data, tis->rx_buf + tis->rx_pos, take);
        tis->rx_pos += take;
      }
    }
    return true;
  }
  if (!is_write) {
    memset(data, 0, len);
    for (uint32_t i = 0; i < len; i++) {
      uint32_t p = (uint32_t)(off + i);
      uint32_t reg = p & ~3u;
      uint32_t shift = (p & 3u) * 8u;
      data[i] = (uint8_t)(tis_read_reg32(tis, reg) >> shift);
    }
  }
  else {
    for (uint32_t i = 0; i < len; i++)
      tis_write_byte(vm, tis, (uint32_t)(off + i), data[i]);
  }
  return true;
}

bool mime_tpm_mmio(MimeVm *vm, uint64_t addr, uint32_t len, bool is_write,
                   uint8_t *data) {
  MimeTpmCrb *crb = &vm->tpm_crb;
  if (!crb->initialized || !len || len > 8)
    return false;
  if (g_tpm_tis.active && g_tpm_tis.owner == vm) {
    if (addr < 0xFED40000ull || addr + len > 0xFED45000ull)
      return false;
    pthread_mutex_lock(&vm->tpm_lock);
    bool handled = tis_mmio(vm, &g_tpm_tis, addr - 0xFED40000ull, len,
                            is_write, data);
    pthread_mutex_unlock(&vm->tpm_lock);
    return handled;
  }
  uint64_t off = 0;
  bool hit = false;
  if ((crb->ctrl_area & 0xFFFull) != 0x40ull &&
      addr >= crb->ctrl_area && addr + len <= crb->ctrl_area + 0xFC0ull) {
    off = 0x40ull + (addr - crb->ctrl_area);
    hit = true;
  }
  else if (addr >= crb->base && addr + len <= crb->base + 0x5000ull) {
    off = addr - crb->base;
    hit = true;
  }
  else if (crb->base != 0xFED40000ull && addr >= 0xFED40000ull &&
           addr + len <= 0xFED45000ull) {
    off = addr - 0xFED40000ull;
    hit = true;
  }
  if (!hit)
    return false;
  uint32_t loc = (uint32_t)(off >> 12);
  uint32_t lo = (uint32_t)(off & 0xFFFull);
  if (loc >= 5u || lo + len > 0x1000u) {
    if (!is_write)
      memset(data, 0, len);
    return true;
  }
  pthread_mutex_lock(&vm->tpm_lock);
  if (lo >= 0x80u && lo + len <= 0x1000u) {
    if (crb_loc_active(crb, loc)) {
      if (is_write)
        memcpy(crb->data + (lo - 0x80u), data, len);
      else
        memcpy(data, crb->data + (lo - 0x80u), len);
    }
    else if (!is_write) {
      memset(data, 0, len);
    }
    pthread_mutex_unlock(&vm->tpm_lock);
    return true;
  }
  if (!is_write) {
    memset(data, 0, len);
    for (uint32_t i = 0; i < len; i++) {
      uint32_t p = lo + i;
      if (p >= 0x80u) {
        data[i] = crb_loc_active(crb, loc) ? crb->data[p - 0x80u] : 0u;
      }
      else {
        uint32_t reg = p & ~3u;
        uint32_t shift = (p & 3u) * 8u;
        data[i] = (uint8_t)(crb_read32(crb, loc, reg) >> shift);
      }
    }
  }
  else {
    uint32_t pos = 0;
    while (pos < len) {
      uint32_t p = lo + pos;
      if (p >= 0x80u) {
        if (crb_loc_active(crb, loc))
          crb->data[p - 0x80u] = data[pos];
        pos++;
        continue;
      }
      uint32_t reg = p & ~3u;
      uint32_t cur = crb_read32(crb, loc, reg);
      uint32_t start = p & 3u;
      uint32_t take = 4u - start;
      if (take > len - pos)
        take = len - pos;
      for (uint32_t k = 0; k < take; k++) {
        uint32_t shift = (start + k) * 8u;
        cur = (cur & ~(0xFFu << shift)) | ((uint32_t)data[pos + k] << shift);
      }
      crb_write32(vm, crb, loc, reg, cur);
      pos += take;
    }
  }
  pthread_mutex_unlock(&vm->tpm_lock);
  return true;
}

static void ioapic_add(MimeVm *vm, uint64_t base, uint32_t id)
{
  if (vm->ioapic_count >= 4)
    return;
  for (uint32_t i = 0; i < vm->ioapic_count; i++) {
    if (vm->ioapic_bases[i] == base)
      return;
  }
  uint32_t idx = vm->ioapic_count++;
  vm->ioapic_bases[idx] = base;
  vm->ioapic_ids[idx] = id;
  vm->ioapic_sels[idx] = 0;
  for (uint32_t r = 0; r < 48u; r++)
    vm->ioapic_redir[idx][r] = (r & 1u) ? 0u : 0x00010000u;
}

static void iommu_add(MimeVm *vm, uint64_t base, bool is_amd)
{
  uint64_t span = is_amd ? 0x4000ull : 0x1000ull;
  if (base < 0x100000ull || base > MIME_RAM_BASE - span ||
      (base & 0xFFFull) != 0)
    return;
  if (vm->iommu_count >= 4)
    return;
  for (uint32_t i = 0; i < vm->iommu_count; i++) {
    if (vm->iommu_bases[i] == base)
      return;
  }
  uint32_t idx = vm->iommu_count++;
  vm->iommu_bases[idx] = base;
  vm->iommu_is_amd[idx] = is_amd;
}

void mime_platform_timers_init(MimeVm *vm)
{
  uint16_t vendor_id = 0x8086u;
#if defined(__x86_64__)
  uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
  __asm__ volatile("cpuid"
                   : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                   : "a"(0u), "c"(0u));
  if (ebx == 0x68747541u)
    vendor_id = 0x1022u;
#endif
  vm->hpet_base = 0xFED00000ull;
  vm->hpet_start_ns = mime_now_ns();
  vm->hpet_gen_conf = 1ull;
  vm->hpet_counter_base = 0ull;
  vm->hpet_int_status = 0ull;
  vm->hpet_block_id = ((uint32_t)vendor_id << 16) | 0xA201u;
  vm->pm_tmr_port = 0;
  vm->pm_tmr_32bit = false;
  vm->pm_tmr_start_ns = vm->hpet_start_ns;
  vm->ioapic_count = 0;
  memset(vm->ioapic_bases, 0, sizeof(vm->ioapic_bases));
  memset(vm->ioapic_sels, 0, sizeof(vm->ioapic_sels));
  memset(vm->ioapic_ids, 0, sizeof(vm->ioapic_ids));
  memset(vm->ioapic_redir, 0, sizeof(vm->ioapic_redir));
  vm->iommu_count = 0;
  memset(vm->iommu_bases, 0, sizeof(vm->iommu_bases));
  memset(vm->iommu_is_amd, 0, sizeof(vm->iommu_is_amd));
  vm->iommu_dmar_haw = vm->hv_phys_bits > 0
                           ? (uint8_t)(vm->hv_phys_bits - 1u)
                           : 38u;
  memset(vm->cmos_idx, 0, sizeof(vm->cmos_idx));
  memset(vm->cmos_ram, 0, sizeof(vm->cmos_ram));
  vm->cmos_ram[0x0A] = 0x26u;
  vm->cmos_ram[0x0B] = 0x02u;
  vm->cmos_ram[0x0C] = 0x00u;
  vm->cmos_ram[0x0D] = 0x80u;
  vm->cmos_ram[0x0E] = 0x00u;
  vm->cmos_ram[0x0F] = 0x00u;
  vm->cmos_ram[0x14] = 0x01u;
  vm->cmos_ram[0x15] = 0x80u;
  vm->cmos_ram[0x16] = 0x02u;
  uint64_t ext_kb = vm->ram_size > 0x100000ull
                        ? (vm->ram_size - 0x100000ull) / 1024ull
                        : 0ull;
  uint16_t ext16 = ext_kb > 0xFFFFull ? 0xFFFFu : (uint16_t)ext_kb;
  vm->cmos_ram[0x17] = (uint8_t)ext16;
  vm->cmos_ram[0x18] = (uint8_t)(ext16 >> 8);
  vm->cmos_ram[0x30] = (uint8_t)ext16;
  vm->cmos_ram[0x31] = (uint8_t)(ext16 >> 8);
  if (vm->ram_size > (16ull << 20)) {
    uint64_t above16 = (vm->ram_size - (16ull << 20)) >> 16;
    if (above16 > 0xFFFFull)
      above16 = 0xFFFFull;
    vm->cmos_ram[0x34] = (uint8_t)above16;
    vm->cmos_ram[0x35] = (uint8_t)(above16 >> 8);
  }
  uint16_t cmos_sum = 0;
  for (int r = 0x10; r <= 0x2D; r++)
    cmos_sum = (uint16_t)(cmos_sum + vm->cmos_ram[r]);
  vm->cmos_ram[0x2E] = (uint8_t)(cmos_sum >> 8);
  vm->cmos_ram[0x2F] = (uint8_t)cmos_sum;
  memset(vm->pit_ch, 0, sizeof(vm->pit_ch));
  for (int c = 0; c < 3; c++) {
    vm->pit_ch[c].reload = 0u;
    vm->pit_ch[c].mode = 3u;
    vm->pit_ch[c].access = 3u;
    vm->pit_ch[c].active = true;
    vm->pit_ch[c].start_ns = vm->hpet_start_ns;
  }
  vm->port61 = 0x00u;
  if (vm->boot && vm->boot->firmware_phys &&
      vm->boot->firmware_size >= sizeof(MimeFirmware)) {
    const MimeFirmware *fw =
        (const MimeFirmware *)(vm->ram + MIME_LAYOUT_FIRMWARE);
    if (fw->magic == MIME_FIRMWARE_MAGIC) {
      for (uint32_t i = 0; i < fw->count; i++) {
        const MimeFirmwareTable *t = &fw->tables[i];
        if ((uint64_t)t->offset + t->length > vm->boot->firmware_size)
          continue;
        const uint8_t *tbl = (const uint8_t *)fw + t->offset;
        if (t->signature == 0x54455048u && t->length >= 52) {
          uint32_t bid = 0;
          memcpy(&bid, tbl + 36, sizeof(bid));
          if (bid && bid != 0xFFFFFFFFu)
            vm->hpet_block_id = bid;
          uint64_t addr = 0;
          memcpy(&addr, tbl + 44, sizeof(addr));
          if (addr >= 0x100000ull && addr < MIME_RAM_BASE)
            vm->hpet_base = addr & ~0xFFFull;
        }
        else if (t->signature == 0x43495041u && t->length >= 44) {
          uint32_t pos = 44;
          while (pos + 2 <= t->length) {
            uint8_t type = tbl[pos];
            uint8_t rlen = tbl[pos + 1];
            if (rlen < 2 || pos + rlen > t->length)
              break;
            if (type == 1 && rlen >= 12) {
              uint32_t addr = 0;
              memcpy(&addr, tbl + pos + 4, sizeof(addr));
              if (addr >= 0x100000u && addr < 0xFEE00000u)
                ioapic_add(vm, (uint64_t)addr & ~0xFFFull, tbl[pos + 2]);
            }
            pos += rlen;
          }
        }
        else if (t->signature == 0x53525649u && t->length >= 48) {
          uint32_t pos = 48;
          while (pos + 4 <= t->length) {
            uint8_t type = tbl[pos];
            uint16_t rlen = 0;
            memcpy(&rlen, tbl + pos + 2, sizeof(rlen));
            if (rlen < 4 || pos + rlen > t->length)
              break;
            if ((type == 0x10u || type == 0x11u || type == 0x40u) &&
                rlen >= 16) {
              uint64_t base = 0;
              memcpy(&base, tbl + pos + 8, sizeof(base));
              if (base >= 0x100000ull && base < MIME_RAM_BASE &&
                  (base & 0xFFFull) == 0)
                iommu_add(vm, base, true);
            }
            pos += rlen;
          }
        }
        else if (t->signature == 0x52414D44u && t->length >= 48) {
          if (tbl[36])
            vm->iommu_dmar_haw = tbl[36];
          uint32_t pos = 48;
          while (pos + 4 <= t->length) {
            uint16_t type = 0, rlen = 0;
            memcpy(&type, tbl + pos, sizeof(type));
            memcpy(&rlen, tbl + pos + 2, sizeof(rlen));
            if (rlen < 4 || pos + rlen > t->length)
              break;
            if (type == 0u && rlen >= 16) {
              uint64_t base = 0;
              memcpy(&base, tbl + pos + 8, sizeof(base));
              if (base >= 0x100000ull && base < MIME_RAM_BASE &&
                  (base & 0xFFFull) == 0)
                iommu_add(vm, base, false);
            }
            pos += rlen;
          }
        }
        else if (t->signature == 0x50434146u && t->length >= 116) {
          uint32_t pm_blk = 0, flags = 0;
          memcpy(&pm_blk, tbl + 76, sizeof(pm_blk));
          memcpy(&flags, tbl + 112, sizeof(flags));
          vm->pm_tmr_32bit = (flags & (1u << 8)) != 0;
          if (t->length >= 220 && tbl[208] == 1) {
            uint64_t xaddr = 0;
            memcpy(&xaddr, tbl + 212, sizeof(xaddr));
            if (xaddr > 0 && xaddr <= 0xFFFFu)
              vm->pm_tmr_port = (uint16_t)xaddr;
          }
          if (!vm->pm_tmr_port && pm_blk > 0 && pm_blk <= 0xFFFFu)
            vm->pm_tmr_port = (uint16_t)pm_blk;
        }
      }
    }
  }
  if (!vm->ioapic_count)
    ioapic_add(vm, 0xFEC00000ull, 0u);
}

static uint64_t hpet_counter_now(const MimeVm *vm)
{
  uint64_t ticks = vm->hpet_counter_base;
  if (vm->hpet_gen_conf & 1ull) {
    uint64_t now = mime_now_ns();
    uint64_t ns = now > vm->hpet_start_ns ? now - vm->hpet_start_ns : 0ull;
    ticks += (uint64_t)(((__uint128_t)ns * 14318180ull) / 1000000000ull);
  }
  if (!(vm->hpet_block_id & (1u << 13)))
    ticks &= 0xFFFFFFFFull;
  return ticks;
}

static uint64_t hpet_read64(const MimeVm *vm, uint32_t reg)
{
  switch (reg) {
    case 0x00:
      return (uint64_t)vm->hpet_block_id | (69841279ull << 32);
    case 0x10:
      return vm->hpet_gen_conf;
    case 0x20:
      return vm->hpet_int_status;
    case 0xF0:
      return hpet_counter_now(vm);
    default:
      if (reg >= 0x100u && (reg & 0x1Fu) == 0) {
        uint32_t idx = (reg - 0x100u) >> 5;
        uint32_t count = ((vm->hpet_block_id >> 8) & 0x1Fu) + 1u;
        if (idx < count)
          return (vm->hpet_block_id & (1u << 13)) ? 0x30ull : 0x10ull;
      }
      return 0;
  }
}

static void hpet_write64(MimeVm *vm, uint32_t reg, uint64_t val)
{
  switch (reg) {
    case 0x10: {
      bool was_en = (vm->hpet_gen_conf & 1ull) != 0;
      bool now_en = (val & 1ull) != 0;
      if (was_en && !now_en)
        vm->hpet_counter_base = hpet_counter_now(vm);
      else if (!was_en && now_en)
        vm->hpet_start_ns = mime_now_ns();
      vm->hpet_gen_conf = val & 3ull;
      break;
    }
    case 0x20:
      vm->hpet_int_status &= ~val;
      break;
    case 0xF0:
      if (!(vm->hpet_block_id & (1u << 13)))
        val &= 0xFFFFFFFFull;
      vm->hpet_counter_base = val;
      vm->hpet_start_ns = mime_now_ns();
      break;
    default:
      break;
  }
}

static uint32_t ioapic_read_reg(const MimeVm *vm, uint32_t idx, uint32_t sel)
{
  switch (sel) {
    case 0x00:
      return (vm->ioapic_ids[idx] & 0xFu) << 24;
    case 0x01:
      return (23u << 16) | 0x20u;
    case 0x02:
      return (vm->ioapic_ids[idx] & 0xFu) << 24;
    default:
      if (sel >= 0x10u && sel < 0x40u)
        return vm->ioapic_redir[idx][sel - 0x10u];
      return 0;
  }
}

static void ioapic_write_reg(MimeVm *vm, uint32_t idx, uint32_t sel,
                             uint32_t val)
{
  if (sel == 0x00u)
    vm->ioapic_ids[idx] = (val >> 24) & 0xFu;
  else if (sel >= 0x10u && sel < 0x40u)
    vm->ioapic_redir[idx][sel - 0x10u] = val;
}

static uint64_t iommu_read64(const MimeVm *vm, bool is_amd, uint32_t idx,
                             uint32_t reg)
{
  bool active = vm->hv_host_iommu || (vm->boot && vm->boot->host_iommu);
  if (is_amd) {
    uint64_t base_pa = 0x000000007F400000ull + (uint64_t)idx * 0x40000ull;
    switch (reg) {
      case 0x00:
        return active ? (base_pa | 0x1FFull) : 0ull;
      case 0x08:
        return active ? ((base_pa + 0x10000ull) | (8ull << 56)) : 0ull;
      case 0x10:
        return active ? ((base_pa + 0x20000ull) | (8ull << 56)) : 0ull;
      case 0x18:
        return active ? 0x000000000000100Full : 0ull;
      case 0x30:
        return 0x0000000000002849ull;
      case 0x2020:
        return active ? 0x30ull : 0ull;
      default:
        return 0ull;
    }
  }
  uint64_t haw = vm->iommu_dmar_haw ? vm->iommu_dmar_haw : 38u;
  if (haw < 38u)
    haw = 38u;
  if (haw > 56u)
    haw = 56u;
  uint64_t base_pa = 0x000000007F400000ull + (uint64_t)idx * 0x10000ull;
  switch (reg) {
    case 0x00:
      return 0x10ull;
    case 0x08: {
      uint64_t sagaw = haw >= 47u ? 0x06ull : 0x02ull;
      return 0x02ull | (1ull << 5) | (1ull << 6) | (sagaw << 8) |
             ((haw & 0x3Full) << 16) | (1ull << 22) | (0x22ull << 24) |
             (0x3ull << 34) | (1ull << 39) | (0x07ull << 40) |
             (0x12ull << 48) | (1ull << 54) | (1ull << 55);
    }
    case 0x10:
      return 0x0000000000F0105Eull;
    case 0x18:
      return active ? (0xC7000000ull << 32) : 0ull;
    case 0x20:
      return active ? base_pa : 0ull;
    case 0x90:
      return active ? (base_pa + 0x4000ull) : 0ull;
    case 0xB8:
      return active ? ((base_pa + 0x8000ull) | 0x0Bull) : 0ull;
    default:
      return 0ull;
  }
}

bool mime_platform_mmio(MimeVm *vm, uint64_t addr, uint32_t len, bool is_write,
                        uint8_t *data)
{
  if (!len || len > 8)
    return false;
  if (addr < 0xE0000ull && addr + len <= 0xE0000ull) {
    if (!is_write)
      memset(data, 0, len);
    return true;
  }
  if (vm->bios_rom_ready && addr >= 0xE0000ull && addr + len <= 0x100000ull) {
    if (!is_write)
      memcpy(data, vm->bios_rom + (addr - 0xE0000ull), len);
    return true;
  }
  if (vm->hpet_base && addr >= vm->hpet_base &&
      addr + len <= vm->hpet_base + 0x1000ull) {
    uint32_t off = (uint32_t)(addr - vm->hpet_base);
    pthread_mutex_lock(&g_platform_lock);
    if (!is_write) {
      uint32_t reg = off & ~7u;
      uint64_t val = hpet_read64(vm, reg);
      for (uint32_t i = 0; i < len; i++) {
        uint32_t p = off + i;
        if ((p & ~7u) != reg) {
          reg = p & ~7u;
          val = hpet_read64(vm, reg);
        }
        data[i] = (uint8_t)(val >> ((p & 7u) * 8u));
      }
    }
    else {
      uint32_t pos = 0;
      while (pos < len) {
        uint32_t p = off + pos;
        uint32_t reg = p & ~7u;
        uint32_t start = p & 7u;
        uint32_t take = 8u - start;
        if (take > len - pos)
          take = len - pos;
        uint64_t cur = hpet_read64(vm, reg);
        for (uint32_t k = 0; k < take; k++) {
          uint32_t shift = (start + k) * 8u;
          cur = (cur & ~(0xFFull << shift)) | ((uint64_t)data[pos + k] << shift);
        }
        hpet_write64(vm, reg, cur);
        pos += take;
      }
    }
    pthread_mutex_unlock(&g_platform_lock);
    return true;
  }
  for (uint32_t i = 0; i < vm->ioapic_count; i++) {
    uint64_t base = vm->ioapic_bases[i];
    if (!base || addr < base || addr + len > base + 0x1000ull)
      continue;
    uint32_t off = (uint32_t)(addr - base);
    pthread_mutex_lock(&g_platform_lock);
    if (off == 0x00u && len <= 4) {
      if (is_write) {
        uint32_t v = 0;
        memcpy(&v, data, len);
        vm->ioapic_sels[i] = v & 0xFFu;
      }
      else {
        uint32_t v = vm->ioapic_sels[i];
        memcpy(data, &v, len);
      }
    }
    else if (off == 0x10u && len <= 4) {
      uint32_t sel = vm->ioapic_sels[i];
      if (is_write) {
        uint32_t cur = ioapic_read_reg(vm, i, sel);
        uint32_t v = 0;
        memcpy(&v, data, len);
        uint32_t mask = len == 4u ? 0xFFFFFFFFu : ((1u << (len * 8u)) - 1u);
        ioapic_write_reg(vm, i, sel, (cur & ~mask) | (v & mask));
      }
      else {
        uint32_t v = ioapic_read_reg(vm, i, sel);
        memcpy(data, &v, len);
      }
    }
    else if (!is_write) {
      memset(data, 0, len);
    }
    pthread_mutex_unlock(&g_platform_lock);
    return true;
  }
  for (uint32_t i = 0; i < vm->iommu_count; i++) {
    uint64_t base = vm->iommu_bases[i];
    uint64_t span = vm->iommu_is_amd[i] ? 0x4000ull : 0x1000ull;
    if (!base || addr < base || addr + len > base + span)
      continue;
    if (!is_write) {
      uint32_t off = (uint32_t)(addr - base);
      uint32_t reg = off & ~7u;
      uint64_t val = iommu_read64(vm, vm->iommu_is_amd[i], i, reg);
      for (uint32_t k = 0; k < len; k++) {
        uint32_t p = off + k;
        if ((p & ~7u) != reg) {
          reg = p & ~7u;
          val = iommu_read64(vm, vm->iommu_is_amd[i], i, reg);
        }
        data[k] = (uint8_t)(val >> ((p & 7u) * 8u));
      }
    }
    return true;
  }
  return false;
}

static uint8_t cmos_enc(uint8_t v, bool bin)
{
  if (bin)
    return v;
  return (uint8_t)(((v / 10u) << 4) | (v % 10u));
}

static uint8_t cmos_read_reg(MimeVm *vm, uint8_t idx)
{
  if (idx == 0x0Cu) {
    __atomic_store_n(&vm->cmos_ram[0x0C], 0u, __ATOMIC_RELAXED);
    return 0u;
  }
  if (idx == 0x0Au) {
    uint8_t v = __atomic_load_n(&vm->cmos_ram[0x0A], __ATOMIC_RELAXED) & 0x7Fu;
    struct timespec ts = {};
    if (clock_gettime(CLOCK_REALTIME, &ts) == 0 && ts.tv_nsec >= 999756000L)
      v |= 0x80u;
    return v;
  }
  if (idx == 0x00u || idx == 0x02u || idx == 0x04u || idx == 0x06u ||
      idx == 0x07u || idx == 0x08u || idx == 0x09u || idx == 0x32u) {
    time_t now = time(nullptr);
    struct tm tm = {};
    gmtime_r(&now, &tm);
    uint8_t reg_b = __atomic_load_n(&vm->cmos_ram[0x0B], __ATOMIC_RELAXED);
    bool bin = (reg_b & 0x04u) != 0;
    switch (idx) {
      case 0x00u: {
        uint8_t sec = tm.tm_sec > 59 ? 59u : (uint8_t)tm.tm_sec;
        return cmos_enc(sec, bin);
      }
      case 0x02u:
        return cmos_enc((uint8_t)tm.tm_min, bin);
      case 0x04u: {
        uint8_t h = (uint8_t)tm.tm_hour;
        if (!(reg_b & 0x02u)) {
          uint8_t pm = h >= 12u ? 0x80u : 0u;
          h = (uint8_t)(h % 12u);
          if (h == 0u)
            h = 12u;
          return (uint8_t)(cmos_enc(h, bin) | pm);
        }
        return cmos_enc(h, bin);
      }
      case 0x06u:
        return cmos_enc((uint8_t)(tm.tm_wday + 1), bin);
      case 0x07u:
        return cmos_enc((uint8_t)tm.tm_mday, bin);
      case 0x08u:
        return cmos_enc((uint8_t)(tm.tm_mon + 1), bin);
      case 0x09u:
        return cmos_enc((uint8_t)(tm.tm_year % 100), bin);
      case 0x32u:
        return cmos_enc((uint8_t)((tm.tm_year + 1900) / 100), bin);
      default:
        break;
    }
  }
  return __atomic_load_n(&vm->cmos_ram[idx], __ATOMIC_RELAXED);
}

static void cmos_write_reg(MimeVm *vm, uint8_t idx, uint8_t val)
{
  if (idx == 0x0Cu || idx == 0x0Du)
    return;
  if (idx == 0x0Au)
    val &= 0x7Fu;
  __atomic_store_n(&vm->cmos_ram[idx], val, __ATOMIC_RELAXED);
}

static uint16_t pit_current_count(const MimePitChan *ch)
{
  uint64_t reload = ch->reload ? (uint64_t)ch->reload : 65536ull;
  if (!ch->active)
    return (uint16_t)reload;
  uint64_t now = mime_now_ns();
  uint64_t ns = now > ch->start_ns ? now - ch->start_ns : 0ull;
  uint64_t ticks = (uint64_t)(((__uint128_t)ns * 1193182ull) / 1000000000ull);
  uint64_t rem = ticks % reload;
  return (uint16_t)((reload - rem) & 0xFFFFu);
}

static bool pit_ch2_out(const MimeVm *vm)
{
  const MimePitChan *ch = &vm->pit_ch[2];
  if (!(vm->port61 & 0x01u))
    return ch->mode != 0u;
  if (!ch->active)
    return ch->mode != 0u;
  uint64_t reload = ch->reload ? (uint64_t)ch->reload : 65536ull;
  uint64_t now = mime_now_ns();
  uint64_t ns = now > ch->start_ns ? now - ch->start_ns : 0ull;
  uint64_t ticks = (uint64_t)(((__uint128_t)ns * 1193182ull) / 1000000000ull);
  if (ch->mode == 0u || ch->mode == 1u || ch->mode == 4u || ch->mode == 5u)
    return ticks >= reload;
  if (ch->mode == 2u)
    return (ticks % reload) != (reload - 1ull);
  return (ticks % reload) < (reload >> 1);
}

bool mime_platform_io(MimeVm *vm, uint16_t port, uint32_t size, bool is_write,
                      uint8_t *data)
{
  if (port >= 0x40u && port <= 0x43u) {
    if (size != 1u)
      return false;
    pthread_mutex_lock(&g_platform_lock);
    if (port == 0x43u) {
      if (is_write) {
        uint8_t cmd = data[0];
        uint8_t ch_idx = (cmd >> 6) & 3u;
        if (ch_idx < 3u) {
          MimePitChan *ch = &vm->pit_ch[ch_idx];
          uint8_t acc = (cmd >> 4) & 3u;
          if (acc == 0u) {
            if (!ch->latched) {
              ch->latch = pit_current_count(ch);
              ch->latched = true;
              ch->read_hi = 0u;
            }
          }
          else {
            ch->access = acc;
            ch->mode = (cmd >> 1) & 7u;
            ch->read_hi = 0u;
            ch->write_hi = 0u;
            ch->latched = false;
            ch->active = false;
          }
        }
        else if (!(cmd & 0x20u)) {
          for (uint8_t i = 0; i < 3u; i++) {
            if ((cmd & (1u << (i + 1u))) && !vm->pit_ch[i].latched) {
              vm->pit_ch[i].latch = pit_current_count(&vm->pit_ch[i]);
              vm->pit_ch[i].latched = true;
              vm->pit_ch[i].read_hi = 0u;
            }
          }
        }
      }
      else {
        data[0] = 0xFFu;
      }
    }
    else {
      MimePitChan *ch = &vm->pit_ch[port - 0x40u];
      if (is_write) {
        bool done = false;
        if (ch->access == 1u) {
          ch->reload = (ch->reload & 0xFF00u) | data[0];
          done = true;
        }
        else if (ch->access == 2u) {
          ch->reload = (ch->reload & 0x00FFu) | ((uint16_t)data[0] << 8);
          done = true;
        }
        else {
          if (!ch->write_hi) {
            ch->reload = (ch->reload & 0xFF00u) | data[0];
            ch->write_hi = 1u;
          }
          else {
            ch->reload = (ch->reload & 0x00FFu) | ((uint16_t)data[0] << 8);
            ch->write_hi = 0u;
            done = true;
          }
        }
        if (done) {
          ch->start_ns = mime_now_ns();
          ch->active = true;
        }
      }
      else {
        uint16_t val = ch->latched ? ch->latch : pit_current_count(ch);
        if (ch->access == 1u) {
          data[0] = (uint8_t)val;
          ch->latched = false;
        }
        else if (ch->access == 2u) {
          data[0] = (uint8_t)(val >> 8);
          ch->latched = false;
        }
        else {
          if (!ch->read_hi) {
            data[0] = (uint8_t)val;
            ch->read_hi = 1u;
          }
          else {
            data[0] = (uint8_t)(val >> 8);
            ch->read_hi = 0u;
            ch->latched = false;
          }
        }
      }
    }
    pthread_mutex_unlock(&g_platform_lock);
    return true;
  }
  if (port == 0x61u) {
    if (size != 1u)
      return false;
    pthread_mutex_lock(&g_platform_lock);
    if (is_write) {
      bool was_gate = (vm->port61 & 0x01u) != 0;
      vm->port61 = (vm->port61 & ~0x03u) | (data[0] & 0x03u);
      bool now_gate = (vm->port61 & 0x01u) != 0;
      if (!was_gate && now_gate) {
        vm->pit_ch[2].start_ns = mime_now_ns();
        vm->pit_ch[2].active = true;
      }
    }
    else {
      uint8_t v = vm->port61 & 0x03u;
      if (((mime_now_ns() / 15085ull) & 1ull) != 0)
        v |= 0x10u;
      if (pit_ch2_out(vm))
        v |= 0x20u;
      data[0] = v;
    }
    pthread_mutex_unlock(&g_platform_lock);
    return true;
  }
  if (port >= 0x70u && port <= 0x73u) {
    if (size != 1u)
      return false;
    switch (port) {
      case 0x70u:
        if (is_write) {
          __atomic_store_n(&vm->cmos_idx[0], data[0] & 0x7Fu,
                           __ATOMIC_RELAXED);
        }
        else {
          data[0] = 0xFFu;
        }
        return true;
      case 0x71u: {
        uint8_t idx =
            __atomic_load_n(&vm->cmos_idx[0], __ATOMIC_RELAXED) & 0x7Fu;
        if (is_write)
          cmos_write_reg(vm, idx, data[0]);
        else
          data[0] = cmos_read_reg(vm, idx);
        return true;
      }
      case 0x72u:
        if (is_write) {
          __atomic_store_n(&vm->cmos_idx[1], data[0] & 0x7Fu,
                           __ATOMIC_RELAXED);
        }
        else {
          data[0] = 0xFFu;
        }
        return true;
      case 0x73u: {
        uint8_t idx =
            0x80u |
            (__atomic_load_n(&vm->cmos_idx[1], __ATOMIC_RELAXED) & 0x7Fu);
        if (is_write)
          __atomic_store_n(&vm->cmos_ram[idx], data[0], __ATOMIC_RELAXED);
        else
          data[0] = __atomic_load_n(&vm->cmos_ram[idx], __ATOMIC_RELAXED);
        return true;
      }
      default:
        break;
    }
  }
  if (!vm->pm_tmr_port || port != vm->pm_tmr_port || size != 4)
    return false;
  if (!is_write) {
    uint64_t ns = mime_now_ns() - vm->pm_tmr_start_ns;
    uint64_t ticks = (uint64_t)(((__uint128_t)ns * 3579545ull) / 1000000000ull);
    uint32_t val =
        vm->pm_tmr_32bit ? (uint32_t)ticks : (uint32_t)(ticks & 0x00FFFFFFu);
    memcpy(data, &val, sizeof(val));
  }
  return true;
}
