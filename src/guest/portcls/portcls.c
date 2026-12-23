#include <mime/ddk.h>
#include "rtl.h"

#define PC_TAG 'lcCP'

#ifndef STATUS_MORE_PROCESSING_REQUIRED
#define STATUS_MORE_PROCESSING_REQUIRED ((NTSTATUS)0xC0000016L)
#endif

NTKERNELAPI NTSTATUS NTAPI ZwOpenKey(
  PHANDLE key_handle,
  ACCESS_MASK desired_access,
  POBJECT_ATTRIBUTES object_attributes
);
NTKERNELAPI NTSTATUS NTAPI ZwCreateKey(
  PHANDLE key_handle,
  ACCESS_MASK desired_access,
  POBJECT_ATTRIBUTES object_attributes,
  ULONG title_index,
  PUNICODE_STRING klass,
  ULONG create_options,
  PULONG disposition
);
NTKERNELAPI NTSTATUS NTAPI ZwDeleteKey(HANDLE key_handle);
NTKERNELAPI NTSTATUS NTAPI ZwQueryValueKey(
  HANDLE key_handle,
  PUNICODE_STRING value_name,
  ULONG key_value_info_class,
  PVOID key_value_info,
  ULONG length,
  PULONG result_length
);
NTKERNELAPI NTSTATUS NTAPI ZwSetValueKey(
  HANDLE key_handle,
  PUNICODE_STRING value_name,
  ULONG title_index,
  ULONG type,
  PVOID data,
  ULONG data_size
);
NTKERNELAPI NTSTATUS NTAPI IoAttachDeviceToDeviceStackSafe(
  PDEVICE_OBJECT source_device,
  PDEVICE_OBJECT target_device,
  PDEVICE_OBJECT *attached_to_device_object
);
NTKERNELAPI PDEVICE_OBJECT NTAPI IoAttachDeviceToDeviceStack(
  PDEVICE_OBJECT source_device,
  PDEVICE_OBJECT target_device
);

typedef struct _PC_SUBDEVICE {
  LIST_ENTRY Link;
  WCHAR Name[64];
  PVOID Unknown;
} PC_SUBDEVICE;

typedef struct _PC_PHYS_CONN {
  LIST_ENTRY Link;
  PVOID FromUnknown;
  ULONG FromPin;
  PVOID ToUnknown;
  ULONG ToPin;
} PC_PHYS_CONN;

typedef struct _PC_STREAM_RES {
  LIST_ENTRY Link;
  PVOID DeviceObject;
  PVOID Descriptor;
} PC_STREAM_RES;

typedef struct _PC_ADAPTER_EXT {
  ULONG Magic;
  PDEVICE_OBJECT LowerDevice;
  PDEVICE_OBJECT PhysicalDevice;
  PVOID StartDevice;
  PVOID PowerMgmt;
  PVOID PnpMgmt;
  ULONG MaxObjects;
  LIST_ENTRY Subdevices;
  LIST_ENTRY Connections;
  KSPIN_LOCK Lock;
} PC_ADAPTER_EXT;

#define PC_MAGIC 0x534C4350u

static KSPIN_LOCK g_pc_lock = 0;
static LIST_ENTRY g_pc_resources = {&g_pc_resources, &g_pc_resources};

typedef NTSTATUS(NTAPI *PC_START_DEVICE)(
  PDEVICE_OBJECT device,
  PIRP irp,
  PVOID resource_list
);

typedef struct _PC_COM_VTBL {
  NTSTATUS(NTAPI *QueryInterface)(PVOID self, const GUID *riid, PVOID *out);
  ULONG(NTAPI *AddRef)(PVOID self);
  ULONG(NTAPI *Release)(PVOID self);
  PVOID Methods[16];
} PC_COM_VTBL;

typedef struct _PC_PORT_OBJ {
  const PC_COM_VTBL *Vtbl;
  volatile LONG Refs;
  GUID ClassId;
} PC_PORT_OBJ;

typedef struct _PC_REG_OBJ {
  const PC_COM_VTBL *Vtbl;
  volatile LONG Refs;
  HANDLE KeyHandle;
} PC_REG_OBJ;

/* the methods mime has nothing behind, an adapter calls them all the same. */
static NTSTATUS NTAPI pc_refuse(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

static ULONG_PTR NTAPI pc_nothing(void)
{
  return 0;
}

static NTSTATUS NTAPI pc_port_qi(PVOID self, const GUID *riid, PVOID *out)
{
  (void)riid;
  if (!out) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_PORT_OBJ *p = (PC_PORT_OBJ *)self;
  __atomic_add_fetch(&p->Refs, 1, __ATOMIC_ACQ_REL);
  *out = p;
  return STATUS_SUCCESS;
}

static ULONG NTAPI pc_port_addref(PVOID self)
{
  PC_PORT_OBJ *p = (PC_PORT_OBJ *)self;
  return (ULONG)__atomic_add_fetch(&p->Refs, 1, __ATOMIC_ACQ_REL);
}

static ULONG NTAPI pc_port_release(PVOID self)
{
  PC_PORT_OBJ *p = (PC_PORT_OBJ *)self;
  ULONG r = (ULONG)__atomic_sub_fetch(&p->Refs, 1, __ATOMIC_ACQ_REL);
  if (r == 0) {
    ExFreePoolWithTag(p, PC_TAG);
  }
  return r;
}

static const PC_COM_VTBL g_pc_port_vtbl = {
  pc_port_qi,
  pc_port_addref,
  pc_port_release,
  {[0 ... 15] = pc_refuse}
};

/* an IResourceList without an entry, plug and play has no resources to give. */
static const PC_COM_VTBL g_pc_resources_vtbl = {
  pc_port_qi,
  pc_port_addref,
  pc_port_release,
  {
    pc_nothing, /* NumberOfEntries */
    pc_nothing, /* NumberOfEntriesOfType */
    pc_nothing, /* FindTranslatedEntry */
    pc_nothing, /* FindUntranslatedEntry */
    pc_refuse,  /* AddEntry */
    pc_refuse,  /* AddEntryFromParent */
    pc_nothing, /* TranslatedList */
    pc_nothing, /* UntranslatedList */
  }
};

static PC_PORT_OBJ *pc_new_object(const PC_COM_VTBL *vtbl)
{
  PC_PORT_OBJ *obj = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*obj), PC_TAG);
  if (obj) {
    obj->Vtbl = vtbl;
    obj->Refs = 1;
  }
  return obj;
}

static NTSTATUS NTAPI pc_reg_qi(PVOID self, const GUID *riid, PVOID *out)
{
  (void)riid;
  if (!out) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_REG_OBJ *r = (PC_REG_OBJ *)self;
  __atomic_add_fetch(&r->Refs, 1, __ATOMIC_ACQ_REL);
  *out = r;
  return STATUS_SUCCESS;
}

static ULONG NTAPI pc_reg_addref(PVOID self)
{
  PC_REG_OBJ *r = (PC_REG_OBJ *)self;
  return (ULONG)__atomic_add_fetch(&r->Refs, 1, __ATOMIC_ACQ_REL);
}

static ULONG NTAPI pc_reg_release(PVOID self)
{
  PC_REG_OBJ *r = (PC_REG_OBJ *)self;
  ULONG cnt = (ULONG)__atomic_sub_fetch(&r->Refs, 1, __ATOMIC_ACQ_REL);
  if (cnt == 0) {
    if (r->KeyHandle) {
      ZwClose(r->KeyHandle);
    }
    ExFreePoolWithTag(r, PC_TAG);
  }
  return cnt;
}

static const PC_COM_VTBL g_pc_reg_vtbl = {
  pc_reg_qi,
  pc_reg_addref,
  pc_reg_release,
  {[0 ... 15] = pc_refuse}
};

static NTSTATUS NTAPI pc_sync_completion(
  PDEVICE_OBJECT device,
  PIRP irp,
  PVOID context
)
{
  (void)device;
  (void)irp;
  KeSetEvent((PKEVENT)context, IO_NO_INCREMENT, FALSE);
  return STATUS_MORE_PROCESSING_REQUIRED;
}

NTSTATUS NTAPI PcForwardIrpSynchronous(PDEVICE_OBJECT device, PIRP irp)
{
  if (!device || !irp) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_ADAPTER_EXT *ext = (PC_ADAPTER_EXT *)device->DeviceExtension;
  if (!ext || ext->Magic != PC_MAGIC || !ext->LowerDevice) {
    return STATUS_INVALID_DEVICE_REQUEST;
  }

  KEVENT ev;
  KeInitializeEvent(&ev, NotificationEvent, FALSE);
  IoCopyCurrentIrpStackLocationToNext(irp);
  IoSetCompletionRoutine(irp, pc_sync_completion, &ev, TRUE, TRUE, TRUE);
  NTSTATUS st = IofCallDriver(ext->LowerDevice, irp);
  if (st == STATUS_PENDING) {
    KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, nullptr);
    st = irp->IoStatus.Status;
  }
  return st;
}

static void pc_free_list(PC_ADAPTER_EXT *ext, PLIST_ENTRY list)
{
  for (;;) {
    KIRQL irql;
    KeAcquireSpinLock(&ext->Lock, &irql);
    PLIST_ENTRY entry = IsListEmpty(list) ? nullptr : RemoveHeadList(list);
    KeReleaseSpinLock(&ext->Lock, irql);
    if (!entry) {
      return;
    }
    ExFreePoolWithTag(entry, PC_TAG);
  }
}

/* forgets what the adapter registered when it started. */
static void pc_stop(PC_ADAPTER_EXT *ext)
{
  pc_free_list(ext, &ext->Connections);
  pc_free_list(ext, &ext->Subdevices);
  ext->PowerMgmt = nullptr;
  ext->PnpMgmt = nullptr;
}

static NTSTATUS pc_start(PDEVICE_OBJECT device, PIRP irp)
{
  PC_ADAPTER_EXT *ext = (PC_ADAPTER_EXT *)device->DeviceExtension;
  NTSTATUS st = PcForwardIrpSynchronous(device, irp);
  if (NT_SUCCESS(st) && ext->StartDevice) {
    PC_PORT_OBJ *resources = pc_new_object(&g_pc_resources_vtbl);
    st = resources
      ? ((PC_START_DEVICE)ext->StartDevice)(device, irp, resources)
      : STATUS_INSUFFICIENT_RESOURCES;
    if (resources) {
      pc_port_release(resources);
    }
    if (!NT_SUCCESS(st)) {
      pc_stop(ext);
    }
  }
  irp->IoStatus.Status = st;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return st;
}

static NTSTATUS pc_pnp(PDEVICE_OBJECT device, PIRP irp)
{
  PC_ADAPTER_EXT *ext = (PC_ADAPTER_EXT *)device->DeviceExtension;
  PDEVICE_OBJECT lower = ext->LowerDevice;
  UCHAR minor = IoGetCurrentIrpStackLocation(irp)->MinorFunction;
  switch (minor) {
    case IRP_MN_START_DEVICE:
      return pc_start(device, irp);
    case IRP_MN_STOP_DEVICE:
    case IRP_MN_SURPRISE_REMOVAL:
    case IRP_MN_REMOVE_DEVICE:
      pc_stop(ext);
      irp->IoStatus.Status = STATUS_SUCCESS;
      break;
    case IRP_MN_QUERY_REMOVE_DEVICE:
    case IRP_MN_CANCEL_REMOVE_DEVICE:
    case IRP_MN_QUERY_STOP_DEVICE:
    case IRP_MN_CANCEL_STOP_DEVICE:
      irp->IoStatus.Status = STATUS_SUCCESS;
      break;
  }

  IoSkipCurrentIrpStackLocation(irp);
  NTSTATUS st = IofCallDriver(lower, irp);
  if (minor == IRP_MN_REMOVE_DEVICE) {
    IoDetachDevice(lower);
    IoDeleteDevice(device);
  }
  return st;
}

NTSTATUS NTAPI PcDispatchIrp(PDEVICE_OBJECT device, PIRP irp)
{
  if (!device || !irp) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_ADAPTER_EXT *ext = (PC_ADAPTER_EXT *)device->DeviceExtension;
  if (ext && ext->Magic == PC_MAGIC && ext->LowerDevice) {
    if (IoGetCurrentIrpStackLocation(irp)->MajorFunction == IRP_MJ_PNP) {
      return pc_pnp(device, irp);
    }
    IoSkipCurrentIrpStackLocation(irp);
    return IofCallDriver(ext->LowerDevice, irp);
  }
  irp->IoStatus.Status = STATUS_SUCCESS;
  irp->IoStatus.Information = 0;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcInitializeAdapterDriver(
  PDRIVER_OBJECT driver_object,
  PUNICODE_STRING registry_path,
  PVOID add_device
)
{
  (void)registry_path;
  if (!driver_object) {
    return STATUS_INVALID_PARAMETER;
  }
  for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
    driver_object->MajorFunction[i] = PcDispatchIrp;
  }
  if (driver_object->DriverExtension && add_device) {
    driver_object->DriverExtension->AddDevice = (PDRIVER_ADD_DEVICE)add_device;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcAddAdapterDevice(
  PDRIVER_OBJECT driver_object,
  PDEVICE_OBJECT physical_device,
  PVOID start_device,
  ULONG max_objects,
  ULONG device_extension_size
)
{
  if (!driver_object || !physical_device) {
    return STATUS_INVALID_PARAMETER;
  }
  ULONG ext_sz = device_extension_size > sizeof(PC_ADAPTER_EXT)
    ? device_extension_size
    : (ULONG)sizeof(PC_ADAPTER_EXT);

  PDEVICE_OBJECT fdo = nullptr;
  NTSTATUS st = IoCreateDevice(
    driver_object, ext_sz, nullptr, FILE_DEVICE_UNKNOWN, 0, FALSE, &fdo
  );
  if (!NT_SUCCESS(st)) {
    return st;
  }

  PC_ADAPTER_EXT *ext = (PC_ADAPTER_EXT *)fdo->DeviceExtension;
  memset(ext, 0, ext_sz);
  ext->Magic = PC_MAGIC;
  ext->PhysicalDevice = physical_device;
  ext->StartDevice = start_device;
  ext->MaxObjects = max_objects;
  InitializeListHead(&ext->Subdevices);
  InitializeListHead(&ext->Connections);
  KeInitializeSpinLock(&ext->Lock);
  ext->LowerDevice = IoAttachDeviceToDeviceStack(fdo, physical_device);
  if (!ext->LowerDevice) {
    IoDeleteDevice(fdo);
    return STATUS_NO_SUCH_DEVICE;
  }
  fdo->Flags &= ~DO_DEVICE_INITIALIZING;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcNewPort(PVOID *out_port, const GUID *class_id)
{
  if (!out_port || !class_id) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_PORT_OBJ *obj = pc_new_object(&g_pc_port_vtbl);
  if (!obj) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  obj->ClassId = *class_id;
  *out_port = obj;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcNewRegistryKey(
  PVOID *out_reg_key,
  PVOID outer_unknown,
  ULONG key_type,
  ACCESS_MASK desired_access,
  PVOID device_object,
  PVOID subdevice,
  POBJECT_ATTRIBUTES object_attributes,
  ULONG create_options,
  PULONG disposition
)
{
  (void)outer_unknown;
  (void)key_type;
  (void)device_object;
  (void)subdevice;
  if (!out_reg_key) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_REG_OBJ *obj = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*obj), PC_TAG);
  if (!obj) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(obj, 0, sizeof(*obj));
  obj->Vtbl = &g_pc_reg_vtbl;
  obj->Refs = 1;

  if (object_attributes) {
    NTSTATUS st = ZwCreateKey(
      &obj->KeyHandle,
      desired_access ? desired_access : 0x20019u,
      object_attributes,
      0,
      nullptr,
      create_options,
      disposition
    );
    if (!NT_SUCCESS(st)) {
      ExFreePoolWithTag(obj, PC_TAG);
      return st;
    }
  }
  *out_reg_key = obj;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcRegisterSubdevice(
  PDEVICE_OBJECT device_object,
  PWSTR name,
  PVOID unknown
)
{
  if (!device_object || !name || !unknown) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_ADAPTER_EXT *ext = (PC_ADAPTER_EXT *)device_object->DeviceExtension;
  if (!ext || ext->Magic != PC_MAGIC) {
    return STATUS_INVALID_DEVICE_REQUEST;
  }

  PC_SUBDEVICE *sub = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*sub), PC_TAG
  );
  if (!sub) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memset(sub, 0, sizeof(*sub));
  for (ULONG i = 0; i < 63 && name[i]; i++) {
    sub->Name[i] = name[i];
  }
  sub->Unknown = unknown;

  KIRQL irql;
  KeAcquireSpinLock(&ext->Lock, &irql);
  InsertTailList(&ext->Subdevices, &sub->Link);
  KeReleaseSpinLock(&ext->Lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcRegisterPhysicalConnection(
  PDEVICE_OBJECT device_object,
  PVOID from_unknown,
  ULONG from_pin,
  PVOID to_unknown,
  ULONG to_pin
)
{
  if (!device_object || !from_unknown || !to_unknown) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_ADAPTER_EXT *ext = (PC_ADAPTER_EXT *)device_object->DeviceExtension;
  if (!ext || ext->Magic != PC_MAGIC) {
    return STATUS_INVALID_DEVICE_REQUEST;
  }

  PC_PHYS_CONN *c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), PC_TAG);
  if (!c) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  c->FromUnknown = from_unknown;
  c->FromPin = from_pin;
  c->ToUnknown = to_unknown;
  c->ToPin = to_pin;

  KIRQL irql;
  KeAcquireSpinLock(&ext->Lock, &irql);
  InsertTailList(&ext->Connections, &c->Link);
  KeReleaseSpinLock(&ext->Lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcRegisterAdapterPowerManagement(
  PVOID unknown,
  PVOID device_object
)
{
  if (!device_object || !unknown) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_ADAPTER_EXT *ext =
    (PC_ADAPTER_EXT *)((PDEVICE_OBJECT)device_object)->DeviceExtension;
  if (!ext || ext->Magic != PC_MAGIC) {
    return STATUS_INVALID_DEVICE_REQUEST;
  }
  ext->PowerMgmt = unknown;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcUnregisterAdapterPowerManagement(PDEVICE_OBJECT device_object)
{
  if (!device_object) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_ADAPTER_EXT *ext = (PC_ADAPTER_EXT *)device_object->DeviceExtension;
  if (!ext || ext->Magic != PC_MAGIC) {
    return STATUS_INVALID_DEVICE_REQUEST;
  }
  ext->PowerMgmt = nullptr;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcRegisterAdapterPnpManagement(
  PVOID unknown,
  PDEVICE_OBJECT device_object
)
{
  if (!device_object || !unknown) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_ADAPTER_EXT *ext = (PC_ADAPTER_EXT *)device_object->DeviceExtension;
  if (!ext || ext->Magic != PC_MAGIC) {
    return STATUS_INVALID_DEVICE_REQUEST;
  }
  ext->PnpMgmt = unknown;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcUnregisterAdapterPnpManagement(PDEVICE_OBJECT device_object)
{
  if (!device_object) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_ADAPTER_EXT *ext = (PC_ADAPTER_EXT *)device_object->DeviceExtension;
  if (!ext || ext->Magic != PC_MAGIC) {
    return STATUS_INVALID_DEVICE_REQUEST;
  }
  ext->PnpMgmt = nullptr;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcRequestNewPowerState(
  PDEVICE_OBJECT device_object,
  ULONG requested_new_state
)
{
  (void)requested_new_state;
  if (!device_object) {
    return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcAddStreamResource(
  PDEVICE_OBJECT physical_device,
  PVOID resource_set,
  PVOID resource_descriptor,
  PVOID *resource_handle_out
)
{
  (void)resource_set;
  if (!physical_device || !resource_descriptor || !resource_handle_out) {
    return STATUS_INVALID_PARAMETER;
  }
  PC_STREAM_RES *res = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*res), PC_TAG
  );
  if (!res) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  res->DeviceObject = physical_device;
  res->Descriptor = resource_descriptor;

  KIRQL irql;
  KeAcquireSpinLock(&g_pc_lock, &irql);
  InsertTailList(&g_pc_resources, &res->Link);
  KeReleaseSpinLock(&g_pc_lock, irql);

  *resource_handle_out = res;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PcRemoveStreamResource(PVOID resource_handle)
{
  PC_STREAM_RES *res = (PC_STREAM_RES *)resource_handle;
  if (!res) {
    return STATUS_INVALID_PARAMETER;
  }

  BOOLEAN found = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_pc_lock, &irql);
  for (
    PLIST_ENTRY e = g_pc_resources.Flink;
    e != &g_pc_resources;
    e = e->Flink
  ) {
    if (CONTAINING_RECORD(e, PC_STREAM_RES, Link) == res) {
      RemoveEntryList(&res->Link);
      found = TRUE;
      break;
    }
  }
  KeReleaseSpinLock(&g_pc_lock, irql);

  if (!found) {
    return STATUS_INVALID_PARAMETER;
  }
  ExFreePoolWithTag(res, PC_TAG);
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
