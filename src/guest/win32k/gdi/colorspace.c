/*
 * the logical color spaces of CreateColorSpace, which gdi32 builds its color management on: an object of type 9 with
 * the LOGCOLORSPACEW it was made of, and the stock one in srgb that every dc starts with, whose handle gdi32 reads at
 * 0x10 of the attributes. the kernel converts no colors, gdi32 does with mscms.
 */
#include "../win32k.h"

typedef struct COLOR_SPACE {
    GDI_OBJECT Header;
    LOGCOLORSPACEW Log;
    DWORD Flags; /* LOGCOLORSPACEEXW.dwFlags. */
} COLOR_SPACE;

static COLOR_SPACE *g_stock_space;

/* as windows 11 shows the stock one: srgb by its profile in the color directory, for images. */
GDI_OBJECT *ColorSpaceStock(void)
{
    if (g_stock_space)
        return &g_stock_space->Header;
    COLOR_SPACE *c = W32Alloc(sizeof(COLOR_SPACE));
    if (!c)
        return nullptr;
    memset(c, 0, sizeof(*c));
    /* LCS_SIGNATURE, version 0x400, LCS_sRGB, LCS_GM_IMAGES. */
    c->Log = (LOGCOLORSPACEW){0x50534F43, 0x400, sizeof(LOGCOLORSPACEW), 0x73524742, 4};
    static const WCHAR profile[] = L"C:\\WINDOWS\\system32\\spool\\drivers\\color\\sRGB Color Space Profile.icm";
    memcpy(c->Log.lcsFilename, profile, sizeof(profile));
    if (!GdiCreateHandle(&c->Header, GDI_TYPE_COLORSPACE)) {
        W32Free(c);
        return nullptr;
    }
    c->Header.Flags |= GDI_FLAG_STOCK;
    c->Header.OwnerPid = 0;
    GdiMakeStockHandle(&c->Header);
    g_stock_space = c;
    return &c->Header;
}

HANDLE NTAPI NtGdiCreateColorSpace(const void *user_log)
{
    struct {
        LOGCOLORSPACEW Log;
        DWORD Flags;
    } in;
    if (!user_log || !NT_SUCCESS(MimeCopyFromUser(&in, user_log, sizeof(in))))
        return nullptr;
    COLOR_SPACE *c = W32Alloc(sizeof(COLOR_SPACE));
    if (!c)
        return nullptr;
    memset(c, 0, sizeof(*c));
    c->Log = in.Log;
    c->Log.lcsFilename[MAX_PATH - 1] = 0;
    c->Flags = in.Flags;
    UserEnter();
    HANDLE h = GdiCreateHandle(&c->Header, GDI_TYPE_COLORSPACE);
    UserLeave();
    if (!h)
        W32Free(c);
    return h;
}

/* the stock one stays and answers TRUE, one selected into a dc is not deleted. */
BOOL NTAPI NtGdiDeleteColorSpace(HANDLE handle)
{
    UserEnter();
    GDI_OBJECT *o = GdiLookup(handle, GDI_TYPE_COLORSPACE);
    BOOL ok = o && !o->SelectCount;
    if (ok)
        GdiDeleteObject(o);
    UserLeave();
    return ok;
}

BOOL NTAPI NtGdiSetColorSpace(HDC hdc, HANDLE handle)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    GDI_OBJECT *o = GdiLookup(handle, GDI_TYPE_COLORSPACE);
    BOOL ok = dc && o;
    if (ok)
        DcSelectColorSpace(dc, o);
    UserLeave();
    return ok;
}

const LOGCOLORSPACEW *ColorSpaceLog(GDI_OBJECT *o)
{
    return &((COLOR_SPACE *)o)->Log;
}

#define MAX_COLOR_TRANSFORMS 128

typedef struct COLOR_TRANSFORM {
  HANDLE Handle;
  HANDLE OwnerPid;
  HDC Hdc;
  LOGCOLORSPACEW Log;
  ULONG SrcSize;
  ULONG DstSize;
  ULONG TargetSize;
} COLOR_TRANSFORM;

static COLOR_TRANSFORM g_xforms[MAX_COLOR_TRANSFORMS];
static ULONG g_xform_seq;

static COLOR_TRANSFORM *xform_find(HANDLE h)
{
  ULONG_PTR v = (ULONG_PTR)h;
  if ((v & 0xFFFF0000u) != 0x54430000u) {
    return nullptr;
  }

  for (ULONG i = 0; i < MAX_COLOR_TRANSFORMS; i++) {
    if (g_xforms[i].Handle == h) {
      return &g_xforms[i];
    }
  }

  return nullptr;
}

HANDLE NTAPI NtGdiCreateColorTransform(HDC hdc, const LOGCOLORSPACEW *user_log,
                                       PVOID user_src, ULONG src_size,
                                       PVOID user_dst, ULONG dst_size,
                                       PVOID user_target, ULONG target_size)
{
  if (src_size > 16 * 1024 * 1024 || dst_size > 16 * 1024 * 1024 ||
      target_size > 16 * 1024 * 1024) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return nullptr;
  }

  LOGCOLORSPACEW log;
  if (user_log) {
    if (!NT_SUCCESS(MimeCopyFromUser(&log, user_log, sizeof(log)))) {
      W32SetLastError(ERROR_INVALID_PARAMETER);
      return nullptr;
    }

    log.lcsFilename[MAX_PATH - 1] = 0;
  }
  else {
    memset(&log, 0, sizeof(log));
    log.lcsSignature = 0x50534F43u;
    log.lcsVersion = 0x400u;
    log.lcsSize = sizeof(LOGCOLORSPACEW);
    log.lcsCSType = 0x73524742u;
    log.lcsIntent = 4;
  }

  BYTE probe = 0;
  if ((src_size && (!user_src || !NT_SUCCESS(MimeCopyFromUser(&probe, user_src,
                                                              1)))) ||
      (dst_size && (!user_dst || !NT_SUCCESS(MimeCopyFromUser(&probe, user_dst,
                                                              1)))) ||
      (target_size && (!user_target || !NT_SUCCESS(MimeCopyFromUser(&probe,
                                                                    user_target,
                                                                    1))))) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return nullptr;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  HANDLE h = nullptr;
  if (dc) {
    for (ULONG i = 0; i < MAX_COLOR_TRANSFORMS; i++) {
      if (!g_xforms[i].Handle) {
        ULONG id = (++g_xform_seq & 0x7FFFu) + 1u;
        h = (HANDLE)(ULONG_PTR)(0x54430000u | id);
        g_xforms[i].Handle = h;
        g_xforms[i].OwnerPid = PsGetCurrentProcessId();
        g_xforms[i].Hdc = hdc;
        g_xforms[i].Log = log;
        g_xforms[i].SrcSize = src_size;
        g_xforms[i].DstSize = dst_size;
        g_xforms[i].TargetSize = target_size;
        break;
      }
    }
  }

  UserLeave();
  if (!dc) {
    W32SetLastError(ERROR_INVALID_HANDLE);
  }

  return h;
}

BOOL NTAPI NtGdiDeleteColorTransform(HDC hdc, HANDLE hcxform)
{
  UserEnter();
  if (hdc && !DcLookup(hdc)) {
    UserLeave();
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  COLOR_TRANSFORM *ct = xform_find(hcxform);
  BOOL ok = ct != nullptr;
  if (ok) {
    memset(ct, 0, sizeof(*ct));
  }

  UserLeave();
  if (!ok) {
    W32SetLastError(ERROR_INVALID_HANDLE);
  }

  return ok;
}

BOOL NTAPI NtGdiCheckBitmapBits(HDC hdc, HANDLE hcxform, PVOID user_bits,
                                ULONG format, DWORD width, DWORD height,
                                DWORD stride, PBYTE user_result)
{
  (void)format;
  (void)stride;
  if (!user_bits || !user_result || !width || !height || width > 32768 ||
      height > 32768) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  SIZE_T total = (SIZE_T)width * (SIZE_T)height;
  if (total > 64 * 1024 * 1024) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  BYTE probe = 0;
  if (!NT_SUCCESS(MimeCopyFromUser(&probe, user_bits, 1))) {
    W32SetLastError(ERROR_NOACCESS);
    return FALSE;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  BOOLEAN valid_xf = !hcxform || xform_find(hcxform) != nullptr;
  UserLeave();
  if (!dc || !valid_xf) {
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  BYTE zeros[1024];
  memset(zeros, 0, sizeof(zeros));
  SIZE_T done = 0;
  while (done < total) {
    SIZE_T chunk = total - done;
    if (chunk > sizeof(zeros)) {
      chunk = sizeof(zeros);
    }

    if (!NT_SUCCESS(MimeCopyToUser(user_result + done, zeros, chunk))) {
      W32SetLastError(ERROR_NOACCESS);
      return FALSE;
    }

    done += chunk;
  }

  return TRUE;
}

HANDLE NTAPI NtGdiGetColorSpaceforBitmap(HBITMAP hbm)
{
  UserEnter();
  SURFACE *s = SurfaceLookup(hbm);
  HANDLE h = nullptr;
  if (s) {
    DC *dc = GdiSelectingDc(s);
    GDI_OBJECT *cs = (dc && dc->ColorSpace) ? dc->ColorSpace
                                            : ColorSpaceStock();
    h = cs ? cs->Handle : nullptr;
  }

  UserLeave();
  return h;
}
