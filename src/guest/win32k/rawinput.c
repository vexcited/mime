/*
 * registered processes receive WM_INPUT before legacy messages; RIDEV_NOLEGACY suppresses the latter. packets stay
 * valid until the ring wraps, unlike Windows, which frees them after message processing. guessed: no program
 * reads a packet that late. the host pointer follows ClipCursor and locks for relative motion when the foreground
 * program hides and confines the cursor, captures raw input, or recenters it.
 */
#include "win32k.h"

NTKERNELAPI extern MimeBootInfo *HalBootInfo;
NTKERNELAPI NTSTATUS NTAPI IoGetDeviceInterfaces(
  const GUID *klass,
  PVOID pdo,
  ULONG flags,
  PWSTR *list
);

static PUCHAR g_kbd_preparsed;
static ULONG g_kbd_preparsed_len;
static PUCHAR g_mou_preparsed;
static ULONG g_mou_preparsed_len;

static BOOLEAN hid_input_preparsed(BOOLEAN is_mouse, const UCHAR **data,
                                   ULONG *length)
{
  PUCHAR *cache = is_mouse ? &g_mou_preparsed : &g_kbd_preparsed;
  ULONG *cache_len = is_mouse ? &g_mou_preparsed_len : &g_kbd_preparsed_len;
  if (!*cache) {
    UNICODE_STRING dev_name;
    RtlInitUnicodeString(
      &dev_name, is_mouse ? L"\\Device\\PointerClass0"
                          : L"\\Device\\KeyboardClass0");
    PFILE_OBJECT fo = nullptr;
    PDEVICE_OBJECT dev = nullptr;
    if (NT_SUCCESS(IoGetDeviceObjectPointer(
          &dev_name, FILE_READ_DATA, &fo, &dev))) {
      struct {
        ULONG DescriptorSize;
        BOOLEAN Polled;
        UCHAR Reserved;
        USHORT VendorID;
        USHORT ProductID;
        USHORT VersionNumber;
      } ci = {};
      KEVENT ev;
      IO_STATUS_BLOCK iosb = {};
      KeInitializeEvent(&ev, NotificationEvent, FALSE);
      PIRP irp = IoBuildDeviceIoControlRequest(
        0x000B01A8u, dev, nullptr, 0, &ci, sizeof(ci), FALSE, &ev, &iosb);
      NTSTATUS st =
        irp ? IofCallDriver(dev, irp) : STATUS_INSUFFICIENT_RESOURCES;
      if (st == STATUS_PENDING) {
        KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, nullptr);
        st = iosb.Status;
      }
      if (NT_SUCCESS(st) && ci.DescriptorSize > 0 &&
          ci.DescriptorSize <= 65536u) {
        PUCHAR buf = ExAllocatePool2(
          POOL_FLAG_NON_PAGED, ci.DescriptorSize, 'PdiH');
        if (buf) {
          memset(&iosb, 0, sizeof(iosb));
          KeInitializeEvent(&ev, NotificationEvent, FALSE);
          irp = IoBuildDeviceIoControlRequest(
            0x000B0193u, dev, nullptr, 0, buf, ci.DescriptorSize, FALSE, &ev,
            &iosb);
          st = irp ? IofCallDriver(dev, irp) : STATUS_INSUFFICIENT_RESOURCES;
          if (st == STATUS_PENDING) {
            KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, nullptr);
            st = iosb.Status;
          }
          if (NT_SUCCESS(st)) {
            *cache = buf;
            *cache_len = ci.DescriptorSize;
          }
          else {
            ExFreePool(buf);
          }
        }
      }
      ObDereferenceObject(fo);
    }
  }
  if (!*cache || !*cache_len) {
    return FALSE;
  }
  *data = *cache;
  *length = *cache_len;
  return TRUE;
}

#define KEYBOARD_HANDLE ((HANDLE)(ULONG_PTR)0x10041)
#define MOUSE_HANDLE ((HANDLE)(ULONG_PTR)0x10043)

static const GUID GUID_DEVINTERFACE_KEYBOARD = {
  0x884b96c3, 0x56ef, 0x11d1,
  {0xbc, 0x8c, 0x00, 0xa0, 0xc9, 0x14, 0x05, 0xdd}
};
static const GUID GUID_DEVINTERFACE_MOUSE = {
  0x378de44c, 0x56ef, 0x11d1,
  {0xbc, 0x8c, 0x00, 0xa0, 0xc9, 0x14, 0x05, 0xdd}
};

static ULONG hid_input_hash(USHORT vid, USHORT pid, BOOLEAN is_mouse)
{
  ULONG64 h = 0xCBF29CE484222325ull;
  if (HalBootInfo) {
    h ^= HalBootInfo->install_filetime;
    for (ULONG i = 0; i < 16; i++)
      h = (h ^ HalBootInfo->system_uuid[i]) * 0x100000001B3ull;
  }
  h = (h ^ vid) * 0x100000001B3ull;
  h = (h ^ pid) * 0x100000001B3ull;
  h = (h ^ (is_mouse ? 1u : 0u)) * 0x100000001B3ull;
  ULONG id = (ULONG)(h ^ (h >> 32));
  return id ? id : 0x10000001u;
}

static void input_device_name(BOOLEAN keyboard, WCHAR *out, ULONG chars)
{
  PWSTR list = nullptr;
  const GUID *guid = keyboard
    ? &GUID_DEVINTERFACE_KEYBOARD
    : &GUID_DEVINTERFACE_MOUSE;
  if (NT_SUCCESS(IoGetDeviceInterfaces(guid, nullptr, 0, &list)) && list) {
    if (list[0]) {
      ULONG n = (ULONG)wcslen(list);
      if (n >= chars)
        n = chars - 1;
      memcpy(out, list, n * sizeof(WCHAR));
      out[n] = 0;
      if (n >= 4 && out[0] == L'\\' && out[1] == L'?' &&
          out[2] == L'?' && out[3] == L'\\') {
        out[1] = L'\\';
        out[2] = L'?';
      }
      ExFreePool(list);
      return;
    }
    ExFreePool(list);
  }

  BOOLEAN is_mouse = !keyboard;
  const MimeBootHid *hid = HalBootInfo
    ? (is_mouse ? &HalBootInfo->hid_mou : &HalBootInfo->hid_kbd)
    : nullptr;
  BOOLEAN virt = hid && (hid->bus == 0x06u || hid->vendor_id == 0x0627u ||
                         hid->vendor_id == 0x1AF4u ||
                         hid->vendor_id == 0x80EEu ||
                         hid->vendor_id == 0x15ADu ||
                         hid->vendor_id == 0x0E0Fu);
  USHORT vid = (hid && !virt && hid->vendor_id) ? hid->vendor_id : 0x045Eu;
  USHORT pid = (hid && !virt && hid->product_id)
    ? hid->product_id
    : (is_mouse ? 0x0040u : 0x0750u);
  ULONG id = hid_input_hash(vid, pid, is_mouse);
  PCWSTR suffix = keyboard
    ? L"{884b96c3-56ef-11d1-bc8c-00a0c91405dd}"
    : L"{378de44c-56ef-11d1-bc8c-00a0c91405dd}";
  if (hid && !virt && hid->bus == 0x0005u) {
    _snwprintf(
      out, chars - 1,
      L"\\\\?\\HID#{00001124-0000-1000-8000-00805f9b34fb}_VID&0002%04X_PID&%04X"
      L"#8&%08x&0&%04u#%ls",
      vid, pid, id, is_mouse ? 1u : 0u, suffix
    );
  }
  else {
    _snwprintf(
      out, chars - 1, L"\\\\?\\HID#VID_%04X&PID_%04X#7&%08x&0&%04u#%ls",
      vid, pid, id, is_mouse ? 1u : 0u, suffix
    );
  }
  out[chars - 1] = 0;
}

#define MAX_REGISTRATIONS 64
#define RING 1024
#define MAX_PADS 16
#define MAX_HID_DATA 32
#define MAX_PACKET (sizeof(RAWINPUTHEADER) + 8 + MAX_HID_DATA)

typedef struct W32RAW {
    RAWINPUTDEVICE Devices[MAX_REGISTRATIONS];
    ULONG Count;
    BOOLEAN Warped; /* moved the hidden cursor with SetCursorPos. */
} W32RAW;

typedef struct PACKET {
    ULONG Serial;
    DWORD Type;
    HANDLE Device;
    WPARAM Wparam;
    union {
        RAWMOUSE Mouse;
        RAWKEYBOARD Keyboard;
        struct {
            DWORD SizeHid, Count;
            BYTE Data[MAX_HID_DATA];
        } Hid;
    };
} PACKET;

/* a game controller HID collection exposed through raw input. */
typedef struct HID_DEVICE {
    BOOLEAN Used;
    ULONG HostId;
    HANDLE Handle;
    MIME_PAD_HID Info;
} HID_DEVICE;

static HID_DEVICE g_hid[MAX_PADS];
static ULONG g_hid_handles;

static PACKET g_ring[RING];
static ULONG g_serial;

static RECT g_clip;
static BOOLEAN g_clipped;
static W32PROCESS *g_clip_owner;
static ULONG g_pointer = MIME_POINTER_FREE, g_pointer_window;
static RECT g_pointer_rect;

/* the cursor. */

static RECT screen(void)
{
    return MonitorVirtualScreen();
}

/* use the clip rectangle or the screen, excluding the right and bottom edges. */
POINT InputClampCursor(POINT pt)
{
    RECT r = g_clipped ? g_clip : screen();
    if (pt.x < r.left)
        pt.x = r.left;
    if (pt.x >= r.right)
        pt.x = r.right - 1;
    if (pt.y < r.top)
        pt.y = r.top;
    if (pt.y >= r.bottom)
        pt.y = r.bottom - 1;
    return pt;
}

static BOOLEAN captures_mouse(const W32RAW *raw)
{
    for (ULONG i = 0; raw && i < raw->Count; i++) {
        const RAWINPUTDEVICE *d = &raw->Devices[i];
        if (d->usUsagePage == 1 && d->usUsage == 2 &&
            ((d->dwFlags & RIDEV_EXMODEMASK) == RIDEV_NOLEGACY || (d->dwFlags & RIDEV_CAPTUREMOUSE)))
            return TRUE;
    }
    return FALSE;
}

/* the mouse is registered with RIDEV_CAPTUREMOUSE, the raw input mode zzzUpdateCursorImage looks at. */
BOOLEAN RawInputCapturesMouse(const W32PROCESS *p)
{
    const W32RAW *raw = p ? p->Raw : nullptr;
    for (ULONG i = 0; raw && i < raw->Count; i++) {
        const RAWINPUTDEVICE *d = &raw->Devices[i];
        if (d->usUsagePage == 1 && d->usUsage == 2 && (d->dwFlags & RIDEV_CAPTUREMOUSE))
            return TRUE;
    }
    return FALSE;
}

void InputUpdatePointer(void)
{
    ULONG mode = MIME_POINTER_FREE, window = 0;
    RECT rect = {};
    WND *fg = InputForeground;
    WND *top = fg ? WndTopLevel(fg) : nullptr;
    if (top && (top->Flags & WNDF_HOST_WINDOW) && fg->Thread) {
        W32PROCESS *p = fg->Thread->Process;
        W32RAW *raw = p ? p->Raw : nullptr;
        BOOLEAN clip = g_clipped && g_clip_owner == p;
        BOOLEAN tiny_clip = clip && (g_clip.right - g_clip.left) <= 4 &&
                            (g_clip.bottom - g_clip.top) <= 4;
        if (InputCursorHidden &&
            (tiny_clip || captures_mouse(raw) || (raw && raw->Warped)))
            mode = MIME_POINTER_RELATIVE;
        else if (clip)
            mode = MIME_POINTER_CONFINED;
        window = (ULONG)(ULONG_PTR)WndHandle(top);
        rect = g_clip;
    }
    if (mode == g_pointer && window == g_pointer_window &&
        (mode != MIME_POINTER_CONFINED || !memcmp(&rect, &g_pointer_rect, sizeof(rect))))
        return;
    g_pointer = mode;
    g_pointer_window = window;
    g_pointer_rect = rect;
    HalMimeHypercall(MIME_HC_POINTER, mode, window, (ULONG64)(LONG64)rect.left, (ULONG64)(LONG64)rect.top,
                     (ULONG64)(LONG64)rect.right, (ULONG64)(LONG64)rect.bottom, nullptr);
}

/* moving a hidden cursor indicates recentering for relative motion. */
void InputCursorMoved(void)
{
    InputCursorByProgram = TRUE;
    InputCursorPos = InputClampCursor(InputCursorPos);
    W32PROCESS *p = W32GetProcess();
    if (p && InputCursorHidden && InputForeground && InputForeground->Thread &&
        InputForeground->Thread->Process == p) {
        if (!p->Raw)
            p->Raw = W32Alloc(sizeof(W32RAW));
        if (p->Raw && !p->Raw->Warped) {
            p->Raw->Warped = TRUE;
            InputUpdatePointer();
        }
    }
}

/* a visible cursor no longer indicates recentering. */
void InputCursorShown(void)
{
    WND *fg = InputForeground;
    W32PROCESS *p = fg && fg->Thread ? fg->Thread->Process : nullptr;
    if (p && p->Raw)
        p->Raw->Warped = FALSE;
    InputUpdatePointer();
}

/* clear clipping on a foreground process change. guessed behavior; Windows keeps it. */
void InputForegroundChanged(void)
{
    WND *fg = InputForeground;
    W32PROCESS *p = fg && fg->Thread ? fg->Thread->Process : nullptr;
    if (g_clipped && p && g_clip_owner != p) {
        g_clipped = FALSE;
        g_clip_owner = nullptr;
    }
    MenuForegroundChanged();
    LayoutForegroundChanged();
    InputUpdatePointer();
}

BOOL NTAPI NtUserClipCursor(const RECT *user_rect)
{
    RECT r;
    if (user_rect && !NT_SUCCESS(MimeCopyFromUser(&r, user_rect, sizeof(r)))) {
        W32SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    UserEnter();
    if (!user_rect) {
        g_clipped = FALSE;
        g_clip_owner = nullptr;
    } else {
        /* Windows orders the edges and clips to the screen. */
        if (r.left > r.right) {
            LONG t = r.left;
            r.left = r.right;
            r.right = t;
        }
        if (r.top > r.bottom) {
            LONG t = r.top;
            r.top = r.bottom;
            r.bottom = t;
        }
        DpiRectConvert(&r, DpiCurrentAwareness(), DPI_PHYSICAL);
        RECT s = screen();
        RECT c = {r.left > s.left ? r.left : s.left, r.top > s.top ? r.top : s.top,
                  r.right < s.right ? r.right : s.right, r.bottom < s.bottom ? r.bottom : s.bottom};
        if (c.right <= c.left)
            c.right = c.left + 1;
        if (c.bottom <= c.top)
            c.bottom = c.top + 1;
        g_clip = c;
        g_clipped = TRUE;
        g_clip_owner = W32GetProcess();
        InputCursorPos = InputClampCursor(InputCursorPos);
    }
    InputUpdatePointer();
    UserLeave();
    return TRUE;
}

BOOL NTAPI NtUserGetClipCursor(LPRECT user_rect)
{
    UserEnter();
    RECT r = g_clipped ? g_clip : screen();
    DpiRectConvert(&r, DPI_PHYSICAL, DpiCurrentAwareness());
    UserLeave();
    if (!user_rect || !NT_SUCCESS(MimeCopyToUser(user_rect, &r, sizeof(r)))) {
        W32SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    return TRUE;
}

/* registration. */

static BOOLEAN usage_matches(const RAWINPUTDEVICE *d, USHORT page, USHORT usage)
{
    if (d->usUsagePage != page)
        return FALSE;
    return d->usUsage == usage || ((d->dwFlags & RIDEV_EXMODEMASK) == RIDEV_PAGEONLY && !d->usUsage);
}

/* prefer an exact usage registration over a usage page; return null when excluded. */
static const RAWINPUTDEVICE *registration(const W32RAW *raw, USHORT page, USHORT usage)
{
    const RAWINPUTDEVICE *page_only = nullptr;
    for (ULONG i = 0; raw && i < raw->Count; i++) {
        const RAWINPUTDEVICE *d = &raw->Devices[i];
        if (d->usUsagePage != page)
            continue;
        if (d->usUsage == usage)
            return (d->dwFlags & RIDEV_EXMODEMASK) == RIDEV_EXCLUDE ? nullptr : d;
        if (!d->usUsage && (d->dwFlags & RIDEV_EXMODEMASK) == RIDEV_PAGEONLY)
            page_only = d;
    }
    return page_only;
}

/* notify an exact usage registration of existing devices when it is added or removed. */
static void notify_device(const RAWINPUTDEVICE *d, HWND target, BOOLEAN arrival)
{
    WND *w = WndLookup(target);
    if (!w)
        return;
    WPARAM change = arrival ? GIDC_ARRIVAL : GIDC_REMOVAL;
    if (usage_matches(d, 1, 6))
        QueuePost(w->Thread, target, WM_INPUT_DEVICE_CHANGE, change, (LPARAM)KEYBOARD_HANDLE);
    if (usage_matches(d, 1, 2))
        QueuePost(w->Thread, target, WM_INPUT_DEVICE_CHANGE, change, (LPARAM)MOUSE_HANDLE);
    for (ULONG i = 0; i < MAX_PADS; i++)
        if (g_hid[i].Used && d->usUsagePage == g_hid[i].Info.UsagePage && d->usUsage == g_hid[i].Info.Usage)
            QueuePost(w->Thread, target, WM_INPUT_DEVICE_CHANGE, change, (LPARAM)g_hid[i].Handle);
}

/* validate each entry, then replace the process's registration for its usage. */
BOOL NTAPI NtUserRegisterRawInputDevices(PCRAWINPUTDEVICE user_devices, UINT count, UINT size)
{
    if (size != sizeof(RAWINPUTDEVICE) || !count || count > MAX_REGISTRATIONS) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    RAWINPUTDEVICE devices[MAX_REGISTRATIONS];
    if (!user_devices || !NT_SUCCESS(MimeCopyFromUser(devices, user_devices, count * sizeof(*devices)))) {
        W32SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    UserEnter();
    W32PROCESS *p = W32GetProcess();
    BOOL ok = p != nullptr;
    for (UINT i = 0; ok && i < count; i++) {
        const RAWINPUTDEVICE *d = &devices[i];
        DWORD mode = d->dwFlags & RIDEV_EXMODEMASK;
        ULONG error = 0;
        if (d->dwFlags & ~(RIDEV_REMOVE | RIDEV_EXMODEMASK | RIDEV_INPUTSINK | RIDEV_CAPTUREMOUSE | RIDEV_APPKEYS |
                           RIDEV_EXINPUTSINK | RIDEV_DEVNOTIFY))
            error = ERROR_INVALID_FLAGS;
        else if (mode && mode != RIDEV_EXCLUDE && mode != RIDEV_PAGEONLY && mode != RIDEV_NOLEGACY)
            error = ERROR_INVALID_FLAGS;
        else if ((mode == RIDEV_PAGEONLY) != (d->usUsage == 0) && !(d->dwFlags & RIDEV_REMOVE))
            error = ERROR_INVALID_PARAMETER;
        else if ((d->dwFlags & RIDEV_REMOVE) && d->hwndTarget)
            error = ERROR_INVALID_PARAMETER;
        else if ((d->dwFlags & (RIDEV_INPUTSINK | RIDEV_EXINPUTSINK)) && !d->hwndTarget)
            error = ERROR_INVALID_PARAMETER;
        else if ((d->dwFlags & RIDEV_CAPTUREMOUSE) && !(d->usUsagePage == 1 && d->usUsage == 6) &&
                 mode != RIDEV_NOLEGACY)
            error = ERROR_INVALID_FLAGS;
        else if (d->hwndTarget) {
            WND *w = WndLookup(d->hwndTarget);
            if (!w || !w->Thread || w->Thread->Process != p)
                error = ERROR_INVALID_WINDOW_HANDLE;
        }
        if (error) {
            W32SetLastError(error);
            ok = FALSE;
        }
    }
    if (ok && !p->Raw && !(p->Raw = W32Alloc(sizeof(W32RAW)))) {
        W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        ok = FALSE;
    }
    for (UINT i = 0; ok && i < count; i++) {
        const RAWINPUTDEVICE *d = &devices[i];
        W32RAW *raw = p->Raw;
        ULONG at = 0;
        while (at < raw->Count &&
               (raw->Devices[at].usUsagePage != d->usUsagePage || raw->Devices[at].usUsage != d->usUsage))
            at++;
        if (d->dwFlags & RIDEV_REMOVE) {
            if (at < raw->Count) {
                RAWINPUTDEVICE old = raw->Devices[at];
                raw->Devices[at] = raw->Devices[--raw->Count];
                if ((old.dwFlags & RIDEV_DEVNOTIFY) && old.hwndTarget)
                    notify_device(&old, old.hwndTarget, FALSE);
            }
            continue;
        }
        if (at == raw->Count) {
            if (raw->Count == MAX_REGISTRATIONS) {
                W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                ok = FALSE;
                break;
            }
            raw->Count++;
        }
        raw->Devices[at] = *d;
        if ((d->dwFlags & RIDEV_DEVNOTIFY) && d->hwndTarget)
            notify_device(d, d->hwndTarget, TRUE);
    }
    InputUpdatePointer();
    UserLeave();
    return ok;
}

UINT NTAPI NtUserGetRegisteredRawInputDevices(PRAWINPUTDEVICE user_devices, PUINT user_count, UINT size)
{
    UINT count;
    if (size != sizeof(RAWINPUTDEVICE) || !user_count || !NT_SUCCESS(MimeCopyFromUser(&count, user_count, sizeof(count)))) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return (UINT)-1;
    }
    UserEnter();
    W32PROCESS *p = W32GetProcess();
    W32RAW *raw = p ? p->Raw : nullptr;
    UINT have = raw ? raw->Count : 0;
    RAWINPUTDEVICE devices[MAX_REGISTRATIONS];
    if (have)
        memcpy(devices, raw->Devices, have * sizeof(*devices));
    UserLeave();
    if (!user_devices) {
        MimeCopyToUser(user_count, &have, sizeof(have));
        return 0;
    }
    if (count < have) {
        MimeCopyToUser(user_count, &have, sizeof(have));
        W32SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return (UINT)-1;
    }
    if (have && !NT_SUCCESS(MimeCopyToUser(user_devices, devices, have * sizeof(*devices)))) {
        W32SetLastError(ERROR_NOACCESS);
        return (UINT)-1;
    }
    return have;
}

void RawFreeProcess(W32PROCESS *p)
{
    if (g_clip_owner == p) {
        g_clipped = FALSE;
        g_clip_owner = nullptr;
    }
    W32Free(p->Raw);
    p->Raw = nullptr;
    InputUpdatePointer();
}

/* delivery. */

/*
 * deliver to registered processes: the foreground target or focus window, and background subscribers. return true if
 * the foreground registration suppresses legacy messages.
 */
static BOOLEAN deliver_usage(PACKET *packet, USHORT page, USHORT usage)
{
    WND *fg = InputForeground;
    W32THREAD *fg_thread = fg ? fg->Thread : nullptr;
    W32PROCESS *fg_process = fg_thread ? fg_thread->Process : nullptr;
    BOOLEAN no_legacy = FALSE;
    BOOLEAN fg_registered = fg_process && registration(fg_process->Raw, page, usage);
    for (PLIST_ENTRY e = W32Processes.Flink; e != &W32Processes; e = e->Flink) {
        W32PROCESS *p = CONTAINING_RECORD(e, W32PROCESS, Links);
        const RAWINPUTDEVICE *d = registration(p->Raw, page, usage);
        if (!d)
            continue;
        HWND target = d->hwndTarget;
        WPARAM code;
        if (p == fg_process) {
            code = RIM_INPUT;
            if (!target)
                target = fg_thread->Focus ? fg_thread->Focus : WndHandle(fg);
            if ((d->dwFlags & RIDEV_EXMODEMASK) == RIDEV_NOLEGACY)
                no_legacy = TRUE;
        } else if ((d->dwFlags & RIDEV_INPUTSINK) || ((d->dwFlags & RIDEV_EXINPUTSINK) && !fg_registered)) {
            code = RIM_INPUTSINK;
        } else {
            continue;
        }
        WND *w = target ? WndLookup(target) : nullptr;
        if (!w || !w->Thread)
            continue;
        ULONG serial = ++g_serial ? g_serial : ++g_serial;
        PACKET *slot = &g_ring[serial % RING];
        *slot = *packet;
        slot->Serial = serial;
        slot->Wparam = code;
        QueuePost(w->Thread, target, WM_INPUT, code, (LPARAM)(ULONG_PTR)serial);
    }
    return no_legacy;
}

/* RIDEV_NOHOTKEYS of the foreground program's keyboard turns the hot keys of programs off. */
BOOLEAN RawInputNoHotkeys(void)
{
    W32THREAD *t = InputForeground ? InputForeground->Thread : nullptr;
    const RAWINPUTDEVICE *d = t && t->Process ? registration(t->Process->Raw, 1, 6) : nullptr;
    return d && (d->dwFlags & RIDEV_NOHOTKEYS);
}

static BOOLEAN deliver(PACKET *packet, USHORT usage)
{
    return deliver_usage(packet, 1, usage);
}

/* return false to keep the legacy messages for this host event. */
BOOLEAN RawInputEventEx(const MimeInputEvent *ev, BOOLEAN injected, ULONG extra)
{
    PACKET packet = {};
    packet.Device = injected ? nullptr : (ev->type == MIME_INPUT_KEY_DOWN || ev->type == MIME_INPUT_KEY_UP)
                                             ? KEYBOARD_HANDLE
                                             : MOUSE_HANDLE;
    switch (ev->type) {
    case MIME_INPUT_KEY_DOWN:
    case MIME_INPUT_KEY_UP: {
        BOOLEAN up = ev->type == MIME_INPUT_KEY_UP;
        packet.Type = RIM_TYPEKEYBOARD;
        packet.Keyboard.ExtraInformation = extra;
        UINT vk = ev->vk;
        /* raw input reports the generic modifier keys. */
        if (vk == VK_LSHIFT || vk == VK_RSHIFT)
            vk = VK_SHIFT;
        else if (vk == VK_LCONTROL || vk == VK_RCONTROL)
            vk = VK_CONTROL;
        else if (vk == VK_LMENU || vk == VK_RMENU)
            vk = VK_MENU;
        BOOLEAN alt = (ev->modifiers & MIME_MOD_ALT) || vk == VK_MENU || vk == VK_F10;
        packet.Keyboard.VKey = (USHORT)vk;
        packet.Keyboard.Message = alt ? (up ? WM_SYSKEYUP : WM_SYSKEYDOWN) : (up ? WM_KEYUP : WM_KEYDOWN);
        if (vk == VK_PAUSE) {
            /* Pause is e1 1d 45, sent in two packets. */
            packet.Keyboard.MakeCode = 0x1D;
            packet.Keyboard.Flags = RI_KEY_E1 | (up ? RI_KEY_BREAK : 0);
            deliver(&packet, 6);
            packet.Keyboard.MakeCode = 0x45;
            packet.Keyboard.Flags = up ? RI_KEY_BREAK : RI_KEY_MAKE;
            return deliver(&packet, 6);
        }
        packet.Keyboard.MakeCode = (USHORT)(ev->scancode & 0xFF);
        packet.Keyboard.Flags = (USHORT)((up ? RI_KEY_BREAK : 0) | ((ev->scancode & 0x100) ? RI_KEY_E0 : 0));
        return deliver(&packet, 6);
    }
    case MIME_INPUT_MOUSE_MOVE:
        if (!ev->dx && !ev->dy)
            return (ev->flags & 4) != 0;
        packet.Type = RIM_TYPEMOUSE;
        packet.Mouse.usFlags = MOUSE_MOVE_RELATIVE;
        packet.Mouse.lLastX = ev->dx;
        packet.Mouse.lLastY = ev->dy;
        packet.Mouse.ulExtraInformation = extra;
        return deliver(&packet, 2);
    case MIME_INPUT_MOUSE_DOWN:
    case MIME_INPUT_MOUSE_UP: {
        static const USHORT DOWN[] = {0, RI_MOUSE_LEFT_BUTTON_DOWN, RI_MOUSE_RIGHT_BUTTON_DOWN,
                                      RI_MOUSE_MIDDLE_BUTTON_DOWN, RI_MOUSE_BUTTON_4_DOWN, RI_MOUSE_BUTTON_5_DOWN};
        if (ev->button < 1 || ev->button > 5)
            return FALSE;
        packet.Type = RIM_TYPEMOUSE;
        packet.Mouse.usButtonFlags = (USHORT)(ev->type == MIME_INPUT_MOUSE_DOWN ? DOWN[ev->button] : DOWN[ev->button] << 1);
        packet.Mouse.ulExtraInformation = extra;
        return deliver(&packet, 2);
    }
    case MIME_INPUT_MOUSE_WHEEL:
        packet.Type = RIM_TYPEMOUSE;
        packet.Mouse.usButtonFlags = (ev->flags & 1) ? RI_MOUSE_HWHEEL : RI_MOUSE_WHEEL;
        packet.Mouse.usButtonData = (USHORT)(SHORT)ev->wheel;
        packet.Mouse.ulExtraInformation = extra;
        return deliver(&packet, 2);
    default:
        return FALSE;
    }
}

BOOLEAN RawInputEvent(const MimeInputEvent *ev, BOOLEAN injected)
{
    return RawInputEventEx(ev, injected, 0);
}

/* reading packets. */

static PACKET *lookup(HRAWINPUT input)
{
    ULONG serial = (ULONG)(ULONG_PTR)input;
    if (!serial || (ULONG_PTR)input > 0xFFFFFFFFu)
        return nullptr;
    PACKET *p = &g_ring[serial % RING];
    return p->Serial == serial ? p : nullptr;
}

static UINT body_size(const PACKET *p)
{
    if (p->Type == RIM_TYPEHID)
        return 8 + p->Hid.SizeHid * p->Hid.Count;
    return p->Type == RIM_TYPEMOUSE ? sizeof(RAWMOUSE) : sizeof(RAWKEYBOARD);
}

/* caller layout: header followed by device data. */
static UINT render(const PACKET *p, BYTE *out)
{
    RAWINPUTHEADER h = {p->Type, (DWORD)(sizeof(h) + body_size(p)), p->Device, p->Wparam};
    memcpy(out, &h, sizeof(h));
    if (p->Type == RIM_TYPEMOUSE)
        memcpy(out + sizeof(h), &p->Mouse, sizeof(p->Mouse));
    else if (p->Type == RIM_TYPEHID)
        memcpy(out + sizeof(h), &p->Hid, body_size(p));
    else
        memcpy(out + sizeof(h), &p->Keyboard, sizeof(p->Keyboard));
    return h.dwSize;
}

UINT NTAPI NtUserGetRawInputData(HRAWINPUT input, UINT command, PVOID user_data, PUINT user_size, UINT header_size)
{
    if (header_size != sizeof(RAWINPUTHEADER) || (command != RID_INPUT && command != RID_HEADER) || !user_size) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return (UINT)-1;
    }
    BYTE buffer[MAX_PACKET];
    UserEnter();
    PACKET *p = lookup(input);
    UINT need = p ? (command == RID_HEADER ? sizeof(RAWINPUTHEADER) : render(p, buffer)) : 0;
    if (p && command == RID_HEADER)
        render(p, buffer);
    UserLeave();
    if (!p) {
        W32SetLastError(ERROR_INVALID_HANDLE);
        return (UINT)-1;
    }
    if (!user_data) {
        if (!NT_SUCCESS(MimeCopyToUser(user_size, &need, sizeof(need)))) {
            W32SetLastError(ERROR_NOACCESS);
            return (UINT)-1;
        }
        return 0;
    }
    UINT size;
    if (!NT_SUCCESS(MimeCopyFromUser(&size, user_size, sizeof(size)))) {
        W32SetLastError(ERROR_NOACCESS);
        return (UINT)-1;
    }
    if (size < need) {
        W32SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return (UINT)-1;
    }
    if (!NT_SUCCESS(MimeCopyToUser(user_data, buffer, need))) {
        W32SetLastError(ERROR_NOACCESS);
        return (UINT)-1;
    }
    return need;
}

/* remove as many WM_INPUT messages from the calling thread queue as fit. */
UINT NTAPI NtUserGetRawInputBuffer(PRAWINPUT user_data, PUINT user_size, UINT header_size)
{
    if (header_size != sizeof(RAWINPUTHEADER) || !user_size) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return (UINT)-1;
    }
    UINT size;
    if (!NT_SUCCESS(MimeCopyFromUser(&size, user_size, sizeof(size)))) {
        W32SetLastError(ERROR_NOACCESS);
        return (UINT)-1;
    }
    UserEnter();
    W32THREAD *t = W32GetThread();
    UINT count = 0, used = 0, first = 0;
    BYTE buffer[MAX_PACKET];
    UINT result = 0;
    for (PLIST_ENTRY e = t ? t->Posted.Flink : nullptr; e && e != &t->Posted;) {
        QUEUED_MESSAGE *qm = CONTAINING_RECORD(e, QUEUED_MESSAGE, Links);
        e = e->Flink;
        if (qm->Kind != QM_POSTED || qm->Msg.message != WM_INPUT)
            continue;
        PACKET *p = lookup((HRAWINPUT)qm->Msg.lParam);
        if (!p) {
            RemoveEntryList(&qm->Links);
            W32Free(qm);
            continue;
        }
        UINT n = render(p, buffer);
        UINT aligned = (n + 7) & ~7u;
        if (!first)
            first = n;
        if (!user_data)
            break;
        if (used + n > size)
            break;
        if (!NT_SUCCESS(MimeCopyToUser((BYTE *)user_data + used, buffer, n))) {
            W32SetLastError(ERROR_NOACCESS);
            result = (UINT)-1;
            break;
        }
        used += aligned;
        count++;
        RemoveEntryList(&qm->Links);
        W32Free(qm);
    }
    UserLeave();
    if (result == (UINT)-1)
        return result;
    if (!user_data) {
        MimeCopyToUser(user_size, &first, sizeof(first));
        return 0;
    }
    if (!count && first) {
        MimeCopyToUser(user_size, &first, sizeof(first));
        W32SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return (UINT)-1;
    }
    return count;
}

/* devices. */

static HID_DEVICE *hid_device(HANDLE handle)
{
    for (ULONG i = 0; i < MAX_PADS; i++)
        if (g_hid[i].Used && g_hid[i].Handle == handle)
            return &g_hid[i];
    return nullptr;
}

/* keyboard, mouse, then HID collections in arrival order. */
UINT NTAPI NtUserGetRawInputDeviceList(PRAWINPUTDEVICELIST user_list, PUINT user_count, UINT size)
{
    RAWINPUTDEVICELIST devices[2 + MAX_PADS] = {{KEYBOARD_HANDLE, RIM_TYPEKEYBOARD}, {MOUSE_HANDLE, RIM_TYPEMOUSE}};
    UINT have = 2, count;
    if (size != sizeof(RAWINPUTDEVICELIST) || !user_count) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return (UINT)-1;
    }
    UserEnter();
    HID_DEVICE *order[MAX_PADS];
    UINT pads = 0;
    for (ULONG i = 0; i < MAX_PADS; i++)
        if (g_hid[i].Used)
            order[pads++] = &g_hid[i];
    /* increasing handles preserve the Windows device listing order. */
    for (UINT i = 1; i < pads; i++)
        for (UINT j = i; j && order[j - 1]->Handle > order[j]->Handle; j--) {
            HID_DEVICE *t = order[j];
            order[j] = order[j - 1];
            order[j - 1] = t;
        }
    for (UINT i = 0; i < pads; i++)
        devices[have++] = (RAWINPUTDEVICELIST){order[i]->Handle, RIM_TYPEHID};
    UserLeave();
    if (!user_list) {
        if (!NT_SUCCESS(MimeCopyToUser(user_count, &have, sizeof(have)))) {
            W32SetLastError(ERROR_NOACCESS);
            return (UINT)-1;
        }
        return 0;
    }
    if (!NT_SUCCESS(MimeCopyFromUser(&count, user_count, sizeof(count)))) {
        W32SetLastError(ERROR_NOACCESS);
        return (UINT)-1;
    }
    if (count < have) {
        MimeCopyToUser(user_count, &have, sizeof(have));
        W32SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return (UINT)-1;
    }
    if (!NT_SUCCESS(MimeCopyToUser(user_list, devices, have * sizeof(*devices)))) {
        W32SetLastError(ERROR_NOACCESS);
        return (UINT)-1;
    }
    return have;
}

/* name sizes are in characters; other sizes are in bytes. null data queries the size. */
UINT NTAPI NtUserGetRawInputDeviceInfo(HANDLE device, UINT command, PVOID user_data, PUINT user_size)
{
    UINT size;
    if (!user_size || !NT_SUCCESS(MimeCopyFromUser(&size, user_size, sizeof(size)))) {
        W32SetLastError(ERROR_NOACCESS);
        return (UINT)-1;
    }
    UserEnter();
    HID_DEVICE *hid = hid_device(device);
    HID_DEVICE copy;
    if (hid)
        copy = *hid;
    UserLeave();
    if (device != KEYBOARD_HANDLE && device != MOUSE_HANDLE && !hid) {
        W32SetLastError(ERROR_INVALID_HANDLE);
        return (UINT)-1;
    }
    BOOLEAN keyboard = device == KEYBOARD_HANDLE;
    const void *data;
    UINT need, units;
    WCHAR dev_name[160] = {};
    RID_DEVICE_INFO info = {sizeof(info)};
    switch (command) {
    case RIDI_DEVICENAME:
      if (hid) {
        data = copy.Info.Path;
        units = (UINT)wcslen(copy.Info.Path) + 1;
      }
      else {
        input_device_name(keyboard, dev_name, RTL_NUMBER_OF(dev_name));
        data = dev_name;
        units = (UINT)wcslen(dev_name) + 1;
      }
      need = units * sizeof(WCHAR);
      break;
    case RIDI_DEVICEINFO:
        if (hid) {
            info.dwType = RIM_TYPEHID;
            info.hid = (RID_DEVICE_INFO_HID){copy.Info.VendorId, copy.Info.ProductId, copy.Info.Version,
                                             copy.Info.UsagePage, copy.Info.Usage};
        } else if (keyboard) {
            info.dwType = RIM_TYPEKEYBOARD;
            const KEYBOARD_ATTRIBUTES *attributes = KeyboardAttributes();
            info.keyboard = (RID_DEVICE_INFO_KEYBOARD){attributes->KeyboardIdentifier.Type,
                                                       attributes->KeyboardIdentifier.Subtype,
                                                       attributes->KeyboardMode,
                                                       attributes->NumberOfFunctionKeys,
                                                       attributes->NumberOfIndicators,
                                                       attributes->NumberOfKeysTotal};
        } else {
            info.dwType = RIM_TYPEMOUSE;
            info.mouse = (RID_DEVICE_INFO_MOUSE){256, 5, 0, TRUE};
        }
        data = &info;
        units = need = sizeof(info);
        if (user_data && size >= sizeof(info)) {
            DWORD cb;
            if (!NT_SUCCESS(MimeCopyFromUser(&cb, user_data, sizeof(cb)))) {
                W32SetLastError(ERROR_NOACCESS);
                return (UINT)-1;
            }
            if (cb != sizeof(info)) {
                W32SetLastError(ERROR_INVALID_PARAMETER);
                return (UINT)-1;
            }
        }
        break;
    case RIDI_PREPARSEDDATA:
        if (hid) {
            data = copy.Info.Preparsed;
            units = need = copy.Info.PreparsedLength;
        } else {
            const UCHAR *preparsed = nullptr;
            ULONG preparsed_len = 0;
            if (hid_input_preparsed(!keyboard, &preparsed, &preparsed_len)) {
                data = preparsed;
                units = need = preparsed_len;
            } else {
                data = nullptr;
                units = need = 0;
            }
        }
        break;
    default:
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return (UINT)-1;
    }
    if (!user_data || size < units) {
        MimeCopyToUser(user_size, &units, sizeof(units));
        if (!user_data)
            return 0;
        W32SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return (UINT)-1;
    }
    if (need && !NT_SUCCESS(MimeCopyToUser(user_data, data, need))) {
        W32SetLastError(ERROR_NOACCESS);
        return (UINT)-1;
    }
    return units;
}

/* game controllers. */

/* notify processes registered for this usage of collection arrival or removal. */
static void notify_all(const HID_DEVICE *d, BOOLEAN arrival)
{
    for (PLIST_ENTRY e = W32Processes.Flink; e != &W32Processes; e = e->Flink) {
        W32PROCESS *p = CONTAINING_RECORD(e, W32PROCESS, Links);
        const RAWINPUTDEVICE *r = registration(p->Raw, d->Info.UsagePage, d->Info.Usage);
        WND *w = r && (r->dwFlags & RIDEV_DEVNOTIFY) && r->hwndTarget ? WndLookup(r->hwndTarget) : nullptr;
        if (w)
            QueuePost(w->Thread, r->hwndTarget, WM_INPUT_DEVICE_CHANGE, arrival ? GIDC_ARRIVAL : GIDC_REMOVAL,
                      (LPARAM)d->Handle);
    }
}

/* each controller collection follows device lifetime; each state update produces one report. */
void RawPadEvent(const MimeInputEvent *ev)
{
    HID_DEVICE *d = nullptr;
    for (ULONG i = 0; i < MAX_PADS && !d; i++)
        if (g_hid[i].Used && g_hid[i].HostId == ev->pad)
            d = &g_hid[i];
    switch (ev->type) {
    case MIME_INPUT_PAD_ADDED:
        for (ULONG i = 0; i < MAX_PADS && !d; i++)
            if (!g_hid[i].Used)
                d = &g_hid[i];
        if (!d || d->Used || !MimePadHidInfo(ev->pad, &d->Info))
            return;
        d->Used = TRUE;
        d->HostId = ev->pad;
        /* guessed Windows device handles. */
        d->Handle = (HANDLE)(ULONG_PTR)(0x10101 + 2 * g_hid_handles++);
        notify_all(d, TRUE);
        return;
    case MIME_INPUT_PAD_REMOVED:
        if (!d)
            return;
        notify_all(d, FALSE);
        d->Used = FALSE;
        return;
    case MIME_INPUT_PAD_STATE: {
        MIME_PAD_HID now;
        if (!d || !MimePadHidInfo(ev->pad, &now))
            return;
        PACKET packet = {};
        packet.Type = RIM_TYPEHID;
        packet.Device = d->Handle;
        packet.Hid.SizeHid = sizeof(now.Report);
        packet.Hid.Count = 1;
        memcpy(packet.Hid.Data, now.Report, sizeof(now.Report));
        deliver_usage(&packet, d->Info.UsagePage, d->Info.Usage);
        return;
    }
    }
}

BOOL NTAPI NtUserGetPointerDevice(HANDLE device, PVOID user_info)
{
  (void)device;
  (void)user_info;
  W32SetLastError(ERROR_INVALID_HANDLE);
  return FALSE;
}

BOOL NTAPI NtUserGetPointerDeviceProperties(HANDLE device, PULONG count,
                                            PVOID props)
{
  (void)device;
  (void)props;
  if (!count) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  ULONG zero = 0u;
  return NT_SUCCESS(MimeCopyToUser(count, &zero, sizeof(zero)));
}

BOOL NTAPI NtUserGetPointerDeviceCursors(HANDLE device, PULONG count,
                                         PVOID cursors)
{
  (void)device;
  (void)cursors;
  if (!count) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  ULONG zero = 0u;
  return NT_SUCCESS(MimeCopyToUser(count, &zero, sizeof(zero)));
}

BOOL NTAPI NtUserGetPointerDeviceOrientation(HANDLE device, PULONG user_orient)
{
  (void)device;
  if (!user_orient) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  ULONG orient = 0u;
  return NT_SUCCESS(MimeCopyToUser(user_orient, &orient, sizeof(orient)));
}

BOOL NTAPI NtUserGetRawPointerDeviceData(UINT id, UINT history, UINT props,
                                         PVOID prop_desc, PVOID values)
{
  (void)id;
  (void)history;
  (void)props;
  (void)prop_desc;
  (void)values;
  W32SetLastError(ERROR_INVALID_PARAMETER);
  return FALSE;
}

BOOL NTAPI NtUserGetPointerFrameTimes(UINT id, UINT count, PVOID times)
{
  (void)id;
  (void)count;
  (void)times;
  W32SetLastError(ERROR_INVALID_PARAMETER);
  return FALSE;
}

BOOL NTAPI NtUserDiscardPointerFrameMessages(UINT id)
{
  return id == 1u;
}

UINT NTAPI NtUserGetPointerIdForPromotion(void)
{
  return 0u;
}

BOOL NTAPI NtUserGetPointerProprietaryId(UINT id, PVOID out)
{
  (void)id;
  (void)out;
  W32SetLastError(ERROR_NO_DATA);
  return FALSE;
}

BOOL NTAPI NtUserGetExtendedPointerDeviceProperty(HANDLE device, PVOID prop)
{
  (void)device;
  (void)prop;
  W32SetLastError(ERROR_INVALID_HANDLE);
  return FALSE;
}

BOOL NTAPI NtUserEnableMouseInPointerForThread(void)
{
  return TRUE;
}

BOOL NTAPI NtUserEnableMouseInPointerForWindow(HWND hwnd, BOOL enable)
{
  (void)enable;
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

BOOL NTAPI NtUserAutoPromoteMouseInPointer(BOOL enable)
{
  (void)enable;
  return TRUE;
}

BOOL NTAPI NtUserPromoteMouseInPointer(BOOL promote)
{
  (void)promote;
  return TRUE;
}

BOOL NTAPI NtUserEnableMouseInputForCursorSuppression(BOOL enable)
{
  (void)enable;
  return TRUE;
}

ULONG NTAPI NtUserGetDeviceChangeInfo(void)
{
  return 0u;
}

BOOL NTAPI NtUserGetInputContainerId(PVOID a, PVOID b, PVOID c, PVOID d)
{
  (void)a;
  (void)b;
  (void)c;
  (void)d;
  return TRUE;
}

BOOL NTAPI NtUserGetLatestInputMessageData(PVOID user_data)
{
  if (!user_data) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  ULONG zero[4] = {0};
  return NT_SUCCESS(MimeCopyToUser(user_data, zero, sizeof(zero)));
}

BOOL NTAPI NtUserGetTouchValidationStatus(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  UserLeave();
  return w != nullptr;
}

typedef struct RIM_OBJECT {
  HANDLE Handle;
  ULONG TypeMask;
  HANDLE PnpEvent;
  BOOLEAN InUse;
  BOOLEAN TestMode;
  ULONG DeadzoneRotation;
} RIM_OBJECT;

typedef struct RIM_OBSERVER {
  HANDLE Handle;
  PVOID Buffer;
  ULONG BufferSize;
  ULONG Msg;
  BOOLEAN InUse;
} RIM_OBSERVER;

#define RIM_MAX_OBJECTS 32u
#define RIM_MAX_OBSERVERS 32u
static RIM_OBJECT g_rim_objects[RIM_MAX_OBJECTS];
static RIM_OBSERVER g_rim_observers[RIM_MAX_OBSERVERS];
static ULONG g_rim_seq = 1u;

static HANDLE rim_make_handle(ULONG tag, ULONG seq, ULONG slot)
{
  return (HANDLE)(ULONG_PTR)(tag | ((seq & 0xFFFFu) << 5) | slot);
}

static RIM_OBJECT *rim_lookup(HANDLE h)
{
  ULONG_PTR v = (ULONG_PTR)h;
  if (!v) {
    return nullptr;
  }

  ULONG idx = (ULONG)(v & (RIM_MAX_OBJECTS - 1u));
  if (g_rim_objects[idx].InUse && g_rim_objects[idx].Handle == h) {
    return &g_rim_objects[idx];
  }

  return nullptr;
}

static RIM_OBSERVER *rim_obs_lookup(HANDLE h)
{
  ULONG_PTR v = (ULONG_PTR)h;
  if (!v) {
    return nullptr;
  }

  ULONG idx = (ULONG)(v & (RIM_MAX_OBSERVERS - 1u));
  if (g_rim_observers[idx].InUse && g_rim_observers[idx].Handle == h) {
    return &g_rim_observers[idx];
  }

  return nullptr;
}

NTSTATUS NTAPI NtRIMRegisterForInputEx(ULONG type_mask, PVOID pnp_list,
                                       ULONG list_count, HANDLE pnp_event,
                                       PVOID a, PVOID b, PVOID c, PVOID d,
                                       PHANDLE user_out, PVOID e)
{
  (void)pnp_list;
  (void)list_count;
  (void)a;
  (void)b;
  (void)c;
  (void)d;
  (void)e;

  if (!user_out) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  HANDLE h = nullptr;
  for (ULONG i = 0; i < RIM_MAX_OBJECTS; i++) {
    if (!g_rim_objects[i].InUse) {
      g_rim_objects[i].InUse = TRUE;
      g_rim_objects[i].TypeMask = type_mask;
      g_rim_objects[i].PnpEvent = pnp_event;
      g_rim_objects[i].Handle = rim_make_handle(0x52000000u, g_rim_seq++, i);
      h = g_rim_objects[i].Handle;
      break;
    }
  }
  UserLeave();

  if (!h) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  return MimeCopyToUser(user_out, &h, sizeof(h));
}

NTSTATUS NTAPI NtRIMUnregisterForInput(HANDLE rim)
{
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  if (obj) {
    memset(obj, 0, sizeof(*obj));
  }
  UserLeave();
  return obj ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMAddInputObserver(PVOID buf, ULONG buf_size, HANDLE event,
                                     ULONG msg, ULONG flags, ULONG a, ULONG b,
                                     PHANDLE user_out)
{
  (void)event;
  (void)flags;
  (void)a;
  (void)b;

  if (!user_out) {
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  HANDLE h = nullptr;
  for (ULONG i = 0; i < RIM_MAX_OBSERVERS; i++) {
    if (!g_rim_observers[i].InUse) {
      g_rim_observers[i].InUse = TRUE;
      g_rim_observers[i].Buffer = buf;
      g_rim_observers[i].BufferSize = buf_size;
      g_rim_observers[i].Msg = msg;
      g_rim_observers[i].Handle = rim_make_handle(0x53000000u, g_rim_seq++, i);
      h = g_rim_observers[i].Handle;
      break;
    }
  }
  UserLeave();

  if (!h) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  return MimeCopyToUser(user_out, &h, sizeof(h));
}

NTSTATUS NTAPI NtRIMRemoveInputObserver(HANDLE obs)
{
  UserEnter();
  RIM_OBSERVER *o = rim_obs_lookup(obs);
  if (o) {
    memset(o, 0, sizeof(*o));
  }
  UserLeave();
  return o ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMUpdateInputObserverRegistration(HANDLE obs, ULONG flags,
                                                    PVOID buf, ULONG size)
{
  (void)flags;
  UserEnter();
  RIM_OBSERVER *o = rim_obs_lookup(obs);
  if (o) {
    o->Buffer = buf;
    o->BufferSize = size;
  }
  UserLeave();
  return o ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMObserveNextInput(HANDLE obs)
{
  UserEnter();
  RIM_OBSERVER *o = rim_obs_lookup(obs);
  UserLeave();
  return o ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMReadInput(HANDLE rim, PVOID buf, ULONG size, HANDLE event,
                              PVOID a, PVOID b, PVOID c)
{
  (void)buf;
  (void)size;
  (void)event;
  (void)a;
  (void)b;
  (void)c;
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  UserLeave();
  return obj ? STATUS_PENDING : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMFreeInputBuffer(HANDLE rim, PVOID buf)
{
  (void)buf;
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  UserLeave();
  return obj ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMOnPnpNotification(HANDLE rim)
{
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  UserLeave();
  return obj ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMOnAsyncPnpWorkNotification(HANDLE rim)
{
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  UserLeave();
  return obj ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMOnTimerNotification(HANDLE rim)
{
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  UserLeave();
  return obj ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMAreSiblingDevices(HANDLE rim, HANDLE dev1, HANDLE dev2)
{
  (void)dev1;
  (void)dev2;
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  UserLeave();
  return obj ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMDeviceIoControl(HANDLE rim, HANDLE dev, ULONG code,
                                    PVOID in_buf, ULONG in_len, PVOID out_buf,
                                    ULONG out_len, PULONG user_ret, ULONG flags)
{
  (void)dev;
  (void)code;
  (void)in_buf;
  (void)in_len;
  (void)out_buf;
  (void)out_len;
  (void)flags;
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  UserLeave();

  if (!obj) {
    return STATUS_INVALID_HANDLE;
  }

  if (user_ret) {
    ULONG zero = 0u;
    MimeCopyToUser(user_ret, &zero, sizeof(zero));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtRIMEnableMonitorMappingForDevice(HANDLE rim, HANDLE dev,
                                                  PVOID map)
{
  (void)dev;
  (void)map;
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  UserLeave();
  return obj ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMGetDevicePreparsedData(HANDLE rim, HANDLE dev, PVOID buf,
                                           PULONG user_size)
{
  (void)dev;
  (void)buf;
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  UserLeave();

  if (!obj) {
    return STATUS_INVALID_HANDLE;
  }

  if (user_size) {
    ULONG zero = 0u;
    MimeCopyToUser(user_size, &zero, sizeof(zero));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtRIMGetDevicePreparsedDataLockfree(HANDLE dev, PVOID buf,
                                                   PULONG user_size)
{
  (void)dev;
  (void)buf;
  if (user_size) {
    ULONG zero = 0u;
    MimeCopyToUser(user_size, &zero, sizeof(zero));
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtRIMGetDeviceProperties(HANDLE rim, HANDLE dev, PVOID props)
{
  (void)dev;
  (void)props;
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  UserLeave();
  return obj ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMGetDevicePropertiesLockfree(HANDLE dev, PVOID props)
{
  (void)dev;
  (void)props;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtRIMGetPhysicalDeviceRect(HANDLE rim, HANDLE dev,
                                          RECT *user_rect)
{
  (void)dev;
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  RECT r = {0, 0, 0, 0};
  if (obj) {
    ScreenMonitorRect(0, &r);
  }
  UserLeave();

  if (!obj) {
    return STATUS_INVALID_HANDLE;
  }

  if (!user_rect) {
    return STATUS_INVALID_PARAMETER;
  }

  return MimeCopyToUser(user_rect, &r, sizeof(r));
}

NTSTATUS NTAPI NtRIMGetSourceProcessId(HANDLE rim, HANDLE dev, PULONG user_pid)
{
  (void)dev;
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  UserLeave();

  if (!obj) {
    return STATUS_INVALID_HANDLE;
  }

  if (user_pid) {
    ULONG pid = (ULONG)(ULONG_PTR)PsGetCurrentProcessId();
    return MimeCopyToUser(user_pid, &pid, sizeof(pid));
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtRIMQueryDevicePath(HANDLE dev, PVOID user_path)
{
  (void)dev;
  if (!user_path) {
    return STATUS_INVALID_PARAMETER;
  }

  WCHAR zero = 0;
  return MimeCopyToUser(user_path, &zero, sizeof(zero));
}

ULONG g_rim_deadzone_rot;
BOOLEAN g_rim_test_mode;

NTSTATUS NTAPI NtRIMSetDeadzoneRotation(ULONG rot)
{
  UserEnter();
  g_rim_deadzone_rot = rot;
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtRIMSetExtendedDeviceProperty(HANDLE rim, PVOID prop,
                                              ULONG size)
{
  (void)prop;
  (void)size;
  UserEnter();
  RIM_OBJECT *obj = rim_lookup(rim);
  UserLeave();
  return obj ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtRIMSetTestModeStatus(BOOL enabled)
{
  UserEnter();
  g_rim_test_mode = enabled != FALSE;
  UserLeave();
  return STATUS_SUCCESS;
}

typedef struct MIT_TRANSFORM_OFFSET {
  HWND Hwnd;
  LONG Dx;
  LONG Dy;
  BOOLEAN InUse;
} MIT_TRANSFORM_OFFSET;

typedef struct MIT_TOUCHPAD {
  HANDLE Handle;
  UCHAR Config[64];
  BOOLEAN InUse;
} MIT_TOUCHPAD;

#define MIT_MAX_OFFSETS 64u
#define MIT_MAX_TOUCHPADS 16u

typedef struct MIT_STATE {
  BOOLEAN Active;
  BOOLEAN MinuserInit;
  BOOLEAN MouseIntercept;
  ULONG MouseInterceptFlags;
  HANDLE ActiveThread;
  HANDLE CursorUpdateEvent;
  ULONG DelegationMode;
  ULONG DelegationFlags;
  ULONG DelegationPid;
  ULONG DelegationTid;
  ULONG ObservationState;
  ULONG ObservationFlags;
  ULONG ObservationTarget;
  ULONG KeyboardRoutingPolicy;
  ULONG KeyboardOverriderState;
  ULONG LastInputRecipient;
  ULONG LastTimerId;
  ULONG InputGlobalsA;
  ULONG InputGlobalsB;
  USHORT InputGlobalsC;
  ULONG InputGlobalsD;
  ULONG InputGlobalsE;
  UCHAR Callbacks[64];
  BOOLEAN HasCallbacks;
  ULONG DispatchCount;
  ULONG DelegateCount;
  MIT_TRANSFORM_OFFSET Offsets[MIT_MAX_OFFSETS];
  MIT_TOUCHPAD Touchpads[MIT_MAX_TOUCHPADS];
} MIT_STATE;

static MIT_STATE g_mit;

BOOL NTAPI NtMITAccessibilityTimerNotification(ULONG timer_id)
{
  UserEnter();
  g_mit.LastTimerId = timer_id;
  UserLeave();
  return TRUE;
}

NTSTATUS NTAPI NtMITActivateInputProcessing(HANDLE thread_handle, PVOID config)
{
  (void)config;

  UserEnter();
  g_mit.Active = TRUE;
  g_mit.ActiveThread = thread_handle ? thread_handle : PsGetCurrentThreadId();
  UserLeave();

  return STATUS_SUCCESS;
}

static MIT_TOUCHPAD *mit_touchpad_find_or_add(HANDLE touchpad)
{
  ULONG_PTR hv = (ULONG_PTR)touchpad;
  ULONG start = (ULONG)(((hv >> 2) ^ (hv >> 6)) & (MIT_MAX_TOUCHPADS - 1u));
  ULONG free_idx = MIT_MAX_TOUCHPADS;

  for (ULONG p = 0; p < MIT_MAX_TOUCHPADS; p++) {
    ULONG idx = (start + p) & (MIT_MAX_TOUCHPADS - 1u);
    if (g_mit.Touchpads[idx].InUse) {
      if (g_mit.Touchpads[idx].Handle == touchpad) {
        return &g_mit.Touchpads[idx];
      }
    }
    else if (free_idx == MIT_MAX_TOUCHPADS) {
      free_idx = idx;
    }
  }

  if (free_idx == MIT_MAX_TOUCHPADS) {
    return nullptr;
  }

  MIT_TOUCHPAD *slot = &g_mit.Touchpads[free_idx];
  memset(slot, 0, sizeof(*slot));
  slot->InUse = TRUE;
  slot->Handle = touchpad;
  return slot;
}

static MIT_TRANSFORM_OFFSET *mit_offset_find(HWND hwnd, BOOLEAN create)
{
  ULONG_PTR hv = (ULONG_PTR)hwnd;
  ULONG start = (ULONG)(((hv >> 2) ^ (hv >> 8) ^ (hv >> 14)) &
                        (MIT_MAX_OFFSETS - 1u));
  ULONG free_idx = MIT_MAX_OFFSETS;

  for (ULONG p = 0; p < MIT_MAX_OFFSETS; p++) {
    ULONG idx = (start + p) & (MIT_MAX_OFFSETS - 1u);
    if (g_mit.Offsets[idx].InUse) {
      if (g_mit.Offsets[idx].Hwnd == hwnd) {
        return &g_mit.Offsets[idx];
      }
    }
    else if (free_idx == MIT_MAX_OFFSETS) {
      free_idx = idx;
    }
  }

  if (!create || free_idx == MIT_MAX_OFFSETS) {
    return nullptr;
  }

  MIT_TRANSFORM_OFFSET *slot = &g_mit.Offsets[free_idx];
  memset(slot, 0, sizeof(*slot));
  slot->InUse = TRUE;
  slot->Hwnd = hwnd;
  return slot;
}

BOOL NTAPI NtMITConfigureVirtualTouchpad(HANDLE touchpad, PVOID config)
{
  UCHAR buf[64];
  memset(buf, 0, sizeof(buf));
  if (config && !NT_SUCCESS(MimeCopyFromUser(buf, config, sizeof(buf)))) {
    W32SetLastError(ERROR_NOACCESS);
    return FALSE;
  }

  UserEnter();
  MIT_TOUCHPAD *slot = mit_touchpad_find_or_add(touchpad);
  if (slot && config) {
    memcpy(slot->Config, buf, sizeof(buf));
  }
  UserLeave();

  return slot != nullptr;
}

NTSTATUS NTAPI NtMITCoreMsgKOpenConnectionTo(ULONG endpoint, PHANDLE user_port)
{
  (void)endpoint;
  if (!user_port) {
    return STATUS_INVALID_PARAMETER;
  }

  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
  HANDLE ev = nullptr;
  NTSTATUS st =
      ZwCreateEvent(&ev, EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  return MimeCopyToUser(user_port, &ev, sizeof(ev));
}

NTSTATUS NTAPI NtMITDeactivateInputProcessing(void)
{
  UserEnter();
  g_mit.Active = FALSE;
  g_mit.ActiveThread = nullptr;
  UserLeave();
  return STATUS_SUCCESS;
}

BOOL NTAPI NtMITDisableMouseIntercept(void)
{
  UserEnter();
  g_mit.MouseIntercept = FALSE;
  g_mit.MouseInterceptFlags = 0u;
  UserLeave();
  return TRUE;
}

NTSTATUS NTAPI NtMITDispatchCompletion(PVOID msg, PVOID info)
{
  (void)msg;
  (void)info;

  UserEnter();
  g_mit.DispatchCount++;
  UserLeave();

  return STATUS_SUCCESS;
}

BOOL NTAPI NtMITEnableMouseIntercept(ULONG flags)
{
  UserEnter();
  g_mit.MouseIntercept = TRUE;
  g_mit.MouseInterceptFlags = flags;
  UserLeave();
  return TRUE;
}

HANDLE NTAPI NtMITGetCursorUpdateHandle(void)
{
  UserEnter();
  HANDLE ev = g_mit.CursorUpdateEvent;
  UserLeave();

  if (!ev) {
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
    NTSTATUS st =
        ZwCreateEvent(&ev, EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE);
    if (!NT_SUCCESS(st)) {
      return (HANDLE)(LONG_PTR)-1;
    }

    HANDLE dup = nullptr;
    UserEnter();
    if (!g_mit.CursorUpdateEvent) {
      g_mit.CursorUpdateEvent = ev;
    }
    else {
      dup = ev;
      ev = g_mit.CursorUpdateEvent;
    }
    UserLeave();
    if (dup) {
      ZwClose(dup);
    }
  }

  return ev;
}

NTSTATUS NTAPI NtMITInitMinuserThread(PVOID config)
{
  (void)config;

  UserEnter();
  g_mit.MinuserInit = TRUE;
  UserLeave();

  return STATUS_SUCCESS;
}

BOOL NTAPI NtMITMinuserSetInputTransformOffset(HWND hwnd, LONG dx, LONG dy)
{
  if (!hwnd) {
    W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    return FALSE;
  }

  UserEnter();
  MIT_TRANSFORM_OFFSET *slot = mit_offset_find(hwnd, TRUE);
  if (slot) {
    slot->Dx = dx;
    slot->Dy = dy;
  }
  UserLeave();

  return slot != nullptr;
}

NTSTATUS NTAPI NtMITMinuserWindowDestroyed(HWND hwnd)
{
  if (!hwnd) {
    return STATUS_SUCCESS;
  }

  UserEnter();
  MIT_TRANSFORM_OFFSET *slot = mit_offset_find(hwnd, FALSE);
  if (slot) {
    memset(slot, 0, sizeof(*slot));
  }
  UserLeave();

  return STATUS_SUCCESS;
}

BOOL NTAPI NtMITPostMouseInputMessage(HWND hwnd, ULONG flags, PVOID input_data,
                                      PVOID extra)
{
  (void)input_data;
  (void)extra;

  UserEnter();
  BOOL ok = TRUE;
  if (hwnd) {
    WND *w = WndLookup(hwnd);
    if (w && w->Thread) {
      QueuePost(w->Thread, hwnd, WM_MOUSEMOVE, flags, 0);
    }
    else {
      W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
      ok = FALSE;
    }
  }
  UserLeave();

  return ok;
}

BOOL NTAPI NtMITPostThreadEventMessage(ULONG tid, PVOID event_data, ULONG msg,
                                       ULONG wparam, ULONG lparam)
{
  (void)event_data;

  UserEnter();
  W32THREAD *t =
      tid ? W32LookupThread((HANDLE)(ULONG_PTR)tid) : W32GetThread();
  BOOL ok = FALSE;
  if (t) {
    ok = QueuePost(t, nullptr, msg, wparam, lparam);
  }
  else {
    W32SetLastError(ERROR_INVALID_THREAD_ID);
  }
  UserLeave();

  return ok;
}

BOOL NTAPI NtMITPostWindowEventMessage(HWND hwnd, PVOID event_data, ULONG msg,
                                       ULONG wparam, ULONG lparam)
{
  (void)event_data;

  UserEnter();
  WND *w = WndLookup(hwnd);
  BOOL ok = FALSE;
  if (w && w->Thread) {
    ok = QueuePost(w->Thread, hwnd, msg, wparam, lparam);
  }
  else {
    W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
  }
  UserLeave();

  return ok;
}

NTSTATUS NTAPI NtMITPrepareReceiveInputMessage(HANDLE channel, PVOID msg_buf,
                                               ULONG buf_size, PVOID a, PVOID b,
                                               PVOID c)
{
  (void)channel;
  (void)a;
  (void)b;
  (void)c;

  if (msg_buf && buf_size) {
    UCHAR zero[64];
    memset(zero, 0, sizeof(zero));
    ULONG n = buf_size < sizeof(zero) ? buf_size : sizeof(zero);
    if (!NT_SUCCESS(MimeCopyToUser(msg_buf, zero, n))) {
      return STATUS_ACCESS_VIOLATION;
    }
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtMITPrepareSendInputMessage(HANDLE channel, ULONG flags,
                                            PVOID msg_buf)
{
  (void)channel;
  (void)flags;
  (void)msg_buf;
  return STATUS_SUCCESS;
}

BOOL NTAPI NtMITProcessDelegateCapturedPointers(PVOID info)
{
  (void)info;

  UserEnter();
  g_mit.DelegateCount++;
  UserLeave();

  return TRUE;
}

NTSTATUS NTAPI NtMITSetInputCallbacks(PVOID user_callbacks)
{
  UCHAR buf[64];
  memset(buf, 0, sizeof(buf));
  if (user_callbacks &&
      !NT_SUCCESS(MimeCopyFromUser(buf, user_callbacks, sizeof(buf)))) {
    return STATUS_ACCESS_VIOLATION;
  }

  UserEnter();
  if (user_callbacks) {
    memcpy(g_mit.Callbacks, buf, sizeof(buf));
    g_mit.HasCallbacks = TRUE;
  }
  else {
    memset(g_mit.Callbacks, 0, sizeof(g_mit.Callbacks));
    g_mit.HasCallbacks = FALSE;
  }
  UserLeave();

  return STATUS_SUCCESS;
}

BOOL NTAPI NtMITSetInputDelegationMode(ULONG mode, ULONG flags,
                                       ULONG target_pid, ULONG target_tid)
{
  UserEnter();
  g_mit.DelegationMode = mode;
  g_mit.DelegationFlags = flags;
  g_mit.DelegationPid = target_pid;
  g_mit.DelegationTid = target_tid;
  UserLeave();
  return TRUE;
}

NTSTATUS NTAPI NtMITSetInputObservationState(ULONG state, ULONG flags,
                                             ULONG target)
{
  UserEnter();
  g_mit.ObservationState = state;
  g_mit.ObservationFlags = flags;
  g_mit.ObservationTarget = target;
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtMITSetKeyboardInputRoutingPolicy(ULONG policy)
{
  UserEnter();
  g_mit.KeyboardRoutingPolicy = policy;
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtMITSetKeyboardOverriderState(ULONG state)
{
  UserEnter();
  g_mit.KeyboardOverriderState = state;
  UserLeave();
  return STATUS_SUCCESS;
}

BOOL NTAPI NtMITSetLastInputRecipient(ULONG tid)
{
  UserEnter();
  g_mit.LastInputRecipient = tid;
  UserLeave();
  return TRUE;
}

NTSTATUS NTAPI NtMITSynthesizeKeyboardInput(ULONG flags, PVOID user_key,
                                            PVOID extra)
{
  (void)extra;

  USHORT kinfo[2] = {0u, 0u};
  if (user_key &&
      !NT_SUCCESS(MimeCopyFromUser(kinfo, user_key, sizeof(kinfo)))) {
    return STATUS_ACCESS_VIOLATION;
  }

  MimeInputEvent ev;
  memset(&ev, 0, sizeof(ev));
  ev.type = (flags & 2u) ? MIME_INPUT_KEY_UP : MIME_INPUT_KEY_DOWN;
  ev.vk = kinfo[0];
  ev.scancode = kinfo[1];

  UserEnter();
  RawInputEvent(&ev, TRUE);
  UserLeave();

  return STATUS_SUCCESS;
}

BOOL NTAPI NtMITSynthesizeMouseInput(PVOID user_mouse, ULONG flags, PVOID extra)
{
  (void)flags;
  (void)extra;

  LONG delta[2] = {0, 0};
  if (user_mouse &&
      !NT_SUCCESS(MimeCopyFromUser(delta, user_mouse, sizeof(delta)))) {
    W32SetLastError(ERROR_NOACCESS);
    return FALSE;
  }

  MimeInputEvent ev;
  memset(&ev, 0, sizeof(ev));
  ev.type = MIME_INPUT_MOUSE_MOVE;
  ev.dx = delta[0];
  ev.dy = delta[1];

  UserEnter();
  RawInputEvent(&ev, TRUE);
  UserLeave();

  return TRUE;
}

BOOL NTAPI NtMITSynthesizeTouchInput(PVOID user_touch)
{
  if (user_touch) {
    ULONG hdr = 0u;
    if (!NT_SUCCESS(MimeCopyFromUser(&hdr, user_touch, sizeof(hdr)))) {
      W32SetLastError(ERROR_NOACCESS);
      return FALSE;
    }
  }

  return TRUE;
}

NTSTATUS NTAPI NtMITUninitMinuserThread(void)
{
  UserEnter();
  g_mit.MinuserInit = FALSE;
  UserLeave();
  return STATUS_SUCCESS;
}

BOOL NTAPI NtMITUpdateInputGlobals(ULONG a, ULONG b, USHORT c, ULONG d, ULONG e)
{
  UserEnter();
  g_mit.InputGlobalsA = a;
  g_mit.InputGlobalsB = b;
  g_mit.InputGlobalsC = c;
  g_mit.InputGlobalsD = d;
  g_mit.InputGlobalsE = e;
  UserLeave();
  return TRUE;
}

