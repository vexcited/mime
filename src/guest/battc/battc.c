#include <mime/ddk.h>
#include "rtl.h"

#define BATTC_TAG 'ttaB'
#define BATTC_MAGIC_BATT 0x54544142u
#define BATTC_MAGIC_ADPT 0x54504441u

#ifndef STATUS_WMI_GUID_NOT_FOUND
#define STATUS_WMI_GUID_NOT_FOUND ((NTSTATUS)0xC0000295L)
#endif

#define IOCTL_BATTERY_QUERY_TAG 0x00294040u
#define IOCTL_BATTERY_QUERY_INFORMATION 0x00294044u
#define IOCTL_BATTERY_SET_INFORMATION 0x00298048u
#define IOCTL_BATTERY_QUERY_STATUS 0x0029404Cu

typedef NTSTATUS(NTAPI *PFN_BCLASS_QUERY_TAG)(
  PVOID context,
  PULONG battery_tag
);
typedef NTSTATUS(NTAPI *PFN_BCLASS_QUERY_INFO)(
  PVOID context,
  ULONG battery_tag,
  ULONG info_level,
  LONG at_rate,
  PVOID buffer,
  ULONG buffer_len,
  PULONG returned_len
);
typedef NTSTATUS(NTAPI *PFN_BCLASS_SET_INFO)(
  PVOID context,
  ULONG battery_tag,
  ULONG info_level,
  PVOID buffer
);
typedef NTSTATUS(NTAPI *PFN_BCLASS_QUERY_STATUS)(
  PVOID context,
  ULONG battery_tag,
  PVOID battery_status
);
typedef NTSTATUS(NTAPI *PFN_BCLASS_SET_STATUS_NOTIFY)(
  PVOID context,
  ULONG battery_tag,
  PVOID battery_notify
);
typedef NTSTATUS(NTAPI *PFN_BCLASS_DISABLE_STATUS_NOTIFY)(PVOID context);

typedef struct _BATTERY_MINIPORT_INFO {
  USHORT MajorVersion;
  USHORT MinorVersion;
  PVOID Context;
  PFN_BCLASS_QUERY_TAG QueryTag;
  PFN_BCLASS_QUERY_INFO QueryInformation;
  PFN_BCLASS_SET_INFO SetInformation;
  PFN_BCLASS_QUERY_STATUS QueryStatus;
  PFN_BCLASS_SET_STATUS_NOTIFY SetStatusNotify;
  PFN_BCLASS_DISABLE_STATUS_NOTIFY DisableStatusNotify;
  PDEVICE_OBJECT Pdo;
  PUNICODE_STRING DeviceName;
} BATTERY_MINIPORT_INFO, *PBATTERY_MINIPORT_INFO;

typedef struct _BATTC_DEVICE {
  ULONG Magic;
  ULONG StatusSeq;
  ULONG PeakPowerSeq;
  BATTERY_MINIPORT_INFO Miniport;
  KSPIN_LOCK Lock;
  LIST_ENTRY Link;
} BATTC_DEVICE;

typedef struct _BATTC_ADAPTER {
  ULONG Magic;
  ULONG StatusSeq;
  PVOID MiniportContext;
  PDEVICE_OBJECT Pdo;
  KSPIN_LOCK Lock;
  LIST_ENTRY Link;
} BATTC_ADAPTER;

static KSPIN_LOCK g_battc_lock = 0;
static LIST_ENTRY g_battc_devices = {&g_battc_devices, &g_battc_devices};
static LIST_ENTRY g_battc_adapters = {&g_battc_adapters, &g_battc_adapters};

NTSTATUS NTAPI BatteryClassInitializeDevice(
  PBATTERY_MINIPORT_INFO miniport_info,
  PVOID *class_data
)
{
  if (!miniport_info || !class_data) {
    return STATUS_INVALID_PARAMETER;
  }

  BATTC_DEVICE *dev = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*dev), BATTC_TAG
  );
  if (!dev) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(dev, 0, sizeof(*dev));
  dev->Magic = BATTC_MAGIC_BATT;
  dev->Miniport = *miniport_info;
  KeInitializeSpinLock(&dev->Lock);

  KIRQL irql;
  KeAcquireSpinLock(&g_battc_lock, &irql);
  InsertTailList(&g_battc_devices, &dev->Link);
  KeReleaseSpinLock(&g_battc_lock, irql);

  *class_data = dev;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BatteryClassUnload(PVOID class_data)
{
  BATTC_DEVICE *dev = (BATTC_DEVICE *)class_data;
  if (!dev || dev->Magic != BATTC_MAGIC_BATT) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_battc_lock, &irql);
  RemoveEntryList(&dev->Link);
  KeReleaseSpinLock(&g_battc_lock, irql);

  dev->Magic = 0;
  ExFreePoolWithTag(dev, BATTC_TAG);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BatteryClassIoctl(PVOID class_data, PIRP irp)
{
  BATTC_DEVICE *dev = (BATTC_DEVICE *)class_data;
  if (!dev || dev->Magic != BATTC_MAGIC_BATT || !irp) {
    return STATUS_INVALID_PARAMETER;
  }

  PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
  ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
  ULONG in_len = sp->Parameters.DeviceIoControl.InputBufferLength;
  ULONG out_len = sp->Parameters.DeviceIoControl.OutputBufferLength;
  PVOID buf = irp->AssociatedIrp.SystemBuffer;
  NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
  ULONG_PTR info = 0;

  switch (code) {
    case IOCTL_BATTERY_QUERY_TAG:
      if (out_len < sizeof(ULONG) || !buf) {
        status = STATUS_BUFFER_TOO_SMALL;
      }
      else if (dev->Miniport.QueryTag) {
        ULONG tag = 0;
        status = dev->Miniport.QueryTag(dev->Miniport.Context, &tag);
        if (NT_SUCCESS(status)) {
          *(PULONG)buf = tag;
          info = sizeof(ULONG);
        }
      }
      else {
        status = STATUS_NO_SUCH_DEVICE;
      }
      break;

    case IOCTL_BATTERY_QUERY_INFORMATION:
      if (in_len < 12 || !buf) {
        status = STATUS_INVALID_PARAMETER;
      }
      else if (dev->Miniport.QueryInformation) {
        const ULONG *req = (const ULONG *)buf;
        ULONG ret_len = 0;
        status = dev->Miniport.QueryInformation(
          dev->Miniport.Context,
          req[0],
          req[1],
          (LONG)req[2],
          buf,
          out_len,
          &ret_len
        );
        if (NT_SUCCESS(status)) {
          info = ret_len;
        }
      }
      else {
        status = STATUS_NO_SUCH_DEVICE;
      }
      break;

    case IOCTL_BATTERY_QUERY_STATUS:
      if (in_len < sizeof(ULONG) || out_len < 16 || !buf) {
        status = STATUS_INVALID_PARAMETER;
      }
      else if (dev->Miniport.QueryStatus) {
        ULONG tag = *(const ULONG *)buf;
        status = dev->Miniport.QueryStatus(dev->Miniport.Context, tag, buf);
        if (NT_SUCCESS(status)) {
          info = 16;
        }
      }
      else {
        status = STATUS_NO_SUCH_DEVICE;
      }
      break;

    case IOCTL_BATTERY_SET_INFORMATION:
      if (in_len < 12 || !buf) {
        status = STATUS_INVALID_PARAMETER;
      }
      else if (dev->Miniport.SetInformation) {
        const ULONG *req = (const ULONG *)buf;
        status = dev->Miniport.SetInformation(
          dev->Miniport.Context, req[0], req[1], (PUCHAR)buf + 8
        );
      }
      else {
        status = STATUS_NO_SUCH_DEVICE;
      }
      break;

    default:
      break;
  }

  irp->IoStatus.Status = status;
  irp->IoStatus.Information = info;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return status;
}

NTSTATUS NTAPI BatteryClassStatusNotify(PVOID class_data)
{
  BATTC_DEVICE *dev = (BATTC_DEVICE *)class_data;
  if (!dev || dev->Magic != BATTC_MAGIC_BATT) {
    return STATUS_INVALID_PARAMETER;
  }
  __atomic_add_fetch(&dev->StatusSeq, 1, __ATOMIC_ACQ_REL);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BatteryClassPeakPowerNotify(PVOID class_data)
{
  BATTC_DEVICE *dev = (BATTC_DEVICE *)class_data;
  if (!dev || dev->Magic != BATTC_MAGIC_BATT) {
    return STATUS_INVALID_PARAMETER;
  }
  __atomic_add_fetch(&dev->PeakPowerSeq, 1, __ATOMIC_ACQ_REL);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BatteryClassUpdateData(PVOID class_data, PVOID update_info)
{
  BATTC_DEVICE *dev = (BATTC_DEVICE *)class_data;
  if (!dev || dev->Magic != BATTC_MAGIC_BATT || !update_info) {
    return STATUS_INVALID_PARAMETER;
  }
  __atomic_add_fetch(&dev->StatusSeq, 1, __ATOMIC_ACQ_REL);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BatteryClassQueryWmiDataBlock(
  PVOID class_data,
  PDEVICE_OBJECT device_object,
  PIRP irp,
  ULONG guid_index,
  PULONG instance_length_array,
  ULONG out_buffer_size,
  PUCHAR buffer
)
{
  (void)device_object;
  (void)guid_index;
  BATTC_DEVICE *dev = (BATTC_DEVICE *)class_data;
  if (!dev || dev->Magic != BATTC_MAGIC_BATT || !irp) {
    return STATUS_INVALID_PARAMETER;
  }
  if (buffer && out_buffer_size) {
    memset(buffer, 0, out_buffer_size);
  }
  if (instance_length_array) {
    *instance_length_array = 0;
  }
  irp->IoStatus.Status = STATUS_WMI_GUID_NOT_FOUND;
  irp->IoStatus.Information = 0;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return STATUS_WMI_GUID_NOT_FOUND;
}

NTSTATUS NTAPI BatteryClassSystemControl(
  PVOID class_data,
  PVOID wmi_lib_context,
  PDEVICE_OBJECT device_object,
  PIRP irp,
  PVOID disposition
)
{
  (void)wmi_lib_context;
  (void)device_object;
  BATTC_DEVICE *dev = (BATTC_DEVICE *)class_data;
  if (!dev || dev->Magic != BATTC_MAGIC_BATT || !irp) {
    return STATUS_INVALID_PARAMETER;
  }
  if (disposition) {
    *(PULONG)disposition = 1;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI AdapterClassInitializeDevice(
  PVOID adapter_info,
  PVOID *class_data
)
{
  if (!adapter_info || !class_data) {
    return STATUS_INVALID_PARAMETER;
  }
  BATTC_ADAPTER *ad = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*ad), BATTC_TAG
  );
  if (!ad) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(ad, 0, sizeof(*ad));
  ad->Magic = BATTC_MAGIC_ADPT;
  ad->MiniportContext = adapter_info;
  KeInitializeSpinLock(&ad->Lock);

  KIRQL irql;
  KeAcquireSpinLock(&g_battc_lock, &irql);
  InsertTailList(&g_battc_adapters, &ad->Link);
  KeReleaseSpinLock(&g_battc_lock, irql);

  *class_data = ad;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI AdapterClassStatusNotify(PVOID class_data)
{
  BATTC_ADAPTER *ad = (BATTC_ADAPTER *)class_data;
  if (!ad || ad->Magic != BATTC_MAGIC_ADPT) {
    return STATUS_INVALID_PARAMETER;
  }
  __atomic_add_fetch(&ad->StatusSeq, 1, __ATOMIC_ACQ_REL);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI AdapterClassUnload(PVOID class_data)
{
  BATTC_ADAPTER *ad = (BATTC_ADAPTER *)class_data;
  if (!ad || ad->Magic != BATTC_MAGIC_ADPT) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_battc_lock, &irql);
  RemoveEntryList(&ad->Link);
  KeReleaseSpinLock(&g_battc_lock, irql);

  ad->Magic = 0;
  ExFreePoolWithTag(ad, BATTC_TAG);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
  (void)registry;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
  (void)driver;
  (void)registry;
  return STATUS_SUCCESS;
}
