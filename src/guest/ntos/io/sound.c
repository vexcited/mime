#define MIME_KERNEL_PNP
#include "../ntos.h"
#include <mime/abi.h>
#include <mime/audio.h>
#include <mime/pnp.h>

#define INSTANCE_CHARS 72

static const GUID DEVINTERFACE_AUDIO_RENDER = {0xE6327CAD, 0xDCEC, 0x4949, {0xAE, 0x8A, 0x99, 0x1E, 0x97, 0x6A, 0x79, 0xD2}};
static const GUID DEVINTERFACE_AUDIO_CAPTURE = {0x2EEF81BE, 0x33FA, 0x4800, {0x96, 0x70, 0x1C, 0xD4, 0x74, 0x97, 0x2C, 0x3F}};

/* only the thread of the host's changes runs here. */
static MimeAudioDeviceList *g_list;
static WCHAR g_known[2][MIME_AUDIO_MAX_DEVICES][INSTANCE_CHARS];
static WCHAR g_now[MIME_AUDIO_MAX_DEVICES][INSTANCE_CHARS];
static PDEVICE_OBJECT g_known_pdo[2][MIME_AUDIO_MAX_DEVICES];
static PDEVICE_OBJECT g_now_pdo[MIME_AUDIO_MAX_DEVICES];
static ULONG g_known_count[2];
static PDRIVER_OBJECT g_hda_driver;
static PDRIVER_OBJECT g_usb_driver;
static PDRIVER_OBJECT g_bth_driver;
static ULONG g_pdo_seq;
static WCHAR g_found_usb_hub[200];
static WCHAR g_found_bth_bus[200];

static NTSTATUS NTAPI audio_pdo_ok(PDEVICE_OBJECT device, PIRP irp)
{
  (void)device;
  irp->IoStatus.Status = STATUS_SUCCESS;
  irp->IoStatus.Information = 0;
  IoCompleteRequest(irp, IO_NO_INCREMENT);
  return STATUS_SUCCESS;
}

static NTSTATUS audio_driver_entry(PDRIVER_OBJECT driver, PUNICODE_STRING reg)
{
  (void)reg;
  driver->MajorFunction[IRP_MJ_CREATE] = audio_pdo_ok;
  driver->MajorFunction[IRP_MJ_CLEANUP] = audio_pdo_ok;
  driver->MajorFunction[IRP_MJ_CLOSE] = audio_pdo_ok;
  return STATUS_SUCCESS;
}

static PDRIVER_OBJECT ensure_bus_driver(PDRIVER_OBJECT *slot, PCWSTR drv_name)
{
  if (*slot) {
    return *slot;
  }
  UNICODE_STRING name;
  RtlInitUnicodeString(&name, drv_name);
  PVOID obj = nullptr;
  if (NT_SUCCESS(ObReferenceObjectByName(&name, OBJ_CASE_INSENSITIVE, nullptr,
                                         0, IoDriverObjectType, KernelMode,
                                         nullptr, &obj))) {
    *slot = (PDRIVER_OBJECT)obj;
    ObDereferenceObject(obj);
    return *slot;
  }
  if (NT_SUCCESS(IoCreateDriver(drv_name, audio_driver_entry, slot))) {
    return *slot;
  }
  return nullptr;
}

static PDRIVER_OBJECT audio_driver_for_bus(ULONG bus)
{
  if (bus == MIME_AUDIO_BUS_USB) {
    return ensure_bus_driver(&g_usb_driver, L"\\Driver\\usbaudio");
  }
  if (bus == MIME_AUDIO_BUS_BLUETOOTH) {
    return ensure_bus_driver(&g_bth_driver, L"\\Driver\\BthA2dp");
  }
  return ensure_bus_driver(&g_hda_driver, L"\\Driver\\HDAudBus");
}

static void find_bus_nodes_cb(PCWSTR instance, PCWSTR klass)
{
  (void)klass;
  if (!g_found_usb_hub[0] && !_wcsnicmp(instance, L"USB\\ROOT_HUB", 12)) {
    _snwprintf(g_found_usb_hub, RTL_NUMBER_OF(g_found_usb_hub) - 1,
               L"%ls", instance);
    g_found_usb_hub[RTL_NUMBER_OF(g_found_usb_hub) - 1] = 0;
  }
  if (!g_found_bth_bus[0] &&
      (!_wcsnicmp(instance, L"BTH\\MS_BTHBRB\\", 14) ||
       !_wcsnicmp(instance, L"BTH\\", 4))) {
    _snwprintf(g_found_bth_bus, RTL_NUMBER_OF(g_found_bth_bus) - 1,
               L"%ls", instance);
    g_found_bth_bus[RTL_NUMBER_OF(g_found_bth_bus) - 1] = 0;
  }
}

static ULONG audio_uuid_hash(const char *tag, PCWSTR parent)
{
  ULONG64 h = 0xCBF29CE484222325ull;
  if (HalBootInfo) {
    for (ULONG i = 0; i < sizeof(HalBootInfo->system_uuid); i++) {
      h = (h ^ HalBootInfo->system_uuid[i]) * 0x100000001B3ull;
    }
  }
  for (const char *p = tag; p && *p; p++) {
    h = (h ^ (UCHAR)*p) * 0x100000001B3ull;
  }
  if (parent && parent[0]) {
    for (PCWSTR w = parent; *w; w++) {
      WCHAR c = (WCHAR)towupper(*w);
      h = (h ^ (UCHAR)(c & 0xFFu)) * 0x100000001B3ull;
      h = (h ^ (UCHAR)(c >> 8)) * 0x100000001B3ull;
    }
  }
  ULONG id = (ULONG)(h ^ (h >> 32));
  return id ? id : 0x10000001u;
}

static PCWSTR audio_parent_instance(ULONG bus, WCHAR out[200])
{
  out[0] = 0;
  const IOP_PCI_DEVICE *list = nullptr;
  ULONG count = IopPciDevices(&list);
  PCWSTR hda = nullptr;
  PCWSTR sof = nullptr;
  PCWSTR usb_pci = nullptr;
  for (ULONG i = 0; i < count; i++) {
    if (list[i].Class == 0x04 && list[i].Subclass == 0x03 && !hda) {
      hda = list[i].Instance;
    }
    if (list[i].Class == 0x04 &&
        (list[i].Subclass == 0x01 || list[i].Subclass == 0x80) && !sof) {
      sof = list[i].Instance;
    }
    if (list[i].Class == 0x0C && list[i].Subclass == 0x03 && !usb_pci) {
      usb_pci = list[i].Instance;
    }
  }
  if (bus == MIME_AUDIO_BUS_USB || bus == MIME_AUDIO_BUS_BLUETOOTH) {
    g_found_usb_hub[0] = 0;
    g_found_bth_bus[0] = 0;
    IopPnpEachDevice(find_bus_nodes_cb);
    if (bus == MIME_AUDIO_BUS_USB) {
      if (g_found_usb_hub[0]) {
        wcscpy(out, g_found_usb_hub);
        return out;
      }
      if (usb_pci) {
        return usb_pci;
      }
    }
    else {
      if (g_found_bth_bus[0]) {
        wcscpy(out, g_found_bth_bus);
        return out;
      }
      PCWSTR bth_parent = g_found_usb_hub[0] ? g_found_usb_hub : usb_pci;
      WCHAR bth_inst[96] = {};
      _snwprintf(
        bth_inst, RTL_NUMBER_OF(bth_inst) - 1, L"BTH\\MS_BTHBRB\\6&%08x&0&1",
        audio_uuid_hash("BTH\\MS_BTHBRB", bth_parent));
      bth_inst[RTL_NUMBER_OF(bth_inst) - 1] = 0;
      static const WCHAR bth_hwids[] = L"BTH\\MS_BTHBRB\0";
      MIME_DEVICE_PROPERTIES bprops = {
        .DeviceDesc = L"Microsoft Bluetooth Enumerator",
        .HardwareIds = bth_hwids,
        .CompatibleIds = bth_hwids,
        .Class = L"Bluetooth",
        .ClassGuid = L"{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}",
        .Manufacturer = L"Microsoft",
        .Service = L"BthEnum",
      };
      if (NT_SUCCESS(MimePnpAddDevice(bth_inst, bth_parent, &bprops))) {
        wcscpy(out, bth_inst);
        return out;
      }
      if (bth_parent) {
        return bth_parent;
      }
    }
  }
  return hda ? hda : (sof ? sof : usb_pci);
}

static PDEVICE_OBJECT create_audio_pdo(ULONG bus, WCHAR out[48])
{
  PDRIVER_OBJECT drv = audio_driver_for_bus(bus);
  if (!drv) {
    return nullptr;
  }
  ULONG id = ++g_pdo_seq;
  PCWSTR fmt = L"\\Device\\HDAudioPdo%u";
  if (bus == MIME_AUDIO_BUS_USB) {
    fmt = L"\\Device\\USBAudioPdo%u";
  }
  else if (bus == MIME_AUDIO_BUS_BLUETOOTH) {
    fmt = L"\\Device\\BthAudioPdo%u";
  }
  _snwprintf(out, 47, fmt, id);
  out[47] = 0;
  UNICODE_STRING u;
  RtlInitUnicodeString(&u, out);
  PDEVICE_OBJECT dev = nullptr;
  if (!NT_SUCCESS(IoCreateDevice(drv, 0, &u, 0x0000001Du, 0, FALSE, &dev))) {
    return nullptr;
  }
  dev->Flags &= ~(ULONG)DO_DEVICE_INITIALIZING;
  return dev;
}

static void widen(const char *utf8, WCHAR *out, ULONG chars)
{
  ULONG written = 0;
  out[0] = 0;
  RtlUTF8ToUnicodeN(out, (chars - 1) * sizeof(WCHAR), &written, utf8,
                    (ULONG)strlen(utf8));
  out[written / sizeof(WCHAR)] = 0;
}

static LONG find_known(WCHAR list[][INSTANCE_CHARS], ULONG count,
                       PCWSTR instance)
{
  for (ULONG i = 0; i < count; i++) {
    if (!wcscmp(list[i], instance))
      return (LONG)i;
  }
  return -1;
}

static PDEVICE_OBJECT add_endpoint(PCWSTR instance, const MimeAudioDevice *d,
                                   BOOLEAN capture)
{
  WCHAR name[RTL_NUMBER_OF(d->name)], port[RTL_NUMBER_OF(d->port)];
  widen(d->name, name, RTL_NUMBER_OF(name));
  widen(d->port, port, RTL_NUMBER_OF(port));
  MIME_DEVICE_PROPERTIES props = {
    .DeviceDesc = port[0] ? port : name,
    .HardwareIds = L"MMDEVAPI\\AudioEndpoints\0",
    .Class = L"AudioEndpoint",
    .ClassGuid = L"{c166523c-fe0c-4a94-a586-f1a80cfbbf3e}",
    .Manufacturer = L"Microsoft",
    .FriendlyName = name,
  };
  WCHAR parent_buf[200];
  PCWSTR parent = audio_parent_instance(d->bus, parent_buf);
  if (!NT_SUCCESS(MimePnpAddDevice(instance, parent, &props)))
    return nullptr;
  WCHAR pdo_name[48] = {};
  PDEVICE_OBJECT pdo = create_audio_pdo(d->bus, pdo_name);
  const GUID *klass =
      capture ? &DEVINTERFACE_AUDIO_CAPTURE : &DEVINTERFACE_AUDIO_RENDER;
  if (pdo && NT_SUCCESS(MimePnpAddInterface(instance, klass, pdo_name)))
    return pdo;
  MimePnpRemoveDevice(instance);
  if (pdo)
    IoDeleteDevice(pdo);
  return nullptr;
}

/* An endpoint that fails is tried again at the next change. */
static void sync_direction(ULONG capture)
{
  ULONG count = 0;
  ULONG listed = g_list->count < MIME_AUDIO_MAX_DEVICES
                     ? g_list->count
                     : MIME_AUDIO_MAX_DEVICES;
  for (ULONG i = 0; i < listed; i++) {
    MimeAudioDevice *d = &g_list->devices[i];
    d->name[sizeof(d->name) - 1] = 0;
    d->port[sizeof(d->port) - 1] = 0;
    if (!d->id || !d->name[0])
      continue;
    ULONG twin = 0;
    for (ULONG j = 0; j < i; j++)
      twin += !strcmp(g_list->devices[j].name, d->name);
    UCHAR g[16];
    mime_audio_device_guid(g, d->name, capture, twin);
    WCHAR *instance = g_now[count];
    _snwprintf(instance, INSTANCE_CHARS,
               L"SWD\\MMDEVAPI\\{0.0.%u.00000000}."
               L"{%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
               L"%02x%02x%02x%02x%02x%02x}",
               capture, g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8],
               g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
    if (find_known(g_now, count, instance) >= 0)
      continue;
    LONG known = find_known(g_known[capture], g_known_count[capture], instance);
    g_now_pdo[count] = known >= 0 ? g_known_pdo[capture][known]
                                  : add_endpoint(instance, d, capture != 0);
    if (g_now_pdo[count])
      count++;
  }
  for (ULONG i = 0; i < g_known_count[capture]; i++) {
    if (find_known(g_now, count, g_known[capture][i]) < 0) {
      MimePnpRemoveDevice(g_known[capture][i]);
      IoDeleteDevice(g_known_pdo[capture][i]);
    }
  }
  memcpy(g_known[capture], g_now, sizeof(g_now[0]) * count);
  memcpy(g_known_pdo[capture], g_now_pdo, sizeof(g_now_pdo[0]) * count);
  g_known_count[capture] = count;
}

void IopSyncAudioEndpoints(void)
{
  SIZE_T bytes = ROUND_TO_PAGES(sizeof(*g_list));
  if (!g_list)
    g_list = MmAllocateContiguousPages(bytes);
  if (!g_list)
    return;
  for (ULONG capture = 0; capture < 2; capture++) {
    memset(g_list, 0, sizeof(*g_list));
    if (HalHypercallUnlocked(MIME_HC_AUDIO_DEVICES, HalPhysicalOf(g_list),
                             bytes, capture, 0, 0, 0,
                             nullptr) == MIME_HC_STATUS_OK)
      sync_direction(capture);
  }
}
