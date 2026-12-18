#include <mime/ddk.h>
#include "rtl.h"

#define USBPORT_TAG 'pbsu'
#define USBPORT_HCI_MN_VERSION 0x10000001u
#define USBPORT_FDO_MAGIC 0x4F444655u

typedef struct _USBPORT_MINIPORT_DRIVER {
  LIST_ENTRY Link;
  PDRIVER_OBJECT DriverObject;
  ULONG MiniportHciVersion;
  ULONG PacketSize;
  PVOID PacketCopy;
} USBPORT_MINIPORT_DRIVER, *PUSBPORT_MINIPORT_DRIVER;

typedef struct _USBPORT_DEVICE_EXTENSION {
  ULONG Magic;
  PDEVICE_OBJECT LowerDevice;
  PUSBPORT_MINIPORT_DRIVER MiniportDriver;
  ULONG HibernateCount;
  ULONG PagingCount;
} USBPORT_DEVICE_EXTENSION, *PUSBPORT_DEVICE_EXTENSION;

static KSPIN_LOCK g_usbport_lock = 0;
static LIST_ENTRY g_usbport_drivers = {
  &g_usbport_drivers,
  &g_usbport_drivers
};

static PUSBPORT_MINIPORT_DRIVER usbport_find_driver_locked(
  PDRIVER_OBJECT driver_object
) {
  PLIST_ENTRY entry;

  for (entry = g_usbport_drivers.Flink; entry != &g_usbport_drivers;
    entry = entry->Flink) {
    PUSBPORT_MINIPORT_DRIVER d = CONTAINING_RECORD(
      entry,
      USBPORT_MINIPORT_DRIVER,
      Link
    );
    if (d->DriverObject == driver_object) {
      return d;
    }
  }

  return NULL;
}

static NTSTATUS NTAPI usbport_default_dispatch(
  PDEVICE_OBJECT device_object,
  PIRP irp
) {
  (void)device_object;
  irp->IoStatus.Status = STATUS_SUCCESS;
  irp->IoStatus.Information = 0;
  IoCompleteRequest(irp, IO_NO_INCREMENT);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI usbport_add_device(
  PDRIVER_OBJECT driver_object,
  PDEVICE_OBJECT physical_device_object
) {
  PDEVICE_OBJECT fdo = NULL;
  PUSBPORT_DEVICE_EXTENSION ext;
  KIRQL old_irql;
  NTSTATUS st;

  st = IoCreateDevice(
    driver_object,
    sizeof(USBPORT_DEVICE_EXTENSION),
    NULL,
    FILE_DEVICE_UNKNOWN,
    0,
    FALSE,
    &fdo
  );
  if (!NT_SUCCESS(st)) {
    return st;
  }

  ext = (PUSBPORT_DEVICE_EXTENSION)fdo->DeviceExtension;
  memset(ext, 0, sizeof(*ext));
  ext->Magic = USBPORT_FDO_MAGIC;

  KeAcquireSpinLock(&g_usbport_lock, &old_irql);
  ext->MiniportDriver = usbport_find_driver_locked(driver_object);
  KeReleaseSpinLock(&g_usbport_lock, old_irql);

  if (physical_device_object) {
    ext->LowerDevice = IoAttachDeviceToDeviceStack(
      fdo,
      physical_device_object
    );
  }

  fdo->Flags &= ~DO_DEVICE_INITIALIZING;
  return STATUS_SUCCESS;
}

ULONG NTAPI USBPORT_GetHciMn(void) {
  return USBPORT_HCI_MN_VERSION;
}

BOOLEAN NTAPI USBPORT_IsControllerInHibernatePath(
  PDEVICE_OBJECT fdo_device_object
) {
  PUSBPORT_DEVICE_EXTENSION ext;

  if (!fdo_device_object || !fdo_device_object->DeviceExtension) {
    return FALSE;
  }

  ext = (PUSBPORT_DEVICE_EXTENSION)fdo_device_object->DeviceExtension;
  if (ext->Magic != USBPORT_FDO_MAGIC) {
    return FALSE;
  }

  return ext->HibernateCount != 0 ? TRUE : FALSE;
}

NTSTATUS NTAPI USBPORT_RegisterUSBPortDriver(
  PDRIVER_OBJECT driver_object,
  ULONG miniport_hci_version,
  PVOID registration_packet,
  PUNICODE_STRING registry_path
) {
  PUSBPORT_MINIPORT_DRIVER drv;
  ULONG pkt_size;
  KIRQL old_irql;
  ULONG i;

  (void)registry_path;

  if (!driver_object || !registration_packet) {
    return STATUS_INVALID_PARAMETER;
  }


  pkt_size = 512u;
  drv = (PUSBPORT_MINIPORT_DRIVER)ExAllocatePoolWithTag(
    NonPagedPoolNx,
    sizeof(*drv) + pkt_size,
    USBPORT_TAG
  );
  if (!drv) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memset(drv, 0, sizeof(*drv) + pkt_size);
  drv->DriverObject = driver_object;
  drv->MiniportHciVersion = miniport_hci_version;
  drv->PacketSize = pkt_size;
  drv->PacketCopy = (PVOID)(drv + 1);
  memcpy(drv->PacketCopy, registration_packet, 64u);

  for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
    driver_object->MajorFunction[i] = usbport_default_dispatch;
  }
  if (driver_object->DriverExtension) {
    driver_object->DriverExtension->AddDevice = usbport_add_device;
  }

  KeAcquireSpinLock(&g_usbport_lock, &old_irql);
  InsertTailList(&g_usbport_drivers, &drv->Link);
  KeReleaseSpinLock(&g_usbport_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(
  PDRIVER_OBJECT driver_object,
  PUNICODE_STRING registry_path
) {
  (void)driver_object;
  (void)registry_path;
  return STATUS_SUCCESS;
}
