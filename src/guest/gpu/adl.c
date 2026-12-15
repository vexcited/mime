#include "adapter.h"

enum {
  ADL_OK = 0,
  ADL_ERR = -1,
  ADL_NOT_INIT = -2,
  ADL_INVALID_SIZE = -4,
  ADL_INVALID_INDEX = -5,
  ADL_NULL_POINTER = -9,
  ADL_INVALID_CALLBACK = -11
};

typedef struct {
  int size, index;
  char udid[256];
  int bus, device, function, vendor;
  char name[256], display[256];
  int present, exists;
  char driver[256], driver_ext[256], pnp[256];
  int display_index;
} AdapterInfo;

typedef struct {
  UINT64 size;
  char type[256];
  UINT64 bandwidth;
} MemoryInfo;

typedef struct {
  char driver[256], catalyst[256], link[256];
} Versions;

typedef struct {
  char driver[256], catalyst[256], crimson[256], link[256];
} VersionsX2;

static_assert(sizeof(AdapterInfo) == 1572);
static_assert(sizeof(MemoryInfo) == 272);

typedef void *(WINAPI *Allocate)(int);
typedef struct Context {
  struct Context *next;
} Context;

static SRWLOCK lock = SRWLOCK_INIT;
static Context *contexts;
static Context legacy;
static UINT users;

static BOOL valid(Context *ctx) {
  AcquireSRWLockShared(&lock);
  BOOL found = ctx == &legacy && users;
  for (Context *it = contexts; it && !found; it = it->next)
    found = it == ctx;
  ReleaseSRWLockShared(&lock);
  return found;
}

int __cdecl ADL_Main_Control_Create(Allocate alloc, int connected) {
  if (!alloc)
    return ADL_INVALID_CALLBACK;
  if (!gpu_init(0x1002))
    return ADL_ERR;
  AcquireSRWLockExclusive(&lock);
  users++;
  ReleaseSRWLockExclusive(&lock);
  return ADL_OK;
}

int __cdecl ADL_Main_Control_Destroy(void) {
  AcquireSRWLockExclusive(&lock);
  BOOL active = users != 0;
  if (active)
    users--;
  ReleaseSRWLockExclusive(&lock);
  return active ? ADL_OK : ADL_NOT_INIT;
}

int __cdecl ADL2_Main_Control_Create(Allocate alloc, int connected,
                                     Context **out) {
  if (!out)
    return ADL_NULL_POINTER;
  *out = nullptr;
  if (!alloc)
    return ADL_INVALID_CALLBACK;
  if (!gpu_init(0x1002))
    return ADL_ERR;

  Context *ctx = HeapAlloc(GetProcessHeap(), 0, sizeof(*ctx));
  if (!ctx)
    return ADL_ERR;
  AcquireSRWLockExclusive(&lock);
  ctx->next = contexts;
  contexts = ctx;
  ReleaseSRWLockExclusive(&lock);
  *out = ctx;
  return ADL_OK;
}

int __cdecl ADL2_Main_Control_Destroy(Context *ctx) {
  AcquireSRWLockExclusive(&lock);
  Context **link = &contexts;
  while (*link && *link != ctx)
    link = &(*link)->next;
  BOOL found = *link != nullptr;
  if (found)
    *link = ctx->next;
  ReleaseSRWLockExclusive(&lock);
  if (!found)
    return ADL_NOT_INIT;
  HeapFree(GetProcessHeap(), 0, ctx);
  return ADL_OK;
}

int __cdecl ADL2_Adapter_NumberOfAdapters_Get(Context *ctx, int *count) {
  if (!valid(ctx))
    return ADL_NOT_INIT;
  if (!count)
    return ADL_NULL_POINTER;
  *count = (int)adapter_count;
  return ADL_OK;
}

int __cdecl ADL_Adapter_NumberOfAdapters_Get(int *count) {
  return ADL2_Adapter_NumberOfAdapters_Get(&legacy, count);
}

int __cdecl ADL2_Adapter_AdapterInfo_Get(Context *ctx, AdapterInfo *out,
                                         int bytes) {
  if (!valid(ctx))
    return ADL_NOT_INIT;
  if (!out)
    return ADL_NULL_POINTER;
  if (bytes < 0 || (UINT)bytes < adapter_count * sizeof(*out))
    return ADL_INVALID_SIZE;

  for (UINT i = 0; i < adapter_count; i++) {
    const GpuAdapter *gpu = &adapters[i];
    const DXGI_ADAPTER_DESC1 *desc = &gpu->desc;
    AdapterInfo *info = &out[i];
    *info = (AdapterInfo){
      .size = sizeof(*info),
      .index = (int)i,
      .bus = gpu->bus,
      .device = gpu->device,
      .function = gpu->function,
      .vendor = 1002, /* ADL uses decimal digits for PCI vendor 0x1002. */
      .present = 1,
      .exists = 1,
      .display_index = -1
    };
    gpu_name(info->name, sizeof(info->name), desc->Description);
    memcpy(info->display, gpu->display, sizeof(gpu->display));
    if (gpu->display[0]) {
      int number = 0;
      for (const char *p = gpu->display; *p; p++) {
        if (*p >= '0' && *p <= '9')
          number = number * 10 + *p - '0';
      }
      info->display_index = number - 1;
    }
    _snprintf(info->pnp, sizeof(info->pnp),
              "PCI\\VEN_%04X&DEV_%04X&SUBSYS_%08X&REV_%02X",
              desc->VendorId, desc->DeviceId, desc->SubSysId, desc->Revision);
    _snprintf(info->udid, sizeof(info->udid), "%s\\%08X&%08X",
              info->pnp, desc->AdapterLuid.HighPart, desc->AdapterLuid.LowPart);
  }
  return ADL_OK;
}

int __cdecl ADL_Adapter_AdapterInfo_Get(AdapterInfo *out, int bytes) {
  return ADL2_Adapter_AdapterInfo_Get(&legacy, out, bytes);
}

static int check_adapter(Context *ctx, int index, void *out) {
  if (!valid(ctx))
    return ADL_NOT_INIT;
  if (!out)
    return ADL_NULL_POINTER;
  return (UINT)index < adapter_count ? ADL_OK : ADL_INVALID_INDEX;
}

int __cdecl ADL2_Adapter_Active_Get(Context *ctx, int index, int *active) {
  int status = check_adapter(ctx, index, active);
  if (!status)
    *active = adapters[index].display[0] != 0;
  return status;
}

int __cdecl ADL_Adapter_Active_Get(int index, int *active) {
  return ADL2_Adapter_Active_Get(&legacy, index, active);
}

int __cdecl ADL2_Adapter_ID_Get(Context *ctx, int index, int *id) {
  int status = check_adapter(ctx, index, id);
  if (!status)
    *id = adapters[index].desc.AdapterLuid.LowPart;
  return status;
}

int __cdecl ADL_Adapter_ID_Get(int index, int *id) {
  return ADL2_Adapter_ID_Get(&legacy, index, id);
}

int __cdecl ADL2_Adapter_MemoryInfo_Get(Context *ctx, int index,
                                        MemoryInfo *out) {
  int status = check_adapter(ctx, index, out);
  if (!status)
    *out = (MemoryInfo){.size = adapters[index].memory};
  return status;
}

int __cdecl ADL_Adapter_MemoryInfo_Get(int index, MemoryInfo *out) {
  return ADL2_Adapter_MemoryInfo_Get(&legacy, index, out);
}

static int versions(Context *ctx, void *out, UINT size) {
  if (!valid(ctx))
    return ADL_NOT_INIT;
  if (!out)
    return ADL_NULL_POINTER;

  LARGE_INTEGER v = adapters[0].version;
  memset(out, 0, size);
  _snprintf(out, 256, "%u.%u.%u.%u", (UINT)v.HighPart >> 16,
            v.HighPart & 0xffff, v.LowPart >> 16, v.LowPart & 0xffff);
  return ADL_OK;
}

int __cdecl ADL2_Graphics_Versions_Get(Context *ctx, Versions *out) {
  return versions(ctx, out, sizeof(*out));
}

int __cdecl ADL_Graphics_Versions_Get(Versions *out) {
  return ADL2_Graphics_Versions_Get(&legacy, out);
}

int __cdecl ADL2_Graphics_VersionsX2_Get(Context *ctx, VersionsX2 *out) {
  return versions(ctx, out, sizeof(*out));
}
