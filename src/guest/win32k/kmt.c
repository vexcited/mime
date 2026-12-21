#include "win32k.h"
#include <mime/gpu_identity.h>

NTKERNELAPI extern MimeBootInfo *HalBootInfo;

#define KMT_HANDLE_BASE 0x40000000u
#define KMT_HANDLE_STEP 0x40u
#define KMT_ADAPTERS (MIME_BOOT_GPUS + 1)

#ifndef KEY_QUERY_VALUE
#define KEY_QUERY_VALUE 0x0001
#endif
#ifndef REG_SZ
#define REG_SZ 1
#endif
#ifndef REG_MULTI_SZ
#define REG_MULTI_SZ 7
#endif

#define KMTQAITYPE_UMDRIVERPRIVATE 0
#define KMTQAITYPE_UMDRIVERNAME 1
#define KMTQAITYPE_GETSEGMENTSIZE 3
#define KMTQAITYPE_ADAPTERGUID 4
#define KMTQAITYPE_FLIPQUEUEINFO 5
#define KMTQAITYPE_ADAPTERADDRESS 6
#define KMTQAITYPE_ADAPTERREGISTRYINFO 8
#define KMTQAITYPE_CURRENTDISPLAYMODE 9
#define KMTQAITYPE_CHECKDRIVERUPDATESTATUS 11
#define KMTQAITYPE_VIRTUALADDRESSINFO 12
#define KMTQAITYPE_DRIVERVERSION 13
#define KMTQAITYPE_ADAPTERTYPE 15
#define KMTQAITYPE_OUTPUTDUPLCONTEXTSCOUNT 16
#define KMTQAITYPE_WDDM_1_2_CAPS 17
#define KMTQAITYPE_UMD_DRIVER_VERSION 18
#define KMTQAITYPE_DIRECTFLIP_SUPPORT 19
#define KMTQAITYPE_MULTIPLANEOVERLAY_SUPPORT 20
#define KMTQAITYPE_WDDM_1_3_CAPS 22
#define KMTQAITYPE_MULTIPLANEOVERLAY_HUD_SUPPORT 23
#define KMTQAITYPE_WDDM_2_0_CAPS 24
#define KMTQAITYPE_NODEMETADATA 25
#define KMTQAITYPE_XBOX 27
#define KMTQAITYPE_INDEPENDENTFLIP_SUPPORT 28
#define KMTQAITYPE_PHYSICALADAPTERCOUNT 30
#define KMTQAITYPE_PHYSICALADAPTERDEVICEIDS 31
#define KMTQAITYPE_DRIVERCAPS_EXT 32
#define KMTQAITYPE_QUERY_GPUMMU_CAPS 34
#define KMTQAITYPE_MULTIPLANEOVERLAY_SECONDARY_SUPPORT 38
#define KMTQAITYPE_INDEPENDENTFLIP_SECONDARY_SUPPORT 39
#define KMTQAITYPE_PANELFITTER_SUPPORT 40
#define KMTQAITYPE_GETSEGMENTGROUPSIZE 42
#define KMTQAITYPE_MPO3DDI_SUPPORT 43
#define KMTQAITYPE_HWDRM_SUPPORT 44
#define KMTQAITYPE_MPOKERNELCAPS_SUPPORT 45
#define KMTQAITYPE_MULTIPLANEOVERLAY_STRETCH_SUPPORT 46
#define KMTQAITYPE_KMD_DRIVER_VERSION 49
#define KMTQAITYPE_ADAPTERGUID_RENDER 52
#define KMTQAITYPE_ADAPTERADDRESS_RENDER 53
#define KMTQAITYPE_CHECKDRIVERUPDATESTATUS_RENDER 55
#define KMTQAITYPE_DRIVERVERSION_RENDER 56
#define KMTQAITYPE_ADAPTERTYPE_RENDER 57
#define KMTQAITYPE_WDDM_2_7_CAPS 58
#define KMTQAITYPE_HYBRID_DLIST_DLL_SUPPORT 60
#define KMTQAITYPE_NODEPERFDATA 61
#define KMTQAITYPE_ADAPTERPERFDATA 62
#define KMTQAITYPE_WDDM_2_9_CAPS 65
#define KMTQAITYPE_DRIVER_DESCRIPTION 66
#define KMTQAITYPE_CROSSADAPTERRESOURCE_SUPPORT 67
#define KMTQAITYPE_WDDM_3_0_CAPS 68
#define KMTQAITYPE_WDDM_3_1_CAPS 71
#define KMTQAITYPE_WDDM_3_2_CAPS 74
#define KMTQAITYPE_ADAPTER_UNIQUE_GUID 75

/* D3DKMT_ADAPTERTYPE. */
#define ADAPTER_RENDER 0x1
#define ADAPTER_DISPLAY 0x2
#define ADAPTER_SOFTWARE 0x4
#define ADAPTER_POST 0x8
#define ADAPTER_ACG 0x100

/* KMT_DRIVERVERSION_WDDM_3_2 for every adapter but the basic display, which windows keeps at 1.3. */
#define WDDM_3_2 3200
#define WDDM_1_3 1300
static ULONG64 g_warp_version;

static ULONG64 kmt_warp_version(void)
{
  ULONG64 cached = __atomic_load_n(&g_warp_version, __ATOMIC_ACQUIRE);
  if (cached)
    return cached;
  ULONG64 ver = 0;
  UNICODE_STRING path;
  RtlInitUnicodeString(&path, L"\\SystemRoot\\System32\\d3d10warp.dll");
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &path,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                             nullptr, nullptr);
  IO_STATUS_BLOCK iosb = {};
  HANDLE h = nullptr;
  if (NT_SUCCESS(ZwCreateFile(&h, FILE_READ_DATA | SYNCHRONIZE, &oa, &iosb,
                              nullptr, 0, FILE_SHARE_READ, FILE_OPEN,
                              FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0))) {
    PUCHAR hdr = ExAllocatePool2(POOL_FLAG_PAGED, 4096, 'KgxD');
    if (hdr) {
      LARGE_INTEGER off = {};
      if (NT_SUCCESS(ZwReadFile(h, nullptr, nullptr, nullptr, &iosb, hdr, 4096,
                                &off, nullptr)) &&
          iosb.Information >= 0x40 && hdr[0] == 'M' && hdr[1] == 'Z') {
        ULONG lfanew = *(ULONG *)(hdr + 0x3C);
        if (lfanew + 24 <= iosb.Information &&
            *(ULONG *)(hdr + lfanew) == 0x00004550u) {
          USHORT nsec = *(USHORT *)(hdr + lfanew + 6);
          USHORT opt = *(USHORT *)(hdr + lfanew + 20);
          ULONG sec_off = lfanew + 24 + opt;
          for (USHORT i = 0; i < nsec && sec_off + 40 <= iosb.Information;
               i++, sec_off += 40) {
            if (memcmp(hdr + sec_off, ".rsrc\0", 6))
              continue;
            ULONG rsize = *(ULONG *)(hdr + sec_off + 16);
            ULONG roff = *(ULONG *)(hdr + sec_off + 20);
            if (rsize >= 52 && rsize <= 256 * 1024) {
              PUCHAR rsrc = ExAllocatePool2(POOL_FLAG_PAGED, rsize, 'KgxD');
              if (rsrc) {
                LARGE_INTEGER ro = {.QuadPart = (LONGLONG)roff};
                if (NT_SUCCESS(ZwReadFile(h, nullptr, nullptr, nullptr, &iosb,
                                          rsrc, rsize, &ro, nullptr))) {
                  for (ULONG p = 0; p + 52 <= iosb.Information; p += 4) {
                    if (*(ULONG *)(rsrc + p) == 0xFEEF04BDu) {
                      ULONG ms = *(ULONG *)(rsrc + p + 8);
                      ULONG ls = *(ULONG *)(rsrc + p + 12);
                      if (ms || ls) {
                        ver = ((ULONG64)ms << 32) | ls;
                        break;
                      }
                    }
                  }
                }
                ExFreePool(rsrc);
              }
            }
            break;
          }
        }
      }
      ExFreePool(hdr);
    }
    ZwClose(h);
  }
  if (!ver)
    ver = MimeDefaultWarpVersion();
  ULONG64 expected = 0;
  if (__atomic_compare_exchange_n(&g_warp_version, &expected, ver, FALSE,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    return ver;
  return expected;
}

static ULONG g_luid_base;

static ULONG kmt_luid_base(void)
{
  ULONG base = __atomic_load_n(&g_luid_base, __ATOMIC_ACQUIRE);
  if (base)
    return base;
  ULONG64 mix = 0xCBF29CE484222325ull;
  if (HalBootInfo) {
    mix ^= HalBootInfo->boot_counter ^ HalBootInfo->boot_filetime ^
      HalBootInfo->install_filetime;
    for (ULONG i = 0; i < HalBootInfo->gpu_count && i < MIME_BOOT_GPUS; i++) {
      mix ^= ((ULONG64)HalBootInfo->gpus[i].vendor << 32) |
        HalBootInfo->gpus[i].device;
      mix = (mix * 0x9E3779B97F4A7C15ull) ^ HalBootInfo->gpus[i].slot;
    }
  }
  mix ^= mix >> 33;
  mix *= 0xFF51AFD7ED558CCDull;
  mix ^= mix >> 33;
  ULONG chosen = (((ULONG)mix & 0x000EFF00u) + 0x00010000u) |
    ((ULONG)(mix >> 16) & 0xF0u);
  ULONG expected = 0;
  if (__atomic_compare_exchange_n(&g_luid_base, &expected, chosen, FALSE,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    return chosen;
  return expected;
}

static ULONG kmt_luid_gpu(ULONG index)
{
  return kmt_luid_base() + index;
}

static ULONG kmt_luid_warp(void)
{
  return kmt_luid_base() + MIME_BOOT_GPUS;
}

static ULONG kmt_luid_basic(void)
{
  return kmt_luid_base() + MIME_BOOT_GPUS + 1;
}

typedef struct KMT_ADAPTER {
  ULONG Luid;
  ULONG Type;
  ULONG DisplaySources;
  ULONG Vendor, Device, SubVendor, SubSystem, Revision, Bus;
  ULONG Wddm;
  ULONG64 UmdVersion;
  ULONG64 Dedicated;
  BOOLEAN Integrated;
  WCHAR Name[128];
  const WCHAR *Umd;
  ULONG Place[3];
  LONG Key;
} KMT_ADAPTER;

typedef struct KMT_ADAPTERINFO {
    UINT Handle;
    LUID AdapterLuid;
    ULONG NumOfSources;
    BOOL PrecisePresentRegionsPreferred;
} KMT_ADAPTERINFO;
MIME_STATIC_ASSERT(sizeof(KMT_ADAPTERINFO) == 20, "adapter info");

typedef struct KMT_ENUMADAPTERS3 {
    ULONG64 Filter;
    UINT NumAdapters;
    KMT_ADAPTERINFO *Adapters;
} KMT_ENUMADAPTERS3;

typedef struct KMT_QUERYADAPTERINFO {
    UINT Adapter;
    UINT Type;
    PVOID Data;
    UINT Size;
} KMT_QUERYADAPTERINFO;

static const WCHAR *gpu_umd_name(ULONG vendor, ULONG version, BOOLEAN wow64)
{
  switch (vendor) {
  case 0x10DE:
    return wow64 ? L"nvldumd.dll" : L"nvldumdx.dll";
  case 0x1002:
    if (version == 3)
      return wow64 ? L"amdxc32.dll" : L"amdxc64.dll";
    return wow64 ? L"aticfx32.dll" : L"aticfx64.dll";
  case 0x8086:
    if (version == 0)
      return wow64 ? L"igdumdim32.dll" : L"igdumdim64.dll";
    if (version == 3)
      return wow64 ? L"igd12umd32.dll" : L"igd12umd64.dll";
    return wow64 ? L"igd10iumd32.dll" : L"igd10iumd64.dll";
  default:
    return L"d3d10warp.dll";
  }
}

static void basic(KMT_ADAPTER *a, ULONG luid, ULONG type, ULONG wddm, const WCHAR *name)
{
    memset(a, 0, sizeof(*a));
    a->Luid = luid;
    a->Type = type;
    a->Vendor = 0x1414;
    a->Device = 0x8C;
    a->Bus = 3;
    a->Wddm = wddm;
    a->UmdVersion = kmt_warp_version();
    a->Umd = L"d3d10warp.dll";
    a->Place[0] = ~0u;
    a->Place[1] = a->Place[2] = 0xFFFF;
    a->Key = -1;
    wcscpy(a->Name, name);
}

/*
 * windows 11 lists each gpu, then the basic render driver; a machine without a gpu has the basic display adapter in its
 * place. the luids are dxgi's and those of the directx database, see guest/dxgi/main.c and guest/ntos/cm/boot.c. the
 * answers of the basic adapters were read on windows 11, those of a gpu follow the same layouts with what the host
 * tells of it.
 */
static MimeMonitor *g_kmt_mon_page;
static FAST_MUTEX g_kmt_mon_lock;
static volatile LONG g_kmt_mon_lock_state;

static void kmt_mon_lock_init(void)
{
  if (__atomic_load_n(&g_kmt_mon_lock_state, __ATOMIC_ACQUIRE) == 2)
    return;
  LONG expected = 0;
  if (__atomic_compare_exchange_n(&g_kmt_mon_lock_state, &expected, 1, FALSE,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    ExInitializeFastMutex(&g_kmt_mon_lock);
    __atomic_store_n(&g_kmt_mon_lock_state, 2, __ATOMIC_RELEASE);
    return;
  }
  while (__atomic_load_n(&g_kmt_mon_lock_state, __ATOMIC_ACQUIRE) != 2) {
  }
}

static ULONG kmt_query_monitors(MimeMonitor *out, ULONG cap)
{
  if (!out || !cap)
    return 0;
  ULONG n = cap < MIME_MAX_MONITORS ? cap : MIME_MAX_MONITORS;
  kmt_mon_lock_init();
  ExAcquireFastMutex(&g_kmt_mon_lock);
  if (!g_kmt_mon_page)
    g_kmt_mon_page = MmAllocateContiguousPages(4096);
  ULONG count = 0;
  if (g_kmt_mon_page) {
    ULONG64 value = 0;
    memset(g_kmt_mon_page, 0, n * sizeof(MimeMonitor));
    if (HalMimeHypercall(
          MIME_HC_MONITORS,
          (ULONG64)MmGetPhysicalAddress(g_kmt_mon_page).QuadPart, n, 0, 0, 0,
          0, &value) == MIME_HC_STATUS_OK &&
        value > 0 && value <= n) {
      count = (ULONG)value;
      memcpy(out, g_kmt_mon_page, count * sizeof(MimeMonitor));
    }
  }
  ExReleaseFastMutex(&g_kmt_mon_lock);
  return count;
}

static ULONG canonical_gpu_order(ULONG order[MIME_BOOT_GPUS])
{
  ULONG cnt = HalBootInfo->gpu_count < MIME_BOOT_GPUS
    ? HalBootInfo->gpu_count
    : MIME_BOOT_GPUS;
  ULONG out = 0;
  for (ULONG i = 0; i < cnt; i++) {
    if (!HalBootInfo->gpus[i].integrated)
      order[out++] = i;
  }
  for (ULONG i = 0; i < cnt; i++) {
    if (HalBootInfo->gpus[i].integrated)
      order[out++] = i;
  }
  return out;
}

static ULONG canonical_index_for_raw(const ULONG order[MIME_BOOT_GPUS],
                                     ULONG gpu_n, ULONG raw_gpu)
{
  for (ULONG i = 0; i < gpu_n; i++) {
    if (order[i] == raw_gpu)
      return i;
  }
  return 0;
}

static ULONG monitor_owner_canonical(const MimeMonitor *m,
                                     const ULONG order[MIME_BOOT_GPUS],
                                     ULONG gpu_n)
{
  if (m && (m->flags & MIME_MONITOR_HAS_GPU) &&
      m->gpu_index < HalBootInfo->gpu_count) {
    return canonical_index_for_raw(order, gpu_n, m->gpu_index);
  }
  return 0;
}

static ULONG adapters(KMT_ADAPTER *list)
{
  ULONG n = 0;
  if (!HalBootInfo->gpu_count) {
    basic(&list[n], kmt_luid_basic(),
          ADAPTER_DISPLAY | ADAPTER_POST | ADAPTER_ACG, WDDM_1_3,
          L"Microsoft Basic Render Driver");
    list[n].DisplaySources = 1;
    list[n].Place[0] = 0;
    list[n].Place[1] = 3;
    list[n].Place[2] = 0;
    list[n++].Key = 0;
  }
  ULONG order[MIME_BOOT_GPUS];
  ULONG gpu_n = canonical_gpu_order(order);
  ULONG sources[MIME_BOOT_GPUS] = {};
  if (gpu_n) {
    MimeMonitor mons[MIME_MAX_MONITORS];
    ULONG mon_count = kmt_query_monitors(mons, MIME_MAX_MONITORS);
    if (!mon_count) {
      sources[0] = 1;
    }
    else {
      for (ULONG m = 0; m < mon_count; m++) {
        ULONG owner = monitor_owner_canonical(&mons[m], order, gpu_n);
        if (owner < gpu_n)
          sources[owner]++;
      }
      ULONG total = 0;
      for (ULONG i = 0; i < gpu_n; i++)
        total += sources[i];
      if (!total)
        sources[0] = 1;
    }
  }
  for (ULONG i = 0; i < gpu_n; i++) {
    const MimeBootGpu *gpu = &HalBootInfo->gpus[order[i]];
    KMT_ADAPTER *a = &list[n++];
    memset(a, 0, sizeof(*a));
    a->Luid = kmt_luid_gpu(i);
    a->Type = ADAPTER_RENDER | ADAPTER_ACG |
              (sources[i] ? ADAPTER_DISPLAY : 0);
    a->DisplaySources = sources[i];
    a->Vendor = gpu->vendor;
    a->Device = gpu->device;
    a->SubVendor = gpu->subsystem & 0xFFFF;
    a->SubSystem = gpu->subsystem >> 16;
    a->Revision = gpu->revision;
    a->Bus = 3;
    a->Place[0] = gpu->bus;
    a->Place[1] = gpu->slot >> 3;
    a->Place[2] = gpu->slot & 7;
    a->Key = (LONG)i;
    a->Wddm = WDDM_3_2;
    a->Integrated = gpu->integrated != 0;
    USHORT parts[4];
    MimeGpuDriverVersion(gpu->vendor, gpu->driver_version, parts);
    a->UmdVersion = (ULONG64)parts[0] << 48 | (ULONG64)parts[1] << 32 |
      (ULONG64)parts[2] << 16 | parts[3];
    a->Umd = gpu_umd_name(gpu->vendor, 2, FALSE);
    a->Dedicated = gpu->integrated
      ? (gpu->memory && gpu->memory <= (512ull << 20) ? gpu->memory
                                                      : (128ull << 20))
      : gpu->memory;
    MimeGpuName(gpu->name, a->Name, RTL_NUMBER_OF(a->Name));
  }
  basic(&list[n++], kmt_luid_warp(),
        ADAPTER_RENDER | ADAPTER_SOFTWARE | ADAPTER_ACG, WDDM_3_2,
        L"Microsoft Basic Render Driver");
  return n;
}

static UINT handle_of(ULONG index)
{
    return KMT_HANDLE_BASE + index * KMT_HANDLE_STEP;
}

static BOOLEAN lookup(UINT handle, KMT_ADAPTER *out)
{
    KMT_ADAPTER list[KMT_ADAPTERS];
    ULONG count = adapters(list);
    if (handle < KMT_HANDLE_BASE || (handle - KMT_HANDLE_BASE) % KMT_HANDLE_STEP)
        return FALSE;
    ULONG index = (handle - KMT_HANDLE_BASE) / KMT_HANDLE_STEP;
    if (index >= count)
        return FALSE;
    *out = list[index];
    return TRUE;
}

BOOLEAN KmtLookupAdapter(UINT handle, LUID *luid, ULONG *type, ULONG64 *dedicated)
{
    KMT_ADAPTER a;
    if (!lookup(handle, &a))
        return FALSE;
    if (luid)
        *luid = (LUID){a.Luid, 0};
    if (type)
        *type = a.Type;
    if (dedicated)
        *dedicated = a.Dedicated;
    return TRUE;
}

BOOLEAN KmtAdapterIsIntegrated(UINT handle)
{
  KMT_ADAPTER a;
  if (!lookup(handle, &a))
    return FALSE;
  return a.Integrated || a.Vendor == 0x1414 || !a.Dedicated;
}

UINT KmtDefaultAdapterHandle(void)
{
    return handle_of(0);
}

ULONG KmtMonitorAdapterLuid(ULONG display)
{
  if (!HalBootInfo || !HalBootInfo->gpu_count)
    return kmt_luid_basic();
  ULONG order[MIME_BOOT_GPUS];
  ULONG gpu_n = canonical_gpu_order(order);
  if (!gpu_n)
    return kmt_luid_basic();
  MimeMonitor mons[MIME_MAX_MONITORS];
  ULONG mon_count = kmt_query_monitors(mons, MIME_MAX_MONITORS);
  if (display < mon_count) {
    ULONG owner = monitor_owner_canonical(&mons[display], order, gpu_n);
    if (owner < gpu_n)
      return kmt_luid_gpu(owner);
  }
  return kmt_luid_gpu(0);
}

ULONG KmtPrimaryAdapterLuid(void)
{
  return KmtMonitorAdapterLuid(0);
}

BOOLEAN KmtAdapterInfoByLuid(ULONG luid, ULONG ids[6], WCHAR name[128], BOOLEAN *software)
{
    KMT_ADAPTER list[KMT_ADAPTERS];
    ULONG count = adapters(list);
    for (ULONG i = 0; i < count; i++) {
        if (list[i].Luid == luid) {
            if (ids) {
                ids[0] = list[i].Bus;
                ids[1] = list[i].Vendor;
                ids[2] = list[i].Device;
                ids[3] = list[i].SubVendor;
                ids[4] = list[i].SubSystem;
                ids[5] = list[i].Revision;
            }
            if (name) {
                memcpy(name, list[i].Name, sizeof(list[i].Name));
                name[127] = 0;
            }
            if (software)
                *software = (list[i].Type & ADAPTER_SOFTWARE) != 0;
            return TRUE;
        }
    }
    return FALSE;
}

BOOLEAN KmtAdapterIndexByLuid(ULONG luid, LONG *gpu_index, BOOLEAN *software)
{
  KMT_ADAPTER list[KMT_ADAPTERS];
  ULONG count = adapters(list);
  for (ULONG i = 0; i < count; i++) {
    if (list[i].Luid != luid)
      continue;
    if (gpu_index)
      *gpu_index = list[i].Key;
    if (software)
      *software = (list[i].Type & ADAPTER_SOFTWARE) != 0;
    return TRUE;
  }
  return FALSE;
}

#define KMT_SESSION_ADAPTERS 34 /* GetMaximumAdapterCountInSession of dxgkrnl on windows 11. */
#define FILTER_BITS 0x7ull
#define FILTER_DISPLAY_ONLY 0x2ull

typedef struct KMT_ENUMADAPTERS2 {
    UINT NumAdapters;
    KMT_ADAPTERINFO *Adapters;
} KMT_ENUMADAPTERS2;

/*
 * DxgkEnumAdapters2Impl and DxgkEnumAdapters3Impl of dxgkrnl: no list is told the most adapters a session has,
 * 34, a list too short fails with STATUS_BUFFER_TOO_SMALL and is left as it was, its count too, and a longer one than
 * 34 counts as 34. enum2 lists every adapter with its video sources, one for an adapter that displays. enum3 tells no
 * sources and leaves out the adapters that only display unless its filter asks for them.
 */
static UINT adapter_infos(KMT_ADAPTERINFO *infos, ULONG64 filter, BOOLEAN sources)
{
    KMT_ADAPTER list[KMT_ADAPTERS];
    ULONG all = adapters(list);
    UINT count = 0;
    for (ULONG i = 0; i < all; i++) {
        BOOLEAN display_only = (list[i].Type & ADAPTER_DISPLAY) && !(list[i].Type & ADAPTER_RENDER);
        if (display_only && !(filter & FILTER_DISPLAY_ONLY))
            continue;
        ULONG src_cnt = sources && (list[i].Type & ADAPTER_DISPLAY)
                          ? (list[i].DisplaySources ? list[i].DisplaySources : 1)
                          : 0;
        infos[count++] = (KMT_ADAPTERINFO){handle_of(i), {list[i].Luid, 0},
                                           src_cnt, FALSE};
    }
    return count;
}

static NTSTATUS kmt_copy_in(void *dst, const void *src, SIZE_T len,
                            BOOLEAN user_mode)
{
  if (user_mode)
    return MimeCopyFromUser(dst, src, len);
  if (!src && len)
    return STATUS_ACCESS_VIOLATION;
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static NTSTATUS kmt_copy_out(void *dst, const void *src, SIZE_T len,
                             BOOLEAN user_mode)
{
  if (user_mode)
    return MimeCopyToUser(dst, src, len);
  if (!dst && len)
    return STATUS_ACCESS_VIOLATION;
  memcpy(dst, src, len);
  return STATUS_SUCCESS;
}

static NTSTATUS enum_adapters(UINT *out_count, KMT_ADAPTERINFO *out_list,
                              UINT room, ULONG64 filter, BOOLEAN sources,
                              BOOLEAN user_mode)
{
  UINT count = KMT_SESSION_ADAPTERS;
  if (out_list) {
    KMT_ADAPTERINFO infos[KMT_ADAPTERS];
    count = adapter_infos(infos, filter, sources);
    if ((room < KMT_SESSION_ADAPTERS ? room : KMT_SESSION_ADAPTERS) < count)
      return STATUS_BUFFER_TOO_SMALL;
    if (!NT_SUCCESS(kmt_copy_out(out_list, infos,
                                 count * sizeof(KMT_ADAPTERINFO), user_mode)))
      return STATUS_ACCESS_VIOLATION;
  }
  return NT_SUCCESS(kmt_copy_out(out_count, &count, sizeof(count), user_mode))
             ? STATUS_SUCCESS
             : STATUS_ACCESS_VIOLATION;
}

static NTSTATUS NTAPI kmt_enum_adapters3_impl(KMT_ENUMADAPTERS3 *arg,
                                              BOOLEAN user_mode, BOOLEAN a3,
                                              ULONG wait_reason)
{
  (void)a3;
  (void)wait_reason;
  KMT_ENUMADAPTERS3 e;
  if (!arg)
    return STATUS_INVALID_PARAMETER;
  if (!NT_SUCCESS(kmt_copy_in(&e, arg, sizeof(e), user_mode)))
    return STATUS_ACCESS_VIOLATION;
  if (e.Filter & ~FILTER_BITS)
    return STATUS_INVALID_PARAMETER;
  return enum_adapters(&arg->NumAdapters, e.Adapters, e.NumAdapters, e.Filter,
                       FALSE, user_mode);
}

NTSTATUS NTAPI NtDxgkEnumAdapters3(KMT_ENUMADAPTERS3 *user)
{
  return kmt_enum_adapters3_impl(user, TRUE, TRUE, 6);
}

static NTSTATUS NTAPI kmt_enum_adapters2_impl(KMT_ENUMADAPTERS2 *arg,
                                              BOOLEAN user_mode, BOOLEAN a3,
                                              ULONG wait_reason)
{
  (void)a3;
  (void)wait_reason;
  KMT_ENUMADAPTERS2 e;
  if (!arg)
    return STATUS_INVALID_PARAMETER;
  if (!NT_SUCCESS(kmt_copy_in(&e, arg, sizeof(e), user_mode)))
    return STATUS_ACCESS_VIOLATION;
  return enum_adapters(&arg->NumAdapters, e.Adapters, e.NumAdapters,
                       FILTER_DISPLAY_ONLY, TRUE, user_mode);
}

NTSTATUS NTAPI NtGdiDdDDIEnumAdapters2(KMT_ENUMADAPTERS2 *user)
{
  return kmt_enum_adapters2_impl(user, TRUE, TRUE, 6);
}

#define KMT_ENUM_ADAPTERS 16

typedef struct KMT_ENUMADAPTERS {
    UINT NumAdapters;
    KMT_ADAPTERINFO Adapters[KMT_ENUM_ADAPTERS];
} KMT_ENUMADAPTERS;
MIME_STATIC_ASSERT(KMT_ADAPTERS <= KMT_ENUM_ADAPTERS, "adapters of the first list");

/*
 * DxgkEnumAdaptersImpl of dxgkrnl: the adapters of the second list in sixteen places written whole, the unused
 * ones as zeros. a list that cannot be written is a wrong parameter.
 */
NTSTATUS NTAPI NtGdiDdDDIEnumAdapters(KMT_ENUMADAPTERS *user)
{
  KMT_ENUMADAPTERS e = {0};
  if (!user)
    return STATUS_INVALID_PARAMETER;
  e.NumAdapters = adapter_infos(e.Adapters, FILTER_DISPLAY_ONLY, TRUE);
  return NT_SUCCESS(MimeCopyToUser(user, &e, sizeof(e)))
             ? STATUS_SUCCESS
             : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI kmt_open_adapter_from_luid_impl(PVOID arg,
                                                      BOOLEAN user_mode)
{
  struct {
    LUID AdapterLuid;
    UINT Adapter;
  } open;
  if (!arg)
    return STATUS_INVALID_PARAMETER;
  if (!NT_SUCCESS(kmt_copy_in(&open, arg, sizeof(open), user_mode)))
    return STATUS_ACCESS_VIOLATION;
  KMT_ADAPTER list[KMT_ADAPTERS];
  ULONG count = adapters(list);
  for (ULONG i = 0; i < count; i++) {
    if (open.AdapterLuid.LowPart == list[i].Luid &&
        !open.AdapterLuid.HighPart) {
      open.Adapter = handle_of(i);
      return NT_SUCCESS(kmt_copy_out(arg, &open, sizeof(open), user_mode))
                 ? STATUS_SUCCESS
                 : STATUS_ACCESS_VIOLATION;
    }
  }
  return STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI kmt_open_adapter_from_luid_internal(PVOID arg)
{
  return kmt_open_adapter_from_luid_impl(arg, FALSE);
}

NTSTATUS NTAPI NtGdiDdDDIOpenAdapterFromLuid(PVOID user)
{
  return kmt_open_adapter_from_luid_impl(user, TRUE);
}

#define COMPUTE_ARRIVAL L"#{1024e4c9-47c9-48d3-b4a8-f9df78523b53}"
#define DISPLAY_ARRIVAL L"#{1ca05180-a699-450a-9a0c-de4fbe3ddd89}"
#define NAME_CHARS 256

/* whether the instance name, \ written #, starts with text, ignoring case. */
static BOOLEAN instance_starts(PCWSTR instance, ULONG chars, PCWSTR text)
{
    ULONG n = (ULONG)wcslen(text);
    if (chars < n)
        return FALSE;
    for (ULONG i = 0; i < n; i++) {
        WCHAR a = instance[i] == L'#' ? L'\\' : instance[i];
        if (RtlUpcaseUnicodeChar(a) != RtlUpcaseUnicodeChar(text[i]))
            return FALSE;
    }
    return TRUE;
}

/* whether the slot, device << 3 | function, ends the instance or follows its last & as pci.sys and the host write it. */
static BOOLEAN instance_slot(PCWSTR instance, ULONG chars, ULONG slot)
{
    WCHAR hex[3];
    _snwprintf(hex, RTL_NUMBER_OF(hex), L"%02X", slot & 0xFF);
    ULONG amp = chars;
    while (amp && instance[amp - 1] != L'&')
        amp--;
    return (chars >= 2 && !_wcsnicmp(instance + chars - 2, hex, 2)) ||
           (amp && chars - amp >= 2 && !_wcsnicmp(instance + amp, hex, 2));
}

/*
 * the adapter the device of an instance runs: warp on the root device of the basic render driver, the basic display
 * adapter on the pci vga device when the host gives no gpu, else the gpu whose hardware id begins the instance.
 */
static LONG adapter_of_instance(PCWSTR instance, ULONG chars,
                                const KMT_ADAPTER *list, ULONG count)
{
  ULONG warp_luid = kmt_luid_warp();
  for (ULONG i = 0; i < count; i++) {
    if (list[i].Luid == warp_luid &&
        instance_starts(instance, chars, L"ROOT\\BasicRender\\"))
      return (LONG)i;
  }
  if (!instance_starts(instance, chars, L"PCI\\"))
    return -1;
  if (!HalBootInfo->gpu_count)
    return list[0].Luid == kmt_luid_basic() ? 0 : -1;
  ULONG order[MIME_BOOT_GPUS];
  ULONG gpu_n = canonical_gpu_order(order);
  LONG found = -1;
  ULONG matches = 0;
  for (ULONG i = 0; i < gpu_n; i++) {
    const MimeBootGpu *gpu = &HalBootInfo->gpus[order[i]];
    WCHAR id[64];
    _snwprintf(id, RTL_NUMBER_OF(id),
               L"PCI\\VEN_%04X&DEV_%04X&SUBSYS_%08X&REV_%02X\\",
               gpu->vendor, gpu->device, gpu->subsystem, gpu->revision & 0xFF);
    if (!instance_starts(instance, chars, id))
      continue;
    if (!matches++ || instance_slot(instance, chars, gpu->slot))
      found = (LONG)i;
  }
  if (found >= 0) {
    ULONG target_luid = kmt_luid_gpu((ULONG)found);
    for (ULONG i = 0; i < count; i++) {
      if (list[i].Luid == target_luid)
        return (LONG)i;
    }
  }
  return -1;
}

/* the handle at 8 and the luid at 12 of D3DKMT_OPENADAPTERFROMDEVICENAME, written one after the other as dxgkrnl does. */
static NTSTATUS write_open(PVOID user, const UINT *adapter, const LUID *luid)
{
    NTSTATUS status = MimeCopyToUser((PUCHAR)user + 8, adapter, sizeof(*adapter));
    return NT_SUCCESS(status) ? MimeCopyToUser((PUCHAR)user + 12, luid, sizeof(*luid)) : status;
}

/*
 * D3DKMTOpenAdapterFromDeviceName, as DxgkOpenAdapterFromDeviceName of dxgkrnl answers it: a name of at most 255
 * characters, \\?\ taken as \??\, that is the compute or display arrival interface of an adapter, ignoring case, opens
 * that adapter. any other name is STATUS_INVALID_PARAMETER with the request left as it was; an empty one passes, as it
 * equals the partition interfaces no adapter here has, and fails to open with both outputs zeroed. measured on windows.
 */
NTSTATUS NTAPI NtGdiDdDDIOpenAdapterFromDeviceName(PVOID user)
{
    struct {
        PCWSTR DeviceName;
        UINT Adapter;
        LUID AdapterLuid;
    } open;
    WCHAR name[NAME_CHARS];
    if (!NT_SUCCESS(MimeCopyFromUser(&open, user, sizeof(open))) || !open.DeviceName)
        return STATUS_INVALID_PARAMETER;
    ULONG chars = 0;
    for (;; chars++) {
        if (chars == NAME_CHARS - 1 || !NT_SUCCESS(MimeCopyFromUser(&name[chars], open.DeviceName + chars, sizeof(WCHAR))))
            return STATUS_INVALID_PARAMETER;
        if (!name[chars])
            break;
    }
    if (!chars) {
        open.Adapter = 0;
        open.AdapterLuid = (LUID){};
        write_open(user, &open.Adapter, &open.AdapterLuid);
        return STATUS_OBJECT_PATH_SYNTAX_BAD;
    }
    if (chars > 1 && name[1] == L'\\')
        name[1] = L'?';
    static const WCHAR prefix[] = L"\\??\\";
    ULONG suffix = RTL_NUMBER_OF(COMPUTE_ARRIVAL) - 1, start = RTL_NUMBER_OF(prefix) - 1;
    if (chars <= start + suffix || _wcsnicmp(name, prefix, start) ||
        (_wcsicmp(name + chars - suffix, COMPUTE_ARRIVAL) && _wcsicmp(name + chars - suffix, DISPLAY_ARRIVAL)))
        return STATUS_INVALID_PARAMETER;
    KMT_ADAPTER list[KMT_ADAPTERS];
    ULONG count = adapters(list);
    LONG index = adapter_of_instance(name + start, chars - start - suffix, list, count);
    if (index < 0)
        return STATUS_INVALID_PARAMETER;
    /* the interface must be one the device tree registered: its link leads to the device. */
    UNICODE_STRING link = {(USHORT)(chars * sizeof(WCHAR)), (USHORT)(chars * sizeof(WCHAR)), name};
    PVOID device;
    if (!NT_SUCCESS(ObReferenceObjectByName(&link, OBJ_CASE_INSENSITIVE, nullptr, 0, nullptr, KernelMode, nullptr,
                                            &device)))
        return STATUS_INVALID_PARAMETER;
    ObDereferenceObject(device);
    open.Adapter = handle_of((ULONG)index);
    open.AdapterLuid = (LUID){list[index].Luid, 0};
    return write_open(user, &open.Adapter, &open.AdapterLuid);
}

static NTSTATUS NTAPI kmt_close_adapter_impl(const UINT *arg, BOOLEAN user_mode)
{
  UINT handle;
  KMT_ADAPTER a;
  if (!arg)
    return STATUS_INVALID_PARAMETER;
  if (!NT_SUCCESS(kmt_copy_in(&handle, arg, sizeof(handle), user_mode)))
    return STATUS_ACCESS_VIOLATION;
  return lookup(handle, &a) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI kmt_close_adapter_internal(const UINT *arg)
{
  return kmt_close_adapter_impl(arg, FALSE);
}

NTSTATUS NTAPI NtGdiDdDDICloseAdapter(const UINT *user)
{
  return kmt_close_adapter_impl(user, TRUE);
}

/*
 * D3DKMTIsFeatureEnabled, as dxgkrnl answers it on a desktop with no overrides: {adapter, feature, result}, of
 * which only the result is written. the top four bits of a feature are its category. adapter 0 asks the features of
 * the system, and a feature known only to adapters is a wrong parameter then. an adapter answers like a driver with
 * none of the feature interface, hardware scheduling or a flip queue. a feature nobody knows is 0, and no error.
 */
#define FEATURE_KNOWN 0x00020000u        /* the feature exists. */
#define FEATURE_ON 0x00130001u           /* known, supported and enabled, version 1. */
#define FEATURE_DRIVER_ON 0x001F0001u    /* the same, and the driver supports it on this configuration. */
#define FEATURE_SUPPORTED 0x00120000u    /* known and supported, not enabled. */
#define FEATURE_ADAPTER_ONLY 0xFFFFFFFFu /* known to adapters alone: a wrong parameter for the system. */

static const ULONG g_driver_features[50] = {
  [0 ... 2] = FEATURE_KNOWN,
  [3] = FEATURE_DRIVER_ON,
  [4] = FEATURE_KNOWN,
  [5] = FEATURE_DRIVER_ON,
  [6 ... 33] = FEATURE_KNOWN,
  [34 ... 36] = FEATURE_ON,
  [37 ... 49] = FEATURE_KNOWN,
};
static const ULONG g_os_features[10] = {FEATURE_ON,        FEATURE_KNOWN, FEATURE_KNOWN, FEATURE_ON,    FEATURE_SUPPORTED,
                                        FEATURE_ON,        FEATURE_ON,    FEATURE_KNOWN, FEATURE_KNOWN, FEATURE_KNOWN};
static const ULONG g_os2_features[3] = {FEATURE_ON, FEATURE_ON, FEATURE_ON};
/* the test features: 0 to 7 follow their defaults and those they depend on, the others are shaped by test settings. */
static const ULONG g_test_features[19] = {
    FEATURE_ON, FEATURE_SUPPORTED, FEATURE_ON, FEATURE_SUPPORTED, FEATURE_ON, FEATURE_SUPPORTED, FEATURE_ON, FEATURE_SUPPORTED,
    [8 ... 17] = FEATURE_KNOWN, [18] = FEATURE_SUPPORTED};

static ULONG feature_answer(UINT id, BOOLEAN adapter)
{
    UINT index = id & 0x0FFFFFFF;
    switch (id >> 28) {
    case 0:
        if (index >= RTL_NUMBER_OF(g_driver_features))
            return 0;
        return adapter || index == 36 ? g_driver_features[index] : FEATURE_ADAPTER_ONLY;
    case 1:
        return index < RTL_NUMBER_OF(g_os_features) ? g_os_features[index] : 0;
    case 2:
        if (index >= RTL_NUMBER_OF(g_os2_features))
            return 0;
        return adapter || index == 2 ? g_os2_features[index] : FEATURE_ADAPTER_ONLY;
    case 3:
        if (index >= RTL_NUMBER_OF(g_test_features))
            return 0;
        return adapter || index == 18 ? g_test_features[index] : FEATURE_ADAPTER_ONLY;
    default:
        return 0;
    }
}

NTSTATUS NTAPI NtDxgkIsFeatureEnabled(UINT *user)
{
    UINT in[3];
    KMT_ADAPTER a;
    if (!NT_SUCCESS(MimeCopyFromUser(in, user, sizeof(in))))
        return STATUS_INVALID_PARAMETER;
    if (in[0] && !lookup(in[0], &a))
        return STATUS_INVALID_PARAMETER;
    ULONG result = feature_answer(in[1], in[0] != 0);
    if (result == FEATURE_ADAPTER_ONLY)
        return STATUS_INVALID_PARAMETER;
    return NT_SUCCESS(MimeCopyToUser(&user[2], &result, sizeof(result))) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS answer_q(UINT type, PVOID data, UINT size, const void *value,
                         UINT length, BOOLEAN user_mode)
{
  (void)type;
  if (size != length)
    return STATUS_INVALID_PARAMETER;
  return NT_SUCCESS(kmt_copy_out(data, value, length, user_mode))
             ? STATUS_SUCCESS
             : STATUS_ACCESS_VIOLATION;
}

static NTSTATUS answer(PVOID data, UINT size, const void *value, UINT length,
                       BOOLEAN user_mode)
{
  if (size != length)
    return STATUS_INVALID_PARAMETER;
  return NT_SUCCESS(kmt_copy_out(data, value, length, user_mode))
             ? STATUS_SUCCESS
             : STATUS_ACCESS_VIOLATION;
}

NTKERNELAPI NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTKERNELAPI NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length,
                                           PULONG returned);

#define REGISTRY_CHARS 260
#define REGISTRY_BYTES 518
#define REGISTRY_INFO_BYTES (4 * REGISTRY_CHARS * sizeof(WCHAR))

/* DpiReadPnpRegistryValue: a value of the adapter's driver key, whatever its type, cut to the room it has. */
static NTSTATUS registry_value(const KMT_ADAPTER *a, PCWSTR value, WCHAR *out)
{
    WCHAR path[160];
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    HANDLE key;
    if (a->Key < 0)
        return STATUS_OBJECT_NAME_NOT_FOUND;
    _snwprintf(path, RTL_NUMBER_OF(path) - 1,
               L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}\\%04d",
               (int)a->Key);
    path[RTL_NUMBER_OF(path) - 1] = 0;
    RtlInitUnicodeString(&name, path);
    InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    NTSTATUS status = ZwOpenKey(&key, KEY_QUERY_VALUE, &oa);
    if (!NT_SUCCESS(status))
        return status;
    struct {
        ULONG title, type, size;
        UCHAR data[REGISTRY_BYTES + 2];
    } info;
    ULONG got = 0;
    RtlInitUnicodeString(&name, value);
    status = ZwQueryValueKey(key, &name, 2, &info, sizeof(info), &got);
    ZwClose(key);
    if (!NT_SUCCESS(status) && status != STATUS_BUFFER_OVERFLOW)
        return status;
    memcpy(out, info.data, info.size < REGISTRY_BYTES ? info.size : REGISTRY_BYTES);
    return STATUS_SUCCESS;
}

/*
 * DpiQueryAdapterRegistryInfo of dxgkrnl: the adapter, bios, dac and chip strings of the driver key. a string
 * that is not there stays empty, and with none of them the answer is that nothing was found.
 */
static NTSTATUS registry_info(const KMT_ADAPTER *a, WCHAR *info)
{
    NTSTATUS first = registry_value(a, L"HardwareInformation.AdapterString", info);
    if (!NT_SUCCESS(first) && first != STATUS_OBJECT_NAME_NOT_FOUND)
        return first;
    NTSTATUS status = registry_value(a, L"HardwareInformation.BiosString", info + REGISTRY_CHARS);
    BOOLEAN found = NT_SUCCESS(status) || NT_SUCCESS(first);
    if (!NT_SUCCESS(status) && status != STATUS_OBJECT_NAME_NOT_FOUND)
        return status;
    status = registry_value(a, L"HardwareInformation.DacType", info + 2 * REGISTRY_CHARS);
    if (NT_SUCCESS(status))
        found = TRUE;
    else if (status != STATUS_OBJECT_NAME_NOT_FOUND)
        return status;
    status = registry_value(a, L"HardwareInformation.ChipType", info + 3 * REGISTRY_CHARS);
    return status == STATUS_OBJECT_NAME_NOT_FOUND && found ? STATUS_SUCCESS : status;
}

static BOOLEAN registry_umd_name(const KMT_ADAPTER *a, ULONG version,
                                 BOOLEAN wow64, WCHAR out[260])
{
  if (a->Key < 0)
    return FALSE;
  WCHAR path[160];
  _snwprintf(
      path, RTL_NUMBER_OF(path) - 1,
      L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\"
      L"{4d36e968-e325-11ce-bfc1-08002be10318}\\%04d",
      (int)a->Key);
  path[RTL_NUMBER_OF(path) - 1] = 0;
  UNICODE_STRING name;
  OBJECT_ATTRIBUTES oa;
  HANDLE key;
  RtlInitUnicodeString(&name, path);
  InitializeObjectAttributes(&oa, &name,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr,
                             nullptr);
  if (!NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &oa)))
    return FALSE;
  struct {
    ULONG title, type, size;
    WCHAR data[512];
  } info;
  ULONG got = 0;
  RtlInitUnicodeString(&name,
                       wow64 ? L"UserModeDriverNameWow"
                             : L"UserModeDriverName");
  NTSTATUS status = ZwQueryValueKey(key, &name, 2, &info, sizeof(info), &got);
  ZwClose(key);
  if (!NT_SUCCESS(status) ||
      (info.type != REG_MULTI_SZ && info.type != REG_SZ) ||
      info.size < sizeof(WCHAR))
    return FALSE;
  ULONG chars = info.size / sizeof(WCHAR);
  if (chars > RTL_NUMBER_OF(info.data))
    chars = RTL_NUMBER_OF(info.data);
  ULONG pos = 0;
  for (ULONG idx = 0; idx < version && pos < chars; idx++) {
    while (pos < chars && info.data[pos])
      pos++;
    if (pos < chars)
      pos++;
  }
  if (pos >= chars || !info.data[pos])
    return FALSE;
  ULONG len = 0;
  while (pos + len < chars && info.data[pos + len])
    len++;
  if (!len || len >= 260 ||
      (len == 2 && info.data[pos] == L'<' && info.data[pos + 1] == L'>'))
    return FALSE;
  memcpy(out, info.data + pos, len * sizeof(WCHAR));
  out[len] = 0;
  return TRUE;
}

static NTSTATUS engine_query(const KMT_ADAPTER *a, ULONG type, PVOID data,
                             UINT size, BOOLEAN user_mode);

static NTSTATUS query_adapter_info_impl(const KMT_QUERYADAPTERINFO *q_in,
                                        const KMT_ADAPTER *a_in,
                                        BOOLEAN user_mode);

static NTSTATUS NTAPI kmt_query_adapter_info_impl(
    const KMT_QUERYADAPTERINFO *arg, BOOLEAN user_mode, PVOID adapter)
{
  if (!arg || (adapter && user_mode))
    return STATUS_INVALID_PARAMETER;
  KMT_QUERYADAPTERINFO q;
  KMT_ADAPTER a;
  if (!NT_SUCCESS(kmt_copy_in(&q, arg, sizeof(q), user_mode)))
    return STATUS_ACCESS_VIOLATION;
  if (!q.Data || !q.Size)
    return STATUS_INVALID_PARAMETER;
  if (!lookup(q.Adapter, &a))
    return STATUS_INVALID_PARAMETER;
  return query_adapter_info_impl(&q, &a, user_mode);
}

NTSTATUS NTAPI NtGdiDdDDIQueryAdapterInfo(const KMT_QUERYADAPTERINFO *user)
{
  return kmt_query_adapter_info_impl(user, TRUE, nullptr);
}

static NTSTATUS query_adapter_info_impl(const KMT_QUERYADAPTERINFO *q_in,
                                        const KMT_ADAPTER *a_in,
                                        BOOLEAN user_mode)
{
    KMT_QUERYADAPTERINFO q = *q_in;
    KMT_ADAPTER a = *a_in;
    switch (q.Type) {
    case KMTQAITYPE_UMDRIVERPRIVATE: {
        if (!q.Data || !q.Size)
            return STATUS_INVALID_PARAMETER;
        UCHAR *zero = ExAllocatePool2(POOL_FLAG_PAGED, q.Size, 'KgxD');
        if (!zero)
            return STATUS_NO_MEMORY;
        memset(zero, 0, q.Size);
        NTSTATUS st = NT_SUCCESS(kmt_copy_out(q.Data, zero, q.Size, user_mode))
                          ? STATUS_SUCCESS
                          : STATUS_ACCESS_VIOLATION;
        ExFreePool(zero);
        return st;
    }
    case KMTQAITYPE_ADAPTERGUID:
    case KMTQAITYPE_ADAPTERGUID_RENDER:
    case KMTQAITYPE_ADAPTER_UNIQUE_GUID: {
        UCHAR b[16];
        memcpy(b, HalBootInfo->system_uuid, 16);
        ULONG mix[4] = {a.Vendor ^ (a.Device << 16), a.Luid ^ 0x9E3779B9u, a.Device ^ (a.Luid << 8),
                        a.Vendor ^ 0x85EBCA6Bu};
        for (ULONG i = 0; i < 4; i++) {
            ULONG w;
            memcpy(&w, b + i * 4, 4);
            w ^= mix[i];
            memcpy(b + i * 4, &w, 4);
        }
        b[6] = (UCHAR)((b[6] & 0x0Fu) | 0x40u);
        b[8] = (UCHAR)((b[8] & 0x3Fu) | 0x80u);
        return answer(q.Data, q.Size, b, sizeof(b), user_mode);
    }
    case KMTQAITYPE_FLIPQUEUEINFO: {
        ULONG fq[3] = {3, 0, 0};
        return answer(q.Data, q.Size, fq, sizeof(fq), user_mode);
    }
    case KMTQAITYPE_CURRENTDISPLAYMODE: {
        struct {
            UINT VidPnSourceId;
            UINT Width, Height, Format, IntegerRefreshRate, RefreshNum, RefreshDen;
            UINT ScanLineOrdering, Orientation, FixedOutput, Flags, Flags2;
        } dm = {};
        if (q.Size != sizeof(dm) ||
            !NT_SUCCESS(kmt_copy_in(&dm.VidPnSourceId, q.Data, sizeof(UINT),
                                    user_mode)))
            return STATUS_INVALID_PARAMETER;
        SURFACE *disp = GdiDisplayBitmap();
        MIME_MONITOR_INFO mon = {};
        BOOLEAN has_mon = MonitorGet(dm.VidPnSourceId, &mon);
        UINT w = has_mon && mon.Rect.right > mon.Rect.left ? (UINT)(mon.Rect.right - mon.Rect.left)
               : disp && disp->Width > 0                   ? (UINT)disp->Width
                                                           : (HalBootInfo->display.width ? HalBootInfo->display.width : 1920u);
        UINT h = has_mon && mon.Rect.bottom > mon.Rect.top ? (UINT)(mon.Rect.bottom - mon.Rect.top)
               : disp && disp->Height > 0                  ? (UINT)disp->Height
                                                           : (HalBootInfo->display.height ? HalBootInfo->display.height : 1080u);
        UINT hz = has_mon && mon.RefreshHz ? mon.RefreshHz : (W32Display.RefreshHz ? W32Display.RefreshHz : 60u);
        dm.Width = w;
        dm.Height = h;
        dm.Format = 21; /* D3DDDIFMT_A8R8G8B8 */
        dm.IntegerRefreshRate = hz;
        dm.RefreshNum = hz;
        dm.RefreshDen = 1;
        dm.ScanLineOrdering = 1;
        dm.Orientation = 1;
        dm.Flags = 1;
        return answer_q(q.Type, q.Data, q.Size, &dm, sizeof(dm), user_mode);
    }
    case KMTQAITYPE_VIRTUALADDRESSINFO: {
        ULONG va = 1; /* VirtualAddressSupported = 1 */
        return answer(q.Data, q.Size, &va, sizeof(va), user_mode);
    }
    case KMTQAITYPE_WDDM_1_2_CAPS: {
      /* Pixel graphics preemption and dispatch compute preemption. */
      ULONG caps[3] = {3u, 2u, 0u};
      return answer_q(q.Type, q.Data, q.Size, caps, sizeof(caps), user_mode);
    }
    case KMTQAITYPE_WDDM_1_3_CAPS: {
        ULONG caps = 0;
        return answer(q.Data, q.Size, &caps, sizeof(caps), user_mode);
    }
    case KMTQAITYPE_WDDM_2_0_CAPS: {
        /* Support64BitAtomics(0x1) | GpuMmuSupported(0x2) | SupportContextlessPresent(0x10) | SupportSurfaceless(0x20) */
        ULONG caps = 0x33u;
        return answer(q.Data, q.Size, &caps, sizeof(caps), user_mode);
    }
    case KMTQAITYPE_WDDM_2_7_CAPS:
    case KMTQAITYPE_WDDM_2_9_CAPS:
    case KMTQAITYPE_WDDM_3_1_CAPS:
    case KMTQAITYPE_WDDM_3_2_CAPS:
    case 76:
    case 77:
    case KMTQAITYPE_DRIVERCAPS_EXT:
    case KMTQAITYPE_OUTPUTDUPLCONTEXTSCOUNT:
    case KMTQAITYPE_DIRECTFLIP_SUPPORT:
    case KMTQAITYPE_MULTIPLANEOVERLAY_SUPPORT:
    case KMTQAITYPE_XBOX:
    case KMTQAITYPE_INDEPENDENTFLIP_SUPPORT:
    case KMTQAITYPE_MULTIPLANEOVERLAY_SECONDARY_SUPPORT:
    case KMTQAITYPE_INDEPENDENTFLIP_SECONDARY_SUPPORT:
    case KMTQAITYPE_PANELFITTER_SUPPORT:
    case KMTQAITYPE_MPO3DDI_SUPPORT:
    case KMTQAITYPE_HWDRM_SUPPORT:
    case KMTQAITYPE_MPOKERNELCAPS_SUPPORT:
    case KMTQAITYPE_MULTIPLANEOVERLAY_STRETCH_SUPPORT: {
        ULONG zero = 0;
        return answer_q(q.Type, q.Data, q.Size, &zero, sizeof(zero), user_mode);
    }
    case KMTQAITYPE_WDDM_3_0_CAPS: {
        if (q.Size == 1) {
            UCHAR z = 0;
            return answer_q(q.Type, q.Data, q.Size, &z, 1, user_mode);
        }
        ULONG zero = 0;
        return answer_q(q.Type, q.Data, q.Size, &zero, sizeof(zero), user_mode);
    }
    case KMTQAITYPE_HYBRID_DLIST_DLL_SUPPORT: {
        if (q.Size == 80) {
            UCHAR z[80] = {};
            return answer_q(q.Type, q.Data, q.Size, z, sizeof(z), user_mode);
        }
        ULONG zero = 0;
        return answer_q(q.Type, q.Data, q.Size, &zero, sizeof(zero), user_mode);
    }
    case KMTQAITYPE_MULTIPLANEOVERLAY_HUD_SUPPORT: {
        ULONG hud[3] = {0, 0, 0};
        return answer(q.Data, q.Size, hud, sizeof(hud), user_mode);
    }
    case KMTQAITYPE_CROSSADAPTERRESOURCE_SUPPORT: {
        ULONG tier[2] = {2, 0}; /* D3DKMT_CROSSADAPTERRESOURCE_SUPPORT_TIER_TEXTURE */
        return answer_q(q.Type, q.Data, q.Size, tier, sizeof(tier), user_mode);
    }
    case KMTQAITYPE_KMD_DRIVER_VERSION:
        return answer(q.Data, q.Size, &a.UmdVersion, sizeof(a.UmdVersion),
                      user_mode);
    case KMTQAITYPE_QUERY_GPUMMU_CAPS: {
        struct {
            UINT PhysicalAdapterIndex;
            UINT Flags;
            UINT VirtualAddressBitCount;
        } mmu = {};
        if (q.Size != sizeof(mmu) ||
            !NT_SUCCESS(kmt_copy_in(&mmu.PhysicalAdapterIndex, q.Data,
                                    sizeof(UINT), user_mode)))
            return STATUS_INVALID_PARAMETER;
        mmu.Flags = 0x7u; /* ReadOnlyMemorySupported | NoExecuteMemorySupported | CacheCoherentMemorySupported */
        mmu.VirtualAddressBitCount = 40;
        return answer(q.Data, q.Size, &mmu, sizeof(mmu), user_mode);
    }
    case KMTQAITYPE_GETSEGMENTGROUPSIZE: {
        struct {
            UINT PhysicalAdapterIndex;
            UINT _pad;
            ULONG64 LegacyDedicatedVideo;
            ULONG64 LegacyDedicatedSystem;
            ULONG64 LegacySharedSystem;
            ULONG64 LocalMemory;
            ULONG64 NonLocalMemory;
            ULONG64 NonBudgetMemory;
        } sg = {};
        if (q.Size != sizeof(sg) ||
            !NT_SUCCESS(kmt_copy_in(&sg.PhysicalAdapterIndex, q.Data,
                                    sizeof(UINT), user_mode)))
            return STATUS_INVALID_PARAMETER;
        ULONG64 phys_ram = HalBootInfo->phys_ram_size ? HalBootInfo->phys_ram_size : HalBootInfo->ram_size;
        ULONG64 shared = phys_ram / 2;
        BOOLEAN uma = a.Integrated || a.Vendor == 0x1414 || !a.Dedicated;
        sg.LegacyDedicatedVideo = a.Dedicated;
        sg.LegacySharedSystem = shared;
        sg.LocalMemory = uma ? shared : a.Dedicated;
        sg.NonLocalMemory = uma ? 0ull : shared;
        return answer(q.Data, q.Size, &sg, sizeof(sg), user_mode);
    }
    case KMTQAITYPE_ADAPTERTYPE:
    case KMTQAITYPE_ADAPTERTYPE_RENDER:
        return answer(q.Data, q.Size, &a.Type, sizeof(ULONG), user_mode);
    case KMTQAITYPE_ADAPTERADDRESS:
    case KMTQAITYPE_ADAPTERADDRESS_RENDER:
        return answer(q.Data, q.Size, a.Place, sizeof(a.Place), user_mode);
    case KMTQAITYPE_ADAPTERREGISTRYINFO: {
        if (q.Size != REGISTRY_INFO_BYTES || !q.Data)
            return STATUS_INVALID_PARAMETER;
        WCHAR *strings = ExAllocatePool2(POOL_FLAG_PAGED, REGISTRY_INFO_BYTES, 'KgxD');
        if (!strings)
            return STATUS_NO_MEMORY;
        NTSTATUS status = registry_info(&a, strings);
        if (NT_SUCCESS(status))
            status = answer(q.Data, q.Size, strings, REGISTRY_INFO_BYTES,
                            user_mode);
        ExFreePool(strings);
        return status;
    }
    case KMTQAITYPE_NODEMETADATA:
    case KMTQAITYPE_NODEPERFDATA:
    case KMTQAITYPE_ADAPTERPERFDATA:
        return engine_query(&a, q.Type, q.Data, q.Size, user_mode);
    case KMTQAITYPE_PHYSICALADAPTERCOUNT: {
        ULONG one = 1;
        return answer(q.Data, q.Size, &one, sizeof(one), user_mode);
    }
    case KMTQAITYPE_PHYSICALADAPTERDEVICEIDS: {
        ULONG ids[7];
        if (q.Size != sizeof(ids) ||
            !NT_SUCCESS(kmt_copy_in(ids, q.Data, sizeof(ULONG), user_mode)))
            return STATUS_INVALID_PARAMETER;
        if (ids[0])
            return STATUS_INVALID_PARAMETER;
        ids[1] = a.Vendor;
        ids[2] = a.Device;
        ids[3] = a.SubVendor;
        ids[4] = a.SubSystem;
        ids[5] = a.Revision;
        ids[6] = a.Bus;
        return answer(q.Data, q.Size, ids, sizeof(ids), user_mode);
    }
    case KMTQAITYPE_UMD_DRIVER_VERSION:
        return answer(q.Data, q.Size, &a.UmdVersion, sizeof(a.UmdVersion),
                      user_mode);
    case KMTQAITYPE_GETSEGMENTSIZE: {
        ULONG64 phys_ram = HalBootInfo->phys_ram_size ? HalBootInfo->phys_ram_size : HalBootInfo->ram_size;
        ULONG64 sizes[3] = {a.Dedicated, 0, phys_ram / 2};
        return answer(q.Data, q.Size, sizes, sizeof(sizes), user_mode);
    }
    case KMTQAITYPE_DRIVERVERSION:
    case KMTQAITYPE_DRIVERVERSION_RENDER: {
        ULONG version = q.Type == KMTQAITYPE_DRIVERVERSION_RENDER ? WDDM_3_2 : a.Wddm;
        return answer(q.Data, q.Size, &version, sizeof(version), user_mode);
    }
    case KMTQAITYPE_CHECKDRIVERUPDATESTATUS:
    case KMTQAITYPE_CHECKDRIVERUPDATESTATUS_RENDER: {
        ULONG none = 0;
        return answer(q.Data, q.Size, &none, sizeof(none), user_mode);
    }
    case KMTQAITYPE_DRIVER_DESCRIPTION: {
        WCHAR name[128] = {};
        if (q.Size < sizeof(name))
            return STATUS_INVALID_PARAMETER;
        wcscpy(name, (a.Type & ADAPTER_SOFTWARE) || a.Vendor == 0x1414 ? L"Microsoft Basic Render Driver" : a.Name);
        return NT_SUCCESS(kmt_copy_out(q.Data, name, sizeof(name), user_mode))
                   ? STATUS_SUCCESS
                   : STATUS_ACCESS_VIOLATION;
    }
    case KMTQAITYPE_UMDRIVERNAME: {
      struct {
        ULONG Version;
        WCHAR File[260];
      } umd;
      if (q.Size != sizeof(umd) ||
          !NT_SUCCESS(kmt_copy_in(&umd.Version, q.Data, sizeof(ULONG),
                                  user_mode)) ||
          umd.Version > 3)
        return STATUS_INVALID_PARAMETER;
      memset(umd.File, 0, sizeof(umd.File));
      BOOLEAN wow64 =
          PsGetProcessWow64Process(PsGetCurrentProcess()) != nullptr;
      if (!registry_umd_name(&a, umd.Version, wow64, umd.File)) {
        const WCHAR *name = (a.Key >= 0 && a.Vendor != 0x1414)
                                ? gpu_umd_name(a.Vendor, umd.Version, wow64)
                                : a.Umd;
        if (!name)
          return STATUS_INVALID_PARAMETER;
        wcscpy(umd.File, name);
      }
      return answer(q.Data, q.Size, &umd, sizeof(umd), user_mode);
    }
    default:
        /* as windows refuses a type an adapter has no answer for. */
        return STATUS_INVALID_PARAMETER;
    }
}

/*
 * D3DKMTQueryStatistics, as dxgkrnl and dxgmms2 answer it. the request is 0x328 bytes, the result the 0x308 at
 * +0x18, written back only on success. Mime has no video memory manager or scheduler, so every counter is 0 and only
 * the shape of each adapter shows. no process
 * creates a dxgkrnl device here, so the queries about a process on an adapter fail as they do on windows without one.
 */
#define QS_SIZE 0x328
#define QS_RESULT 0x18
#define QS_INPUT_OFFSET 0x320

enum {
    QS_ADAPTER, QS_PROCESS, QS_PROCESS_ADAPTER, QS_SEGMENT, QS_PROCESS_SEGMENT, QS_NODE, QS_PROCESS_NODE,
    QS_VIDPNSOURCE, QS_PROCESS_VIDPNSOURCE, QS_PROCESS_SEGMENT_GROUP, QS_PHYSICAL_ADAPTER, QS_ADAPTER2, QS_SEGMENT2,
    QS_PROCESS_ADAPTER2, QS_PROCESS_SEGMENT2, QS_PROCESS_SEGMENT_GROUP2, QS_SEGMENT_USAGE, QS_SEGMENT_GROUP_USAGE,
    QS_NODE2, QS_PROCESS_NODE2,
};

typedef struct KMT_SEGMENT {
    ULONG64 Size;       /* all ones for the system memory segment video memory management adds. */
    BOOLEAN Aperture;   /* an aperture or system memory segment. */
    ULONG Power;        /* PowerFlags. */
    ULONG Properties;   /* SegmentProperties: system memory, type, memory group, all cpu visible. */
} KMT_SEGMENT;

typedef struct KMT_SHAPE {
    ULONG Segments, Nodes, Sources, Groups;
    ULONG64 Group[2];
    BOOLEAN Driver; /* the driver answers the performance data queries. */
    BOOLEAN VSync;
    KMT_SEGMENT Segment[2];
} KMT_SHAPE;

/*
 * the basic render driver has one aperture segment the size of the memory, cpu visible, a 3d engine per processor and
 * one more, between 3 and 62, and no performance data; its memory group is half the memory. measured on windows 11. a
 * gpu has its local memory and the system memory group, and one engine: Mime submits on one queue. both get the system
 * memory segment of video memory management last.
 */
static void shape_of(const KMT_ADAPTER *a, KMT_SHAPE *s)
{
    memset(s, 0, sizeof(*s));
    ULONG64 phys_ram = HalBootInfo->phys_ram_size ? HalBootInfo->phys_ram_size : HalBootInfo->ram_size;
    s->Sources = 1;
    s->Segments = 2;
    if (a->Vendor == 0x1414) {
        ULONG nodes = HalBootInfo->cpu_count + 1;
        s->Nodes = nodes < 3 ? 3 : nodes > 62 ? 62 : nodes;
        s->Groups = 1;
        s->Group[0] = phys_ram / 2;
        s->Segment[0] = (KMT_SEGMENT){phys_ram, TRUE, 0, 0x101};
        s->Segment[1] = (KMT_SEGMENT){~0ull, TRUE, 3, 0x109};
        return;
    }
    s->Nodes = 1;
    s->Driver = TRUE;
    s->VSync = (a->Type & ADAPTER_DISPLAY) != 0;
    if (a->Integrated || !a->Dedicated) {
      s->Groups = 1;
      s->Group[0] = phys_ram / 2;
      s->Group[1] = 0;
      s->Segment[0] = (KMT_SEGMENT){phys_ram / 2, TRUE, 0, 0x101};
      s->Segment[1] = (KMT_SEGMENT){~0ull, TRUE, 3, 0x109};
    }
    else {
      s->Groups = 2;
      s->Group[0] = a->Dedicated;
      s->Group[1] = phys_ram / 2;
      s->Segment[0] = (KMT_SEGMENT){a->Dedicated, FALSE, 0, 1 << 2};
      s->Segment[1] = (KMT_SEGMENT){~0ull, TRUE, 3, 0x149};
    }
}

#define NODEMETADATA_SIZE 78
#define NODEPERFDATA_SIZE 56
#define ADAPTERPERFDATA_SIZE 64
#define ENGINE_3D 1

/*
 * what dxgkrnl tells of the engines: every node is a 3d engine named 3DNode and its number, under an io mmu,
 * where the driver names none. the frequencies, voltages, fan and temperature are the driver's: the basic drivers
 * have none and refuse, and a gpu's are zeros, Mime reads none of them from the host. an adapter that only displays
 * is answered by the basic render driver, as for the statistics. measured on windows 11 for the basic adapters.
 */
static NTSTATUS engine_query(const KMT_ADAPTER *a, ULONG type, PVOID data,
                             UINT size, BOOLEAN user_mode)
{
    KMT_ADAPTER list[KMT_ADAPTERS];
    KMT_SHAPE s;
    UCHAR in[NODEMETADATA_SIZE];
    UINT wanted = type == KMTQAITYPE_NODEMETADATA ? NODEMETADATA_SIZE
                  : type == KMTQAITYPE_NODEPERFDATA ? NODEPERFDATA_SIZE : ADAPTERPERFDATA_SIZE;
    if (size != wanted || !NT_SUCCESS(kmt_copy_in(in, data, wanted, user_mode)))
        return STATUS_INVALID_PARAMETER;
    if (!(a->Type & ADAPTER_RENDER))
        a = &list[adapters(list) - 1];
    shape_of(a, &s);
    ULONG first = *(ULONG *)in, second = *(ULONG *)(in + 4);
    switch (type) {
    case KMTQAITYPE_NODEMETADATA: {
        if (first >> 16 || first >= s.Nodes)
            return STATUS_INVALID_PARAMETER;
        memset(in + 4, 0, sizeof(in) - 4);
        *(ULONG *)(in + 4) = ENGINE_3D;
        WCHAR name[12];
        _snwprintf(name, RTL_NUMBER_OF(name), L"3DNode%02u", first);
        memcpy(in + 8, name, sizeof(L"3DNode00"));
        in[76] = TRUE;
        in[77] = TRUE;
        break;
    }
    case KMTQAITYPE_NODEPERFDATA: {
      if (!s.Driver || first >= s.Nodes || second)
        return STATUS_INVALID_PARAMETER;
      memset(in + 8, 0, wanted - 8);
      BOOLEAN igpu = a->Integrated;
      ULONG seed = (a->Vendor ^ a->Device) & 0xFFu;
      ULONG64 freq = igpu
        ? (850000000ull + (ULONG64)(seed % 6u) * 50000000ull)
        : (1725000000ull + (ULONG64)(seed % 6u) * 45000000ull);
      ULONG64 max_freq = igpu
        ? (1450000000ull + (ULONG64)(seed % 6u) * 50000000ull)
        : (2400000000ull + (ULONG64)(seed % 6u) * 50000000ull);
      ULONG64 max_oc = max_freq + 150000000ull;
      ULONG volt = igpu ? 760u : 850u;
      ULONG vmax = igpu ? 1000u : 1085u;
      ULONG vmax_oc = vmax + 50u;
      ULONG64 lat = 1000ull;
      memcpy(in + 8, &freq, sizeof(freq));
      memcpy(in + 16, &max_freq, sizeof(max_freq));
      memcpy(in + 24, &max_oc, sizeof(max_oc));
      memcpy(in + 32, &volt, sizeof(volt));
      memcpy(in + 36, &vmax, sizeof(vmax));
      memcpy(in + 40, &vmax_oc, sizeof(vmax_oc));
      memcpy(in + 48, &lat, sizeof(lat));
      break;
    }
    default: {
      if (!s.Driver || first)
        return STATUS_INVALID_PARAMETER;
      memset(in + 4, 0, wanted - 4);
      BOOLEAN igpu = a->Integrated;
      ULONG seed = (a->Vendor ^ a->Device) & 0xFFu;
      ULONG64 mem_freq = igpu ? 2400000000ull : 9000000000ull;
      ULONG64 mem_max = igpu ? 3200000000ull : 10500000000ull;
      ULONG64 mem_oc = igpu ? 3400000000ull : 11000000000ull;
      ULONG64 mem_bw = igpu ? 51200000000ull : 384000000000ull;
      ULONG64 pcie_bw = igpu ? 15754000000ull : 31508000000ull;
      ULONG fan = igpu ? 0u : (1120u + (seed % 7u) * 35u);
      ULONG power = igpu ? 120u : 185u;
      ULONG temp = (igpu ? 410u : 440u) + (seed % 5u) * 10u;
      memcpy(in + 8, &mem_freq, sizeof(mem_freq));
      memcpy(in + 16, &mem_max, sizeof(mem_max));
      memcpy(in + 24, &mem_oc, sizeof(mem_oc));
      memcpy(in + 32, &mem_bw, sizeof(mem_bw));
      memcpy(in + 40, &pcie_bw, sizeof(pcie_bw));
      memcpy(in + 48, &fan, sizeof(fan));
      memcpy(in + 52, &power, sizeof(power));
      memcpy(in + 56, &temp, sizeof(temp));
      in[60] = 0;
      break;
    }
    }
    return answer(data, size, in, wanted, user_mode);
}

static const KMT_ADAPTER *adapter_by_luid(const KMT_ADAPTER *list, ULONG count, LUID luid)
{
    for (ULONG i = 0; i < count; i++)
        if (!luid.HighPart && luid.LowPart == list[i].Luid)
            return &list[i];
    return nullptr;
}

static NTSTATUS query_statistics(const UCHAR *in, const KMT_ADAPTER *a, PUCHAR out)
{
    KMT_SHAPE s;
    shape_of(a, &s);
    ULONG type = *(const ULONG *)in;
    ULONG id = *(const ULONG *)(in + QS_INPUT_OFFSET);
    USHORT physical = *(const USHORT *)(in + QS_INPUT_OFFSET), second = *(const USHORT *)(in + QS_INPUT_OFFSET + 2);
    switch (type) {
    case QS_ADAPTER:
    case QS_ADAPTER2:
        if (type == QS_ADAPTER2 && physical)
            return STATUS_INVALID_PARAMETER;
        *(ULONG *)(out + 0) = s.Segments;
        *(ULONG *)(out + 4) = s.Nodes;
        *(ULONG *)(out + 8) = s.Sources;
        *(ULONG *)(out + 12) = s.VSync;
        *(ULONG *)(out + 712) = s.Groups;
        return STATUS_SUCCESS;
    case QS_PROCESS:
        *(ULONG *)(out + 0) = s.Nodes;
        *(ULONG *)(out + 4) = s.Sources;
        return STATUS_SUCCESS;
    case QS_SEGMENT:
    case QS_SEGMENT2:
    case QS_SEGMENT_USAGE: {
        ULONG segment = type == QS_SEGMENT ? id : second;
        if ((type != QS_SEGMENT && physical) || segment >= s.Segments)
            return STATUS_INVALID_PARAMETER;
        const KMT_SEGMENT *g = &s.Segment[segment];
        if (type == QS_SEGMENT_USAGE) {
            *(ULONG64 *)(out + 8) = g->Size;
            return STATUS_SUCCESS;
        }
        *(ULONG64 *)(out + 0) = g->Size;
        *(ULONG *)(out + 40) = g->Aperture;
        *(ULONG64 *)(out + 96) = g->Power;
        *(ULONG64 *)(out + 104) = g->Properties;
        return STATUS_SUCCESS;
    }
    case QS_SEGMENT_GROUP_USAGE: {
        if (physical || second > 1)
            return STATUS_INVALID_PARAMETER;
        *(ULONG64 *)(out + 8) = s.Group[second];
        return STATUS_SUCCESS;
    }
    case QS_NODE:
    case QS_NODE2:
        if ((type == QS_NODE2 && physical) || (type == QS_NODE ? id : second) >= s.Nodes)
            return STATUS_INVALID_PARAMETER;
        /* the driver's frequencies and voltages follow the counters: a driver without them fails the query. */
        return s.Driver ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
    case QS_VIDPNSOURCE:
        if (id >= s.Sources)
            return STATUS_INVALID_PARAMETER;
        *(ULONG *)(out + 16) = s.VSync;
        return STATUS_SUCCESS;
    case QS_PHYSICAL_ADAPTER:
        if (a->Wddm < 2400)
            return STATUS_NOT_IMPLEMENTED;
        if (id || !s.Driver)
            return STATUS_INVALID_PARAMETER;
        return STATUS_SUCCESS;
    default:
        /* the process ones need a device of the process on the adapter, and other types are unknown. */
        return STATUS_INVALID_PARAMETER;
    }
}

static NTSTATUS NTAPI kmt_query_statistics_internal(PVOID arg,
                                                    BOOLEAN user_mode)
{
  UCHAR request[QS_SIZE];
  if (!arg ||
      !NT_SUCCESS(kmt_copy_in(request, arg, sizeof(request), user_mode)))
    return STATUS_INVALID_PARAMETER;
  UCHAR result[QS_INPUT_OFFSET - QS_RESULT];
  memset(result, 0, sizeof(result));
  KMT_ADAPTER list[KMT_ADAPTERS];
  ULONG count = adapters(list);
  LUID luid;
  memcpy(&luid, request + 4, sizeof(luid));
  const KMT_ADAPTER *a = adapter_by_luid(list, count, luid);
  if (!a)
    return STATUS_INVALID_PARAMETER;
  HANDLE process = *(HANDLE *)(request + 0x10);
  if (process) {
    PEPROCESS target;
    KPROCESSOR_MODE mode = user_mode ? UserMode : KernelMode;
    if (!NT_SUCCESS(ObReferenceObjectByHandle(
            process, PROCESS_QUERY_INFORMATION, PsProcessType, mode,
            (PVOID *)&target, nullptr)))
      return STATUS_INVALID_PARAMETER;
    BOOLEAN exiting = PsGetProcessExitStatus(target) != STATUS_PENDING;
    ObDereferenceObject(target);
    if (exiting)
      return STATUS_INVALID_PARAMETER;
  }
  if (!(a->Type & ADAPTER_RENDER))
    a = &list[count - 1];
  NTSTATUS status = query_statistics(request, a, result);
  if (!NT_SUCCESS(status))
    return status;
  return NT_SUCCESS(kmt_copy_out((PUCHAR)arg + QS_RESULT, result,
                                 sizeof(result), user_mode))
             ? STATUS_SUCCESS
             : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI NtGdiDdDDIQueryStatistics(PVOID user)
{
  return kmt_query_statistics_internal(user, TRUE);
}

static const MIME_SYSIMAGE_CALL g_dxgkrnl_calls[] = {
  {"dxgkrnl.sys", "NtGdiDdDDIEnumAdapters", NtGdiDdDDIEnumAdapters,
   NtGdiDdDDIEnumAdapters},
  {"dxgkrnl.sys", "NtGdiDdDDIEnumAdapters2", NtGdiDdDDIEnumAdapters2,
   kmt_enum_adapters2_impl},
  {"dxgkrnl.sys", "NtDxgkEnumAdapters3", NtDxgkEnumAdapters3,
   kmt_enum_adapters3_impl},
  {"dxgkrnl.sys", "NtGdiDdDDIQueryAdapterInfo", NtGdiDdDDIQueryAdapterInfo,
   kmt_query_adapter_info_impl},
  {"dxgkrnl.sys", "NtGdiDdDDICloseAdapter", NtGdiDdDDICloseAdapter,
   kmt_close_adapter_impl},
  {"dxgkrnl.sys", "DxgkCloseAdapterInternal", kmt_close_adapter_internal,
   kmt_close_adapter_impl},
  {"dxgkrnl.sys", "NtGdiDdDDIOpenAdapterFromLuid",
   NtGdiDdDDIOpenAdapterFromLuid, kmt_open_adapter_from_luid_impl},
  {"dxgkrnl.sys", "DxgkOpenAdapterFromLuidInternal",
   kmt_open_adapter_from_luid_internal, kmt_open_adapter_from_luid_impl},
  {"dxgkrnl.sys", "NtGdiDdDDIQueryStatistics", NtGdiDdDDIQueryStatistics,
   kmt_query_statistics_internal},
  {"dxgkrnl.sys", "NtGdiDdDDIOpenAdapterFromDeviceName",
   NtGdiDdDDIOpenAdapterFromDeviceName, nullptr},
  {"dxgkrnl.sys", "NtDxgkIsFeatureEnabled", NtDxgkIsFeatureEnabled, nullptr},
};

const MIME_SYSIMAGE_CALL *KmtSystemImageCalls(ULONG *count)
{
  if (count)
    *count = RTL_NUMBER_OF(g_dxgkrnl_calls);
  return g_dxgkrnl_calls;
}
