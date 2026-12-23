#include <mime/ddk.h>
#include "rtl.h"
#include <stdarg.h>

#define STREAM_TAG 'mrtS'

#ifndef FILE_DEVICE_KS
#define FILE_DEVICE_KS 0x0000002Fu
#endif

#define STREAM_NOTIFY_READY_NEXT_DEV_REQ 0u
#define STREAM_NOTIFY_DEV_REQ_COMPLETE 1u
#define STREAM_NOTIFY_READY_NEXT_DATA_REQ 10u
#define STREAM_NOTIFY_READY_NEXT_CTRL_REQ 11u
#define STREAM_NOTIFY_STREAM_REQ_COMPLETE 12u

typedef struct _HW_STREAM_REQUEST_BLOCK {
  ULONG SizeOfThisPacket;
  ULONG Command;
  NTSTATUS Status;
  PVOID StreamObject;
  PVOID HwDeviceExtension;
  PVOID SRBExtension;
} HW_STREAM_REQUEST_BLOCK, *PHW_STREAM_REQUEST_BLOCK;

typedef struct _STREAM_TIME_CONTEXT {
  PVOID HwDeviceExtension;
  PVOID HwStreamObject;
  ULONG Function;
  ULONGLONG Time;
  ULONGLONG SystemTime;
} STREAM_TIME_CONTEXT, *PSTREAM_TIME_CONTEXT;

typedef struct _STREAM_ADAPTER_REG {
  LIST_ENTRY Link;
  PDRIVER_OBJECT DriverObject;
  PVOID InitDataCopy;
  ULONG InitDataSize;
  ULONG CompletedRequests;
  ULONG ReadySignals;
} STREAM_ADAPTER_REG, *PSTREAM_ADAPTER_REG;

/* the extension of the devices made here, a driver may have others. */
typedef struct _STREAM_DEVICE {
  ULONG Magic;
  PDEVICE_OBJECT Lower;
} STREAM_DEVICE, *PSTREAM_DEVICE;

static KSPIN_LOCK g_stream_lock = 0;
static LIST_ENTRY g_stream_adapters = {
  &g_stream_adapters,
  &g_stream_adapters
};

static NTSTATUS stream_pass_down(
  PDEVICE_OBJECT device_object,
  PDEVICE_OBJECT lower,
  PIRP irp
) {
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  BOOLEAN pnp = stack->MajorFunction == IRP_MJ_PNP;
  UCHAR minor = stack->MinorFunction;
  NTSTATUS st;

  /* the bus only has to answer the start, not a removal or a stop. */
  if (pnp && ((minor >= IRP_MN_QUERY_REMOVE_DEVICE &&
    minor <= IRP_MN_CANCEL_STOP_DEVICE) || minor == IRP_MN_SURPRISE_REMOVAL)) {
    irp->IoStatus.Status = STATUS_SUCCESS;
  }

  IoSkipCurrentIrpStackLocation(irp);
  st = IofCallDriver(lower, irp);
  if (pnp && minor == IRP_MN_REMOVE_DEVICE) {
    IoDetachDevice(lower);
    IoDeleteDevice(device_object);
  }
  return st;
}

static NTSTATUS NTAPI stream_default_dispatch(
  PDEVICE_OBJECT device_object,
  PIRP irp
) {
  PSTREAM_DEVICE device = (PSTREAM_DEVICE)device_object->DeviceExtension;
  UCHAR major = IoGetCurrentIrpStackLocation(irp)->MajorFunction;

  if (device && device->Magic == STREAM_TAG && (major == IRP_MJ_PNP ||
    major == IRP_MJ_POWER || major == IRP_MJ_SYSTEM_CONTROL)) {
    return stream_pass_down(device_object, device->Lower, irp);
  }
  irp->IoStatus.Status = STATUS_SUCCESS;
  irp->IoStatus.Information = 0;
  IoCompleteRequest(irp, IO_NO_INCREMENT);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI stream_add_device(
  PDRIVER_OBJECT driver_object,
  PDEVICE_OBJECT physical_device_object
) {
  PDEVICE_OBJECT fdo = NULL;
  PSTREAM_DEVICE device;
  NTSTATUS st;

  if (!physical_device_object) {
    return STATUS_INVALID_PARAMETER;
  }

  st = IoCreateDevice(
    driver_object,
    sizeof(STREAM_DEVICE),
    NULL,
    FILE_DEVICE_KS,
    0,
    FALSE,
    &fdo
  );
  if (!NT_SUCCESS(st)) {
    return st;
  }

  device = (PSTREAM_DEVICE)fdo->DeviceExtension;
  device->Magic = STREAM_TAG;
  device->Lower = IoAttachDeviceToDeviceStack(fdo, physical_device_object);
  if (!device->Lower) {
    IoDeleteDevice(fdo);
    return STATUS_NO_SUCH_DEVICE;
  }

  fdo->Flags &= ~DO_DEVICE_INITIALIZING;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI StreamClassRegisterAdapter(
  PVOID argument1,
  PVOID argument2,
  PVOID hw_init_data
) {
  PDRIVER_OBJECT driver_object = (PDRIVER_OBJECT)argument1;
  PSTREAM_ADAPTER_REG reg;
  ULONG init_size;
  KIRQL old_irql;
  ULONG i;

  (void)argument2;

  if (!driver_object || !hw_init_data) {
    return STATUS_INVALID_PARAMETER;
  }


  init_size = *(PULONG)hw_init_data;
  if (init_size == 0 || init_size > 4096u) {
    init_size = 128u;
  }

  reg = (PSTREAM_ADAPTER_REG)ExAllocatePoolWithTag(
    NonPagedPoolNx,
    sizeof(*reg) + init_size,
    STREAM_TAG
  );
  if (!reg) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memset(reg, 0, sizeof(*reg) + init_size);
  reg->DriverObject = driver_object;
  reg->InitDataCopy = (PVOID)(reg + 1);
  reg->InitDataSize = init_size;
  memcpy(reg->InitDataCopy, hw_init_data, init_size);

  for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
    driver_object->MajorFunction[i] = stream_default_dispatch;
  }
  if (driver_object->DriverExtension) {
    driver_object->DriverExtension->AddDevice = stream_add_device;
  }

  KeAcquireSpinLock(&g_stream_lock, &old_irql);
  InsertTailList(&g_stream_adapters, &reg->Link);
  KeReleaseSpinLock(&g_stream_lock, old_irql);

  return STATUS_SUCCESS;
}

void StreamClassDeviceNotification(
  ULONG notification_type,
  PVOID hw_device_extension,
  ...
) {
  va_list ap;
  PHW_STREAM_REQUEST_BLOCK srb;
  KIRQL old_irql;
  PLIST_ENTRY entry;

  (void)hw_device_extension;

  va_start(ap, hw_device_extension);
  if (notification_type == STREAM_NOTIFY_DEV_REQ_COMPLETE) {
    srb = va_arg(ap, PHW_STREAM_REQUEST_BLOCK);
    if (srb && srb->Status == STATUS_PENDING) {
      srb->Status = STATUS_SUCCESS;
    }
  }
  va_end(ap);

  KeAcquireSpinLock(&g_stream_lock, &old_irql);
  for (entry = g_stream_adapters.Flink; entry != &g_stream_adapters;
    entry = entry->Flink) {
    PSTREAM_ADAPTER_REG r = CONTAINING_RECORD(
      entry,
      STREAM_ADAPTER_REG,
      Link
    );
    if (notification_type == STREAM_NOTIFY_DEV_REQ_COMPLETE) {
      r->CompletedRequests++;
    }
    else {
      r->ReadySignals++;
    }
  }
  KeReleaseSpinLock(&g_stream_lock, old_irql);
}

void StreamClassStreamNotification(
  ULONG notification_type,
  PVOID hw_stream_object,
  ...
) {
  va_list ap;
  PHW_STREAM_REQUEST_BLOCK srb;
  KIRQL old_irql;
  PLIST_ENTRY entry;

  (void)hw_stream_object;

  va_start(ap, hw_stream_object);
  if (notification_type == STREAM_NOTIFY_STREAM_REQ_COMPLETE) {
    srb = va_arg(ap, PHW_STREAM_REQUEST_BLOCK);
    if (srb && srb->Status == STATUS_PENDING) {
      srb->Status = STATUS_SUCCESS;
    }
  }
  va_end(ap);

  KeAcquireSpinLock(&g_stream_lock, &old_irql);
  for (entry = g_stream_adapters.Flink; entry != &g_stream_adapters;
    entry = entry->Flink) {
    PSTREAM_ADAPTER_REG r = CONTAINING_RECORD(
      entry,
      STREAM_ADAPTER_REG,
      Link
    );
    if (notification_type == STREAM_NOTIFY_STREAM_REQ_COMPLETE) {
      r->CompletedRequests++;
    }
    else {
      r->ReadySignals++;
    }
  }
  KeReleaseSpinLock(&g_stream_lock, old_irql);
}

NTSTATUS NTAPI StreamClassQueryMasterClockSync(
  HANDLE master_clock_handle,
  PSTREAM_TIME_CONTEXT time_context
) {
  LARGE_INTEGER sys_time;

  (void)master_clock_handle;

  if (!time_context) {
    return STATUS_INVALID_PARAMETER;
  }

  KeQuerySystemTime(&sys_time);
  time_context->SystemTime = (ULONGLONG)sys_time.QuadPart;
  time_context->Time = (ULONGLONG)sys_time.QuadPart;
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
