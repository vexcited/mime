/*
 * the session clipboard, as win32kfull keeps it. memory formats are clipboard data objects that user32 makes with
 * NtUserConvertMemHandle and copies back out with NtUserCreateLocalMemHandle, gdi formats keep their handle, a
 * delayed format has none until its owner renders it, and the formats the system derives hold a dummy handle that
 * the first read converts.
 *
 * the contents are shared with the host clipboard, see MIME_CLIP_* in abi.h. closing the clipboard after a change
 * offers the host what it can take, and the host asks for the data only when a host program pastes. a host copy
 * replaces the contents with ownerless formats that are read from the host on demand.
 */
#include "win32k.h"

/* a memory format: a user object without an owner, which only the clipboard frees. */
typedef struct CLIP_DATA {
    USER_OBJECT Header;
    ULONG Size;
    UCHAR Bytes[];
} CLIP_DATA;

/* the data of the formats the system derives, converted when read. */
#define DUMMY_TEXT ((HANDLE)1)
#define DUMMY_DIB ((HANDLE)2)
#define DUMMY_METARENDER ((HANDLE)3)
#define DUMMY_METACLONE ((HANDLE)4)

typedef struct CLIP_FORMAT {
    UINT Format;
    HANDLE Data;    /* null while delayed, a dummy, a clipboard data object or a gdi handle. */
    BOOL Global;    /* SETCLIPBDATA.fGlobalHandle. */
    ULONG HostKind; /* MIME_CLIP_* kind fetched from the host on demand, 0 for the session's own. */
} CLIP_FORMAT;

#define MAX_CLIP_FORMATS 128
#define MAX_LISTENERS 32

static CLIP_FORMAT g_formats[MAX_CLIP_FORMATS];
static ULONG g_format_count;
static W32THREAD *g_open_thread;
static HWND g_open_window;
static HWND g_owner;
static W32THREAD *g_owner_thread;
static HWND g_viewer;
static HWND g_listeners[MAX_LISTENERS];
static DWORD g_sequence = 1;
static BOOLEAN g_changed;    /* WSF_CLIPBOARDCHANGED: the contents changed since the viewers were told. */
static BOOLEAN g_rendering;  /* WSF_INDELAYEDRENDERING: the owner is answering WM_RENDERFORMAT. */
static BOOLEAN g_host_pending; /* the host clipboard changed while the clipboard was open. */
static ULONG g_host_mask;      /* the kinds the host clipboard holds. */
static ULONG g_host_generation;
static BOOLEAN g_host_fetch_failed; /* a fetch got unsupported: the host only shares text. */
static BOOLEAN g_offer_unsupported; /* the host takes text only, in one piece. */
static ULONG g_offer_sequence;      /* the sequence number the host was last offered. */
static ATOM g_format_png, g_format_html, g_format_url, g_format_effect;

/* ------------------------------------------------------------------ clipboard data objects */

static HANDLE clipdata_create(const void *bytes, ULONG size, BOOLEAN user)
{
    CLIP_DATA *d = W32Alloc(sizeof(CLIP_DATA) + (size ? size : 1));
    if (!d)
        return nullptr;
    memset(d, 0, sizeof(*d));
    d->Size = size;
    if (size && user ? !NT_SUCCESS(MimeCopyFromUser(d->Bytes, bytes, size)) : (memcpy(d->Bytes, bytes, size), FALSE)) {
        W32Free(d);
        return nullptr;
    }
    HANDLE h = UserCreateHandle(&d->Header, USER_TYPE_CLIPDATA);
    if (!h)
        W32Free(d);
    return h;
}

static CLIP_DATA *clipdata_of(HANDLE h)
{
    return h ? (CLIP_DATA *)UserLookup(h, USER_TYPE_CLIPDATA) : nullptr;
}

static void clipdata_destroy(HANDLE h)
{
    CLIP_DATA *d = clipdata_of(h);
    if (d) {
        d->Header.Destroyed = TRUE;
        UserDereference(&d->Header);
    }
}

/* ------------------------------------------------------------------ formats */

enum { FORMAT_PRIVATE, FORMAT_GDI, FORMAT_MEMORY, FORMAT_METAFILE };

/* UT_GetFormatType. */
static int format_type(UINT format)
{
    switch (format) {
    case CF_BITMAP:
    case CF_PALETTE:
    case CF_DSPBITMAP:
        return FORMAT_GDI;
    case CF_METAFILEPICT:
    case CF_ENHMETAFILE:
    case CF_DSPMETAFILEPICT:
    case CF_DSPENHMETAFILE:
        return FORMAT_METAFILE;
    case CF_OWNERDISPLAY:
        return FORMAT_PRIVATE;
    }
    return FORMAT_MEMORY;
}

static BOOLEAN is_dummy(HANDLE h)
{
    return (ULONG_PTR)h - 1 <= 3;
}

static CLIP_FORMAT *find_format(UINT format)
{
    for (ULONG i = 0; format && i < g_format_count; i++)
        if (g_formats[i].Format == format)
            return &g_formats[i];
    return nullptr;
}

/* UT_FreeCBFormat. mime makes no server metafiles, so a metafile format holds nothing of the clipboard's. */
static void free_format(CLIP_FORMAT *f)
{
    HANDLE h = f->Data;
    f->Data = nullptr;
    if (!h)
        return;
    switch (format_type(f->Format)) {
    case FORMAT_PRIVATE:
        if (f->Global)
            clipdata_destroy(h);
        break;
    case FORMAT_MEMORY:
        if (h != DUMMY_TEXT && h != DUMMY_DIB)
            clipdata_destroy(h);
        break;
    case FORMAT_GDI:
        if (h != DUMMY_DIB) {
            GDI_OBJECT *o = GdiLookup(h, 0);
            if (o && !(o->Flags & (GDI_FLAG_STOCK | GDI_FLAG_SYSTEM)))
                GdiDeleteObject(o);
        }
        break;
    }
}

static void empty_formats(void)
{
    for (ULONG i = 0; i < g_format_count; i++)
        free_format(&g_formats[i]);
    g_format_count = 0;
}

static BOOLEAN caller_has_open(W32THREAD *t)
{
    return t && g_open_thread == t;
}

/* InternalSetClipboardData, less its check that the clipboard is open. a change counts in the sequence number unless
 * the owner is rendering. */
static BOOL set_format(UINT format, HANDLE data, BOOL global, BOOL change)
{
    if (!format) {
        W32SetLastError(ERROR_CLIPBOARD_NOT_OPEN);
        return FALSE;
    }
    CLIP_FORMAT *f = find_format(format);
    if (f) {
        free_format(f);
    } else if (g_format_count < MAX_CLIP_FORMATS) {
        f = &g_formats[g_format_count++];
        memset(f, 0, sizeof(*f));
        f->Format = format;
    } else {
        W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    f->Data = data;
    f->Global = global;
    f->HostKind = 0;
    if (change) {
        g_changed = TRUE;
        if (!g_rendering)
            g_sequence++;
    }
    return TRUE;
}

static void make_public(HANDLE h)
{
    GDI_OBJECT *o = GdiLookup(h, 0);
    if (o)
        o->OwnerPid = 0;
}

/*
 * MungeClipData: the formats the system derives from the ones a program set, in windows' order. the locale and the
 * other text formats, the other metafile format, then the other image formats. the screen has no palette, so no
 * CF_PALETTE is made.
 */
static void synthesize_formats(void)
{
    BOOLEAN text = find_format(CF_TEXT) != nullptr, oem = find_format(CF_OEMTEXT) != nullptr,
            unicode = find_format(CF_UNICODETEXT) != nullptr;
    if (text || oem || unicode) {
        if (!find_format(CF_LOCALE)) {
            DWORD lcid = W32GetThread() ? LOWORD((ULONG_PTR)KeyboardCurrentLayout()) : 0;
            if (!lcid)
                lcid = 0x0409;
            HANDLE h = clipdata_create(&lcid, sizeof(lcid), FALSE);
            if (h && !set_format(CF_LOCALE, h, FALSE, TRUE))
                clipdata_destroy(h);
        }
        if (!text)
            set_format(CF_TEXT, DUMMY_TEXT, FALSE, TRUE);
        if (!oem)
            set_format(CF_OEMTEXT, DUMMY_TEXT, FALSE, TRUE);
        if (!unicode)
            set_format(CF_UNICODETEXT, DUMMY_TEXT, FALSE, TRUE);
    }
    CLIP_FORMAT *m;
    if (!find_format(CF_METAFILEPICT) && (m = find_format(CF_ENHMETAFILE)))
        set_format(CF_METAFILEPICT, m->Data ? DUMMY_METACLONE : DUMMY_METARENDER, FALSE, TRUE);
    else if (!find_format(CF_ENHMETAFILE) && (m = find_format(CF_METAFILEPICT)))
        set_format(CF_ENHMETAFILE, m->Data ? DUMMY_METACLONE : DUMMY_METARENDER, FALSE, TRUE);
    BOOLEAN bitmap = find_format(CF_BITMAP) != nullptr, dib = find_format(CF_DIB) != nullptr,
            v5 = find_format(CF_DIBV5) != nullptr;
    if (!bitmap) {
        if (!dib && !v5)
            return;
        set_format(CF_BITMAP, DUMMY_DIB, FALSE, TRUE);
    }
    if (!dib)
        set_format(CF_DIB, DUMMY_DIB, FALSE, TRUE);
    if (!v5)
        set_format(CF_DIBV5, DUMMY_DIB, FALSE, TRUE);
}

/* xxxDrawClipboard: the viewer is told, the listeners get the count of formats. */
static void draw_clipboard(BOOLEAN posted)
{
    g_changed = FALSE;
    WND *v = g_viewer ? WndLookup(g_viewer) : nullptr;
    if (!v)
        g_viewer = nullptr;
    else if (posted)
        QueuePost(v->Thread, g_viewer, WM_DRAWCLIPBOARD, (WPARAM)g_owner, 0);
    else
        MsgSendEvent(v, WM_DRAWCLIPBOARD, (WPARAM)g_owner, 0);
    for (ULONG i = 0; i < MAX_LISTENERS; i++) {
        WND *w = g_listeners[i] ? WndLookup(g_listeners[i]) : nullptr;
        if (!w) {
            g_listeners[i] = nullptr;
            continue;
        }
        QueuePost(w->Thread, g_listeners[i], WM_CLIPBOARDUPDATE, g_format_count, 0);
    }
}

/* ------------------------------------------------------------------ host clipboard */

#define HOST_CHUNK 65536

static PUCHAR g_host_page; /* hypercall bounce buffer, used under the user lock. */

static BOOLEAN host_page(void)
{
    if (!g_host_page)
        g_host_page = MmAllocateContiguousPages(HOST_CHUNK);
    return g_host_page != nullptr;
}

static HANDLE render(UINT format);

static void register_formats(void)
{
    if (!g_format_png) {
        g_format_png = AtomAdd(L"PNG");
        g_format_html = AtomAdd(L"HTML Format");
        g_format_url = AtomAdd(L"UniformResourceLocatorW");
        g_format_effect = AtomAdd(L"Preferred DropEffect");
    }
}

/* maps a host kind to its clipboard format and back. needs the user lock. */
UINT ClipboardFormatOfKind(ULONG kind)
{
    register_formats();
    switch (kind) {
    case MIME_CLIP_TEXT:
        return CF_UNICODETEXT;
    case MIME_CLIP_DIB:
        return CF_DIB;
    case MIME_CLIP_DIBV5:
        return CF_DIBV5;
    case MIME_CLIP_PNG:
        return g_format_png;
    case MIME_CLIP_HTML:
        return g_format_html;
    case MIME_CLIP_HDROP:
        return CF_HDROP;
    case MIME_CLIP_URL:
        return g_format_url;
    case MIME_CLIP_DROPEFFECT:
        return g_format_effect;
    }
    return 0;
}

ULONG ClipboardKindOfFormat(UINT format)
{
    for (ULONG kind = 1; kind <= MIME_CLIP_DROPEFFECT; kind <<= 1)
        if (format && ClipboardFormatOfKind(kind) == format)
            return kind;
    return 0;
}

/* a format a program stored, not one the system derives or the host owns. */
static CLIP_FORMAT *own_format(UINT format)
{
    CLIP_FORMAT *f = find_format(format);
    return f && !is_dummy(f->Data) && !f->HostKind ? f : nullptr;
}

static ULONG offerable_kinds(void)
{
    register_formats();
    ULONG mask = 0;
    if (own_format(CF_UNICODETEXT) || own_format(CF_TEXT) || own_format(CF_OEMTEXT))
        mask |= MIME_CLIP_TEXT;
    if (own_format(CF_DIB) || own_format(CF_BITMAP))
        mask |= MIME_CLIP_DIB;
    if (own_format(CF_DIBV5))
        mask |= MIME_CLIP_DIBV5;
    if (own_format(g_format_png))
        mask |= MIME_CLIP_PNG;
    if (own_format(g_format_html))
        mask |= MIME_CLIP_HTML;
    if (own_format(CF_HDROP))
        mask |= MIME_CLIP_HDROP;
    if (own_format(g_format_url))
        mask |= MIME_CLIP_URL;
    /* the drop effect says whether the files were cut, so it goes with them. */
    if ((mask & MIME_CLIP_HDROP) && own_format(g_format_effect))
        mask |= MIME_CLIP_DROPEFFECT;
    return mask;
}

/* 32 bit dib, bottom row first. */
static PUCHAR bitmap_to_dib(HANDLE bitmap, SIZE_T *size)
{
    SURFACE *s = SurfaceLookup((HBITMAP)bitmap);
    if (!s || s->Width <= 0 || s->Height <= 0 || s->Width > 32768 || s->Height > 32768)
        return nullptr;
    SIZE_T stride = (SIZE_T)s->Width * 4, total = sizeof(BITMAPINFOHEADER) + stride * (SIZE_T)s->Height;
    PUCHAR dib = W32Alloc(total);
    if (!dib)
        return nullptr;
    BITMAPINFOHEADER *h = (BITMAPINFOHEADER *)dib;
    h->biSize = sizeof(*h);
    h->biWidth = s->Width;
    h->biHeight = s->Height;
    h->biPlanes = 1;
    h->biBitCount = 32;
    h->biCompression = BI_RGB;
    h->biSizeImage = (DWORD)(stride * (SIZE_T)s->Height);
    for (LONG row = 0; row < s->Height; row++) {
        PULONG out = (PULONG)(dib + sizeof(*h) + stride * (SIZE_T)row);
        for (LONG x = 0; x < s->Width; x++)
            out[x] = SurfaceGetPixel(s, x, s->Height - 1 - row) & 0x00FFFFFF;
    }
    *size = total;
    return dib;
}

/*
 * a delayed format is rendered first, which drops the user lock while the owner answers. text comes back as
 * utf-16 without its terminator, other kinds as the raw format bytes.
 */
static PUCHAR gather(ULONG kind, SIZE_T *size)
{
    UINT candidates[3] = {0, 0, 0};
    switch (kind) {
    case MIME_CLIP_TEXT:
        candidates[0] = CF_UNICODETEXT;
        candidates[1] = CF_TEXT;
        candidates[2] = CF_OEMTEXT;
        break;
    case MIME_CLIP_DIB:
        candidates[0] = CF_DIB;
        candidates[1] = CF_BITMAP;
        break;
    case MIME_CLIP_DIBV5:
        candidates[0] = CF_DIBV5;
        break;
    case MIME_CLIP_PNG:
        candidates[0] = g_format_png;
        break;
    case MIME_CLIP_HTML:
        candidates[0] = g_format_html;
        break;
    case MIME_CLIP_HDROP:
        candidates[0] = CF_HDROP;
        break;
    case MIME_CLIP_URL:
        candidates[0] = g_format_url;
        break;
    case MIME_CLIP_DROPEFFECT:
        candidates[0] = g_format_effect;
        break;
    }
    for (ULONG i = 0; i < RTL_NUMBER_OF(candidates); i++) {
        UINT id = candidates[i];
        CLIP_FORMAT *f = own_format(id);
        if (!f)
            continue;
        if (!f->Data) {
            render(id);
            f = own_format(id);
            if (!f || !f->Data)
                continue;
        }
        if (format_type(id) == FORMAT_GDI) {
            PUCHAR dib = bitmap_to_dib(f->Data, size);
            if (dib)
                return dib;
            continue;
        }
        CLIP_DATA *cd = clipdata_of(f->Data);
        if (!cd)
            continue;
        if (kind != MIME_CLIP_TEXT) {
            PUCHAR copy = W32Alloc(cd->Size ? cd->Size : 1);
            if (copy)
                memcpy(copy, cd->Bytes, cd->Size);
            *size = cd->Size;
            return copy;
        }
        SIZE_T chars = 0;
        if (id == CF_UNICODETEXT) {
            const WCHAR *w = (const WCHAR *)cd->Bytes;
            SIZE_T max = cd->Size / sizeof(WCHAR);
            while (chars < max && w[chars])
                chars++;
            PUCHAR copy = W32Alloc(chars * sizeof(WCHAR) + 2);
            if (copy)
                memcpy(copy, w, chars * sizeof(WCHAR));
            *size = chars * sizeof(WCHAR);
            return copy;
        }
        /* ansi and oem text are widened as latin 1, which covers ascii. */
        while (chars < cd->Size && cd->Bytes[chars])
            chars++;
        PWCHAR wide = W32Alloc(chars * sizeof(WCHAR) + 2);
        if (!wide)
            return nullptr;
        for (SIZE_T k = 0; k < chars; k++)
            wide[k] = cd->Bytes[k];
        *size = chars * sizeof(WCHAR);
        return (PUCHAR)wide;
    }
    return nullptr;
}

/* sends the answer in chunks, or an empty answer. runs without the user lock. */
static void provide(ULONG request, const UCHAR *data, SIZE_T size)
{
    if (!data || !size) {
        HalMimeHypercall(MIME_HC_CLIP_PROVIDE, request, 0, 0, 0, MIME_CLIP_NONE, 0, nullptr);
        return;
    }
    PUCHAR page = MmAllocateContiguousPages(HOST_CHUNK);
    if (!page) {
        HalMimeHypercall(MIME_HC_CLIP_PROVIDE, request, 0, 0, 0, MIME_CLIP_NONE, 0, nullptr);
        return;
    }
    ULONG64 pa = (ULONG64)MmGetPhysicalAddress(page).QuadPart;
    for (SIZE_T offset = 0; offset < size;) {
        SIZE_T n = size - offset < HOST_CHUNK ? size - offset : HOST_CHUNK;
        memcpy(page, data + offset, n);
        if (HalMimeHypercall(MIME_HC_CLIP_PROVIDE, request, pa, n, offset, size, 0, nullptr) != MIME_HC_STATUS_OK)
            break;
        offset += n;
    }
    MmFreeContiguousPages(page, HOST_CHUNK);
}

typedef struct CLIP_REQUEST {
    ULONG Kind;
    ULONG Id;
    ULONG Sequence;
} CLIP_REQUEST;

/* one thread per host paste, since the owner of a delayed format may be slow to answer. */
static void NTAPI request_thread(PVOID context)
{
    CLIP_REQUEST *r = context;
    PUCHAR data = nullptr;
    SIZE_T size = 0;
    UserEnter();
    if (r->Sequence == g_sequence) {
        data = gather(r->Kind, &size);
        /* something else may have taken the clipboard over while the owner rendered. */
        if (r->Sequence != g_sequence) {
            W32Free(data);
            data = nullptr;
        }
    }
    UserLeave();
    provide(r->Id, data, size);
    W32Free(data);
    W32Free(r);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

void ClipboardHostRequest(ULONG kind, ULONG id)
{
    CLIP_REQUEST *r = W32Alloc(sizeof(*r));
    HANDLE thread;
    if (r) {
        *r = (CLIP_REQUEST){kind, id, g_offer_sequence};
        if (NT_SUCCESS(PsCreateSystemThread(&thread, 0, nullptr, nullptr, nullptr, request_thread, r))) {
            ZwClose(thread);
            return;
        }
        W32Free(r);
    }
    HalMimeHypercall(MIME_HC_CLIP_PROVIDE, id, 0, 0, 0, MIME_CLIP_NONE, 0, nullptr);
}

/* for hosts that only take text. sends an empty text when there is none. */
static void push_text_to_host(void)
{
    if (!host_page())
        return;
    SIZE_T size = 0;
    PUCHAR text = gather(MIME_CLIP_TEXT, &size);
    ULONG64 total = size;
    ULONG64 offset = 0;
    do {
        ULONG64 n = total - offset < HOST_CHUNK ? total - offset : HOST_CHUNK;
        if (n)
            memcpy(g_host_page, text + offset, (SIZE_T)n);
        if (HalMimeHypercall(MIME_HC_CLIP_SET, (ULONG64)MmGetPhysicalAddress(g_host_page).QuadPart, n, offset, total, 0,
                             0, nullptr) != MIME_HC_STATUS_OK)
            break;
        offset += n;
    } while (offset < total);
    W32Free(text);
}

/* the host only asks for the data of a kind when it is pasted. */
static void offer_to_host(void)
{
    if (g_offer_unsupported) {
        push_text_to_host();
        return;
    }
    /* unchanged contents that came from the host still belong to it. */
    ULONG mask = offerable_kinds();
    g_offer_sequence = g_sequence;
    if (HalMimeHypercall(MIME_HC_CLIP_OFFER, mask, 0, 0, 0, 0, 0, nullptr) == MIME_HC_STATUS_UNSUPPORTED) {
        g_offer_unsupported = TRUE;
        push_text_to_host();
    }
}

/* leaves the format empty when the host has no data. */
static void fetch_host(CLIP_FORMAT *f)
{
    if (!host_page())
        return;
    ULONG64 pa = (ULONG64)MmGetPhysicalAddress(g_host_page).QuadPart;
    ULONG64 total = 0, status;
    if (g_host_fetch_failed) {
        status = f->HostKind == MIME_CLIP_TEXT ? HalMimeHypercall(MIME_HC_CLIP_GET, pa, 0, 0, 0, 0, 0, &total)
                                               : MIME_HC_STATUS_UNSUPPORTED;
    } else {
        status = HalMimeHypercall(MIME_HC_CLIP_FETCH, f->HostKind, pa, 0, 0, g_host_generation, 0, &total);
        /* a text-only host answers unsupported: its text comes through the older call. */
        if (status == MIME_HC_STATUS_UNSUPPORTED) {
            g_host_fetch_failed = TRUE;
            status = f->HostKind == MIME_CLIP_TEXT ? HalMimeHypercall(MIME_HC_CLIP_GET, pa, 0, 0, 0, 0, 0, &total)
                                                   : MIME_HC_STATUS_UNSUPPORTED;
        }
    }
    if (status != MIME_HC_STATUS_OK || !total || total > (256u << 20))
        return;
    PUCHAR data = W32Alloc((SIZE_T)total + sizeof(WCHAR));
    if (!data)
        return;
    ULONG64 offset = 0;
    while (offset < total) {
        ULONG64 n = total - offset < HOST_CHUNK ? total - offset : HOST_CHUNK;
        ULONG64 now = 0;
        if (g_host_fetch_failed)
            status = HalMimeHypercall(MIME_HC_CLIP_GET, pa, n, offset, 0, 0, 0, &now);
        else
            status = HalMimeHypercall(MIME_HC_CLIP_FETCH, f->HostKind, pa, n, offset, g_host_generation, 0, &now);
        if (status != MIME_HC_STATUS_OK || now != total) {
            /* the host contents changed meanwhile: a new notification follows. */
            W32Free(data);
            return;
        }
        memcpy(data + offset, g_host_page, (SIZE_T)n);
        offset += n;
    }
    /* text carries its terminator, which the host leaves out. */
    if (f->HostKind == MIME_CLIP_TEXT)
        *(PWCHAR)(data + total) = 0;
    f->Data = clipdata_create(data, (ULONG)total + (f->HostKind == MIME_CLIP_TEXT ? sizeof(WCHAR) : 0), FALSE);
    f->Global = f->Data != nullptr;
    W32Free(data);
}

static void add_host_format(UINT format, ULONG kind)
{
    if (!format || g_format_count >= MAX_CLIP_FORMATS)
        return;
    CLIP_FORMAT *f = &g_formats[g_format_count++];
    memset(f, 0, sizeof(*f));
    f->Format = format;
    f->HostKind = kind;
}

/* a host application copied: take over its contents, read lazily. */
static void pull_from_host(void)
{
    WND *old = g_owner ? WndLookup(g_owner) : nullptr;
    if (old)
        QueuePost(old->Thread, g_owner, WM_DESTROYCLIPBOARD, 0, 0);
    empty_formats();
    g_owner = nullptr;
    g_owner_thread = nullptr;
    register_formats();
    if (g_host_mask & MIME_CLIP_TEXT)
        add_host_format(CF_UNICODETEXT, MIME_CLIP_TEXT);
    if (g_host_mask & MIME_CLIP_PNG)
        add_host_format(g_format_png, MIME_CLIP_PNG);
    if (g_host_mask & MIME_CLIP_DIBV5)
        add_host_format(CF_DIBV5, MIME_CLIP_DIBV5);
    if (g_host_mask & MIME_CLIP_DIB)
        add_host_format(CF_DIB, MIME_CLIP_DIB);
    if (g_host_mask & MIME_CLIP_HTML)
        add_host_format(g_format_html, MIME_CLIP_HTML);
    if (g_host_mask & MIME_CLIP_HDROP)
        add_host_format(CF_HDROP, MIME_CLIP_HDROP);
    if (g_host_mask & MIME_CLIP_URL)
        add_host_format(g_format_url, MIME_CLIP_URL);
    if (g_host_mask & MIME_CLIP_DROPEFFECT)
        add_host_format(g_format_effect, MIME_CLIP_DROPEFFECT);
    synthesize_formats();
    g_sequence++;
    /* the host no longer holds what the guest offered. */
    g_offer_sequence = g_sequence;
    /* posted rather than sent: this runs on the input thread. */
    draw_clipboard(TRUE);
}

void ClipboardHostChanged(ULONG mask, ULONG generation)
{
    g_host_mask = mask;
    g_host_generation = generation;
    if (g_open_thread)
        g_host_pending = TRUE;
    else
        pull_from_host();
}

/* ------------------------------------------------------------------ reading */

static void fetch_host(CLIP_FORMAT *f);

/* xxxGetRenderData: the owner sets the data in WM_RENDERFORMAT, which is no change of the contents. */
static HANDLE render(UINT format)
{
    CLIP_FORMAT *f = find_format(format);
    if (f && f->HostKind) {
        if (!f->Data)
            fetch_host(f);
    } else {
        WND *owner = g_owner ? WndLookup(g_owner) : nullptr;
        if (owner) {
            BOOLEAN rendering = g_rendering, changed = g_changed;
            g_rendering = TRUE;
            UserReference(&owner->Header);
            MsgSendKernel(owner, WM_RENDERFORMAT, format, 0, MIME_LPARAM_VALUE, 0);
            UserDereference(&owner->Header);
            g_rendering = rendering;
            g_changed = changed;
        }
    }
    f = find_format(format);
    return f ? f->Data : nullptr;
}

static HANDLE get_data(UINT format, GETCLIPBDATA *d);

/* xxxGetDummyText: the stored text user32 converts, of the unicode format first, with the locale it was set in. */
static HANDLE dummy_text(UINT format, GETCLIPBDATA *d)
{
    UINT first, second;
    switch (format) {
    case CF_TEXT:
        first = CF_UNICODETEXT, second = CF_OEMTEXT;
        break;
    case CF_OEMTEXT:
        first = CF_UNICODETEXT, second = CF_TEXT;
        break;
    case CF_UNICODETEXT:
        first = CF_TEXT, second = CF_OEMTEXT;
        break;
    default:
        return nullptr;
    }
    CLIP_FORMAT *f = find_format(first);
    if (!f)
        return nullptr;
    UINT source = first;
    if (f->Data == DUMMY_TEXT) {
        CLIP_FORMAT *s = find_format(second);
        if (!s || s->Data == DUMMY_TEXT)
            return nullptr;
        source = second;
    }
    if (!get_data(source, d) || !(f = find_format(source)))
        return nullptr;
    d->uFmtRet = f->Format;
    CLIP_FORMAT *locale = find_format(CF_LOCALE);
    d->hLocale = locale ? locale->Data : nullptr;
    return f->Data;
}

static HANDLE stored(UINT format, GETCLIPBDATA *d)
{
    CLIP_FORMAT *f = find_format(format);
    return f && f->Data != DUMMY_DIB ? get_data(format, d) : nullptr;
}

/* a converted image takes the place of its dummy, or is dropped when the format went meanwhile. */
static BOOLEAN keep_converted(UINT format, HANDLE h, GETCLIPBDATA *d)
{
    CLIP_FORMAT *f = find_format(format);
    if (!f)
        return FALSE;
    free_format(f);
    f->Data = h;
    d->uFmtRet = format;
    return TRUE;
}

/* xxxGetDummyBitmap: user32 makes the bitmap of a version 5 dib, the kernel the one of a plain dib. */
static HANDLE dummy_bitmap(GETCLIPBDATA *d)
{
    HANDLE h = stored(CF_DIBV5, d);
    if (h) {
        d->uFmtRet = CF_DIBV5;
        d->hLocale = nullptr;
        return h;
    }
    CLIP_DATA *dib = clipdata_of(stored(CF_DIB, d));
    HBITMAP bitmap = dib ? GdiBitmapFromPackedDib(dib->Bytes, dib->Size) : nullptr;
    if (!bitmap)
        return nullptr;
    if (!keep_converted(CF_BITMAP, bitmap, d)) {
        GDI_OBJECT *o = GdiLookup(bitmap, 0);
        if (o)
            GdiDeleteObject(o);
        return nullptr;
    }
    make_public(bitmap);
    return bitmap;
}

/* xxxGetDummyDib: user32 converts a version 5 dib, the kernel reads the bits of a bitmap. */
static HANDLE dummy_dib(GETCLIPBDATA *d)
{
    HANDLE h = stored(CF_DIBV5, d);
    if (h) {
        d->uFmtRet = CF_DIBV5;
        d->hLocale = nullptr;
        return h;
    }
    HANDLE bitmap = stored(CF_BITMAP, d);
    SIZE_T size = 0;
    PUCHAR dib = bitmap ? GdiPackedDibFromBitmap(bitmap, &size) : nullptr;
    h = dib ? clipdata_create(dib, (ULONG)size, FALSE) : nullptr;
    W32Free(dib);
    if (h && !keep_converted(CF_DIB, h, d)) {
        clipdata_destroy(h);
        h = nullptr;
    }
    return h;
}

/* SizeOfDibColorTable. */
static ULONG dib_table_size(const BITMAPINFOHEADER *h)
{
    switch (h->biCompression) {
    case BI_BITFIELDS:
        return h->biBitCount == 16 || h->biBitCount == 32 ? 12 : 0;
    case BI_RLE8:
        return 1024;
    case BI_RLE4:
        return 64;
    case BI_RGB:
        if (h->biClrUsed)
            return 4 * h->biClrUsed;
        return h->biBitCount <= 8 ? 4u << h->biBitCount : 0;
    }
    return 0;
}

/* DIBtoDIBV5: the header grows to 124 bytes in srgb, the masks or the table and the bits follow it. */
static PUCHAR dib_to_v5(const UCHAR *dib, SIZE_T size, ULONG *out_size)
{
    if (size < sizeof(BITMAPINFOHEADER))
        return nullptr;
    const BITMAPINFOHEADER *h = (const BITMAPINFOHEADER *)dib;
    if (h->biSize != sizeof(BITMAPINFOHEADER))
        return nullptr;
    ULONG64 bits = (ULONG64)(ULONG)h->biWidth * h->biBitCount;
    ULONG height = h->biHeight < 0 ? (ULONG)-h->biHeight : (ULONG)h->biHeight;
    ULONG64 image = bits > 0xFFFFFFFF ? ~0ull : (ULONG64)height * ((((ULONG)bits + 31) >> 3) & ~3u);
    ULONG table = dib_table_size(h);
    if (image > 0xFFFFFFFF || size < sizeof(*h) + table + image)
        return nullptr;
    ULONG total = 124 + table + (ULONG)image;
    PUCHAR v5 = W32Alloc(total);
    if (!v5)
        return nullptr;
    memset(v5, 0, 124);
    memcpy(v5, dib, sizeof(*h));
    *(PULONG)v5 = 124;
    *(PULONG)(v5 + 56) = 0x73524742; /* LCS_sRGB. */
    *(PULONG)(v5 + 108) = 4;         /* LCS_GM_IMAGES. */
    if (h->biCompression == BI_BITFIELDS && (h->biBitCount == 16 || h->biBitCount == 32))
        memcpy(v5 + 40, dib + sizeof(*h), 12);
    memcpy(v5 + 124, dib + sizeof(*h), table + (SIZE_T)image);
    *out_size = total;
    return v5;
}

/* xxxGetDummyDibV5: the kernel converts a plain dib, or the bits of a bitmap. */
static HANDLE dummy_dibv5(GETCLIPBDATA *d)
{
    PUCHAR v5 = nullptr;
    ULONG size = 0;
    CLIP_DATA *dib = clipdata_of(stored(CF_DIB, d));
    if (dib)
        v5 = dib_to_v5(dib->Bytes, dib->Size, &size);
    if (!v5) {
        HANDLE bitmap = stored(CF_BITMAP, d);
        SIZE_T n = 0;
        PUCHAR plain = bitmap ? GdiPackedDibFromBitmap(bitmap, &n) : nullptr;
        if (plain) {
            v5 = dib_to_v5(plain, n, &size);
            W32Free(plain);
        }
    }
    HANDLE h = v5 ? clipdata_create(v5, size, FALSE) : nullptr;
    W32Free(v5);
    if (h && !keep_converted(CF_DIBV5, h, d)) {
        clipdata_destroy(h);
        h = nullptr;
    }
    return h;
}

/* xxxGetClipboardData. d->uFmtRet comes in as the asked format and leaves as the one of the data. */
static HANDLE get_data(UINT format, GETCLIPBDATA *d)
{
    CLIP_FORMAT *f = find_format(format);
    if (!f) {
        W32SetLastError(ERROR_NOT_FOUND);
        return nullptr;
    }
    if (f->Data == DUMMY_METARENDER || f->Data == DUMMY_METACLONE) {
        format = format == CF_ENHMETAFILE ? CF_METAFILEPICT : format == CF_METAFILEPICT ? CF_ENHMETAFILE : format;
        if (!(f = find_format(format)))
            return nullptr;
    }
    HANDLE h = f->Data;
    if (!h || h == DUMMY_METARENDER) {
        h = render(format);
    } else if (h == DUMMY_DIB) {
        h = format == CF_BITMAP ? dummy_bitmap(d) : format == CF_DIB ? dummy_dib(d) : format == CF_DIBV5 ? dummy_dibv5(d) : nullptr;
    } else if (h == DUMMY_TEXT) {
        h = dummy_text(format, d);
    } else {
        d->fGlobalHandle = f->Global;
        return h;
    }
    if (!(f = find_format(format)))
        return nullptr;
    d->fGlobalHandle = f->Global;
    return h;
}

/* ------------------------------------------------------------------ cleanup */

/*
 * xxxDisownClipboard: the owner gets WM_RENDERALLFORMATS before WM_DESTROY and opens the clipboard to set what it
 * renders. the formats it leaves delayed go, as does a derived text whose source went, which counts as a change.
 */
void ClipboardDisown(WND *w)
{
    HWND h = WndHandle(w);
    if (g_owner != h)
        return;
    MsgSendKernel(w, WM_RENDERALLFORMATS, 0, 0, MIME_LPARAM_VALUE, 0);
    ULONG kept = 0;
    BOOLEAN text = FALSE;
    for (ULONG i = 0; i < g_format_count; i++) {
        CLIP_FORMAT *f = &g_formats[i];
        if (!f->Data || (f->Data == DUMMY_TEXT && !text))
            continue;
        if (f->Data != DUMMY_TEXT && (f->Format == CF_TEXT || f->Format == CF_OEMTEXT || f->Format == CF_UNICODETEXT))
            text = TRUE;
        g_formats[kept++] = *f;
    }
    if (g_owner == h) {
        g_owner = nullptr;
        g_owner_thread = nullptr;
    }
    if (kept != g_format_count) {
        g_changed = TRUE;
        g_sequence++;
    }
    g_format_count = kept;
    if (g_changed) {
        draw_clipboard(FALSE);
        synthesize_formats();
        offer_to_host();
    }
}

void ClipboardWindowDestroyed(WND *w)
{
    HWND h = WndHandle(w);
    if (g_open_window == h)
        g_open_window = nullptr;
    if (g_owner == h) {
        ULONG kept = 0;
        for (ULONG i = 0; i < g_format_count; i++) {
            if (!g_formats[i].Data && !g_formats[i].HostKind)
                continue;
            g_formats[kept++] = g_formats[i];
        }
        BOOLEAN dropped = kept != g_format_count;
        g_format_count = kept;
        g_owner = nullptr;
        g_owner_thread = nullptr;
        if (dropped) {
            g_sequence++;
            offer_to_host();
        }
    }
    if (g_viewer == h)
        g_viewer = nullptr;
    for (ULONG i = 0; i < MAX_LISTENERS; i++)
        if (g_listeners[i] == h)
            g_listeners[i] = nullptr;
}

void ClipboardThreadDestroyed(W32THREAD *t)
{
    if (g_open_thread == t) {
        g_open_thread = nullptr;
        g_open_window = nullptr;
        if (g_host_pending) {
            g_host_pending = FALSE;
            pull_from_host();
        }
    }
    if (g_owner_thread == t)
        g_owner_thread = nullptr;
}

/* ------------------------------------------------------------------ services */

/* *empty_client tells user32 to forget the handles it made for formats of another process. */
BOOL NTAPI NtUserOpenClipboard(HWND owner, BOOL *empty_client)
{
    UserEnter();
    W32THREAD *t = W32GetThread();
    WND *w = owner ? WndLookup(owner) : nullptr;
    BOOL ok = FALSE, empty = FALSE;
    ULONG error = 0;
    if (owner && !w) {
        error = ERROR_INVALID_WINDOW_HANDLE;
    } else if (!t) {
        error = ERROR_ACCESS_DENIED;
    } else if (g_open_thread == t && g_open_window == owner) {
        ok = TRUE;
    } else if (g_open_thread) {
        error = ERROR_ACCESS_DENIED;
    } else {
        g_open_thread = t;
        g_open_window = owner;
        WND *o = g_owner ? WndLookup(g_owner) : nullptr;
        empty = !o || !o->Thread || o->Thread->Process != t->Process;
        ok = TRUE;
    }
    UserLeave();
    if (empty_client && !NT_SUCCESS(MimeCopyToUser(empty_client, &empty, sizeof(empty))))
        ok = FALSE;
    if (error)
        W32SetLastError(error);
    return ok;
}

/* xxxCloseClipboard: a change is completed with the derived formats, and the viewers and the host are told. */
BOOL NTAPI NtUserCloseClipboard(void)
{
    UserEnter();
    W32THREAD *t = W32GetThread();
    BOOL ok = caller_has_open(t);
    if (ok) {
        if (g_changed)
            synthesize_formats();
        g_open_thread = nullptr;
        g_open_window = nullptr;
        if (g_changed) {
            /* contents written after the host change are newer than it. */
            g_host_pending = FALSE;
            offer_to_host();
            draw_clipboard(FALSE);
        } else if (g_host_pending) {
            g_host_pending = FALSE;
            pull_from_host();
        }
    }
    UserLeave();
    if (!ok)
        W32SetLastError(ERROR_CLIPBOARD_NOT_OPEN);
    return ok;
}

BOOL NTAPI NtUserEmptyClipboard(void)
{
    if (W32UiLimited(W32_UILIMIT_WRITECLIPBOARD)) {
        W32SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    UserEnter();
    W32THREAD *t = W32GetThread();
    BOOL ok = caller_has_open(t);
    if (ok) {
        /* like windows, the owner gets WM_DESTROYCLIPBOARD even when it is the one emptying the clipboard. */
        WND *old = g_owner ? WndLookup(g_owner) : nullptr;
        if (old)
            MsgSendKernel(old, WM_DESTROYCLIPBOARD, 0, 0, MIME_LPARAM_VALUE, 0);
        empty_formats();
        g_owner = g_open_window;
        g_owner_thread = g_open_window ? t : nullptr;
        g_changed = TRUE;
        g_rendering = FALSE;
        g_sequence++;
    }
    UserLeave();
    if (!ok)
        W32SetLastError(ERROR_CLIPBOARD_NOT_OPEN);
    return ok;
}

/*
 * the handle is a clipboard data object when data->fGlobalHandle says so, a gdi handle for the gdi formats, any value
 * for a private format, or null for delayed rendering. the clipboard must be open, by any thread: the owner renders a
 * delayed format while the reader has it open.
 */
BOOL NTAPI NtUserSetClipboardData(UINT format, HANDLE handle, const SETCLIPBDATA *data)
{
    if (W32UiLimited(W32_UILIMIT_WRITECLIPBOARD)) {
        W32SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    SETCLIPBDATA d;
    if (!data || !NT_SUCCESS(MimeCopyFromUser(&d, data, sizeof(d)))) {
        W32SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    UserEnter();
    BOOL ok = FALSE;
    if (is_dummy(handle)) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
    } else if (!g_open_thread && !g_rendering) {
        W32SetLastError(ERROR_CLIPBOARD_NOT_OPEN);
    } else {
        ok = set_format(format, handle, d.fGlobalHandle != 0, d.fIncSerialNumber != 0);
        if (ok && handle && (format == CF_BITMAP || format == CF_PALETTE))
            make_public(handle);
    }
    UserLeave();
    return ok;
}

HANDLE NTAPI NtUserGetClipboardData(UINT format, GETCLIPBDATA *user_data)
{
    W32SetLastError(0);
    if (W32UiLimited(W32_UILIMIT_READCLIPBOARD)) {
        W32SetLastError(ERROR_ACCESS_DENIED);
        return nullptr;
    }
    UserEnter();
    GETCLIPBDATA d = {format, FALSE, nullptr};
    HANDLE h = nullptr;
    if (!caller_has_open(W32GetThread()))
        W32SetLastError(ERROR_CLIPBOARD_NOT_OPEN);
    else
        h = get_data(format, &d);
    UserLeave();
    if (h && !NT_SUCCESS(MimeCopyToUser(user_data, &d, sizeof(d)))) {
        W32SetLastError(ERROR_NOACCESS);
        h = nullptr;
    }
    return h;
}

HANDLE NTAPI NtUserConvertMemHandle(const void *data, UINT size)
{
    UserEnter();
    HANDLE h = clipdata_create(data, size, TRUE);
    UserLeave();
    return h;
}

/* the size goes to *needed, the bytes to data when it has room for them all. */
NTSTATUS NTAPI NtUserCreateLocalMemHandle(HANDLE handle, PVOID data, UINT size, UINT *needed)
{
    UserEnter();
    CLIP_DATA *cd = clipdata_of(handle);
    NTSTATUS status = STATUS_SUCCESS;
    if (!cd)
        status = STATUS_INVALID_HANDLE;
    else if (needed && !NT_SUCCESS(MimeCopyToUser(needed, &cd->Size, sizeof(UINT))))
        status = STATUS_ACCESS_VIOLATION;
    else if (!data || size < cd->Size)
        status = STATUS_BUFFER_TOO_SMALL;
    else if (!NT_SUCCESS(MimeCopyToUser(data, cd->Bytes, cd->Size)))
        status = STATUS_ACCESS_VIOLATION;
    UserLeave();
    return status;
}

BOOL NTAPI NtUserIsClipboardFormatAvailable(UINT format)
{
    if (W32UiLimited(W32_UILIMIT_READCLIPBOARD)) {
        W32SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    UserEnter();
    BOOL r = find_format(format) != nullptr;
    UserLeave();
    return r;
}

/* includes synthesized formats, and returns the full count even when there is room for fewer. */
BOOL NTAPI NtUserGetUpdatedClipboardFormats(UINT *user_formats, UINT count, UINT *user_out)
{
    if (!user_out) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    UINT formats[MAX_CLIP_FORMATS], n;
    UserEnter();
    n = g_format_count;
    for (UINT i = 0; i < n; i++)
        formats[i] = g_formats[i].Format;
    UserLeave();
    BOOL ok = n <= count && (!n || user_formats);
    if (ok && n && !NT_SUCCESS(MimeCopyToUser(user_formats, formats, n * sizeof(UINT)))) {
        W32SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    if (!NT_SUCCESS(MimeCopyToUser(user_out, &n, sizeof(n)))) {
        W32SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    if (!ok)
        W32SetLastError(ERROR_INSUFFICIENT_BUFFER);
    return ok;
}

int NTAPI NtUserCountClipboardFormats(void)
{
    UserEnter();
    int n = (int)g_format_count;
    UserLeave();
    return n;
}

UINT NTAPI NtUserEnumClipboardFormats(UINT format)
{
    if (W32UiLimited(W32_UILIMIT_READCLIPBOARD)) {
        W32SetLastError(ERROR_ACCESS_DENIED);
        return 0;
    }
    UserEnter();
    W32THREAD *t = W32GetThread();
    UINT next = 0;
    BOOL open = caller_has_open(t);
    if (open) {
        if (!format) {
            next = g_format_count ? g_formats[0].Format : 0;
        } else {
            for (ULONG i = 0; i + 1 < g_format_count; i++)
                if (g_formats[i].Format == format) {
                    next = g_formats[i + 1].Format;
                    break;
                }
        }
    }
    UserLeave();
    W32SetLastError(open ? ERROR_SUCCESS : ERROR_CLIPBOARD_NOT_OPEN);
    return next;
}

int NTAPI NtUserGetClipboardFormatName(UINT format, LPWSTR user_name, int max)
{
    if (max <= 0 || !user_name) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    WCHAR name[256];
    UserEnter();
    /* only registered formats have names; the predefined ones do not. */
    ULONG n = format >= 0xC000 && format <= 0xFFFF ? AtomGetName((ATOM)format, name, RTL_NUMBER_OF(name)) : 0;
    UserLeave();
    if (!n) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (n >= (ULONG)max)
        n = (ULONG)max - 1;
    name[n] = 0;
    if (!NT_SUCCESS(MimeCopyToUser(user_name, name, (n + 1) * sizeof(WCHAR)))) {
        W32SetLastError(ERROR_NOACCESS);
        return 0;
    }
    return (int)n;
}

HWND NTAPI NtUserGetClipboardOwner(void)
{
    UserEnter();
    HWND h = g_owner && WndLookup(g_owner) ? g_owner : nullptr;
    UserLeave();
    return h;
}

HWND NTAPI NtUserGetOpenClipboardWindow(void)
{
    UserEnter();
    HWND h = g_open_thread ? g_open_window : nullptr;
    UserLeave();
    return h;
}

HWND NTAPI NtUserGetClipboardViewer(void)
{
    UserEnter();
    HWND h = g_viewer && WndLookup(g_viewer) ? g_viewer : nullptr;
    UserLeave();
    return h;
}

HWND NTAPI NtUserSetClipboardViewer(HWND viewer)
{
    UserEnter();
    WND *w = WndLookup(viewer);
    HWND next = nullptr;
    if (w) {
        next = g_viewer && WndLookup(g_viewer) ? g_viewer : nullptr;
        g_viewer = viewer;
        /* the new viewer draws the current contents at once. */
        MsgSendKernel(w, WM_DRAWCLIPBOARD, (WPARAM)g_owner, 0, MIME_LPARAM_VALUE, 0);
    }
    UserLeave();
    if (!w)
        W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    return next;
}

BOOL NTAPI NtUserChangeClipboardChain(HWND remove, HWND next)
{
    UserEnter();
    WND *w = WndLookup(remove);
    BOOL r = FALSE;
    if (w) {
        WND *first = g_viewer ? WndLookup(g_viewer) : nullptr;
        if (g_viewer == remove) {
            /* the first viewer leaves: the next one takes its place. */
            g_viewer = next;
            r = TRUE;
        } else if (first) {
            r = (BOOL)MsgSendKernel(first, WM_CHANGECBCHAIN, (WPARAM)remove, (LPARAM)next, MIME_LPARAM_VALUE, 0);
        }
    }
    UserLeave();
    if (!w)
        W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    return r;
}

DWORD NTAPI NtUserGetClipboardSequenceNumber(void)
{
    UserEnter();
    DWORD n = g_sequence;
    UserLeave();
    return n;
}

BOOL NTAPI NtUserAddClipboardFormatListener(HWND hwnd)
{
    UserEnter();
    WND *w = WndLookup(hwnd);
    BOOL ok = FALSE;
    if (w) {
        for (ULONG i = 0; i < MAX_LISTENERS && !ok; i++)
            if (g_listeners[i] == hwnd)
                ok = TRUE;
        for (ULONG i = 0; i < MAX_LISTENERS && !ok; i++)
            if (!g_listeners[i] || !WndLookup(g_listeners[i])) {
                g_listeners[i] = hwnd;
                ok = TRUE;
            }
    }
    UserLeave();
    if (!ok)
        W32SetLastError(w ? ERROR_NOT_ENOUGH_MEMORY : ERROR_INVALID_WINDOW_HANDLE);
    return ok;
}

BOOL NTAPI NtUserRemoveClipboardFormatListener(HWND hwnd)
{
    UserEnter();
    BOOL ok = FALSE;
    for (ULONG i = 0; i < MAX_LISTENERS; i++)
        if (g_listeners[i] == hwnd) {
            g_listeners[i] = nullptr;
            ok = TRUE;
        }
    UserLeave();
    if (!ok)
        W32SetLastError(ERROR_INVALID_PARAMETER);
    return ok;
}

BOOL NTAPI NtUserCheckProcessForClipboardAccess(DWORD pid, PULONG user_result)
{
  (void)pid;
  ULONG access = 1u;
  if (user_result &&
      !NT_SUCCESS(MimeCopyToUser(user_result, &access, sizeof(access)))) {
    W32SetLastError(ERROR_NOACCESS);
    return FALSE;
  }

  return TRUE;
}

BOOL NTAPI NtUserGetClipboardAccessToken(PHANDLE user_token, DWORD access)
{
  (void)access;
  if (!user_token) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  HANDLE tok = nullptr;
  if (!NT_SUCCESS(MimeCopyToUser(user_token, &tok, sizeof(tok)))) {
    W32SetLastError(ERROR_NOACCESS);
    return FALSE;
  }

  return TRUE;
}

BOOL NTAPI NtUserGetClipboardMetadata(UINT format, PVOID user_meta)
{
  if (!user_meta) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  UserEnter();
  BOOLEAN found = FALSE;
  for (ULONG i = 0; i < g_format_count; i++) {
    if (g_formats[i].Format == format) {
      found = TRUE;
      break;
    }
  }
  UserLeave();

  if (!found) {
    W32SetLastError(ERROR_CLIPBOARD_NOT_OPEN);
    return FALSE;
  }

  ULONG zero[4] = {0, 0, 0, 0};
  return NT_SUCCESS(MimeCopyToUser(user_meta, zero, sizeof(zero)));
}

int NTAPI NtUserGetPriorityClipboardFormat(UINT *user_list, int count)
{
  if (count <= 0 || !user_list) {
    return 0;
  }

  if (count > 256) {
    count = 256;
  }

  UINT list[256];
  SIZE_T bytes = (SIZE_T)count * sizeof(UINT);
  if (!NT_SUCCESS(MimeCopyFromUser(list, user_list, bytes))) {
    W32SetLastError(ERROR_NOACCESS);
    return -1;
  }

  UserEnter();
  int found = g_format_count ? -1 : 0;

  if (g_format_count) {
    for (int i = 0; i < count; i++) {
      for (ULONG j = 0; j < g_format_count; j++) {
        if (g_formats[j].Format == list[i]) {
          found = (int)list[i];
          goto done;
        }
      }
    }
  }

done:
  UserLeave();
  return found;
}
