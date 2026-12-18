#define MIME_KERNEL_PNP
#include "../ntos.h"
#include <mime/abi.h>
#include <mime/audio.h>
#include <mime/pnp.h>

#define INSTANCE_CHARS 72
#define MAX_ENDPOINTS (MIME_AUDIO_MAX_DEVICES * 2)

static const GUID DEVINTERFACE_AUDIO_RENDER = {0xE6327CAD, 0xDCEC, 0x4949, {0xAE, 0x8A, 0x99, 0x1E, 0x97, 0x6A, 0x79, 0xD2}};
static const GUID DEVINTERFACE_AUDIO_CAPTURE = {0x2EEF81BE, 0x33FA, 0x4800, {0x96, 0x70, 0x1C, 0xD4, 0x74, 0x97, 0x2C, 0x3F}};

/* only the thread of the host's changes runs here. */
static MimeAudioDeviceList *g_list;
static WCHAR g_known[MAX_ENDPOINTS][INSTANCE_CHARS];
static WCHAR g_now[MAX_ENDPOINTS][INSTANCE_CHARS];
static PDEVICE_OBJECT g_known_pdo[MAX_ENDPOINTS];
static PDEVICE_OBJECT g_now_pdo[MAX_ENDPOINTS];
static ULONG g_known_count;
static PDRIVER_OBJECT g_audio_driver;
static ULONG g_pdo_seq;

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

static PDRIVER_OBJECT audio_driver(void)
{
  if (g_audio_driver)
    return g_audio_driver;
  UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Driver\\HDAudBus");
  PVOID obj = nullptr;
  if (NT_SUCCESS(ObReferenceObjectByName(&name, OBJ_CASE_INSENSITIVE, nullptr,
                                         0, IoDriverObjectType, KernelMode,
                                         nullptr, &obj))) {
    g_audio_driver = (PDRIVER_OBJECT)obj;
    ObDereferenceObject(obj);
    return g_audio_driver;
  }
  if (NT_SUCCESS(IoCreateDriver(L"\\Driver\\HDAudBus", audio_driver_entry,
                                &g_audio_driver)))
    return g_audio_driver;
  return nullptr;
}

static PCWSTR audio_parent_instance(void)
{
  const IOP_PCI_DEVICE *list = nullptr;
  ULONG count = IopPciDevices(&list);
  for (ULONG i = 0; i < count; i++) {
    if (list[i].Class == 0x04 && list[i].Subclass == 0x03)
      return list[i].Instance;
  }
  return nullptr;
}

static PDEVICE_OBJECT create_audio_pdo(WCHAR out[48])
{
  PDRIVER_OBJECT drv = audio_driver();
  if (!drv)
    return nullptr;
  ULONG id = ++g_pdo_seq;
  _snwprintf(out, 47, L"\\Device\\HDAudioPdo%u", id);
  out[47] = 0;
  UNICODE_STRING u;
  RtlInitUnicodeString(&u, out);
  PDEVICE_OBJECT dev = nullptr;
  if (!NT_SUCCESS(IoCreateDevice(drv, 0, &u, 0x0000001Du, 0, FALSE, &dev)))
    return nullptr;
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
  if (NT_SUCCESS(MimePnpAddDevice(instance, audio_parent_instance(), &props))) {
    WCHAR pdo_name[48] = {};
    PDEVICE_OBJECT pdo = create_audio_pdo(pdo_name);
    if (pdo) {
      MimePnpAddInterface(
        instance,
        capture ? &DEVINTERFACE_AUDIO_CAPTURE : &DEVINTERFACE_AUDIO_RENDER,
        pdo_name);
      return pdo;
    }
  }
  return nullptr;
}

void IopSyncAudioEndpoints(void)
{
    SIZE_T bytes = ROUND_TO_PAGES(sizeof(*g_list));
    if (!g_list)
        g_list = MmAllocateContiguousPages(bytes);
    if (!g_list)
        return;
    ULONG count = 0;
    for (ULONG capture = 0; capture < 2; capture++) {
        memset(g_list, 0, sizeof(*g_list));
        if (HalMimeHypercall(MIME_HC_AUDIO_DEVICES, HalPhysicalOf(g_list), bytes, capture, 0, 0, 0, nullptr) != MIME_HC_STATUS_OK)
            continue;
        ULONG listed = g_list->count < MIME_AUDIO_MAX_DEVICES ? g_list->count : MIME_AUDIO_MAX_DEVICES;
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
                       L"SWD\\MMDEVAPI\\{0.0.%u.00000000}.{%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
                       capture, g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14],
                       g[15]);
            if (find_known(g_now, count, instance) >= 0)
              continue;
            LONG old_idx = find_known(g_known, g_known_count, instance);
            if (old_idx >= 0)
              g_now_pdo[count] = g_known_pdo[old_idx];
            else
              g_now_pdo[count] = add_endpoint(instance, d, capture != 0);
            count++;
        }
    }
    for (ULONG i = 0; i < g_known_count; i++) {
      if (find_known(g_now, count, g_known[i]) < 0) {
        MimePnpRemoveDevice(g_known[i]);
        if (g_known_pdo[i]) {
          IoDeleteDevice(g_known_pdo[i]);
          g_known_pdo[i] = nullptr;
        }
      }
    }
    memcpy(g_known, g_now, sizeof(g_known[0]) * count);
    memcpy(g_known_pdo, g_now_pdo, sizeof(g_known_pdo[0]) * count);
    g_known_count = count;
}
