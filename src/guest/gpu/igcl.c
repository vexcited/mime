#include "adapter.h"

enum {
  CTL_SUCCESS = 0,
  CTL_STILL_OPEN = 1,
  CTL_UNINITIALIZED = 0x40000008,
  CTL_UNSUPPORTED_VERSION = 0x40000009,
  CTL_INVALID_API_HANDLE = 0x4000000c,
  CTL_NULL_HANDLE = 0x4000000d,
  CTL_NULL_POINTER = 0x4000000e,
  CTL_INVALID_SIZE = 0x4000000f,
  CTL_DEVICE_UNAVAILABLE = 0x40000027,
  CTL_VERSION = 0x10001
};

typedef struct {
  UINT size;
  BYTE version;
  UINT app_version, flags, supported_version;
  GUID application;
} CtlInitArgs;

typedef struct {
  UINT size;
  BYTE version;
  void *id;
  UINT id_size, type, functions;
  UINT64 driver, firmware[3];
  UINT vendor, device, revision;
  UINT eus, subslices, slices;
  char name[100];
  UINT properties, frequency;
  USHORT subsystem, subsystem_vendor;
  BYTE bus, slot, function;
  UINT cores;
  char reserved[108];
} CtlProperties;

static_assert(sizeof(CtlInitArgs) == 36);
static_assert(sizeof(CtlProperties) == (sizeof(void *) == 8 ? 320 : 312));

static LONG users;

UINT __cdecl ctlInit(CtlInitArgs *args, void **handle) {
  if (!args || !handle)
    return CTL_NULL_POINTER;
  *handle = nullptr;
  if (args->size < sizeof(*args))
    return CTL_INVALID_SIZE;
  if ((args->app_version >> 16) != (CTL_VERSION >> 16))
    return CTL_UNSUPPORTED_VERSION;
  if (!gpu_init(0x8086))
    return CTL_DEVICE_UNAVAILABLE;

  args->supported_version = CTL_VERSION;
  InterlockedIncrement(&users);
  *handle = &users;
  return CTL_SUCCESS;
}

UINT __cdecl ctlClose(void *handle) {
  if (!handle)
    return CTL_NULL_HANDLE;
  if (handle != &users)
    return CTL_INVALID_API_HANDLE;

  LONG n = __atomic_load_n(&users, __ATOMIC_ACQUIRE);
  while (n > 0) {
    if (__atomic_compare_exchange_n(&users, &n, n - 1, FALSE,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
      return n == 1 ? CTL_SUCCESS : CTL_STILL_OPEN;
  }
  return CTL_UNINITIALIZED;
}

UINT __cdecl ctlEnumerateDevices(void *handle, UINT *count, void **devices) {
  if (!handle)
    return CTL_NULL_HANDLE;
  if (handle != &users)
    return CTL_INVALID_API_HANDLE;
  if (!count)
    return CTL_NULL_POINTER;
  if (!__atomic_load_n(&users, __ATOMIC_ACQUIRE))
    return CTL_UNINITIALIZED;

  UINT capacity = *count;
  if (!capacity || capacity > adapter_count)
    *count = adapter_count;
  if (capacity && devices) {
    for (UINT i = 0; i < *count; i++)
      devices[i] = &adapters[i];
  }
  return CTL_SUCCESS;
}

UINT __cdecl ctlGetDeviceProperties(void *device, CtlProperties *out) {
  if (!device)
    return CTL_NULL_HANDLE;
  if (!out)
    return CTL_NULL_POINTER;
  if (!__atomic_load_n(&users, __ATOMIC_ACQUIRE))
    return CTL_UNINITIALIZED;

  const GpuAdapter *gpu = nullptr;
  for (UINT i = 0; i < adapter_count; i++) {
    if (device == &adapters[i])
      gpu = &adapters[i];
  }
  if (!gpu)
    return CTL_INVALID_API_HANDLE;
  if (out->size < sizeof(*out))
    return CTL_INVALID_SIZE;
  if (out->version > 3)
    return CTL_UNSUPPORTED_VERSION;
  if (out->id && out->id_size < sizeof(LUID))
    return CTL_INVALID_SIZE;

  const DXGI_ADAPTER_DESC1 *desc = &gpu->desc;
  *out = (CtlProperties){
    .size = out->size,
    .version = out->version,
    .id = out->id,
    .id_size = out->id_size,
    .type = 1,
    .driver = gpu->version.QuadPart,
    .vendor = desc->VendorId,
    .device = desc->DeviceId,
    .revision = desc->Revision,
    .properties = gpu->integrated ? 1 : 0
  };

  if (out->id)
    memcpy(out->id, &desc->AdapterLuid, sizeof(LUID));
  gpu_name(out->name, sizeof(out->name), desc->Description);
  if (out->version >= 2) {
    out->subsystem = desc->SubSysId >> 16;
    out->subsystem_vendor = (USHORT)desc->SubSysId;
    out->bus = gpu->bus;
    out->slot = gpu->device;
    out->function = gpu->function;
  }
  return CTL_SUCCESS;
}
