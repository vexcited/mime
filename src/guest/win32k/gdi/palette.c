/*
 * palette objects, as gdi32 asks for them and measured on windows. the display is true color: a palette
 * selected into a dc only decides what PALETTEINDEX colors are, realizing maps nothing and the system palette is not
 * the device's.
 */
#include "../win32k.h"

/* CreateHalftonePalette on any dc, measured on windows. its first and last ten are the stock palette's. */
static const ULONG g_halftone[256] = {
    0x00000000, 0x00000080, 0x00008000, 0x00008080, 0x00800000, 0x00800080,
    0x00808000, 0x00c0c0c0, 0x00c0dcc0, 0x00f0caa6, 0x04330000, 0x04000033,
    0x04330033, 0x04333300, 0x04161616, 0x041c1c1c, 0x04222222, 0x04292929,
    0x04555555, 0x044d4d4d, 0x04424242, 0x04393939, 0x04807cff, 0x045050ff,
    0x049300d6, 0x04ffeccc, 0x04c6d6ef, 0x04d6e7e7, 0x0490a9ad, 0x0400ff33,
    0x04000066, 0x04000099, 0x040000cc, 0x04003300, 0x04003333, 0x04003366,
    0x04003399, 0x040033cc, 0x040033ff, 0x04006600, 0x04006633, 0x04006666,
    0x04006699, 0x040066cc, 0x040066ff, 0x04009900, 0x04009933, 0x04009966,
    0x04009999, 0x040099cc, 0x040099ff, 0x0400cc00, 0x0400cc33, 0x0400cc66,
    0x0400cc99, 0x0400cccc, 0x0400ccff, 0x0400ff66, 0x0400ff99, 0x0400ffcc,
    0x0433ff00, 0x04ff0033, 0x04330066, 0x04330099, 0x043300cc, 0x043300ff,
    0x04ff3300, 0x04333333, 0x04333366, 0x04333399, 0x043333cc, 0x043333ff,
    0x04336600, 0x04336633, 0x04336666, 0x04336699, 0x043366cc, 0x043366ff,
    0x04339900, 0x04339933, 0x04339966, 0x04339999, 0x043399cc, 0x043399ff,
    0x0433cc00, 0x0433cc33, 0x0433cc66, 0x0433cc99, 0x0433cccc, 0x0433ccff,
    0x0433ff33, 0x0433ff66, 0x0433ff99, 0x0433ffcc, 0x0433ffff, 0x04660000,
    0x04660033, 0x04660066, 0x04660099, 0x046600cc, 0x046600ff, 0x04663300,
    0x04663333, 0x04663366, 0x04663399, 0x046633cc, 0x046633ff, 0x04666600,
    0x04666633, 0x04666666, 0x04666699, 0x046666cc, 0x04669900, 0x04669933,
    0x04669966, 0x04669999, 0x046699cc, 0x046699ff, 0x0466cc00, 0x0466cc33,
    0x0466cc99, 0x0466cccc, 0x0466ccff, 0x0466ff00, 0x0466ff33, 0x0466ff99,
    0x0466ffcc, 0x04cc00ff, 0x04ff00cc, 0x04999900, 0x04993399, 0x04990099,
    0x049900cc, 0x04990000, 0x04993333, 0x04990066, 0x049933cc, 0x049900ff,
    0x04996600, 0x04996633, 0x04993366, 0x04996699, 0x049966cc, 0x049933ff,
    0x04999933, 0x04999966, 0x04999999, 0x049999cc, 0x049999ff, 0x0499cc00,
    0x0499cc33, 0x0466cc66, 0x0499cc99, 0x0499cccc, 0x0499ccff, 0x0499ff00,
    0x0499ff33, 0x0499cc66, 0x0499ff99, 0x0499ffcc, 0x0499ffff, 0x04cc0000,
    0x04990033, 0x04cc0066, 0x04cc0099, 0x04cc00cc, 0x04993300, 0x04cc3333,
    0x04cc3366, 0x04cc3399, 0x04cc33cc, 0x04cc33ff, 0x04cc6600, 0x04cc6633,
    0x04996666, 0x04cc6699, 0x04cc66cc, 0x049966ff, 0x04cc9900, 0x04cc9933,
    0x04cc9966, 0x04cc9999, 0x04cc99cc, 0x04cc99ff, 0x04cccc00, 0x04cccc33,
    0x04cccc66, 0x04cccc99, 0x04cccccc, 0x04ccccff, 0x04ccff00, 0x04ccff33,
    0x0499ff66, 0x04ccff99, 0x04ccffcc, 0x04ccffff, 0x04cc0033, 0x04ff0066,
    0x04ff0099, 0x04cc3300, 0x04ff3333, 0x04ff3366, 0x04ff3399, 0x04ff33cc,
    0x04ff33ff, 0x04ff6600, 0x04ff6633, 0x04cc6666, 0x04ff6699, 0x04ff66cc,
    0x04cc66ff, 0x04ff9900, 0x04ff9933, 0x04ff9966, 0x04ff9999, 0x04ff99cc,
    0x04ff99ff, 0x04ffcc00, 0x04ffcc33, 0x04ffcc66, 0x04ffcc99, 0x04ffcccc,
    0x04ffccff, 0x04ffff33, 0x04ccff66, 0x04ffff99, 0x04ffffcc, 0x046666ff,
    0x0466ff66, 0x0466ffff, 0x04ff6666, 0x04ff66ff, 0x04ffff66, 0x042100a5,
    0x045f5f5f, 0x04777777, 0x04868686, 0x04969696, 0x04cbcbcb, 0x04b2b2b2,
    0x04d7d7d7, 0x04dddddd, 0x04e3e3e3, 0x04eaeaea, 0x04f1f1f1, 0x04f8f8f8,
    0x00f0fbff, 0x00a4a0a0, 0x00808080, 0x000000ff, 0x0000ff00, 0x0000ffff,
    0x00ff0000, 0x00ff00ff, 0x00ffff00, 0x00ffffff,
};

#define PALETTE_MAX 1024

PALETTE *PaletteLookup(HPALETTE handle)
{
    return (PALETTE *)GdiLookup(handle, GDI_TYPE_PALETTE);
}

static PALETTE *palette_create(ULONG count)
{
    PALETTE *p = W32Alloc(sizeof(PALETTE));
    if (!p)
        return nullptr;
    p->Entries = W32Alloc(count * sizeof(PALETTEENTRY));
    if (!p->Entries) {
        W32Free(p);
        return nullptr;
    }
    p->Count = count;
    if (!GdiCreateHandle(&p->Header, GDI_TYPE_PALETTE)) {
        W32Free(p->Entries);
        W32Free(p);
        return nullptr;
    }
    return p;
}

void PaletteFree(PALETTE *p)
{
    GdiFreeHandle(&p->Header);
    W32Free(p->Entries);
    W32Free(p);
}

/* DEFAULT_PALETTE: the twenty static colors. */
PALETTE *PaletteCreateStock(void)
{
    PALETTE *p = palette_create(20);
    if (!p)
        return nullptr;
    for (ULONG i = 0; i < 20; i++)
        memcpy(&p->Entries[i], &g_halftone[i < 10 ? i : 236 + i], sizeof(PALETTEENTRY));
    return p;
}

/* the palette a dc draws PALETTEINDEX colors with: the one selected, else the stock one. */
static PALETTE *dc_palette(DC *dc)
{
    return dc && dc->Palette ? dc->Palette : (PALETTE *)GdiStockObject(DEFAULT_PALETTE);
}

static ULONG entry_rgb(const PALETTEENTRY *e)
{
    return (ULONG)e->peRed | (ULONG)e->peGreen << 8 | (ULONG)e->peBlue << 16;
}

/* a COLORREF as plain rgb: PALETTEINDEX, any color with bit 24, is the entry of the palette, the first past its end. */
COLORREF PaletteResolve(DC *dc, COLORREF color)
{
    if (!(color & 0x01000000))
        return color & 0xFFFFFF;
    PALETTE *p = dc_palette(dc);
    if (!p || !p->Count)
        return 0;
    ULONG index = color & 0xFFFF;
    return entry_rgb(&p->Entries[index < p->Count ? index : 0]);
}

ULONG DcColorPixel(DC *dc, COLORREF color)
{
    return ColorToPixel(PaletteResolve(dc, color));
}

static ULONG distance(ULONG a, ULONG b)
{
    LONG dr = (LONG)(a & 0xFF) - (LONG)(b & 0xFF), dg = (LONG)((a >> 8) & 0xFF) - (LONG)((b >> 8) & 0xFF),
         db = (LONG)((a >> 16) & 0xFF) - (LONG)((b >> 16) & 0xFF);
    return (ULONG)(dr * dr + dg * dg + db * db);
}

/* the entry nearest a color, the first of equals. */
static ULONG nearest_entry(const PALETTE *p, COLORREF rgb)
{
    ULONG best = 0, best_distance = 0xFFFFFFFF;
    for (ULONG i = 0; i < p->Count; i++) {
        ULONG d = distance(entry_rgb(&p->Entries[i]), rgb);
        if (d < best_distance) {
            best_distance = d;
            best = i;
        }
    }
    return best;
}

HPALETTE NTAPI NtGdiCreatePaletteInternal(const LOGPALETTE *user_palette, UINT count)
{
    LOGPALETTE head;
    if (!count || !user_palette || !NT_SUCCESS(MimeCopyFromUser(&head, user_palette, FIELD_OFFSET(LOGPALETTE, palPalEntry))) ||
        head.palVersion != 0x300 || count > 0xFFFF)
        return nullptr;
    UserEnter();
    PALETTE *p = palette_create(count);
    HPALETTE h = nullptr;
    if (p) {
        if (NT_SUCCESS(MimeCopyFromUser(p->Entries, user_palette->palPalEntry, count * sizeof(PALETTEENTRY))))
            h = (HPALETTE)p->Header.Handle;
        else
            PaletteFree(p);
    }
    UserLeave();
    return h;
}

HPALETTE NTAPI NtGdiCreateHalftonePalette(HDC hdc)
{
    (void)hdc;
    UserEnter();
    PALETTE *p = palette_create(256);
    HPALETTE h = nullptr;
    if (p) {
        memcpy(p->Entries, g_halftone, sizeof(g_halftone));
        h = (HPALETTE)p->Header.Handle;
    }
    UserLeave();
    return h;
}

/* the functions of gdi32: 0 animate, 1 set, 2 get, 3 the system palette, 4 and 5 the color table of a dib. */
static ULONG do_palette(HGDIOBJ object, WORD start, WORD count, PVOID user_entries, DWORD function)
{
    PALETTE *p = PaletteLookup(object);
    if (!p) {
        /* measured on windows 11: only reading the entries says the handle is wrong. */
        if (function == 2)
            W32SetLastError(ERROR_INVALID_HANDLE);
        return 0;
    }
    if (function == 2 && !user_entries)
        return p->Count;
    if (start >= p->Count)
        return 0;
    ULONG n = W32Min(count, (LONG)(p->Count - start));
    if (function == 2) {
        if (!NT_SUCCESS(MimeCopyToUser(user_entries, p->Entries + start, n * sizeof(PALETTEENTRY))))
            return 0;
        return n;
    }
    /* the stock palette never changes. */
    if (p->Header.Flags & GDI_FLAG_STOCK)
        return 0;
    PALETTEENTRY in[256];
    ULONG done = 0, changed = 0;
    while (done < n) {
        ULONG chunk = W32Min((LONG)(n - done), 256);
        if (!NT_SUCCESS(MimeCopyFromUser(in, (PALETTEENTRY *)user_entries + done, chunk * sizeof(PALETTEENTRY))))
            return 0;
        for (ULONG i = 0; i < chunk; i++) {
            PALETTEENTRY *e = &p->Entries[start + done + i];
            /* AnimatePalette changes only the entries made PC_RESERVED. */
            if (function == 1 || (e->peFlags & PC_RESERVED)) {
                *e = in[i];
                changed++;
            }
        }
        done += chunk;
    }
    /* measured on windows 11: animating is TRUE when an entry took a color. */
    return function == 0 ? changed != 0 : n;
}

ULONG NTAPI NtGdiDoPalette(HGDIOBJ object, WORD start, WORD count, PVOID user_entries, DWORD function, BOOL inbound)
{
    (void)inbound;
    if (function == MIME_PAL_GETDIBCOLORTABLE || function == MIME_PAL_SETDIBCOLORTABLE)
        return GdiDibColorTable((HDC)object, start, count, user_entries, function == MIME_PAL_SETDIBCOLORTABLE);
    /* the system palette exists only on a palette device, and gdi32 asks for it only there. */
    if (function > 2)
        return 0;
    UserEnter();
    ULONG n = do_palette(object, start, count, user_entries, function);
    UserLeave();
    return n;
}

BOOL NTAPI NtGdiResizePalette(HPALETTE palette, UINT count)
{
    UserEnter();
    PALETTE *p = PaletteLookup(palette);
    BOOL ok = FALSE;
    if (p && !(p->Header.Flags & GDI_FLAG_STOCK) && count && count <= PALETTE_MAX) {
        PALETTEENTRY *entries = W32Alloc(count * sizeof(PALETTEENTRY));
        if (entries) {
            memcpy(entries, p->Entries, W32Min((LONG)count, (LONG)p->Count) * sizeof(PALETTEENTRY));
            W32Free(p->Entries);
            p->Entries = entries;
            p->Count = count;
            ok = TRUE;
        }
    }
    UserLeave();
    return ok;
}

UINT NTAPI NtGdiGetNearestPaletteIndex(HPALETTE palette, COLORREF color)
{
    UserEnter();
    PALETTE *p = PaletteLookup(palette);
    UINT index = CLR_INVALID;
    if (!p)
        W32SetLastError(ERROR_INVALID_HANDLE);
    else if (color & 0x01000000)
        index = (color & 0xFFFF) < p->Count ? color & 0xFFFF : 0;
    else
        index = nearest_entry(p, color & 0xFFFFFF);
    UserLeave();
    return index;
}

/* the color a dc would draw: through its palette, then the nearest the surface holds. */
COLORREF NTAPI NtGdiGetNearestColor(HDC hdc, COLORREF color)
{
    UserEnter();
    DC *dc = DcLookup(hdc);
    COLORREF result = CLR_INVALID;
    if (dc) {
        result = PaletteResolve(dc, color);
        SURFACE *s = dc->Surface;
        if (s && s->Bpp <= 8 && s->ColorCount) {
            ULONG best = 0, best_distance = 0xFFFFFFFF;
            for (ULONG i = 0; i < s->ColorCount; i++) {
                RGBQUAD q = s->Colors[i];
                ULONG rgb = (ULONG)q.rgbRed | (ULONG)q.rgbGreen << 8 | (ULONG)q.rgbBlue << 16, d = distance(rgb, result);
                if (d < best_distance) {
                    best_distance = d;
                    best = rgb;
                }
            }
            result = best;
        }
    } else {
        W32SetLastError(ERROR_INVALID_HANDLE);
    }
    UserLeave();
    return result;
}

/* the old palette, the stock one for a dc that has none of its own; 0 and no change for what is not a palette. */
HPALETTE NTAPI NtUserSelectPalette(HDC hdc, HPALETTE palette, BOOL background)
{
    (void)background;
    UserEnter();
    DC *dc = DcLookup(hdc);
    PALETTE *p = PaletteLookup(palette);
    HPALETTE old = nullptr;
    if (dc && p) {
        PALETTE *was = dc_palette(dc);
        old = was ? (HPALETTE)was->Header.Handle : nullptr;
        DcSelectPalette(dc, (p->Header.Flags & GDI_FLAG_STOCK) ? nullptr : p);
    }
    UserLeave();
    return old;
}

/* a true color display maps no entry. */
UINT NTAPI NtUserRealizePalette(HDC hdc)
{
    UserEnter();
    UINT n = DcLookup(hdc) ? 0 : GDI_ERROR;
    UserLeave();
    return n;
}

UINT NTAPI NtGdiGetSystemPaletteUse(HDC hdc)
{
    (void)hdc;
    return SYSPAL_ERROR;
}

UINT NTAPI NtGdiSetSystemPaletteUse(HDC hdc, UINT use)
{
    (void)hdc;
    (void)use;
    return SYSPAL_ERROR;
}

/* a palette is realized again on its next selection: nothing to forget on a true color display. */
BOOL NTAPI NtGdiUnrealizeObject(HGDIOBJ object)
{
    UserEnter();
    BOOL ok = GdiLookup(object, 0) != nullptr;
    UserLeave();
    return ok;
}

#define XO_SRCPALETTE 1u
#define XO_DESTPALETTE 2u
#define XO_DESTDCPALETTE 3u
#define XO_SRCBITFIELDS 4u
#define XO_DESTBITFIELDS 5u

typedef struct ENG_PAL_META {
  HPALETTE Handle;
  PALOBJ Pal;
  ULONG Mode;
  ULONG Count;
  FLONG RedMask;
  FLONG GreenMask;
  FLONG BlueMask;
  ULONG *Colors;
} ENG_PAL_META;

static ENG_PAL_META **g_eng_pals;
static ULONG g_eng_pal_count;
static ULONG g_eng_pal_cap;

static ENG_PAL_META *eng_pal_find_handle(HPALETTE hpal)
{
  if (!hpal || !g_eng_pals) {
    return nullptr;
  }

  for (ULONG i = 0; i < g_eng_pal_count; i++) {
    if (g_eng_pals[i]->Handle == hpal) {
      return g_eng_pals[i];
    }
  }

  return nullptr;
}

static ENG_PAL_META *eng_pal_find_obj(PALOBJ *ppalo)
{
  if (!ppalo || !g_eng_pals) {
    return nullptr;
  }

  for (ULONG i = 0; i < g_eng_pal_count; i++) {
    if (&g_eng_pals[i]->Pal == ppalo) {
      return g_eng_pals[i];
    }
  }

  return nullptr;
}

static BOOLEAN eng_pal_register(ENG_PAL_META *meta)
{
  if (g_eng_pal_count == g_eng_pal_cap) {
    ULONG cap = g_eng_pal_cap ? g_eng_pal_cap * 2 : 32;
    ENG_PAL_META **next = W32Alloc(cap * sizeof(ENG_PAL_META *));
    if (!next) {
      return FALSE;
    }

    if (g_eng_pal_count) {
      memcpy(next, g_eng_pals, g_eng_pal_count * sizeof(ENG_PAL_META *));
    }

    W32Free(g_eng_pals);
    g_eng_pals = next;
    g_eng_pal_cap = cap;
  }

  g_eng_pals[g_eng_pal_count++] = meta;
  return TRUE;
}

static void eng_pal_remove(HPALETTE hpal)
{
  if (!hpal || !g_eng_pals) {
    return;
  }

  for (ULONG i = 0; i < g_eng_pal_count; i++) {
    if (g_eng_pals[i]->Handle == hpal) {
      ENG_PAL_META *meta = g_eng_pals[i];
      g_eng_pals[i] = g_eng_pals[--g_eng_pal_count];
      W32Free(meta->Colors);
      W32Free(meta);
      return;
    }
  }
}

HPALETTE NTAPI EngCreatePalette(ULONG iMode, ULONG cColors, ULONG *pulColors,
                                FLONG flRed, FLONG flGreen, FLONG flBlue)
{
  if (iMode != PAL_INDEXED && iMode != PAL_BITFIELDS && iMode != PAL_RGB &&
      iMode != PAL_BGR) {
    return nullptr;
  }

  if (iMode == PAL_INDEXED && cColors > 65536) {
    return nullptr;
  }

  ULONG count = iMode == PAL_INDEXED ? cColors : 0;
  ULONG alloc_entries = count ? count : 1;

  UserEnter();
  PALETTE *p = palette_create(alloc_entries);
  if (!p) {
    UserLeave();
    return nullptr;
  }

  p->Count = count;
  if (count && pulColors) {
    for (ULONG i = 0; i < count; i++) {
      ULONG c = pulColors[i];
      p->Entries[i].peRed = (BYTE)(c & 0xFF);
      p->Entries[i].peGreen = (BYTE)((c >> 8) & 0xFF);
      p->Entries[i].peBlue = (BYTE)((c >> 16) & 0xFF);
      p->Entries[i].peFlags = (BYTE)((c >> 24) & 0xFF);
    }
  }

  ENG_PAL_META *meta = W32Alloc(sizeof(ENG_PAL_META));
  if (!meta) {
    PaletteFree(p);
    UserLeave();
    return nullptr;
  }

  meta->Handle = (HPALETTE)p->Header.Handle;
  meta->Mode = iMode;
  meta->Count = count;
  meta->RedMask = flRed;
  meta->GreenMask = flGreen;
  meta->BlueMask = flBlue;
  if (count) {
    meta->Colors = W32Alloc((SIZE_T)count * sizeof(ULONG));
    if (!meta->Colors) {
      W32Free(meta);
      PaletteFree(p);
      UserLeave();
      return nullptr;
    }

    if (pulColors) {
      memcpy(meta->Colors, pulColors, (SIZE_T)count * sizeof(ULONG));
    }
  }

  if (!eng_pal_register(meta)) {
    W32Free(meta->Colors);
    W32Free(meta);
    PaletteFree(p);
    UserLeave();
    return nullptr;
  }

  HPALETTE h = meta->Handle;
  UserLeave();
  return h;
}

BOOL NTAPI EngDeletePalette(HPALETTE hpal)
{
  if (!hpal) {
    return FALSE;
  }

  UserEnter();
  PALETTE *p = PaletteLookup(hpal);
  BOOL ok = FALSE;
  if (p && !(p->Header.Flags & (GDI_FLAG_STOCK | GDI_FLAG_SYSTEM))) {
    eng_pal_remove(hpal);
    GdiDeleteObject(&p->Header);
    ok = TRUE;
  }
  else {
    ENG_PAL_META *meta = eng_pal_find_handle(hpal);
    if (meta) {
      eng_pal_remove(hpal);
      ok = TRUE;
    }
  }

  UserLeave();
  return ok;
}

ULONG NTAPI EngQueryPalette(HPALETTE hpal, ULONG *piMode, ULONG cColors,
                            ULONG *pulColors)
{
  if (!hpal) {
    return 0;
  }

  UserEnter();
  ENG_PAL_META *meta = eng_pal_find_handle(hpal);
  ULONG out = 0;
  if (meta) {
    if (piMode) {
      *piMode = meta->Mode;
    }

    if (meta->Mode == PAL_INDEXED) {
      if (!pulColors) {
        out = meta->Count;
      }
      else if (meta->Colors && meta->Count) {
        out = cColors < meta->Count ? cColors : meta->Count;
        if (out) {
          memcpy(pulColors, meta->Colors, (SIZE_T)out * sizeof(ULONG));
        }
      }
    }
    else if (meta->Mode == PAL_BITFIELDS) {
      out = 3;
      if (pulColors && cColors >= 3) {
        pulColors[0] = meta->RedMask;
        pulColors[1] = meta->GreenMask;
        pulColors[2] = meta->BlueMask;
      }
    }
  }
  else {
    PALETTE *p = PaletteLookup(hpal);
    if (p) {
      if (piMode) {
        *piMode = PAL_INDEXED;
      }

      if (!pulColors) {
        out = p->Count;
      }
      else if (p->Entries && p->Count) {
        out = cColors < p->Count ? cColors : p->Count;
        for (ULONG i = 0; i < out; i++) {
          pulColors[i] = entry_rgb(&p->Entries[i]);
        }
      }
    }
  }

  UserLeave();
  return out;
}

ULONG NTAPI PALOBJ_cGetColors(PALOBJ *ppalo, ULONG iStart, ULONG cColors,
                              ULONG *pulColors)
{
  if (!ppalo) {
    return 0;
  }

  UserEnter();
  ENG_PAL_META *meta = eng_pal_find_obj(ppalo);
  ULONG out = 0;
  if (meta) {
    if (!pulColors) {
      out = meta->Count;
    }
    else if (iStart < meta->Count && meta->Colors) {
      ULONG avail = meta->Count - iStart;
      out = cColors < avail ? cColors : avail;
      if (out) {
        memcpy(pulColors, meta->Colors + iStart, (SIZE_T)out * sizeof(ULONG));
      }
    }
  }

  UserLeave();
  return out;
}

static ULONG g_xlate_identity[256];
static BOOLEAN g_xlate_identity_ready;

ULONG *NTAPI XLATEOBJ_piVector(XLATEOBJ *pxlo)
{
  if (!pxlo) {
    return nullptr;
  }

  if (pxlo->pulXlate) {
    return pxlo->pulXlate;
  }

  if ((pxlo->flXlate & XO_TRIVIAL) && pxlo->iSrcType == PAL_INDEXED) {
    if (!g_xlate_identity_ready) {
      for (ULONG i = 0; i < 256; i++) {
        g_xlate_identity[i] = i;
      }

      g_xlate_identity_ready = TRUE;
    }

    return g_xlate_identity;
  }

  return nullptr;
}

ULONG NTAPI XLATEOBJ_cGetPalette(XLATEOBJ *pxlo, ULONG iPal, ULONG cPal,
                                 ULONG *pPal)
{
  if (!pxlo) {
    return 0;
  }

  if (iPal == XO_SRCBITFIELDS || iPal == XO_DESTBITFIELDS) {
    if (!pPal) {
      return 3;
    }

    if (cPal < 3) {
      return 0;
    }

    USHORT ptype = iPal == XO_SRCBITFIELDS ? pxlo->iSrcType : pxlo->iDstType;
    if (ptype == PAL_RGB) {
      pPal[0] = 0x000000FFu;
      pPal[1] = 0x0000FF00u;
      pPal[2] = 0x00FF0000u;
    }
    else {
      pPal[0] = 0x00FF0000u;
      pPal[1] = 0x0000FF00u;
      pPal[2] = 0x000000FFu;
    }

    return 3;
  }

  if (iPal != XO_SRCPALETTE && iPal != XO_DESTPALETTE &&
      iPal != XO_DESTDCPALETTE) {
    return 0;
  }

  if (pxlo->pulXlate && pxlo->cEntries) {
    ULONG total = pxlo->cEntries <= 65536 ? pxlo->cEntries : 65536;
    if (!pPal) {
      return total;
    }

    ULONG n = cPal < total ? cPal : total;
    if (n) {
      memcpy(pPal, pxlo->pulXlate, (SIZE_T)n * sizeof(ULONG));
    }

    return n;
  }

  if (iPal == XO_DESTDCPALETTE) {
    if (!pPal) {
      return 20;
    }

    ULONG n = cPal < 20 ? cPal : 20;
    for (ULONG i = 0; i < n; i++) {
      pPal[i] = g_halftone[i < 10 ? i : 236 + i] & 0x00FFFFFFu;
    }

    return n;
  }

  return 0;
}

typedef struct XLATE_CT_ENTRY {
  XLATEOBJ *Xlo;
  HANDLE Transform;
} XLATE_CT_ENTRY;

#define XLATE_CT_HT_SIZE 64u
#define XLATE_CT_HT_MASK (XLATE_CT_HT_SIZE - 1u)
static XLATE_CT_ENTRY g_xlate_ct[XLATE_CT_HT_SIZE];

VOID XlateSetColorTransform(XLATEOBJ *pxlo, HANDLE hct)
{
  if (!pxlo) {
    return;
  }

  UserEnter();
  ULONG_PTR hv = (ULONG_PTR)pxlo;
  ULONG idx = (ULONG)(((hv >> 3) ^ (hv >> 9)) & XLATE_CT_HT_MASK);
  for (ULONG step = 0; step < XLATE_CT_HT_SIZE; step++) {
    XLATE_CT_ENTRY *e = &g_xlate_ct[idx];
    if (!e->Xlo || e->Xlo == pxlo) {
      e->Xlo = pxlo;
      e->Transform = hct;
      break;
    }
    idx = (idx + 1u) & XLATE_CT_HT_MASK;
  }
  UserLeave();
}

HANDLE NTAPI XLATEOBJ_hGetColorTransform(XLATEOBJ *pxlo)
{
  if (!pxlo) {
    return nullptr;
  }

  UserEnter();
  HANDLE out = nullptr;
  ULONG_PTR hv = (ULONG_PTR)pxlo;
  ULONG idx = (ULONG)(((hv >> 3) ^ (hv >> 9)) & XLATE_CT_HT_MASK);
  for (ULONG step = 0; step < XLATE_CT_HT_SIZE; step++) {
    XLATE_CT_ENTRY *e = &g_xlate_ct[idx];
    if (!e->Xlo) {
      break;
    }
    if (e->Xlo == pxlo) {
      out = e->Transform;
      break;
    }
    idx = (idx + 1u) & XLATE_CT_HT_MASK;
  }
  UserLeave();
  return out;
}

ULONG NTAPI XLATEOBJ_iXlate(XLATEOBJ *pxlo, ULONG iColor)
{
  if (!pxlo || (pxlo->flXlate & XO_TRIVIAL)) {
    return iColor;
  }

  if ((pxlo->flXlate & XO_TABLE) && pxlo->pulXlate) {
    if (iColor < pxlo->cEntries) {
      return pxlo->pulXlate[iColor];
    }

    return pxlo->cEntries ? pxlo->pulXlate[0] : iColor;
  }

  if (pxlo->flXlate & XO_TO_MONO) {
    ULONG r = iColor & 0xFF;
    ULONG g = (iColor >> 8) & 0xFF;
    ULONG b = (iColor >> 16) & 0xFF;
    ULONG lum = (r * 77 + g * 150 + b * 29) >> 8;
    return lum >= 128 ? 1u : 0u;
  }

  if ((pxlo->iSrcType == PAL_RGB && pxlo->iDstType == PAL_BGR) ||
      (pxlo->iSrcType == PAL_BGR && pxlo->iDstType == PAL_RGB)) {
    return (iColor & 0xFF000000u) | ((iColor & 0xFFu) << 16) |
           (iColor & 0xFF00u) | ((iColor >> 16) & 0xFFu);
  }

  return iColor;
}

#define DM_DEFAULT 1u
#define DM_MONOCHROME 2u
#define DCR_SOLID 0u
#define DCR_DRIVER 1u
#define DCR_HALFTONE 2u

static const BYTE g_bayer8[8][8] = {
    {0, 32, 8, 40, 2, 34, 10, 42},
    {48, 16, 56, 24, 50, 18, 58, 26},
    {12, 44, 4, 36, 14, 46, 6, 38},
    {60, 28, 52, 20, 62, 30, 54, 22},
    {3, 35, 11, 43, 1, 33, 9, 41},
    {51, 19, 59, 27, 49, 17, 57, 25},
    {15, 47, 7, 39, 13, 45, 5, 37},
    {63, 31, 55, 23, 61, 29, 53, 21},
};

static const ULONG g_vga16[16] = {
    0x000000u, 0x000080u, 0x008000u, 0x008080u,
    0x800000u, 0x800080u, 0x808000u, 0xC0C0C0u,
    0x808080u, 0x0000FFu, 0x00FF00u, 0x00FFFFu,
    0xFF0000u, 0xFF00FFu, 0xFFFF00u, 0xFFFFFFu,
};

static BYTE clamp_byte(LONG v)
{
  return (BYTE)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static ULONG nearest_vga16(LONG r, LONG g, LONG b)
{
  ULONG best = 0;
  ULONG best_d = 0xFFFFFFFFu;
  for (ULONG i = 0; i < 16; i++) {
    LONG vr = (LONG)(g_vga16[i] & 0xFFu);
    LONG vg = (LONG)((g_vga16[i] >> 8) & 0xFFu);
    LONG vb = (LONG)((g_vga16[i] >> 16) & 0xFFu);
    LONG dr = r - vr;
    LONG dg = g - vg;
    LONG db = b - vb;
    ULONG d = (ULONG)(dr * dr + dg * dg + db * db);
    if (d < best_d) {
      best_d = d;
      best = i;
      if (!d) {
        break;
      }
    }
  }

  return best;
}

ULONG NTAPI EngDitherColor(HDEV hdev, ULONG iMode, ULONG rgb, ULONG *pul)
{
  (void)hdev;
  if (!pul) {
    return DCR_SOLID;
  }

  ULONG c = rgb & 0x00FFFFFFu;
  LONG r = (LONG)(c & 0xFFu);
  LONG g = (LONG)((c >> 8) & 0xFFu);
  LONG b = (LONG)((c >> 16) & 0xFFu);

  if (iMode == DM_MONOCHROME) {
    ULONG lum = (ULONG)((r * 77 + g * 150 + b * 29) >> 8);
    ULONG level = (lum * 64u + 127u) / 255u;
    if (level == 0 || level >= 64u) {
      ULONG fill = level ? 0xFFFFFFFFu : 0u;
      for (ULONG y = 0; y < 8; y++) {
        pul[y] = fill;
      }

      return DCR_SOLID;
    }

    for (ULONG y = 0; y < 8; y++) {
      BYTE row = 0;
      for (ULONG x = 0; x < 8; x++) {
        if (level > g_bayer8[y][x]) {
          row |= (BYTE)(0x80u >> x);
        }
      }

      pul[y] = (ULONG)row * 0x01010101u;
    }

    return DCR_DRIVER;
  }

  for (ULONG i = 0; i < 16; i++) {
    if (g_vga16[i] == c) {
      ULONG fill = i * 0x11111111u;
      for (ULONG y = 0; y < 8; y++) {
        pul[y] = fill;
      }

      return DCR_SOLID;
    }
  }

  BYTE *out = (BYTE *)pul;
  for (ULONG y = 0; y < 8; y++) {
    for (ULONG x = 0; x < 8; x += 2) {
      LONG d0 = ((LONG)g_bayer8[y][x] - 32) * 2;
      LONG d1 = ((LONG)g_bayer8[y][x + 1] - 32) * 2;
      ULONG idx0 = nearest_vga16(clamp_byte(r + d0), clamp_byte(g + d0),
                                 clamp_byte(b + d0));
      ULONG idx1 = nearest_vga16(clamp_byte(r + d1), clamp_byte(g + d1),
                                 clamp_byte(b + d1));
      out[y * 4 + (x >> 1)] = (BYTE)((idx0 << 4) | (idx1 & 0x0Fu));
    }
  }

  return DCR_DRIVER;
}

HPALETTE NTAPI NtGdiEngCreatePalette(ULONG iMode, ULONG cColors,
                                     ULONG *user_colors, FLONG flRed,
                                     FLONG flGreen, FLONG flBlue)
{
  ULONG *colors = nullptr;
  if (iMode == PAL_INDEXED && cColors && user_colors) {
    if (cColors > 65536) {
      return nullptr;
    }

    colors = W32Alloc((SIZE_T)cColors * sizeof(ULONG));
    if (!colors) {
      return nullptr;
    }

    if (!NT_SUCCESS(MimeCopyFromUser(colors, user_colors,
                                     (SIZE_T)cColors * sizeof(ULONG)))) {
      W32Free(colors);
      return nullptr;
    }
  }

  HPALETTE h = EngCreatePalette(iMode, cColors, colors, flRed, flGreen, flBlue);
  W32Free(colors);
  return h;
}

BOOL NTAPI NtGdiEngDeletePalette(HPALETTE hpal)
{
  return EngDeletePalette(hpal);
}

ULONG NTAPI NtGdiXLATEOBJ_iXlate(XLATEOBJ *user_pxlo, ULONG iColor)
{
  if (!user_pxlo) {
    return iColor;
  }

  XLATEOBJ xlo;
  if (!NT_SUCCESS(MimeCopyFromUser(&xlo, user_pxlo, sizeof(xlo)))) {
    return iColor;
  }

  ULONG *table = nullptr;
  if ((xlo.flXlate & XO_TABLE) && xlo.pulXlate && xlo.cEntries) {
    ULONG n = xlo.cEntries <= 65536 ? xlo.cEntries : 65536;
    table = W32Alloc((SIZE_T)n * sizeof(ULONG));
    if (!table ||
        !NT_SUCCESS(MimeCopyFromUser(table, xlo.pulXlate,
                                     (SIZE_T)n * sizeof(ULONG)))) {
      W32Free(table);
      return iColor;
    }

    xlo.cEntries = n;
    xlo.pulXlate = table;
  }
  else {
    xlo.pulXlate = nullptr;
  }

  ULONG res = XLATEOBJ_iXlate(&xlo, iColor);
  W32Free(table);
  return res;
}

ULONG NTAPI NtGdiXLATEOBJ_cGetPalette(XLATEOBJ *user_pxlo, ULONG iPal,
                                      ULONG cPal, ULONG *user_pal)
{
  if (!user_pxlo) {
    return 0;
  }

  XLATEOBJ xlo;
  if (!NT_SUCCESS(MimeCopyFromUser(&xlo, user_pxlo, sizeof(xlo)))) {
    return 0;
  }

  ULONG *table = nullptr;
  if (xlo.pulXlate && xlo.cEntries &&
      (iPal == XO_SRCPALETTE || iPal == XO_DESTPALETTE ||
       iPal == XO_DESTDCPALETTE)) {
    ULONG total = xlo.cEntries <= 65536 ? xlo.cEntries : 65536;
    xlo.cEntries = total;
    if (user_pal) {
      ULONG n = cPal < total ? cPal : total;
      if (n) {
        table = W32Alloc((SIZE_T)n * sizeof(ULONG));
        if (!table ||
            !NT_SUCCESS(MimeCopyFromUser(table, xlo.pulXlate,
                                         (SIZE_T)n * sizeof(ULONG)))) {
          W32Free(table);
          return 0;
        }

        xlo.pulXlate = table;
        xlo.cEntries = n;
      }
      else {
        xlo.pulXlate = nullptr;
        xlo.cEntries = 0;
      }
    }
  }
  else {
    xlo.pulXlate = nullptr;
  }

  if (!user_pal) {
    ULONG needed = XLATEOBJ_cGetPalette(&xlo, iPal, cPal, nullptr);
    W32Free(table);
    return needed;
  }

  ULONG cap = cPal <= 65536 ? cPal : 65536;
  ULONG *buf = cap ? W32Alloc((SIZE_T)cap * sizeof(ULONG)) : nullptr;
  if (cap && !buf) {
    W32Free(table);
    return 0;
  }

  ULONG written = XLATEOBJ_cGetPalette(&xlo, iPal, cap, buf);
  W32Free(table);
  if (written &&
      !NT_SUCCESS(MimeCopyToUser(user_pal, buf,
                                 (SIZE_T)written * sizeof(ULONG)))) {
    written = 0;
  }

  W32Free(buf);
  return written;
}

HANDLE NTAPI NtGdiXLATEOBJ_hGetColorTransform(XLATEOBJ *pxlo)
{
  return XLATEOBJ_hGetColorTransform(pxlo);
}

static BYTE ht_gamma_norm(double x, USHORT gamma_10000)
{
  if (x <= 0.0) {
    return 0;
  }

  if (x >= 1.0) {
    return 255;
  }

  if (gamma_10000 == 0 || gamma_10000 == 10000) {
    LONG linear = (LONG)(x * 255.0 + 0.5);
    return clamp_byte(linear);
  }

  ULONG g = gamma_10000 < 2500 ? 2500
                               : (gamma_10000 > 65000 ? 65000 : gamma_10000);
  int e = 0;
  while (x < 0.7071067811865475) {
    x *= 2.0;
    e--;
  }

  double t = (x - 1.0) / (x + 1.0);
  double t2 = t * t;
  double lnx = 2.0 * t * (1.0 + t2 / 3.0 + t2 * t2 / 5.0 +
                          t2 * t2 * t2 / 7.0) +
               (double)e * 0.6931471805599453;
  double y = (10000.0 / (double)g) * lnx;
  int k = (int)(y / 0.6931471805599453 - 0.5);
  double r = y - (double)k * 0.6931471805599453;
  double p = 1.0;
  double term = 1.0;
  for (int i = 1; i <= 10; i++) {
    term *= r / (double)i;
    p += term;
  }

  while (k < 0) {
    p *= 0.5;
    k++;
  }

  while (k > 0) {
    p *= 2.0;
    k--;
  }

  if (p < 0.0) {
    p = 0.0;
  }
  else if (p > 1.0) {
    p = 1.0;
  }

  LONG out = (LONG)(p * 255.0 + 0.5);
  return clamp_byte(out);
}

static BYTE ht_gamma_byte(BYTE v, USHORT gamma_10000)
{
  if (gamma_10000 == 0 || gamma_10000 == 10000 || v == 0 || v == 255) {
    return v;
  }

  return ht_gamma_norm((double)v / 255.0, gamma_10000);
}

LONG NTAPI HT_ComputeRGBGammaTable(USHORT GammaTableEntries,
                                   USHORT GammaTableType, USHORT RedGamma,
                                   USHORT GreenGamma, USHORT BlueGamma,
                                   LPBYTE pGammaTable)
{
  if (!pGammaTable || GammaTableEntries < 2 || GammaTableEntries > 256 ||
      GammaTableType > 1) {
    return 0;
  }

  ULONG n = GammaTableEntries;
  double denom = (double)(n - 1u);
  for (ULONG i = 0; i < n; i++) {
    double x = (double)i / denom;
    BYTE r = ht_gamma_norm(x, RedGamma);
    BYTE g = ht_gamma_norm(x, GreenGamma);
    BYTE b = ht_gamma_norm(x, BlueGamma);
    if (GammaTableType == 0) {
      pGammaTable[i * 3u] = r;
      pGammaTable[i * 3u + 1u] = g;
      pGammaTable[i * 3u + 2u] = b;
    }
    else {
      pGammaTable[i] = r;
      pGammaTable[n + i] = g;
      pGammaTable[2u * n + i] = b;
    }
  }

  return (LONG)n;
}

LONG NTAPI HT_Get8BPPFormatPalette(LPPALETTEENTRY pPaletteEntry,
                                   USHORT RedGamma, USHORT GreenGamma,
                                   USHORT BlueGamma)
{
  if (!pPaletteEntry) {
    return 256;
  }

  for (ULONG i = 0; i < 256; i++) {
    ULONG c = g_halftone[i];
    pPaletteEntry[i].peRed = ht_gamma_byte((BYTE)(c & 0xFFu), RedGamma);
    pPaletteEntry[i].peGreen =
        ht_gamma_byte((BYTE)((c >> 8) & 0xFFu), GreenGamma);
    pPaletteEntry[i].peBlue =
        ht_gamma_byte((BYTE)((c >> 16) & 0xFFu), BlueGamma);
    pPaletteEntry[i].peFlags = 0;
  }

  return 256;
}

LONG NTAPI HT_Get8BPPMaskPalette(LPPALETTEENTRY pPaletteEntry,
                                 BOOL Use8BPPMaskPal, BYTE CMYMask,
                                 USHORT RedGamma, USHORT GreenGamma,
                                 USHORT BlueGamma)
{
  if (!Use8BPPMaskPal) {
    return HT_Get8BPPFormatPalette(pPaletteEntry, RedGamma, GreenGamma,
                                   BlueGamma);
  }

  if (!pPaletteEntry) {
    return 256;
  }

  for (ULONG i = 0; i < 256; i++) {
    ULONG c = g_halftone[i];
    BYTE r = (BYTE)(c & 0xFFu);
    BYTE g = (BYTE)((c >> 8) & 0xFFu);
    BYTE b = (BYTE)((c >> 16) & 0xFFu);
    if (CMYMask) {
      if (!(CMYMask & 0x01u)) {
        r = 255;
      }

      if (!(CMYMask & 0x02u)) {
        g = 255;
      }

      if (!(CMYMask & 0x04u)) {
        b = 255;
      }
    }

    pPaletteEntry[i].peRed = ht_gamma_byte(r, RedGamma);
    pPaletteEntry[i].peGreen = ht_gamma_byte(g, GreenGamma);
    pPaletteEntry[i].peBlue = ht_gamma_byte(b, BlueGamma);
    pPaletteEntry[i].peFlags = 0;
  }

  return 256;
}

LONG NTAPI NtGdiHT_Get8BPPFormatPalette(PALETTEENTRY *user_entries,
                                        USHORT red_gamma, USHORT green_gamma,
                                        USHORT blue_gamma)
{
  if (!user_entries) {
    return 256;
  }

  PALETTEENTRY out[256];
  LONG count = HT_Get8BPPFormatPalette(out, red_gamma, green_gamma, blue_gamma);
  if (!NT_SUCCESS(MimeCopyToUser(user_entries, out, sizeof(out)))) {
    return 0;
  }

  return count;
}

LONG NTAPI NtGdiHT_Get8BPPMaskPalette(PALETTEENTRY *user_entries,
                                      BOOL use_8bpp_cmy_mask, BYTE cmy_mask,
                                      USHORT red_gamma, USHORT green_gamma,
                                      USHORT blue_gamma)
{
  if (!user_entries) {
    return 256;
  }

  PALETTEENTRY out[256];
  LONG count = HT_Get8BPPMaskPalette(out, use_8bpp_cmy_mask, cmy_mask,
                                     red_gamma, green_gamma, blue_gamma);
  if (!NT_SUCCESS(MimeCopyToUser(user_entries, out, sizeof(out)))) {
    return 0;
  }

  return count;
}

BOOL NTAPI NtGdiUpdateColors(HDC hdc)
{
  UserEnter();
  DC *dc = DcLookup(hdc);
  UserLeave();
  if (!dc) {
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  return TRUE;
}

static PALETTEENTRY g_magic_colors[4] = {
    {0xC0, 0xDC, 0xC0, 0},
    {0xA6, 0xCA, 0xF0, 0},
    {0xFF, 0xFB, 0xF0, 0},
    {0xA0, 0xA0, 0xA4, 0},
};

BOOL NTAPI NtGdiColorCorrectPalette(HDC hdc, HPALETTE hpal, ULONG first,
                                    ULONG count, PALETTEENTRY *user_entries,
                                    ULONG cmd)
{
  if (!count || count > 65536) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  UserEnter();
  DC *dc = DcLookup(hdc);
  PALETTE *p = PaletteLookup(hpal);
  if (!dc || !p) {
    UserLeave();
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  if (first >= p->Count) {
    UserLeave();
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  ULONG n = p->Count - first < count ? p->Count - first : count;
  if (cmd == 1) {
    if (!user_entries) {
      UserLeave();
      return TRUE;
    }

    PALETTEENTRY *copy = W32Alloc((SIZE_T)n * sizeof(PALETTEENTRY));
    if (!copy) {
      UserLeave();
      return FALSE;
    }

    memcpy(copy, p->Entries + first, (SIZE_T)n * sizeof(PALETTEENTRY));
    UserLeave();
    BOOL ok = NT_SUCCESS(MimeCopyToUser(user_entries, copy,
                                        (SIZE_T)n * sizeof(PALETTEENTRY)));
    W32Free(copy);
    return ok;
  }

  if (cmd == 2) {
    if (!user_entries ||
        (p->Header.Flags & (GDI_FLAG_STOCK | GDI_FLAG_SYSTEM))) {
      UserLeave();
      return FALSE;
    }

    PALETTEENTRY *copy = W32Alloc((SIZE_T)n * sizeof(PALETTEENTRY));
    if (!copy) {
      UserLeave();
      return FALSE;
    }

    if (!NT_SUCCESS(MimeCopyFromUser(copy, user_entries,
                                     (SIZE_T)n * sizeof(PALETTEENTRY)))) {
      W32Free(copy);
      UserLeave();
      return FALSE;
    }

    memcpy(p->Entries + first, copy, (SIZE_T)n * sizeof(PALETTEENTRY));
    W32Free(copy);
    UserLeave();
    return TRUE;
  }

  UserLeave();
  return FALSE;
}

BOOL NTAPI NtGdiSetMagicColors(HDC hdc, ULONG color, ULONG index)
{
  UserEnter();
  DC *dc = DcLookup(hdc);
  if (!dc) {
    UserLeave();
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  PALETTEENTRY pe;
  pe.peRed = (BYTE)(color & 0xFFu);
  pe.peGreen = (BYTE)((color >> 8) & 0xFFu);
  pe.peBlue = (BYTE)((color >> 16) & 0xFFu);
  pe.peFlags = (BYTE)((color >> 24) & 0xFFu);

  if (index == 8) {
    g_magic_colors[0] = pe;
  }
  else if (index == 9) {
    g_magic_colors[1] = pe;
  }
  else if (index == 246) {
    g_magic_colors[2] = pe;
  }
  else if (index == 247) {
    g_magic_colors[3] = pe;
  }
  else if (index < 4) {
    g_magic_colors[index] = pe;
  }

  if (dc->Palette &&
      !(dc->Palette->Header.Flags & (GDI_FLAG_STOCK | GDI_FLAG_SYSTEM)) &&
      index < dc->Palette->Count) {
    dc->Palette->Entries[index] = pe;
  }

  UserLeave();
  return TRUE;
}
