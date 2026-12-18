#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define VDISK_MAX_HANDLES 32u
#define VDISK_HANDLE_TAG 0x56440000u

typedef struct VDISK_STORAGE_TYPE {
  ULONG DeviceId;
  BYTE VendorId[16];
} VDISK_STORAGE_TYPE;

typedef struct VDISK_SLOT {
  BOOL InUse;
  BOOL Attached;
  HANDLE FileHandle;
  ULONG DeviceId;
  DWORD DriveIndex;
  DWORD Generation;
  WCHAR Path[MAX_PATH];
} VDISK_SLOT;

static SRWLOCK g_vdisk_lock = SRWLOCK_INIT;
static VDISK_SLOT g_vdisks[VDISK_MAX_HANDLES];

static BOOL vdisk_decode(HANDLE h, DWORD *out_idx) {
  ULONG_PTR v = (ULONG_PTR)h;
  if ((v & 0xFFFF0000u) != VDISK_HANDLE_TAG) {
    return FALSE;
  }
  DWORD idx = (DWORD)(v & 0xFFu);
  DWORD gen = (DWORD)((v >> 8) & 0xFFu);
  if (idx >= VDISK_MAX_HANDLES || !g_vdisks[idx].InUse ||
      (g_vdisks[idx].Generation & 0xFFu) != gen) {
    return FALSE;
  }
  *out_idx = idx;
  return TRUE;
}

static SIZE_T vdisk_wlen(const WCHAR *s) {
  SIZE_T n = 0;
  while (s[n]) {
    n++;
  }
  return n;
}

__declspec(dllexport) DWORD WINAPI OpenVirtualDisk(
    const VDISK_STORAGE_TYPE *virtual_storage_type, PCWSTR path,
    ULONG access_mask, ULONG flags, const void *parameters, PHANDLE handle) {
  (void)flags;
  (void)parameters;

  if (!virtual_storage_type || !path || !handle) {
    return ERROR_INVALID_PARAMETER;
  }
  *handle = INVALID_HANDLE_VALUE;

  DWORD desired = (access_mask & 0x00010000u) ? GENERIC_READ
                                              : (GENERIC_READ | GENERIC_WRITE);
  HANDLE fh = CreateFileW(path, desired, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  if (fh == INVALID_HANDLE_VALUE) {
    return GetLastError();
  }

  AcquireSRWLockExclusive(&g_vdisk_lock);
  DWORD slot = VDISK_MAX_HANDLES;
  for (DWORD i = 0; i < VDISK_MAX_HANDLES; i++) {
    if (!g_vdisks[i].InUse) {
      slot = i;
      break;
    }
  }
  if (slot == VDISK_MAX_HANDLES) {
    ReleaseSRWLockExclusive(&g_vdisk_lock);
    CloseHandle(fh);
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  g_vdisks[slot].InUse = TRUE;
  g_vdisks[slot].Attached = FALSE;
  g_vdisks[slot].FileHandle = fh;
  g_vdisks[slot].DeviceId = virtual_storage_type->DeviceId;
  g_vdisks[slot].DriveIndex = slot + 4u;
  g_vdisks[slot].Generation++;

  SIZE_T len = vdisk_wlen(path);
  if (len >= MAX_PATH) {
    len = MAX_PATH - 1u;
  }
  memcpy(g_vdisks[slot].Path, path, len * sizeof(WCHAR));
  g_vdisks[slot].Path[len] = 0;

  HANDLE vh = (HANDLE)(ULONG_PTR)(VDISK_HANDLE_TAG |
      ((g_vdisks[slot].Generation & 0xFFu) << 8) | (slot & 0xFFu));
  ReleaseSRWLockExclusive(&g_vdisk_lock);

  *handle = vh;
  return ERROR_SUCCESS;
}

__declspec(dllexport) DWORD WINAPI AttachVirtualDisk(
    HANDLE virtual_disk_handle, PVOID security_descriptor, ULONG flags,
    ULONG provider_specific_flags, const void *parameters,
    LPOVERLAPPED overlapped) {
  (void)security_descriptor;
  (void)flags;
  (void)provider_specific_flags;
  (void)parameters;
  (void)overlapped;

  if (!virtual_disk_handle || virtual_disk_handle == INVALID_HANDLE_VALUE) {
    return ERROR_INVALID_HANDLE;
  }

  AcquireSRWLockExclusive(&g_vdisk_lock);
  DWORD idx = 0;
  if (!vdisk_decode(virtual_disk_handle, &idx)) {
    ReleaseSRWLockExclusive(&g_vdisk_lock);
    return ERROR_INVALID_HANDLE;
  }
  g_vdisks[idx].Attached = TRUE;
  ReleaseSRWLockExclusive(&g_vdisk_lock);
  return ERROR_SUCCESS;
}

__declspec(dllexport) DWORD WINAPI DetachVirtualDisk(
    HANDLE virtual_disk_handle, ULONG flags, ULONG provider_specific_flags) {
  (void)flags;
  (void)provider_specific_flags;

  if (!virtual_disk_handle || virtual_disk_handle == INVALID_HANDLE_VALUE) {
    return ERROR_INVALID_HANDLE;
  }

  AcquireSRWLockExclusive(&g_vdisk_lock);
  DWORD idx = 0;
  if (!vdisk_decode(virtual_disk_handle, &idx)) {
    ReleaseSRWLockExclusive(&g_vdisk_lock);
    return ERROR_INVALID_HANDLE;
  }
  g_vdisks[idx].Attached = FALSE;
  if (g_vdisks[idx].FileHandle &&
      g_vdisks[idx].FileHandle != INVALID_HANDLE_VALUE) {
    CloseHandle(g_vdisks[idx].FileHandle);
    g_vdisks[idx].FileHandle = INVALID_HANDLE_VALUE;
  }
  g_vdisks[idx].InUse = FALSE;
  ReleaseSRWLockExclusive(&g_vdisk_lock);
  return ERROR_SUCCESS;
}

__declspec(dllexport) DWORD WINAPI GetVirtualDiskPhysicalPath(
    HANDLE virtual_disk_handle, PULONG disk_path_size_in_bytes,
    PWSTR disk_path) {
  if (!virtual_disk_handle || virtual_disk_handle == INVALID_HANDLE_VALUE ||
      !disk_path_size_in_bytes) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockShared(&g_vdisk_lock);
  DWORD idx = 0;
  if (!vdisk_decode(virtual_disk_handle, &idx)) {
    ReleaseSRWLockShared(&g_vdisk_lock);
    return ERROR_INVALID_HANDLE;
  }
  BOOL attached = g_vdisks[idx].Attached;
  ULONG dev_id = g_vdisks[idx].DeviceId;
  DWORD drv = g_vdisks[idx].DriveIndex;
  ReleaseSRWLockShared(&g_vdisk_lock);

  if (!attached) {
    return ERROR_DEV_NOT_EXIST;
  }

  WCHAR buf[64];
  const WCHAR *prefix = (dev_id == 1u)
      ? L"\\\\.\\CdRom" : L"\\\\.\\PhysicalDrive";
  SIZE_T plen = vdisk_wlen(prefix);
  memcpy(buf, prefix, plen * sizeof(WCHAR));
  if (drv >= 10u) {
    buf[plen++] = (WCHAR)(L'0' + (drv / 10u));
  }
  buf[plen++] = (WCHAR)(L'0' + (drv % 10u));
  buf[plen++] = 0;

  ULONG needed = (ULONG)(plen * sizeof(WCHAR));
  if (!disk_path || *disk_path_size_in_bytes < needed) {
    *disk_path_size_in_bytes = needed;
    return ERROR_INSUFFICIENT_BUFFER;
  }

  memcpy(disk_path, buf, needed);
  *disk_path_size_in_bytes = needed;
  return ERROR_SUCCESS;
}

__declspec(dllexport) DWORD WINAPI GetStorageDependencyInformation(
    HANDLE object_handle, ULONG flags, ULONG storage_dependency_info_size,
    void *storage_dependency_info, PULONG size_used) {
  (void)flags;

  if (!object_handle || object_handle == INVALID_HANDLE_VALUE ||
      !storage_dependency_info || storage_dependency_info_size < 8u) {
    return ERROR_INVALID_PARAMETER;
  }

  if (size_used) {
    *size_used = 8u;
  }
  DWORD *hdr = (DWORD *)storage_dependency_info;
  if (hdr[0] != 1u && hdr[0] != 2u) {
    return ERROR_INVALID_PARAMETER;
  }
  hdr[1] = 0;
  return 0xC03A0015u;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
