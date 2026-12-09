#include "win32k.h"

/* a rectangle of the page as the surface has it, empty when it is turned inside out. */
static BOOLEAN surface_rect(DC *dc, const RECT *logical, RECT *out)
{
    LONG l = logical->left, t = logical->top, r = logical->right, b = logical->bottom;
    DcLogicalToSurface(dc, &l, &t);
    DcLogicalToSurface(dc, &r, &b);
    *out = (RECT){l, t, r, b};
    return l < r && t < b;
}

/*
 * measured on windows 11, with V what the dc may draw, S the scroll rectangle and C the clip rectangle, all of them
 * everything when not given: the bits of V, S and C move, those that land in V and C are kept, and the update is
 * what of S and of S moved lies in V and C and got no bits. the update comes back in device coordinates.
 */
static void scroll_dc(DC *dc, int dx, int dy, const RECT *scroll, const RECT *clip, REGION *update)
{
    RgnClear(update);
    REGION vis, src, valid;
    RgnInit(&vis);
    RgnInit(&src);
    RgnInit(&valid);
    LONG ox = 0, oy = 0, mx = dx, my = dy;
    DcLogicalToSurface(dc, &ox, &oy);
    DcLogicalToSurface(dc, &mx, &my);
    mx -= ox;
    my -= oy;
    RECT s, c;
    BOOLEAN some = dc->Surface && DcGetClip(dc, &vis);
    if (some && clip)
        some = surface_rect(dc, clip, &c) && RgnCombineRect(&vis, &vis, &c, RGN_AND) && !RgnIsEmpty(&vis);
    if (some && scroll && !surface_rect(dc, scroll, &s))
        some = FALSE;
    if (some) {
        RgnCopy(&src, &vis);
        RgnCopy(update, &vis);
        if (scroll) {
            RgnCombineRect(&src, &src, &s, RGN_AND);
            RECT moved = s;
            RectOffset(&moved, mx, my);
            RgnCombineRect(update, update, &moved, RGN_AND);
            RgnCombine(update, update, &src, RGN_OR);
        }
        RgnCopy(&valid, &src);
        RgnOffset(&valid, mx, my);
        RgnCombine(&valid, &valid, &vis, RGN_AND);
        RgnCombine(update, update, &valid, RGN_DIFF);
        /* a rectangle that lands on bits another one still has to read goes first. */
        BOOLEAN backwards = my > 0 || (my == 0 && mx > 0);
        for (ULONG i = 0; (mx || my) && i < valid.Count; i++) {
            RECT r = valid.Rects[backwards ? valid.Count - 1 - i : i];
            REGION one;
            RgnInit(&one);
            if (RgnSetRect(&one, &r))
                BltSurface(dc->Surface, &one, r.left, r.top, r.right - r.left, r.bottom - r.top, dc->Surface, r.left - mx,
                           r.top - my, SRCCOPY, dc);
            RgnFree(&one);
        }
        if ((mx || my) && !RgnIsEmpty(&valid))
            DcMarkDrawn(dc, &valid.Extents, &valid);
        RgnOffset(update, -dc->Origin.x, -dc->Origin.y);
    }
    RgnFree(&vis);
    RgnFree(&src);
    RgnFree(&valid);
}

static BOOLEAN read_rect(const RECT *user, RECT *out, const RECT **use)
{
    *use = nullptr;
    if (!user)
        return TRUE;
    if (!NT_SUCCESS(MimeCopyFromUser(out, (PVOID)user, sizeof(*out))))
        return FALSE;
    *use = out;
    return TRUE;
}

static void give_update(DC *dc, const REGION *update, HRGN region, RECT *user_rect)
{
    GDI_REGION *out = region ? (GDI_REGION *)GdiLookup(region, GDI_TYPE_REGION) : nullptr;
    if (out)
        RgnCopy(&out->Region, update);
    if (user_rect) {
        RECT box = {0, 0, 0, 0};
        if (!RgnIsEmpty(update)) {
            box = update->Extents;
            if (dc) {
                DcDeviceToLogical(dc, &box.left, &box.top);
                DcDeviceToLogical(dc, &box.right, &box.bottom);
            }
        }
        MimeCopyToUser(user_rect, &box, sizeof(box));
    }
}

BOOL NTAPI NtUserScrollDC(HDC hdc, int dx, int dy, const RECT *user_scroll, const RECT *user_clip, HRGN region,
                          RECT *user_update)
{
    RECT s, c;
    const RECT *scroll, *clip;
    if (!read_rect(user_scroll, &s, &scroll) || !read_rect(user_clip, &c, &clip))
        return FALSE;
    UserEnter();
    DC *dc = DcLookup(hdc);
    if (dc) {
        REGION update;
        RgnInit(&update);
        scroll_dc(dc, dx, dy, scroll, clip, &update);
        give_update(dc, &update, region, user_update);
        RgnFree(&update);
    }
    UserLeave();
    return dc != nullptr;
}

/*
 * xxxScrollWindowEx, measured on windows 11: the rectangles are cut to the client area, the bits the window waits to
 * paint do not move, and that update comes back with the place it scrolls to. nothing is invalidated without
 * SW_INVALIDATE. with SW_SCROLLCHILDREN the children move with no message but a WM_MOVE, sent only when no scroll
 * rectangle was given. the caret moves only for ScrollWindow, which sets 0x8000. without a region to fill and
 * without SW_INVALIDATE the answer is a simple region whenever there is one.
 */
#define SW_SCROLLWINDOW 0x8000

int NTAPI NtUserScrollWindowEx(HWND hwnd, int dx, int dy, const RECT *user_scroll, const RECT *user_clip, HRGN region,
                               RECT *user_update, UINT flags)
{
    RECT s, c;
    const RECT *given_scroll, *given_clip;
    if (!read_rect(user_scroll, &s, &given_scroll) || !read_rect(user_clip, &c, &given_clip))
        return ERROR;
    UserEnter();
    WND *w = WndLookup(hwnd);
    if (!w) {
        W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        UserLeave();
        return ERROR;
    }
    RECT client = {0, 0, w->ClientRect.right - w->ClientRect.left, w->ClientRect.bottom - w->ClientRect.top};
    RECT scroll = client, clip = client;
    BOOLEAN some = TRUE;
    if (given_scroll)
        some = RectIntersect(&scroll, given_scroll, &client);
    if (given_clip && !RectIntersect(&clip, given_clip, &client))
        some = FALSE;
    REGION update;
    RgnInit(&update);
    W32THREAD *t = W32GetThread();
    WND *caret = t && t->Caret.Hwnd && (flags & SW_SCROLLWINDOW) ? WndLookup(t->Caret.Hwnd) : nullptr;
    if (caret != w && !((flags & SW_SCROLLCHILDREN) && caret && WndIsChildOf(caret, w)))
        caret = nullptr;
    if (caret)
        CaretHide(t);
    ULONG dcx = DCX_CACHE | ((flags & SW_SCROLLCHILDREN) ? (w->Style & WS_CLIPSIBLINGS ? DCX_CLIPSIBLINGS : 0) : DCX_USESTYLE);
    HDC hdc = some ? PaintGetDC(w, nullptr, dcx) : nullptr;
    DC *dc = hdc ? DcLookup(hdc) : nullptr;
    if (dc) {
        if (!RgnIsEmpty(&w->Update)) {
            REGION waits;
            RgnInit(&waits);
            RgnCopy(&waits, &w->Update);
            RgnOffset(&waits, dc->Origin.x - w->ClientRect.left, dc->Origin.y - w->ClientRect.top);
            RgnCombine(&dc->VisRgn, &dc->VisRgn, &waits, RGN_DIFF);
            RgnFree(&waits);
        }
        scroll_dc(dc, dx, dy, &scroll, &clip, &update);
        PaintReleaseDC(dc);
        PaintPresent(WndTopLevel(w));
    }
    if (some && !RgnIsEmpty(&w->Update)) {
        REGION old, moved;
        RgnInit(&old);
        RgnInit(&moved);
        RgnCopy(&old, &w->Update);
        RgnOffset(&old, -w->ClientRect.left, -w->ClientRect.top);
        RgnCombineRect(&moved, &old, &scroll, RGN_AND);
        RgnOffset(&moved, dx, dy);
        RgnCombine(&old, &old, &moved, RGN_OR);
        RgnCombineRect(&old, &old, &clip, RGN_AND);
        RgnCombine(&update, &update, &old, RGN_OR);
        RgnFree(&old);
        RgnFree(&moved);
    }
    if (some && (flags & SW_SCROLLCHILDREN) && (dx || dy)) {
        RECT hit = scroll;
        RectOffset(&hit, w->ClientRect.left, w->ClientRect.top);
        WndOffsetChildren(w, dx, dy, given_scroll ? &hit : nullptr);
        ULONG count = 0;
        for (WND *child = w->FirstChild; child && !given_scroll; child = child->Next)
            count++;
        HWND *moved = count ? W32Alloc(count * sizeof(HWND)) : nullptr;
        count = 0;
        for (WND *child = w->FirstChild; child && moved; child = child->Next)
            moved[count++] = WndHandle(child);
        for (ULONG i = 0; moved && i < count; i++) {
            WND *child = WndLookup(moved[i]);
            WND *parent = child ? child->Parent : nullptr;
            if (parent)
                MsgSend(child, WM_MOVE, 0,
                        MAKELPARAM(child->ClientRect.left - parent->ClientRect.left,
                                   child->ClientRect.top - parent->ClientRect.top));
        }
        W32Free(moved);
        w = WndLookup(hwnd);
        if (!w) {
            RgnFree(&update);
            UserLeave();
            return ERROR;
        }
    }
    if ((flags & SW_INVALIDATE) && !RgnIsEmpty(&update)) {
        REGION screen;
        RgnInit(&screen);
        RgnCopy(&screen, &update);
        RgnOffset(&screen, w->ClientRect.left, w->ClientRect.top);
        WndInvalidateRegion(w, &screen,
                            RDW_INVALIDATE | ((flags & SW_ERASE) ? RDW_ERASE : 0) |
                                ((flags & SW_SCROLLCHILDREN) ? RDW_ALLCHILDREN : 0));
        RgnFree(&screen);
    }
    give_update(nullptr, &update, region, user_update);
    int kind = RgnComplexity(&update);
    if (!region && !(flags & SW_INVALIDATE) && kind != NULLREGION)
        kind = SIMPLEREGION;
    RgnFree(&update);
    if (caret)
        CaretShowMoved(t, dx, dy, &scroll);
    UserLeave();
    return kind;
}
