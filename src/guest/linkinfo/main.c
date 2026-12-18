#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define LINKINFO_FLAG_VOLUME_ID_AND_LOCAL_BASE_PATH 0x00000001u

typedef struct LINKINFO_HDR {
  DWORD Size;
  DWORD HeaderSize;
  DWORD Flags;
  DWORD VolumeIdOffset;
  DWORD LocalBasePathOffset;
  DWORD CommonNetRelLinkOffset;
  DWORD CommonPathSuffixOffset;
  DWORD LocalBasePathOffsetUnicode;
  DWORD CommonPathSuffixOffsetUnicode;
} LINKINFO_HDR;

typedef struct LINKINFO_VOLID {
  DWORD Size;
  DWORD DriveType;
  DWORD DriveSerialNumber;
  DWORD VolumeLabelOffset;
} LINKINFO_VOLID;

static SIZE_T li_wlen(const WCHAR *s) {
  SIZE_T n = 0;
  while (s[n]) {
    n++;
  }
  return n;
}

__declspec(dllexport) BOOL WINAPI IsValidLinkInfo(const void *link_info) {
  if (!link_info) {
    return FALSE;
  }
  const LINKINFO_HDR *hdr = (const LINKINFO_HDR *)link_info;
  if (hdr->HeaderSize < 0x1Cu || hdr->Size < hdr->HeaderSize) {
    return FALSE;
  }
  if (hdr->CommonPathSuffixOffset >= hdr->Size) {
    return FALSE;
  }
  if (hdr->Flags & LINKINFO_FLAG_VOLUME_ID_AND_LOCAL_BASE_PATH) {
    if (hdr->VolumeIdOffset < hdr->HeaderSize ||
        hdr->VolumeIdOffset + sizeof(LINKINFO_VOLID) > hdr->Size) {
      return FALSE;
    }
    if (hdr->LocalBasePathOffset < hdr->HeaderSize ||
        hdr->LocalBasePathOffset >= hdr->Size) {
      return FALSE;
    }
  }
  return TRUE;
}

__declspec(dllexport) BOOL WINAPI CreateLinkInfoW(
    PCWSTR path, void **out_link_info) {
  if (!path || !out_link_info) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  *out_link_info = NULL;

  SIZE_T wlen = li_wlen(path);
  CHAR ansi_stack[MAX_PATH * 2];
  int alen = WideCharToMultiByte(CP_ACP, 0, path, (int)(wlen + 1u),
                                 ansi_stack, (int)sizeof(ansi_stack),
                                 NULL, NULL);
  if (alen <= 0) {
    ansi_stack[0] = 0;
    alen = 1;
  }

  DWORD hdr_size = sizeof(LINKINFO_HDR);
  DWORD vol_size = sizeof(LINKINFO_VOLID) + 1u;
  DWORD vol_off = hdr_size;
  DWORD local_off = vol_off + vol_size;
  DWORD suffix_off = local_off + (DWORD)alen;
  DWORD local_w_off = (suffix_off + 2u) & ~1u;
  DWORD wbytes = (DWORD)((wlen + 1u) * sizeof(WCHAR));
  DWORD suffix_w_off = local_w_off + wbytes;
  DWORD total = suffix_w_off + sizeof(WCHAR);

  BYTE *buf = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
  if (!buf) {
    SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return FALSE;
  }

  LINKINFO_HDR *hdr = (LINKINFO_HDR *)buf;
  hdr->Size = total;
  hdr->HeaderSize = hdr_size;
  hdr->Flags = LINKINFO_FLAG_VOLUME_ID_AND_LOCAL_BASE_PATH;
  hdr->VolumeIdOffset = vol_off;
  hdr->LocalBasePathOffset = local_off;
  hdr->CommonNetRelLinkOffset = 0;
  hdr->CommonPathSuffixOffset = suffix_off;
  hdr->LocalBasePathOffsetUnicode = local_w_off;
  hdr->CommonPathSuffixOffsetUnicode = suffix_w_off;

  LINKINFO_VOLID *vid = (LINKINFO_VOLID *)(buf + vol_off);
  vid->Size = vol_size;
  vid->DriveType = 3u;
  vid->DriveSerialNumber = 0;
  vid->VolumeLabelOffset = sizeof(LINKINFO_VOLID);

  if (wlen >= 3u && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) {
    WCHAR root[4] = { path[0], L':', L'\\', 0 };
    DWORD serial = 0;
    vid->DriveType = GetDriveTypeW(root);
    if (GetVolumeInformationW(root, NULL, 0, &serial, NULL, NULL, NULL, 0)) {
      vid->DriveSerialNumber = serial;
    }
  }

  memcpy(buf + local_off, ansi_stack, (SIZE_T)alen);
  buf[suffix_off] = 0;
  memcpy(buf + local_w_off, path, wbytes);
  *(WCHAR *)(buf + suffix_w_off) = 0;

  *out_link_info = buf;
  return TRUE;
}

__declspec(dllexport) void WINAPI DestroyLinkInfo(void *link_info) {
  if (!link_info) {
    return;
  }
  HeapFree(GetProcessHeap(), 0, link_info);
}

__declspec(dllexport) BOOL WINAPI GetLinkInfoData(
    const void *link_info, DWORD data_type, const void **out_data) {
  if (!IsValidLinkInfo(link_info) || !out_data) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  *out_data = NULL;

  const BYTE *base = (const BYTE *)link_info;
  const LINKINFO_HDR *hdr = (const LINKINFO_HDR *)link_info;
  const LINKINFO_VOLID *vid =
      (hdr->Flags & LINKINFO_FLAG_VOLUME_ID_AND_LOCAL_BASE_PATH)
          ? (const LINKINFO_VOLID *)(base + hdr->VolumeIdOffset)
          : NULL;

  switch (data_type) {
    case 0:
      if (!vid) {
        return FALSE;
      }
      *out_data = &vid->DriveType;
      return TRUE;
    case 1:
      if (!vid) {
        return FALSE;
      }
      *out_data = &vid->DriveSerialNumber;
      return TRUE;
    case 2:
      if (!vid || hdr->VolumeIdOffset + vid->VolumeLabelOffset >= hdr->Size) {
        return FALSE;
      }
      *out_data = base + hdr->VolumeIdOffset + vid->VolumeLabelOffset;
      return TRUE;
    case 3:
      if (!(hdr->Flags & LINKINFO_FLAG_VOLUME_ID_AND_LOCAL_BASE_PATH)) {
        return FALSE;
      }
      *out_data = base + hdr->LocalBasePathOffset;
      return TRUE;
    case 6:
      *out_data = base + hdr->CommonPathSuffixOffset;
      return TRUE;
    case 9:
      if (hdr->HeaderSize >= sizeof(LINKINFO_HDR) &&
          hdr->LocalBasePathOffsetUnicode > 0 &&
          hdr->LocalBasePathOffsetUnicode < hdr->Size) {
        *out_data = base + hdr->LocalBasePathOffsetUnicode;
        return TRUE;
      }
      return FALSE;
    case 10:
      if (hdr->HeaderSize >= sizeof(LINKINFO_HDR) &&
          hdr->CommonPathSuffixOffsetUnicode > 0 &&
          hdr->CommonPathSuffixOffsetUnicode < hdr->Size) {
        *out_data = base + hdr->CommonPathSuffixOffsetUnicode;
        return TRUE;
      }
      return FALSE;
    default:
      SetLastError(ERROR_INVALID_PARAMETER);
      return FALSE;
  }
}

__declspec(dllexport) BOOL WINAPI ResolveLinkInfoW(
    const void *link_info, PWSTR resolved_path, DWORD flags, HWND hwnd,
    DWORD *out_flags, void **out_updated_link_info) {
  (void)flags;
  (void)hwnd;

  if (!IsValidLinkInfo(link_info) || !resolved_path) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  if (out_flags) {
    *out_flags = 0;
  }
  if (out_updated_link_info) {
    *out_updated_link_info = NULL;
  }

  const WCHAR *wpath = NULL;
  if (GetLinkInfoData(link_info, 9u, (const void **)&wpath) && wpath) {
    SIZE_T len = li_wlen(wpath);
    if (len >= MAX_PATH) {
      len = MAX_PATH - 1u;
    }
    memcpy(resolved_path, wpath, len * sizeof(WCHAR));
    resolved_path[len] = 0;
  }
  else {
    const CHAR *apath = NULL;
    if (!GetLinkInfoData(link_info, 3u, (const void **)&apath) || !apath) {
      SetLastError(ERROR_FILE_NOT_FOUND);
      return FALSE;
    }
    int n = MultiByteToWideChar(CP_ACP, 0, apath, -1, resolved_path, MAX_PATH);
    if (n <= 0) {
      return FALSE;
    }
  }

  if (GetFileAttributesW(resolved_path) == INVALID_FILE_ATTRIBUTES) {
    SetLastError(ERROR_FILE_NOT_FOUND);
    return FALSE;
  }
  return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
