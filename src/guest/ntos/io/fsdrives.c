#define MIME_KERNEL_PNP
#include "ntos.h"
#include <mime/pnp.h>

#define DISK_CLASS L"{4d36e967-e325-11ce-bfc1-08002be10318}"
#define VOLUME_CLASS L"{71a27cdd-812a-11d0-bec7-08002be2092f}"

static const GUID GUID_DEVINTERFACE_DISK = {
  0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}
};
static const GUID GUID_DEVINTERFACE_VOLUME = {
  0x53f5630d, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}
};

static PDEVICE_OBJECT g_devices[26];
static BOOLEAN g_linked[26];
static BOOLEAN g_pnp_registered[26];
static BOOLEAN g_pnp_ready;
static WCHAR g_pnp_disk[26][160];
static WCHAR g_pnp_vol[26][160];
static KEVENT g_wake;

static void widen_ascii(WCHAR *dst, ULONG cap, const char *src)
{
  ULONG n = 0;
  for (; src && src[n] && n + 1 < cap; n++)
    dst[n] = (UCHAR)src[n];
  dst[n] = 0;
}

static void pnp_sanitize(WCHAR *dst, ULONG cap, const char *src,
                         ULONG max_chars)
{
  ULONG n = 0;
  for (ULONG i = 0; src && src[i] && n < max_chars && n + 1 < cap; i++) {
    UCHAR c = (UCHAR)src[i];
    if (c <= ' ' || c == '\\' || c == '/')
      dst[n++] = L'_';
    else
      dst[n++] = c;
  }
  while (n && dst[n - 1] == L'_')
    n--;
  dst[n] = 0;
}

static void drive_pnp_register(ULONG letter, const MimeFsDrive *drive,
                               PCWSTR vol_target)
{
  if (!g_pnp_ready || g_pnp_registered[letter])
    return;
  UCHAR bus_type = 0;
  if (drive->has_drive) {
    bus_type = drive->drive.bus_type;
    if (!bus_type)
      bus_type = drive->drive.is_nvme ? 0x11u : 0x0Bu;
  }
  else if (drive->flags & MIME_FS_DRIVE_REMOVABLE) {
    bus_type = 0x07u;
  }
  BOOLEAN is_usb = (bus_type == 0x07u);
  BOOLEAN is_sd = (bus_type == 0x0Cu || bus_type == 0x0Du);
  BOOLEAN is_nvme = !is_usb && !is_sd &&
                    ((drive->has_drive && drive->drive.is_nvme != 0) ||
                     bus_type == 0x11u);

  PCWSTR parent = L"ACPI\\PNP0A08\\0";
  WCHAR prefix[32] = {};
#if !defined(__aarch64__)
  const IOP_PCI_DEVICE *list = nullptr;
  ULONG pcnt = IopPciDevices(&list);
  const IOP_PCI_DEVICE *ctrl = nullptr;
  if (is_usb) {
    for (ULONG i = 0; i < pcnt; i++) {
      if (list[i].Class == 0x0C && list[i].Subclass == 0x03) {
        if (!ctrl || list[i].Interface == 0x30)
          ctrl = &list[i];
        if (ctrl->Interface == 0x30)
          break;
      }
    }
  }
  else if (is_sd) {
    for (ULONG i = 0; i < pcnt; i++) {
      if (list[i].Class == 0x08 && list[i].Subclass == 0x05) {
        ctrl = &list[i];
        break;
      }
    }
  }
  else {
    UCHAR want_sub = is_nvme ? 0x08u : 0x06u;
    for (ULONG i = 0; i < pcnt && (!ctrl || ctrl->Subclass != want_sub); i++) {
      if (list[i].Class == 0x01 && (!ctrl || list[i].Subclass == want_sub))
        ctrl = &list[i];
    }
  }
  if (ctrl) {
    parent = ctrl->Instance;
    IopParentIdPrefix(parent, ctrl->Level, prefix, RTL_NUMBER_OF(prefix));
  }
#endif
  if (!prefix[0]) {
    ULONG64 h = 0xCBF29CE484222325ull ^ HalBootInfo->install_filetime;
    const MimeBootDrive *bd = &HalBootInfo->drive;
    for (ULONG i = 0; i < sizeof(bd->serial) && bd->serial[i]; i++)
      h = (h ^ (UCHAR)bd->serial[i]) * 0x100000001B3ull;
    for (ULONG i = 0; i < sizeof(bd->model) && bd->model[i]; i++)
      h = (h ^ (UCHAR)bd->model[i]) * 0x100000001B3ull;
    ULONG pid = (ULONG)(h ^ (h >> 32));
    _snwprintf(prefix, RTL_NUMBER_OF(prefix) - 1, L"5&%08x&0",
               pid ? pid : 0x10000001u);
  }
  BOOLEAN cd = (drive->flags & MIME_FS_DRIVE_CDROM) != 0;
  g_pnp_disk[letter][0] = 0;
  PCWSTR vol_parent = parent;
  if (!cd) {
    const MimeBootDrive *ed = &drive->drive;
    PCWSTR bus_enum = is_usb ? L"USBSTOR" : is_sd ? L"SD" : L"SCSI";
    PCWSTR ven = is_usb ? L"USB"
               : is_sd ? (bus_type == 0x0Cu ? L"SD" : L"MMC")
               : is_nvme ? L"NVMe"
               : (bus_type == 0x01u ? L"SCSI" : L"ATA");
    PCWSTR ven8 = is_usb ? L"USB_____"
                : is_sd ? (bus_type == 0x0Cu ? L"SD______" : L"MMC_____")
                : is_nvme ? L"NVMe____"
                : (bus_type == 0x01u ? L"SCSI____" : L"ATA_____");
    PCWSTR compat = is_usb ? L"USBSTOR\\Disk\0USBSTOR\\RAW\0"
                  : is_sd ? L"SD\\Disk\0SD\\RAW\0"
                          : L"SCSI\\Disk\0SCSI\\RAW\0";
    WCHAR friendly[64] = {}, prod[24] = {}, rev4[8] = {};
    if (drive->has_drive) {
      widen_ascii(friendly, RTL_NUMBER_OF(friendly), ed->model);
      pnp_sanitize(prod, RTL_NUMBER_OF(prod), ed->model, 16);
      pnp_sanitize(rev4, RTL_NUMBER_OF(rev4), ed->firmware, 4);
    }
    if (!friendly[0])
      wcscpy(friendly, L"Disk Drive");
    if (!prod[0])
      wcscpy(prod, L"Disk");
    WCHAR prod16[20] = {};
    ULONG pn = (ULONG)wcslen(prod);
    for (ULONG k = 0; k < 16; k++)
      prod16[k] = k < pn ? prod[k] : L'_';
    prod16[16] = 0;
    WCHAR rev1[2] = {rev4[0], 0};
    _snwprintf(g_pnp_disk[letter], RTL_NUMBER_OF(g_pnp_disk[letter]) - 1,
               L"%ls\\Disk&Ven_%ls&Prod_%ls\\%ls&%06X", bus_enum, ven, prod,
               prefix, letter);
    WCHAR hwids[512] = {};
    ULONG at = 0;
    if (rev4[0]) {
      at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
                              L"%ls\\Disk%ls%ls%ls", bus_enum, ven8, prod16,
                              rev4) +
            1;
    }
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
                            L"%ls\\Disk%ls%ls", bus_enum, ven8, prod16) +
          1;
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
                            L"%ls\\Disk%ls", bus_enum, ven8) +
          1;
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
                            L"%ls\\%ls%ls%ls", bus_enum, ven8, prod16, rev1) +
          1;
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
                            L"%ls%ls%ls", ven8, prod16, rev1) +
          1;
    if (is_usb) {
      at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
                              L"USBSTOR\\GenDisk") +
            1;
    }
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
                            L"GenDisk") +
          1;
    hwids[at] = 0;
    MIME_DEVICE_PROPERTIES dp = {
      L"Disk drive", hwids, compat, L"DiskDrive",
      DISK_CLASS, L"(Standard disk drives)", L"disk", nullptr,
      L"{00000000-0000-0000-ffff-ffffffffffff}", friendly,
    };
    MimePnpAddDevice(g_pnp_disk[letter], parent, &dp);
    WCHAR dtarget[48] = {};
    _snwprintf(dtarget, RTL_NUMBER_OF(dtarget) - 1,
               L"\\Device\\Harddisk%u\\DR%u", letter, letter);
    MimePnpAddInterface(g_pnp_disk[letter], &GUID_DEVINTERFACE_DISK, dtarget);
    vol_parent = g_pnp_disk[letter];
  }
  GUID vg;
  MountVolumeGuid((WCHAR)('A' + letter), &vg);
  _snwprintf(
    g_pnp_vol[letter], RTL_NUMBER_OF(g_pnp_vol[letter]) - 1,
    L"STORAGE\\Volume\\"
    L"{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}#0000000000000000",
    vg.Data1, vg.Data2, vg.Data3, vg.Data4[0], vg.Data4[1], vg.Data4[2],
    vg.Data4[3], vg.Data4[4], vg.Data4[5], vg.Data4[6], vg.Data4[7]);
  MIME_DEVICE_PROPERTIES vp = {
    L"Volume", L"STORAGE\\Volume\0", nullptr, L"Volume", VOLUME_CLASS,
    L"Microsoft", L"volume", nullptr,
    L"{00000000-0000-0000-ffff-ffffffffffff}", nullptr,
  };
  MimePnpAddDevice(g_pnp_vol[letter], vol_parent, &vp);
  MimePnpAddInterface(g_pnp_vol[letter], &GUID_DEVINTERFACE_VOLUME, vol_target);
  g_pnp_registered[letter] = TRUE;
}

static void drive_pnp_unregister(ULONG letter)
{
  if (!g_pnp_registered[letter])
    return;
  if (g_pnp_vol[letter][0])
    MimePnpRemoveDevice(g_pnp_vol[letter]);
  if (g_pnp_disk[letter][0])
    MimePnpRemoveDevice(g_pnp_disk[letter]);
  g_pnp_vol[letter][0] = 0;
  g_pnp_disk[letter][0] = 0;
  g_pnp_registered[letter] = FALSE;
}

static void link_name(ULONG letter, PWCHAR out)
{
    wcscpy(out, L"\\GLOBAL??\\X:");
    out[10] = (WCHAR)('A' + letter);
}

/* the other names of the volume, as the fixed ones have them: its number and the guid made from its letter. */
static void other_links(ULONG letter, PCWSTR target)
{
    WCHAR name[80];
    for (ULONG i = 0; i < 2; i++) {
        if (i == 0) {
            _snwprintf(name, RTL_NUMBER_OF(name), L"\\GLOBAL??\\HarddiskVolume%u", letter);
        } else {
            GUID vg;
            MountVolumeGuid((WCHAR)('A' + letter), &vg);
            _snwprintf(name, RTL_NUMBER_OF(name),
                       L"\\GLOBAL??\\Volume{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", vg.Data1, vg.Data2,
                       vg.Data3, vg.Data4[0], vg.Data4[1], vg.Data4[2], vg.Data4[3], vg.Data4[4], vg.Data4[5],
                       vg.Data4[6], vg.Data4[7]);
        }
        UNICODE_STRING n;
        RtlInitUnicodeString(&n, name);
        if (target) {
            UNICODE_STRING t;
            RtlInitUnicodeString(&t, target);
            IoCreateSymbolicLink(&n, &t);
        } else {
            IoDeleteSymbolicLink(&n);
        }
    }
}

static void sync(void)
{
    MimeFsDrive *drives = ExAllocatePool2(POOL_FLAG_NON_PAGED, MIME_FS_MAX_DRIVES * sizeof(MimeFsDrive),
                                          KI_TAG('F', 's', 'D', 'r'));
    if (!drives)
        return;
    ULONG64 count = 0;
    if (HalHypercallUnlocked(MIME_HC_FS_DRIVES, HalPhysicalOf(drives), MIME_FS_MAX_DRIVES, 0, 0, 0, 0, &count) !=
        MIME_HC_STATUS_OK) {
        ExFreePool(drives);
        return;
    }
    if (count > MIME_FS_MAX_DRIVES)
        count = MIME_FS_MAX_DRIVES;
    for (ULONG letter = MIME_FS_DRIVE_FIRST - 'A'; letter <= MIME_FS_DRIVE_LAST - 'A'; letter++) {
        const MimeFsDrive *drive = nullptr;
        for (ULONG i = 0; i < count && !drive; i++)
            if (drives[i].volume == MIME_FS_VOLUME_DRIVE + letter)
                drive = &drives[i];
        WCHAR link[16];
        link_name(letter, link);
        UNICODE_STRING l;
        RtlInitUnicodeString(&l, link);
        if (drive) {
          if (!NT_SUCCESS(MimeFsDriveVolume(drive, FALSE, &g_devices[letter])))
            continue;
          WCHAR target[40];
          MimeFsVolumeDeviceName(drive->volume, target, RTL_NUMBER_OF(target));
          if (!g_linked[letter]) {
            UNICODE_STRING t;
            RtlInitUnicodeString(&t, target);
            NTSTATUS status = IoCreateSymbolicLink(&l, &t);
            g_linked[letter] = NT_SUCCESS(status);
            if (g_linked[letter])
              other_links(letter, target);
            if (!g_linked[letter])
              KiLogPrintf("io: host drive %c: has a letter in use, %08x",
                          'A' + letter, status);
          }
          if (g_linked[letter])
            drive_pnp_register(letter, drive, target);
        }
        else if (g_devices[letter]) {
          drive_pnp_unregister(letter);
          MimeFsDrive gone = {.volume = MIME_FS_VOLUME_DRIVE + letter};
          MimeFsDriveVolume(&gone, TRUE, &g_devices[letter]);
          if (g_linked[letter]) {
            IoDeleteSymbolicLink(&l);
            other_links(letter, nullptr);
            g_linked[letter] = FALSE;
          }
        }
    }
    ExFreePool(drives);
}

static void worker(PVOID context)
{
    (void)context;
    for (;;) {
        sync();
        KeWaitForSingleObject(&g_wake, Executive, KernelMode, FALSE, nullptr);
    }
}

void IopInitializeDrives(void)
{
    KeInitializeEvent(&g_wake, SynchronizationEvent, FALSE);
    sync();
}

void IopStartDrives(void)
{
  g_pnp_ready = TRUE;
  PsCreateSystemThread(nullptr, 0, nullptr, nullptr, nullptr, worker, nullptr);
}

void IopDrivesInterrupt(void)
{
    KeSetEvent(&g_wake, IO_NO_INCREMENT, FALSE);
}
