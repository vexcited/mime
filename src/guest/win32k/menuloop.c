/*
 * menus in use: the popup menus of TrackPopupMenu, the menu bar of a window and its system menu, run by one modal
 * loop as xxxMNLoop of win32kfull runs them. a popup is a #32768 window of the thread, whose procedure is here and
 * which is drawn here; the menu bar is drawn with the frame and told which item is selected. messages come in the
 * order windows sends them: WM_ENTERMENULOOP, WM_INITMENU, WM_MENUSELECT and WM_INITMENUPOPUP while selecting, then
 * WM_UNINITMENUPOPUP, WM_MENUSELECT with 0xFFFF and WM_EXITMENULOOP when it closes, and the command is posted after.
 *
 * all positions are physical pixels of the screen: a popup window is per monitor aware whatever its thread is.
 */
#include "menu.h"
#include <msstyles/msstyles.h>

#define MAX_LEVELS 16
#define MAX_COLUMNS 8
#define OPEN_TIMER 0xFFFD
#define SCROLL_TIMER 0xFFFC
#define OPEN_DELAY 400
#define DOUBLE_CLICK_MS 500
#define ARROW_UP (-2)
#define ARROW_DOWN (-3)
#define SYSTEM_ICON (-2)
#define NO_ITEM (-1)

/* the parts of the Menu class a popup draws. */
enum { MENU_POPUPBACKGROUND = 9, MENU_POPUPBORDERS = 10, MENU_POPUPITEM = 14, MENU_POPUPSEPARATOR = 15 };

enum { HIT_NONE, HIT_LEVEL, HIT_BAR, HIT_BAR_GAP, HIT_ICON };

/* the answers of WM_MENUDRAG and the gaps of WM_MENUGETOBJECT. */
#ifndef MND_ENDMENU
#define MND_CONTINUE 0
#define MND_ENDMENU 1
#endif
#ifndef MNGOF_TOPGAP
#define MNGOF_TOPGAP 1
#define MNGOF_BOTTOMGAP 2
#endif

/* an item as it was when its menu was shown or last edited, with its place in the popup. */
typedef struct ITEM {
    MENU_ITEM I; /* the text is a copy. */
    LONG Top, Height;
    LONG Left, Cx;      /* the column the item is in, in the window, and its width. */
    BOOLEAN RuleBefore; /* the item starts a column that has a line before it. */
} ITEM;

struct LOOP;
static BOOLEAN loop_timer(struct LOOP *l, UINT_PTR id);
static void begin_drag(struct LOOP *l, POINT pt);

typedef struct LEVEL {
    HMENU Menu;
    HWND Window;
    ITEM *Items;
    LONG Count;
    LONG Hot;
    LONG Left, Top, Width, Height; /* on the screen. */
    LONG Border;                   /* the frame of the popup window, which the items lie inside. */
    LONG Gutter;                   /* what a bitmap wider than a check mark adds before the texts. */
    BOOLEAN Rtl;                   /* laid out from the right: texts at the right, arrows and submenus at the left. */
    BOOLEAN DropTarget;            /* user32 registered the window with OLE, for a menu with MNS_DRAGDROP. */
    BOOLEAN Scrollable;            /* the items are taller than the screen, so they scroll between two arrows. */
    LONG Columns;
    LONG Content; /* the height of all the items. */
    LONG Scroll;  /* how far the items have moved up. */
    LONG Arrow;   /* the height of an arrow zone, 0 when the menu does not scroll. */
    BOOLEAN System;
    ULONG Serial;
    LONG ParentItem;
} LEVEL;

typedef struct LOOP {
    W32THREAD *Thread;
    HWND Owner;
    HWND Capture;
    HWND BarWindow;
    HMENU BarMenu;
    HMENU SystemMenu;
    ITEM *BarItems;
    LONG BarCount;
    ULONG BarSerial;
    LONG BarSel;
    BOOLEAN Dropped; /* a popup of the bar has been opened. */
    BOOLEAN Track;   /* TrackPopupMenu, not a bar. */
    UINT Flags;      /* the TPM_ flags of the call. */
    BOOLEAN Notify;
    BOOLEAN Done;
    BOOLEAN Selected;
    BOOLEAN Cues;
    BOOLEAN Dark;
    BOOLEAN ButtonDown;
    BOOLEAN DownSeen; /* a button went down in the loop, as opposed to the one that opened the menu. */
    DWORD StartTick;
    POINT StartPoint;
    BOOLEAN IdlePending;
    BOOLEAN ByMouse; /* the last selection came from the mouse. */
    UINT Dpi;
    FONT_INSTANCE *Font, *BoldFont;
    LEVEL Levels[MAX_LEVELS];
    LONG Depth;
    UINT ResultId;
    HMENU ResultMenu;
    LONG ResultIndex;
    BOOLEAN ResultSystem;
    POINT ResultPos;
    POINT LastMouse;
    BOOLEAN Timer, ScrollTimer;
    LONG ScrollLevel, ScrollDir;
    HWND TimerWindow;
    LONG TimerLevel, TimerItem;
    HWND StartActive;
    WCHAR LastChar;
    DWORD LastCharTick;
    RECT Exclude;
    BOOLEAN HasExclude;
    BOOLEAN Rtl;        /* TPM_LAYOUTRTL, or the window of a bar is laid out from the right. */
    BOOLEAN DragDrop;   /* the popups take drops: user32 registered them with OLE. */
    BOOLEAN Dragging;   /* in WM_MENUDRAG. */
    BOOLEAN DragStale;  /* the drag just came to a popup: the next place is told as a change too. */
    POINT Press;        /* where the button went down on an item. */
    LONG PressLevel, PressItem;
    HWND DragWindow;    /* what the last NtUserMNDragOver was over. */
    LONG DragItem;
    UINT DragGap;
} LOOP;

/* a character that opened the menu from its key down, whose WM_SYSCHAR must not open it again. */
static struct {
    HWND Window;
    WCHAR Char;
    DWORD Tick;
} g_char_guard;

/* the loops that run, in the order they started. one thread has at most one, unless TPM_RECURSE nests them. */
static LOOP *g_loops[16];

static BOOLEAN loop_add(LOOP *l)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_loops); i++)
        if (!g_loops[i]) {
            g_loops[i] = l;
            return TRUE;
        }
    return FALSE;
}

static void loop_remove(LOOP *l)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_loops); i++)
        if (g_loops[i] == l)
            g_loops[i] = nullptr;
}

/* the innermost loop of a thread. */
static LOOP *thread_loop(W32THREAD *t)
{
    LOOP *found = nullptr;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_loops); i++)
        if (g_loops[i] && g_loops[i]->Thread == t)
            found = g_loops[i];
    return found;
}

/* the loop that runs the bar of a window, shows a popup window, or has a popup of a menu on show. */
static LOOP *loop_matching(HWND window, HMENU menu, LEVEL **level)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_loops); i++) {
        LOOP *l = g_loops[i];
        if (!l)
            continue;
        for (LONG d = 0; d < l->Depth; d++)
            if ((window && l->Levels[d].Window == window) || (menu && l->Levels[d].Menu == menu)) {
                if (level)
                    *level = &l->Levels[d];
                return l;
            }
        if (window && l->BarWindow == window) {
            if (level)
                *level = nullptr;
            return l;
        }
    }
    return nullptr;
}

static LONG absl(LONG v)
{
    return v < 0 ? -v : v;
}

static LONG scale(LONG v, UINT dpi)
{
    return W32MulDiv(v, (LONG)dpi, 96);
}

static void end_loop(LOOP *l)
{
    l->Done = TRUE;
}

/* ------------------------------------------------------------------ messages to the window of the menu */

static WND *owner_of(LOOP *l)
{
    WND *w = WndLookup(l->Owner);
    return w && !w->Header.Destroyed ? w : nullptr;
}

static LRESULT notify(LOOP *l, UINT msg, WPARAM wparam, LPARAM lparam)
{
    WND *w = owner_of(l);
    if (!w)
        return 0;
    UserReference(&w->Header);
    LRESULT r = MsgSend(w, msg, wparam, lparam);
    UserDereference(&w->Header);
    return r;
}

/* ------------------------------------------------------------------ items */

static BOOLEAN selectable(const ITEM *it)
{
    return !(it->I.Type & MFT_SEPARATOR);
}

static BOOLEAN enabled(const ITEM *it)
{
    return !(it->I.Type & MFT_SEPARATOR) && !(it->I.State & (MFS_GRAYED | MF_DISABLED));
}

static BOOLEAN in_range(LONG i, LONG count)
{
    return i >= 0 && i < count;
}

static void free_items(ITEM *items, LONG count)
{
    for (LONG i = 0; items && i < count; i++)
        W32Free(items[i].I.Text);
    W32Free(items);
}

static ITEM *load_items(HMENU menu, LONG *count, ULONG *serial)
{
    MENU *m = MenuLookup(menu);
    *count = 0;
    if (!m || !m->Count)
        return nullptr;
    ITEM *items = W32Alloc((SIZE_T)m->Count * sizeof(ITEM));
    if (!items)
        return nullptr;
    for (ULONG i = 0; i < m->Count; i++) {
        items[i].I = m->Items[i];
        items[i].I.Text = m->Items[i].Text ? W32StrDup(m->Items[i].Text, m->Items[i].TextLength) : nullptr;
        if (!items[i].I.Text)
            items[i].I.TextLength = 0;
    }
    *count = (LONG)m->Count;
    if (serial)
        *serial = m->Serial;
    return items;
}

static BOOLEAN is_menu(HMENU menu)
{
    return MenuLookup(menu) != nullptr;
}

/* the text after the tab of an item, which is its accelerator. */
static ULONG accelerator(const ITEM *it, PCWSTR *text)
{
    for (ULONG i = 0; it->I.Text && i < it->I.TextLength; i++)
        if (it->I.Text[i] == L'\t') {
            *text = it->I.Text + i + 1;
            return it->I.TextLength - i - 1;
        }
    *text = nullptr;
    return 0;
}

/* the character after the ampersand, in upper case. */
static WCHAR mnemonic(const ITEM *it)
{
    for (ULONG i = 0; it->I.Text && i < it->I.TextLength && it->I.Text[i] != L'\t'; i++) {
        if (it->I.Text[i] != L'&')
            continue;
        if (i + 1 >= it->I.TextLength || it->I.Text[i + 1] == L'\t')
            return 0;
        if (it->I.Text[i + 1] == L'&') {
            i++;
            continue;
        }
        return RtlUpcaseUnicodeChar(it->I.Text[i + 1]);
    }
    return 0;
}

static FONT_INSTANCE *popup_font(UINT dpi, BOOLEAN bold)
{
    static FONT_INSTANCE *fonts[2];
    static UINT font_dpi[2];
    if (!fonts[bold] || font_dpi[bold] != dpi) {
        LOGFONTW lf = W32MessageFontForDpi(dpi);
        if (bold)
            lf.lfWeight = FW_BOLD;
        FONT_INSTANCE *f = FontRealize(&lf, dpi);
        if (f) {
            fonts[bold] = f;
            font_dpi[bold] = dpi;
        }
    }
    return fonts[bold];
}

/* ------------------------------------------------------------------ the popup windows */

/*
 * the items go down a column, and an item with MFT_MENUBREAK or MFT_MENUBARBREAK starts the next one. the second kind has
 * a line before its column. the columns have the width of their widest item.
 *
 * measured on windows 11 at 96 dpi: the window is 3 pixels larger than its items on every side, an item is 7 pixels
 * taller than the menu font and a separator is 9 pixels high. a column is as wide as its widest label and its widest
 * accelerator and 92 pixels more, whether it has accelerators or submenus or not: the label starts 35 pixels in and
 * the accelerator ends 24 pixels before the end. a bitmap wider than 16 pixels moves the labels by what it has more,
 * and its item is 6 pixels taller than it.
 */
static void level_measure(LOOP *l, LEVEL *lv)
{
    FONT_INSTANCE *fi = l->Font;
    LONG text_height = fi ? fi->Metrics.tmHeight : scale(15, l->Dpi);
    LONG item_height = text_height + scale(7, l->Dpi);
    LONG label_width[MAX_COLUMNS] = {}, accel_width[MAX_COLUMNS] = {}, column_height[MAX_COLUMNS] = {};
    LONG bitmap_width = 0, column = 0;
    LONG border = MetricsGet(SM_CXFIXEDFRAME, l->Dpi);
    LONG y = border;
    WND *owner = owner_of(l);
    for (LONG i = 0; i < lv->Count; i++) {
        ITEM *it = &lv->Items[i];
        if (i > 0 && (it->I.Type & (MFT_MENUBREAK | MFT_MENUBARBREAK)) && column < MAX_COLUMNS - 1) {
            column_height[column] = y + border;
            column++;
            y = border;
            it->RuleBefore = (it->I.Type & MFT_MENUBARBREAK) != 0;
        } else {
            it->RuleBefore = FALSE;
        }
        it->Left = column; /* the index for now, the position when the widths are known. */
        it->Top = y;
        it->Height = item_height;
        if (it->I.Type & MFT_OWNERDRAW) {
            MEASUREITEMSTRUCT mi = {ODT_MENU, 0, it->I.Id, 0, (UINT)item_height, it->I.Data};
            if (owner) {
                UserReference(&owner->Header);
                MsgSendKernel(owner, WM_MEASUREITEM, 0, (LPARAM)&mi, MIME_LPARAM_INOUT, sizeof(mi));
                UserDereference(&owner->Header);
                owner = owner_of(l);
            }
            it->Height = (LONG)mi.itemHeight;
            label_width[column] = W32Max(label_width[column], (LONG)mi.itemWidth - scale(92, l->Dpi));
        } else if (it->I.Type & MFT_SEPARATOR) {
            it->Height = scale(9, l->Dpi);
        } else {
            WCHAR label[256];
            LONG underline;
            ULONG n = MenuItemLabel(&it->I, label, RTL_NUMBER_OF(label), &underline);
            FONT_INSTANCE *font = (it->I.State & MFS_DEFAULT) && l->BoldFont ? l->BoldFont : fi;
            if (n && font)
                label_width[column] = W32Max(label_width[column], FontTextWidth(font, label, n, 0));
            PCWSTR accel;
            ULONG accel_chars = accelerator(it, &accel);
            if (accel_chars && font)
                accel_width[column] = W32Max(accel_width[column], FontTextWidth(font, accel, accel_chars, 0));
            if (it->I.Bitmap && owner) {
                LONG bw, bh;
                UserReference(&owner->Header);
                MenuItemBitmapSize(owner, &it->I, l->Dpi, &bw, &bh);
                UserDereference(&owner->Header);
                owner = owner_of(l);
                bitmap_width = W32Max(bitmap_width, bw);
                it->Height = W32Max(it->Height, bh + scale(6, l->Dpi));
            }
        }
        y += it->Height;
    }
    column_height[column] = y + border;
    lv->Border = border;
    lv->Gutter = W32Max(0, bitmap_width - scale(16, l->Dpi));
    LONG left[MAX_COLUMNS] = {}, width[MAX_COLUMNS] = {};
    LONG total = border, tallest = 0;
    for (LONG c = 0; c <= column; c++) {
        width[c] = lv->Gutter + label_width[c] + accel_width[c] + scale(92, l->Dpi);
        /* measured on windows 11: 4 pixels between two columns at 96 dpi. */
        if (c)
            total += scale(4, l->Dpi);
        left[c] = total;
        total += width[c];
        tallest = W32Max(tallest, column_height[c]);
    }
    total += border;
    for (LONG i = 0; i < lv->Count; i++) {
        ITEM *it = &lv->Items[i];
        LONG c = it->Left;
        it->Left = lv->Rtl ? total - left[c] - width[c] : left[c];
        it->Cx = width[c];
    }
    lv->Width = total;
    lv->Height = tallest;
    lv->Content = tallest;
    lv->Columns = column + 1;
}

/* where an item is in the popup window, as the popup is scrolled. */
static LONG item_top(const LEVEL *lv, const ITEM *it)
{
    return it->Top - lv->Scroll + lv->Arrow;
}

static LONG max_scroll(const LEVEL *lv)
{
    LONG visible = lv->Height - 2 * lv->Arrow;
    return lv->Content > visible ? lv->Content - visible : 0;
}

/* ------------------------------------------------------------------ drawing */

static COLORREF theme_color(LOOP *l, int part, int state, int prop, COLORREF light, COLORREF dark)
{
    COLORREF c;
    return FrameThemeColor(TRUE, l->Dark, part, state, prop, &c) ? c : l->Dark ? dark : light;
}

/* a line of square dots, for the check mark. */
static void stroke(SURFACE *s, const REGION *clip, LONG x0, LONG y0, LONG x1, LONG y1, LONG th, ULONG pixel)
{
    LONG dx = x1 - x0, dy = y1 - y0;
    LONG steps = W32Max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy);
    for (LONG i = 0; i <= steps; i++) {
        LONG x = x0 + (steps ? dx * i / steps : 0), y = y0 + (steps ? dy * i / steps : 0);
        RECT dot = {x, y, x + th, y + th};
        DrawFillRect(s, clip, &dot, pixel);
    }
}

/* a triangle that points right (0), left (2), up (-1) or down (1), from rows or columns of one pixel. */
static void triangle(SURFACE *s, const REGION *clip, LONG cx, LONG cy, LONG size, int direction, ULONG pixel)
{
    for (LONG i = 0; i < size; i++) {
        RECT r;
        if (direction == 0)
            r = (RECT){cx - size / 2 + i, cy - (size - 1 - i), cx - size / 2 + i + 1, cy + (size - 1 - i) + 1};
        else if (direction == 2)
            r = (RECT){cx + size / 2 - i, cy - (size - 1 - i), cx + size / 2 - i + 1, cy + (size - 1 - i) + 1};
        else if (direction < 0)
            r = (RECT){cx - i, cy - size / 2 + i, cx + i + 1, cy - size / 2 + i + 1};
        else
            r = (RECT){cx - (size - 1 - i), cy - size / 2 + i, cx + (size - 1 - i) + 1, cy - size / 2 + i + 1};
        DrawFillRect(s, clip, &r, pixel);
    }
}

static void disc(SURFACE *s, const REGION *clip, LONG cx, LONG cy, LONG radius, ULONG pixel)
{
    for (LONG y = -radius; y <= radius; y++) {
        LONG half = 0;
        while ((half + 1) * (half + 1) + y * y <= radius * radius + radius / 2)
            half++;
        RECT r = {cx - half, cy + y, cx + half + 1, cy + y + 1};
        DrawFillRect(s, clip, &r, pixel);
    }
}

/* an owner drawn item is drawn by the window of the menu, in a device context of the popup. */
static void draw_owner(LOOP *l, LEVEL *lv, WND *w, const REGION *clip, const ITEM *it, const RECT *item, UINT state)
{
    WND *owner = owner_of(l);
    if (!owner)
        return;
    HDC hdc = PaintGetDC(w, nullptr, DCX_WINDOW);
    DC *dc = DcLookup(hdc);
    if (!dc)
        return;
    REGION item_clip;
    RgnInit(&item_clip);
    RgnCombineRect(&item_clip, clip, item, RGN_AND);
    RgnCopy(&dc->VisRgn, &item_clip);
    RgnFree(&item_clip);
    DRAWITEMSTRUCT di;
    memset(&di, 0, sizeof(di));
    di.CtlType = ODT_MENU;
    di.itemID = it->I.Id;
    di.itemAction = ODA_DRAWENTIRE;
    di.itemState = state;
    di.hwndItem = (HWND)lv->Menu;
    di.hDC = hdc;
    di.rcItem = *item;
    di.itemData = it->I.Data;
    UserReference(&owner->Header);
    MsgSendKernel(owner, WM_DRAWITEM, 0, (LPARAM)&di, MIME_LPARAM_IN, sizeof(di));
    UserDereference(&owner->Header);
    if ((dc = DcLookup(hdc)) != nullptr)
        PaintReleaseDC(dc);
}

static void draw_mark(WND *w, SURFACE *s, const REGION *clip, const ITEM *it, HBITMAP bitmap, const RECT *area,
                      COLORREF color, UINT dpi)
{
    MENU_ITEM copy = it->I;
    copy.Bitmap = bitmap;
    LONG bw, bh;
    MenuItemBitmapSize(w, &copy, dpi, &bw, &bh);
    RECT r = {area->left + (area->right - area->left - bw) / 2, area->top, 0, area->bottom};
    r.right = r.left + bw;
    MenuDrawItemBitmap(w, s, clip, &copy, &r, color, dpi, (POINT){0, 0});
}

static void paint_level(LOOP *l, LEVEL *lv)
{
    WND *w = WndLookup(lv->Window);
    if (!w || w->Header.Destroyed || !w->Surface)
        return;
    SURFACE *s = w->Surface;
    UserReference(&w->Header);
    BOOLEAN themed = FrameThemed() || l->Dark;
    COLORREF face, border, rule_color, hot_fill, grey_hot_fill, text_color, grey_text;
    if (themed) {
        face = theme_color(l, MENU_POPUPBACKGROUND, 1, MIME_TMT_FILLCOLOR, RGB(0xF2, 0xF2, 0xF2), RGB(0x2B, 0x2B, 0x2B));
        border = theme_color(l, MENU_POPUPBACKGROUND, 1, MIME_TMT_BORDERCOLOR, RGB(0xCC, 0xCC, 0xCC), RGB(0x80, 0x80, 0x80));
        rule_color = theme_color(l, MENU_POPUPSEPARATOR, 1, MIME_TMT_FILLCOLOR, RGB(0xD7, 0xD7, 0xD7), RGB(0x80, 0x80, 0x80));
        hot_fill = theme_color(l, MENU_POPUPITEM, 2, MIME_TMT_FILLCOLOR, RGB(0x91, 0xC9, 0xF7), RGB(0x41, 0x41, 0x41));
        grey_hot_fill = theme_color(l, MENU_POPUPITEM, 4, MIME_TMT_FILLCOLOR, RGB(0xE6, 0xE6, 0xE6), RGB(0x41, 0x41, 0x41));
        text_color = theme_color(l, MENU_POPUPITEM, 1, MIME_TMT_TEXTCOLOR, MetricsSysColor(COLOR_MENUTEXT), RGB(0xFF, 0xFF, 0xFF));
        grey_text = theme_color(l, MENU_POPUPITEM, 3, MIME_TMT_TEXTCOLOR, RGB(0x6D, 0x6D, 0x6D), RGB(0x6D, 0x6D, 0x6D));
    } else {
        face = MetricsSysColor(COLOR_MENU);
        border = MetricsSysColor(COLOR_3DSHADOW);
        rule_color = MetricsSysColor(COLOR_3DSHADOW);
        hot_fill = grey_hot_fill = MetricsSysColor(COLOR_MENUHILIGHT);
        text_color = MetricsSysColor(COLOR_MENUTEXT);
        grey_text = MetricsSysColor(COLOR_GRAYTEXT);
    }
    MENU *menu = MenuLookup(lv->Menu);
    BRUSH *custom = menu && menu->Background ? (BRUSH *)GdiLookup(menu->Background, GDI_TYPE_BRUSH) : nullptr;
    if (custom && custom->Style == BS_SOLID)
        face = custom->Color;

    RECT all = {0, 0, lv->Width, lv->Height};
    REGION clip;
    RgnInit(&clip);
    RgnSetRect(&clip, &all);
    DrawFillRect(s, &clip, &all, ColorToPixel(face));
    RECT edges[4] = {{0, 0, lv->Width, 1}, {0, lv->Height - 1, lv->Width, lv->Height}, {0, 0, 1, lv->Height},
                     {lv->Width - 1, 0, lv->Width, lv->Height}};
    for (int i = 0; i < 4; i++)
        DrawFillRect(s, &clip, &edges[i], ColorToPixel(border));

    /* the items are cut at the frame, and at the arrows of a menu that scrolls. */
    REGION body;
    RgnInit(&body);
    LONG edge = lv->Border;
    RECT inner = {edge, lv->Scrollable ? lv->Arrow : edge, lv->Width - edge, lv->Height - (lv->Scrollable ? lv->Arrow : edge)};
    RgnSetRect(&body, &inner);
    FONT_INSTANCE *fi = l->Font;
    BOOLEAN rtl = lv->Rtl;
    for (LONG i = 0; i < lv->Count && !w->Header.Destroyed; i++) {
        ITEM *it = &lv->Items[i];
        LONG top = item_top(lv, it);
        if (lv->Scrollable && (top + it->Height <= lv->Arrow || top >= lv->Height - lv->Arrow))
            continue;
        RECT r = {it->Left, top, it->Left + it->Cx, top + it->Height};
        /* a place of the item counted from the side its texts start at. */
#define FROM_START(x) (rtl ? r.right - (x) : r.left + (x))
        if (it->RuleBefore && (i == 0 || lv->Items[i - 1].Left != it->Left)) {
            LONG x = rtl ? r.right : r.left - 1;
            RECT rule = {x, edge + 1, x + 1, lv->Height - edge - 1};
            DrawFillRect(s, &clip, &rule, ColorToPixel(rule_color));
        }
        BOOLEAN hot = i == lv->Hot || (it->I.State & MFS_HILITE) != 0;
        BOOLEAN grey = (it->I.State & (MFS_GRAYED | MF_DISABLED)) != 0;
        if (it->I.Type & MFT_OWNERDRAW) {
            UINT state = (hot ? ODS_SELECTED : 0) | (grey ? ODS_GRAYED | ODS_DISABLED : 0) |
                         ((it->I.State & MFS_CHECKED) ? ODS_CHECKED : 0) | ((it->I.State & MFS_DEFAULT) ? ODS_DEFAULT : 0) |
                         (l->Cues ? 0 : ODS_NOACCEL) | ODS_NOFOCUSRECT;
            draw_owner(l, lv, w, &body, it, &r, state);
            /* the window may have closed the menu in its answer. */
            if (w->Header.Destroyed || lv->Window != WndHandle(w) || !w->Surface)
                break;
            s = w->Surface;
            continue;
        }
        if (it->I.Type & MFT_SEPARATOR) {
            LONG a = FROM_START(scale(31, l->Dpi)), b = FROM_START(it->Cx - scale(3, l->Dpi));
            RECT line = {W32Min(a, b), (r.top + r.bottom) / 2, W32Max(a, b), (r.top + r.bottom) / 2 + 1};
            DrawFillRect(s, &body, &line, ColorToPixel(rule_color));
            continue;
        }
        if (hot)
            DrawFillRect(s, &body, &r, ColorToPixel(grey ? grey_hot_fill : hot_fill));
        /* the drop of a drag goes before or after the item, where the bar is. */
        if (l->DragWindow == lv->Window && l->DragItem == i && l->DragGap) {
            LONG bar = W32Max(2, scale(2, l->Dpi));
            RECT gap = {r.left, l->DragGap == 1 ? r.top : r.bottom - bar, r.right, l->DragGap == 1 ? r.top + bar : r.bottom};
            DrawFillRect(s, &body, &gap, ColorToPixel(text_color));
        }
        COLORREF color = grey ? grey_text : hot && !themed ? MetricsSysColor(COLOR_HIGHLIGHTTEXT) : text_color;
        ULONG pixel = ColorToPixel(color);
        LONG g0 = FROM_START(0), g1 = FROM_START(scale(28, l->Dpi) + lv->Gutter);
        RECT gutter = {W32Min(g0, g1), r.top, W32Max(g0, g1), r.bottom};
        HBITMAP mark = (it->I.State & MFS_CHECKED) ? it->I.Checked : it->I.Unchecked;
        if (mark) {
            draw_mark(w, s, &body, it, mark, &gutter, color, l->Dpi);
        } else if (it->I.Bitmap && !(it->I.Type & MFT_BITMAP)) {
            draw_mark(w, s, &body, it, it->I.Bitmap, &gutter, color, l->Dpi);
        } else if (it->I.State & MFS_CHECKED) {
            /* a check mark, or a dot for radio items. */
            LONG cx = FROM_START(scale(14, l->Dpi)), cy = (r.top + r.bottom) / 2, sz = scale(4, l->Dpi);
            LONG th = W32Max(1, scale(2, l->Dpi));
            if (it->I.Type & MFT_RADIOCHECK) {
                disc(s, &body, cx, cy, W32Max(2, scale(3, l->Dpi)), pixel);
            } else {
                stroke(s, &body, cx - sz, cy, cx - sz / 3, cy + sz - sz / 3, th, pixel);
                stroke(s, &body, cx - sz / 3, cy + sz - sz / 3, cx + sz + 1, cy - sz, th, pixel);
            }
        }
        LONG text_start = scale(35, l->Dpi) + lv->Gutter, accel_end = it->Cx - scale(24, l->Dpi);
        if (it->I.Type & MFT_BITMAP) {
            /* an old style bitmap item is the bitmap alone. */
            LONG bw, bh;
            MenuItemBitmapSize(w, &it->I, l->Dpi, &bw, &bh);
            RECT at = {rtl ? r.right - text_start - bw : r.left + text_start, r.top, 0, r.bottom};
            at.right = at.left + bw;
            MenuDrawItemBitmap(w, s, &body, &it->I, &at, color, l->Dpi, (POINT){0, 0});
            continue;
        }
        FONT_INSTANCE *font = (it->I.State & MFS_DEFAULT) && l->BoldFont ? l->BoldFont : fi;
        if (font) {
            WCHAR label[256];
            LONG underline;
            ULONG n = MenuItemLabel(&it->I, label, RTL_NUMBER_OF(label), &underline);
            LONG height = font->Metrics.tmAscent + font->Metrics.tmDescent;
            LONG baseline = r.top + (r.bottom - r.top - height) / 2 + font->Metrics.tmAscent;
            REGION text_clip;
            RgnInit(&text_clip);
            RgnCombineRect(&text_clip, &body, &r, RGN_AND);
            LONG label_width = n ? FontTextWidth(font, label, n, 0) : 0;
            LONG x = rtl ? r.right - text_start - label_width : r.left + text_start;
            if (n)
                FrameDrawText(s, &text_clip, font, x, baseline, label, n, r.right, pixel);
            if (n && l->Cues && underline >= 0 && (ULONG)underline < n) {
                LONG ux = x + FontTextWidth(font, label, (ULONG)underline, 0);
                const GLYPH *g = FontGetGlyph(font, label[underline], GLYPH_ADVANCE);
                LONG advance = g ? g->Advance : font->Metrics.tmAveCharWidth;
                RECT u = {ux, baseline + font->UnderlinePos, ux + advance,
                          baseline + font->UnderlinePos + W32Max(1, font->UnderlineSize)};
                DrawFillRect(s, &text_clip, &u, pixel);
            }
            PCWSTR accel;
            ULONG accel_chars = accelerator(it, &accel);
            if (accel_chars) {
                LONG aw = FontTextWidth(font, accel, accel_chars, 0);
                FrameDrawText(s, &text_clip, font, rtl ? r.right - accel_end : r.left + accel_end - aw, baseline, accel, accel_chars,
                              r.right, pixel);
            }
            RgnFree(&text_clip);
        }
        if (it->I.SubMenu)
            triangle(s, &body, FROM_START(it->Cx - scale(15, l->Dpi)), (r.top + r.bottom) / 2, W32Max(3, scale(4, l->Dpi)),
                     rtl ? 2 : 0, pixel);
#undef FROM_START
    }
    if (lv->Scrollable && !w->Header.Destroyed && w->Surface) {
        s = w->Surface;
        LONG cx = lv->Width / 2, sz = W32Max(3, scale(4, l->Dpi));
        if (lv->Scroll > 0)
            triangle(s, &clip, cx, lv->Arrow / 2, sz, -1, ColorToPixel(text_color));
        if (lv->Scroll < max_scroll(lv))
            triangle(s, &clip, cx, lv->Height - lv->Arrow / 2, sz, 1, ColorToPixel(text_color));
    }
    if (!w->Header.Destroyed && w->Surface) {
        SurfaceMarkDrawn(w->Surface, &all, &clip);
        if (w->Thread == W32GetThread())
            PaintPresent(w);
    }
    RgnFree(&body);
    RgnFree(&clip);
    UserDereference(&w->Header);
}

static void redraw_level(LOOP *l, LEVEL *lv)
{
    paint_level(l, lv);
}

static void scroll_to(LOOP *l, LEVEL *lv, LONG scroll)
{
    if (!lv->Scrollable)
        return;
    scroll = W32Max(0, W32Min(scroll, max_scroll(lv)));
    if (scroll != lv->Scroll) {
        lv->Scroll = scroll;
        redraw_level(l, lv);
    }
}

/* the item is made visible: the popup scrolls just enough. */
static void show_item(LOOP *l, LEVEL *lv, LONG index)
{
    if (!lv->Scrollable || !in_range(index, lv->Count))
        return;
    const ITEM *it = &lv->Items[index];
    LONG visible = lv->Height - 2 * lv->Arrow;
    if (it->Top < lv->Scroll)
        scroll_to(l, lv, it->Top - 4);
    else if (it->Top + it->Height > lv->Scroll + visible)
        scroll_to(l, lv, it->Top + it->Height - visible + 4);
}

/*
 * the procedure of a popup window, xxxMenuWindowProc. the loop takes the mouse and the keys from the queue itself, so
 * what reaches the window is what the system and other programs send it.
 */
LRESULT MenuWindowProc(WND *w, UINT msg, WPARAM wparam, LPARAM lparam)
{
    LEVEL *lv = nullptr;
    LOOP *l = loop_matching(WndHandle(w), nullptr, &lv);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        PaintBegin(w, &ps);
        if (l && lv && !w->Header.Destroyed)
            paint_level(l, lv);
        PaintEnd(w, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
    case WM_PRINT:
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_CANCELMODE:
        if (l)
            end_loop(l);
        return 0;
    case 0x01E1: /* MN_GETHMENU */
        return lv ? (LRESULT)lv->Menu : 0;
    case WM_SYSTIMER:
        /* the loop of a drag gave the timer of the menu loop to its window. */
        if (l && WndHandle(w) == l->TimerWindow && loop_timer(l, wparam))
            return 0;
        break;
    }
    return DefWindowProcKernel(w, msg, wparam, lparam);
}

/* ------------------------------------------------------------------ notifications */

/* the flags of WM_MENUSELECT for an item. */
static UINT select_flags(const ITEM *it, BOOLEAN system, BOOLEAN mouse)
{
    UINT f = (it->I.Type & 0x4B64) | (it->I.State & 0x8B) | MF_HILITE;
    if (it->I.SubMenu)
        f |= MF_POPUP;
    if (system)
        f |= MF_SYSMENU;
    if (mouse)
        f |= MF_MOUSESELECT;
    return f;
}

static void send_select(LOOP *l, HMENU menu, LONG index, const ITEM *it, BOOLEAN system)
{
    if (!l->Notify)
        return;
    if (index < 0 || !it) {
        notify(l, WM_MENUSELECT, 0, 0);
        return;
    }
    UINT id = it->I.SubMenu ? (UINT)index : it->I.Id;
    notify(l, WM_MENUSELECT, MAKEWPARAM(id, select_flags(it, system, l->ByMouse)), (LPARAM)menu);
}

/* the frame draws the bar in the state of the loop. */
static void set_bar_state(LOOP *l)
{
    WND *w = l->BarWindow ? WndLookup(l->BarWindow) : nullptr;
    if (!w || w->Header.Destroyed)
        return;
    BOOLEAN icon = l->BarSel == SYSTEM_ICON;
    LONG hot = in_range(l->BarSel, l->BarCount) ? l->BarSel + 1 : 0;
    LONG pushed = l->Dropped && l->Depth > 0 ? hot : 0;
    if (icon != w->MenuIcon || hot != w->MenuHot || pushed != w->MenuPushed) {
        w->MenuIcon = icon;
        w->MenuHot = hot;
        w->MenuPushed = pushed;
        MenuBarRedraw(w);
    }
}

/* ------------------------------------------------------------------ levels */

static BOOLEAN monitor_area(POINT pt, BOOLEAN work, RECT *area, UINT *dpi)
{
    RECT at = {pt.x, pt.y, pt.x + 1, pt.y + 1};
    LONG index = MonitorFromRectIndex(&at, TRUE);
    MIME_MONITOR_INFO mi;
    if (index < 0 || !MonitorGet((ULONG)index, &mi))
        return FALSE;
    *area = work ? mi.Work : mi.Rect;
    if (dpi)
        *dpi = mi.Dpi;
    return TRUE;
}

/* a popup that was measured again is cut to its monitor, where it is. */
static void fit_height(LOOP *l, LEVEL *lv)
{
    RECT area;
    lv->Scrollable = FALSE;
    lv->Arrow = 0;
    if (monitor_area((POINT){lv->Left, lv->Top}, FALSE, &area, nullptr) && lv->Content > area.bottom - area.top &&
        lv->Columns == 1) {
        lv->Scrollable = TRUE;
        lv->Arrow = scale(16, l->Dpi);
        lv->Height = area.bottom - area.top;
    }
}

static void place_popup(LOOP *l, LEVEL *lv, LONG *x, LONG *y, const RECT *exclude, UINT flags, BOOLEAN from_bar)
{
    RECT area;
    BOOLEAN have_area = monitor_area((POINT){*x, *y}, (flags & TPM_WORKAREA) != 0, &area, nullptr);
    /* a menu taller than the screen scrolls between two arrows. */
    if (have_area && lv->Height > area.bottom - area.top && lv->Columns == 1) {
        lv->Scrollable = TRUE;
        lv->Arrow = scale(16, l->Dpi);
        lv->Height = area.bottom - area.top;
    }
    UINT h = flags & (TPM_CENTERALIGN | TPM_RIGHTALIGN);
    if (h == TPM_RIGHTALIGN)
        *x -= lv->Width;
    else if (h == TPM_CENTERALIGN)
        *x -= lv->Width / 2;
    if (flags & TPM_BOTTOMALIGN)
        *y -= lv->Height;
    else if (flags & TPM_VCENTERALIGN)
        *y -= lv->Height / 2;
    if (!have_area)
        return;
    /* a popup that does not fit opens on the other side of the point or of the excluded rectangle. */
    if (*x + lv->Width > area.right) {
        /* a popup under a bar item slides left to the edge, one at the side of another opens at its other side. */
        LONG flipped = (exclude ? exclude->left : *x) - lv->Width;
        *x = flipped >= area.left && !from_bar ? flipped : area.right - lv->Width;
    }
    if (*y + lv->Height > area.bottom) {
        LONG flipped = (exclude ? exclude->top : *y) - lv->Height;
        *y = flipped >= area.top ? flipped : area.bottom - lv->Height;
    }
    if (*x < area.left && exclude && h == TPM_RIGHTALIGN && !from_bar && exclude->right + lv->Width <= area.right)
        *x = exclude->right;
    *x = W32Max(*x, area.left);
    *y = W32Max(*y, area.top);
}

static BOOLEAN level_create(LOOP *l, HMENU menu, BOOLEAN system, LONG parent_item, LONG x, LONG y, const RECT *exclude,
                            UINT flags, BOOLEAN from_bar)
{
    if (l->Depth >= MAX_LEVELS)
        return FALSE;
    LEVEL *lv = &l->Levels[l->Depth];
    memset(lv, 0, sizeof(*lv));
    lv->Menu = menu;
    lv->System = system;
    lv->Hot = NO_ITEM;
    lv->ParentItem = parent_item;
    lv->Items = load_items(menu, &lv->Count, &lv->Serial);
    if (!lv->Items)
        return FALSE;
    MENU *m = MenuLookup(menu);
    lv->Rtl = l->Rtl || (m && m->RightToLeft);
    BOOLEAN drops = m && (m->Style & MNS_DRAGDROP);
    level_measure(l, lv);
    if (!owner_of(l) || !is_menu(menu)) {
        free_items(lv->Items, lv->Count);
        lv->Items = nullptr;
        return FALSE;
    }
    place_popup(l, lv, &x, &y, exclude, flags, from_bar);
    lv->Left = x;
    lv->Top = y;
    WND *w = WndCreateMenuWindow(l->Owner, l->Rtl);
    if (!w) {
        free_items(lv->Items, lv->Count);
        lv->Items = nullptr;
        return FALSE;
    }
    lv->Window = WndHandle(w);
    l->Depth++;
    UserReference(&w->Header);
    /* a menu that takes drops: user32 loads OLE once and registers the window with its own drop target. */
    if (drops && !l->DragDrop)
        l->DragDrop = ClientLoadOle();
    if (drops && l->DragDrop && !w->Header.Destroyed && ClientRegisterDragDrop(WndHandle(w)) &&
        l->Depth > 0 && l->Levels[l->Depth - 1].Window == WndHandle(w))
        l->Levels[l->Depth - 1].DropTarget = TRUE;
    WndSetPos(w, nullptr, x, y, lv->Width, lv->Height, SWP_NOACTIVATE | SWP_NOZORDER);
    if (!w->Header.Destroyed)
        WndShow(w, SW_SHOWNOACTIVATE);
    if (!w->Header.Destroyed)
        PaintUpdateNow(w);
    BOOLEAN alive = !w->Header.Destroyed && l->Depth > 0 && l->Levels[l->Depth - 1].Window == WndHandle(w);
    UserDereference(&w->Header);
    if (alive)
        paint_level(l, &l->Levels[l->Depth - 1]);
    return alive;
}

static void level_close(LOOP *l)
{
    if (l->Depth <= 0)
        return;
    LEVEL *lv = &l->Levels[--l->Depth];
    HMENU menu = lv->Menu;
    if (in_range(lv->Hot, lv->Count))
        MenuSetItemHilite(menu, (UINT)lv->Hot, TRUE, FALSE);
    BOOLEAN system = lv->System;
    HWND window = lv->Window;
    BOOLEAN drop_target = lv->DropTarget;
    lv->Window = nullptr;
    free_items(lv->Items, lv->Count);
    lv->Items = nullptr;
    lv->Count = 0;
    if (l->DragWindow == window) {
        l->DragWindow = nullptr;
        l->DragItem = NO_ITEM;
        l->DragGap = 0;
    }
    if (drop_target && WndLookup(window))
        ClientRevokeDragDrop(window);
    WND *w = WndLookup(window);
    if (w && !w->Header.Destroyed)
        WndDestroy(w);
    if (l->Notify)
        notify(l, WM_UNINITMENUPOPUP, (WPARAM)menu, MAKELPARAM(0, system ? MF_SYSMENU : 0));
    /* xxxMNCloseHierarchy tells the window again of the item the loop goes back to, measured on windows 11. */
    if (!l->Notify || l->Done)
        return;
    if (l->Depth > 0) {
        LEVEL *parent = &l->Levels[l->Depth - 1];
        if (in_range(parent->Hot, parent->Count))
            send_select(l, parent->Menu, parent->Hot, &parent->Items[parent->Hot], parent->System);
    } else if (l->BarSel == SYSTEM_ICON) {
        notify(l, WM_MENUSELECT, MAKEWPARAM(0, MF_POPUP | MF_SYSMENU | MF_HILITE | (l->ByMouse ? MF_MOUSESELECT : 0)),
               (LPARAM)l->SystemMenu);
    } else if (in_range(l->BarSel, l->BarCount)) {
        send_select(l, l->BarMenu, l->BarSel, &l->BarItems[l->BarSel], FALSE);
    }
}

static void close_to_depth(LOOP *l, LONG depth)
{
    while (l->Depth > depth)
        level_close(l);
}

static void kill_open_timer(LOOP *l)
{
    if (l->Timer) {
        TimerKill(l->Thread, l->TimerWindow, OPEN_TIMER, TRUE);
        l->Timer = FALSE;
    }
}

static void stop_scroll(LOOP *l)
{
    if (l->ScrollTimer) {
        TimerKill(l->Thread, l->TimerWindow, SCROLL_TIMER, TRUE);
        l->ScrollTimer = FALSE;
    }
}

static void start_scroll(LOOP *l, LONG level, LONG direction)
{
    if (l->ScrollTimer && l->ScrollLevel == level && l->ScrollDir == direction)
        return;
    stop_scroll(l);
    l->ScrollLevel = level;
    l->ScrollDir = direction;
    l->ScrollTimer = TimerSet(l->Thread, l->TimerWindow, SCROLL_TIMER, 50, nullptr, TRUE) != 0;
}

/* an edit of a menu that is on show takes effect at once. */
static void refresh(LOOP *l)
{
    for (LONG d = 0; d < l->Depth; d++) {
        LEVEL *lv = &l->Levels[d];
        MENU *m = MenuLookup(lv->Menu);
        if (!m) {
            close_to_depth(l, d);
            if (d == 0 && l->Track)
                end_loop(l);
            return;
        }
        if (m->Serial == lv->Serial)
            continue;
        LONG count;
        ULONG serial;
        ITEM *items = load_items(lv->Menu, &count, &serial);
        LONG hot = lv->Hot;
        free_items(lv->Items, lv->Count);
        lv->Items = items;
        lv->Count = count;
        lv->Serial = m->Serial;
        if (!count) {
            close_to_depth(l, d);
            return;
        }
        lv->Hot = hot >= count ? NO_ITEM : hot;
        level_measure(l, lv);
        if (d >= l->Depth || l->Levels[d].Items != items)
            return;
        fit_height(l, lv);
        lv->Scroll = W32Max(0, W32Min(lv->Scroll, max_scroll(lv)));
        WND *w = WndLookup(lv->Window);
        if (w && !w->Header.Destroyed)
            WndSetPos(w, nullptr, 0, 0, lv->Width, lv->Height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (d < l->Depth)
            redraw_level(l, &l->Levels[d]);
    }
    MENU *bar = l->BarMenu ? MenuLookup(l->BarMenu) : nullptr;
    if (bar && bar->Serial != l->BarSerial) {
        free_items(l->BarItems, l->BarCount);
        l->BarItems = load_items(l->BarMenu, &l->BarCount, &l->BarSerial);
        l->BarSerial = bar->Serial;
        if (l->BarSel >= l->BarCount)
            l->BarSel = NO_ITEM;
        set_bar_state(l);
    }
}

/* ------------------------------------------------------------------ selection */

static BOOLEAN bar_item_rect(LOOP *l, LONG index, RECT *r)
{
    WND *w = l->BarWindow ? WndLookup(l->BarWindow) : nullptr;
    if (!w || !MenuBarRect(w, index + 1, r))
        return FALSE;
    POINT a = {r->left, r->top}, b = {r->right, r->bottom};
    DpiPixelConvert(&a, w->Awareness, DPI_PHYSICAL);
    DpiPixelConvert(&b, w->Awareness, DPI_PHYSICAL);
    *r = (RECT){a.x, a.y, b.x, b.y};
    return TRUE;
}

/* the icon of the system menu, where the popup of the system menu hangs. */
static BOOLEAN icon_anchor(LOOP *l, RECT *r)
{
    WND *w = l->BarWindow ? WndLookup(l->BarWindow) : nullptr;
    if (!w)
        return FALSE;
    UINT dpi = WndFrameDpi(w);
    LONG frame = (w->Style & WS_MAXIMIZE) ? 0 : MetricsGet(SM_CXSIZEFRAME, dpi) + MetricsGet(SM_CXPADDEDBORDER, dpi);
    POINT a = {w->WindowRect.left, w->WindowRect.top};
    DpiPixelConvert(&a, w->Awareness, DPI_PHYSICAL);
    r->left = a.x + frame;
    r->top = a.y + frame;
    r->right = r->left + MetricsGet(SM_CXSMICON, dpi) + scale(16, dpi);
    r->bottom = r->top + MetricsGet(SM_CYCAPTION, dpi);
    return TRUE;
}

static LONG first_valid(const ITEM *items, LONG count, LONG from, LONG step)
{
    for (LONG n = 0, i = from; n < count; n++, i += step) {
        if (i < 0 || i >= count)
            return NO_ITEM;
        if (selectable(&items[i]))
            return i;
    }
    return NO_ITEM;
}

static void open_submenu(LOOP *l, LONG level, LONG item, BOOLEAN select_first);

/*
 * selects an item of an open popup. the popups below it close: at once from the keys, and after the delay of a menu
 * from the mouse, which may be on its way to them. the popup of the item itself stays.
 */
static void select_level_item(LOOP *l, LONG level, LONG item, BOOLEAN mouse)
{
    LEVEL *lv = &l->Levels[level];
    l->ByMouse = mouse;
    BOOLEAN child_open = l->Depth > level + 1;
    BOOLEAN child_of_item = child_open && l->Levels[level + 1].ParentItem == item;
    if (item == lv->Hot)
        return;
    if (l->Timer && (l->TimerLevel != level || l->TimerItem != item))
        kill_open_timer(l);
    if (!mouse || !child_open)
        close_to_depth(l, level + 1);
    if (level >= l->Depth)
        return;
    /* xxxMNSelectItem keeps the selection in the state of the item too, which GetMenuState reads. */
    if (in_range(lv->Hot, lv->Count))
        MenuSetItemHilite(lv->Menu, (UINT)lv->Hot, TRUE, FALSE);
    if (in_range(item, lv->Count))
        MenuSetItemHilite(lv->Menu, (UINT)item, TRUE, TRUE);
    lv->Hot = item;
    if (!mouse)
        show_item(l, lv, item);
    redraw_level(l, lv);
    send_select(l, lv->Menu, item, in_range(item, lv->Count) ? &lv->Items[item] : nullptr, lv->System);
    if (level >= l->Depth)
        return;
    BOOLEAN opens = in_range(item, lv->Count) && lv->Items[item].I.SubMenu && enabled(&lv->Items[item]);
    if (mouse && (opens || (l->Depth > level + 1 && !child_of_item))) {
        l->TimerLevel = level;
        l->TimerItem = item;
        l->Timer = TimerSet(l->Thread, l->TimerWindow, OPEN_TIMER, OPEN_DELAY, nullptr, TRUE) != 0;
    }
}

/* the mouse reached a popup: the items its parents opened it from are selected again, and it stays open. */
static void keep_parents(LOOP *l, LONG level)
{
    if (l->Timer && l->TimerLevel < level)
        kill_open_timer(l);
    for (LONG d = level - 1; d >= 0 && d + 1 < l->Depth; d--) {
        LEVEL *parent = &l->Levels[d];
        LONG item = l->Levels[d + 1].ParentItem;
        if (parent->Hot != item && in_range(item, parent->Count)) {
            parent->Hot = item;
            redraw_level(l, parent);
        }
    }
}

static void select_bar(LOOP *l, LONG item, BOOLEAN open, BOOLEAN mouse)
{
    l->ByMouse = mouse;
    kill_open_timer(l);
    if (item != l->BarSel) {
        close_to_depth(l, 0);
        l->BarSel = item;
        if (item == SYSTEM_ICON) {
            if (l->Notify)
                notify(l, WM_MENUSELECT, MAKEWPARAM(0, MF_POPUP | MF_SYSMENU | MF_HILITE | (mouse ? MF_MOUSESELECT : 0)),
                       (LPARAM)l->SystemMenu);
        } else {
            send_select(l, l->BarMenu, item, in_range(item, l->BarCount) ? &l->BarItems[item] : nullptr, FALSE);
        }
        set_bar_state(l);
    }
    if (!open || l->Depth != 0)
        return;
    if (item == SYSTEM_ICON && l->SystemMenu) {
        RECT anchor;
        if (!icon_anchor(l, &anchor))
            return;
        if (l->Notify)
            notify(l, WM_INITMENUPOPUP, (WPARAM)l->SystemMenu, MAKELPARAM(0, 1));
        if (is_menu(l->SystemMenu) && level_create(l, l->SystemMenu, TRUE, item, anchor.left, anchor.bottom, &anchor, 0, TRUE)) {
            l->Dropped = TRUE;
            set_bar_state(l);
        }
    } else if (in_range(item, l->BarCount) && l->BarItems[item].I.SubMenu && enabled(&l->BarItems[item])) {
        RECT r;
        if (!bar_item_rect(l, item, &r))
            return;
        HMENU sub = l->BarItems[item].I.SubMenu;
        if (l->Notify)
            notify(l, WM_INITMENUPOPUP, (WPARAM)sub, MAKELPARAM(item, 0));
        if (is_menu(sub) && level_create(l, sub, FALSE, item, r.left, r.bottom, &r, 0, TRUE)) {
            l->Dropped = TRUE;
            set_bar_state(l);
        }
    }
}

static void open_submenu(LOOP *l, LONG level, LONG item, BOOLEAN select_first)
{
    LEVEL *parent = &l->Levels[level];
    if (level >= l->Depth || !in_range(item, parent->Count))
        return;
    ITEM *it = &parent->Items[item];
    if (!it->I.SubMenu || !enabled(it))
        return;
    kill_open_timer(l);
    if (l->Depth > level + 1 && l->Levels[level + 1].Menu == it->I.SubMenu)
        return;
    close_to_depth(l, level + 1);
    if (level >= l->Depth)
        return;
    HMENU sub = it->I.SubMenu;
    /*
     * the first item of the submenu is level with its item, and the two windows lie over each other by their frames.
     * a popup laid out from the right opens its submenus at its left.
     */
    LONG row = item_top(parent, it);
    LONG x = parent->Rtl ? parent->Left + 2 * parent->Border : parent->Left + parent->Width - 2 * parent->Border;
    LONG y = parent->Top + row - parent->Border;
    RECT around = {parent->Left + 2 * parent->Border, parent->Top + row, parent->Left + parent->Width - 2 * parent->Border,
                   parent->Top + row + it->Height};
    BOOLEAN system = parent->System;
    if (l->Notify)
        notify(l, WM_INITMENUPOPUP, (WPARAM)sub, MAKELPARAM(item, system ? 1 : 0));
    if (!is_menu(sub) || level >= l->Depth || l->Depth != level + 1)
        return;
    if (!level_create(l, sub, system, item, x, y, &around, parent->Rtl ? TPM_RIGHTALIGN : 0, FALSE))
        return;
    if (select_first) {
        LEVEL *lv = &l->Levels[l->Depth - 1];
        LONG first = first_valid(lv->Items, lv->Count, 0, 1);
        if (first != NO_ITEM)
            select_level_item(l, l->Depth - 1, first, FALSE);
    }
}

static void execute(LOOP *l, HMENU menu, LONG index, const ITEM *it, BOOLEAN system)
{
    l->Selected = TRUE;
    l->ResultMenu = menu;
    l->ResultIndex = index;
    l->ResultId = it->I.Id;
    l->ResultSystem = system;
    end_loop(l);
}

/* ------------------------------------------------------------------ hit testing */

static BOOLEAN screen_point_in_level(const LEVEL *lv, POINT pt, LONG *item)
{
    if (!lv->Window || pt.x < lv->Left || pt.y < lv->Top || pt.x >= lv->Left + lv->Width || pt.y >= lv->Top + lv->Height)
        return FALSE;
    *item = NO_ITEM;
    LONG y = pt.y - lv->Top;
    if (lv->Scrollable && y < lv->Arrow) {
        *item = ARROW_UP;
        return TRUE;
    }
    if (lv->Scrollable && y >= lv->Height - lv->Arrow) {
        *item = ARROW_DOWN;
        return TRUE;
    }
    LONG x = pt.x - lv->Left;
    for (LONG i = 0; i < lv->Count; i++) {
        LONG top = item_top(lv, &lv->Items[i]);
        if (y >= top && y < top + lv->Items[i].Height && x >= lv->Items[i].Left && x < lv->Items[i].Left + lv->Items[i].Cx) {
            *item = i;
            break;
        }
    }
    return TRUE;
}

static int hit_test(LOOP *l, POINT pt, LONG *level, LONG *item)
{
    *level = -1;
    *item = NO_ITEM;
    for (LONG d = l->Depth - 1; d >= 0; d--)
        if (screen_point_in_level(&l->Levels[d], pt, item)) {
            *level = d;
            return HIT_LEVEL;
        }
    WND *w = l->BarWindow ? WndLookup(l->BarWindow) : nullptr;
    if (w && !w->Header.Destroyed) {
        POINT local = pt;
        DpiPixelConvert(&local, DPI_PHYSICAL, w->Awareness);
        RECT area;
        if (MenuBarArea(w, &area) && RectContains(&area, local.x, local.y)) {
            *item = MenuBarHit(w, local);
            return *item >= 0 ? HIT_BAR : HIT_BAR_GAP;
        }
        if (l->SystemMenu) {
            UserReference(&w->Header);
            LRESULT hit = MsgSend(w, WM_NCHITTEST, 0, MAKELPARAM(local.x, local.y));
            UserDereference(&w->Header);
            if (hit == HTSYSMENU)
                return HIT_ICON;
        }
    }
    return HIT_NONE;
}

/* ------------------------------------------------------------------ keys */

/* moves among the items of an open popup, around the ends. */
static void move_hot(LOOP *l, LONG level, LONG step)
{
    LEVEL *lv = &l->Levels[level];
    LONG i = lv->Hot;
    for (LONG n = 0; n < lv->Count; n++) {
        i = i < 0 ? (step > 0 ? 0 : lv->Count - 1) : (i + step + lv->Count) % lv->Count;
        if (selectable(&lv->Items[i])) {
            select_level_item(l, level, i, FALSE);
            return;
        }
    }
}

/* the order of the bar for the left and right keys: the system menu icon first, when the window has one. */
static LONG bar_step(LOOP *l, LONG from, LONG step)
{
    LONG lead = l->SystemMenu ? 1 : 0;
    LONG span = l->BarCount + lead;
    if (span <= 0)
        return NO_ITEM;
    LONG pos = from == NO_ITEM ? (step > 0 ? -1 : 0) : from == SYSTEM_ICON ? 0 : from + lead;
    pos = (pos + step + span) % span;
    if (lead && pos == 0)
        return SYSTEM_ICON;
    return pos - lead;
}

static void bar_to(LOOP *l, LONG item, BOOLEAN open)
{
    if (item == NO_ITEM)
        return;
    select_bar(l, item, open, FALSE);
    if (open && l->Depth > 0) {
        LEVEL *lv = &l->Levels[0];
        LONG first = first_valid(lv->Items, lv->Count, 0, 1);
        if (first != NO_ITEM)
            select_level_item(l, 0, first, FALSE);
    }
}

static void activate_item(LOOP *l, LONG level)
{
    LEVEL *lv = &l->Levels[level];
    if (level >= l->Depth || !in_range(lv->Hot, lv->Count))
        return;
    ITEM *it = &lv->Items[lv->Hot];
    if (it->I.SubMenu) {
        open_submenu(l, level, lv->Hot, TRUE);
        return;
    }
    if (enabled(it))
        execute(l, lv->Menu, lv->Hot, it, lv->System);
}

static void activate_bar(LOOP *l)
{
    if (l->BarSel == SYSTEM_ICON) {
        bar_to(l, SYSTEM_ICON, TRUE);
        return;
    }
    if (!in_range(l->BarSel, l->BarCount))
        return;
    ITEM *it = &l->BarItems[l->BarSel];
    if (it->I.SubMenu) {
        if (enabled(it))
            bar_to(l, l->BarSel, TRUE);
        return;
    }
    if (enabled(it))
        execute(l, l->BarMenu, l->BarSel, it, FALSE);
}

/* a mnemonic character: it picks an item of the innermost menu, or asks the window with WM_MENUCHAR. */
static void handle_char(LOOP *l, WCHAR ch)
{
    ITEM *items;
    LONG count, start, level = l->Depth - 1;
    HMENU menu;
    BOOLEAN system = FALSE;
    if (l->Depth > 0) {
        LEVEL *lv = &l->Levels[level];
        items = lv->Items;
        count = lv->Count;
        start = lv->Hot;
        menu = lv->Menu;
        system = lv->System;
    } else if (l->BarWindow) {
        items = l->BarItems;
        count = l->BarCount;
        start = l->BarSel;
        menu = l->BarMenu;
    } else {
        return;
    }
    WCHAR upper = RtlUpcaseUnicodeChar(ch);
    LONG first = NO_ITEM, matches = 0, after = NO_ITEM;
    for (LONG i = 0; i < count; i++) {
        if ((items[i].I.Type & MFT_SEPARATOR) || mnemonic(&items[i]) != upper)
            continue;
        if (first == NO_ITEM)
            first = i;
        if (after == NO_ITEM && i > start)
            after = i;
        matches++;
    }
    if (matches) {
        LONG pick = matches == 1 ? first : (after != NO_ITEM ? after : first);
        if (l->Depth > 0)
            select_level_item(l, level, pick, FALSE);
        else
            select_bar(l, pick, FALSE, FALSE);
        /* the only match is carried out. */
        if (matches == 1) {
            if (l->Depth > 0)
                activate_item(l, level);
            else
                activate_bar(l);
        }
        return;
    }
    /* measured on windows 11: the window is given the character as it was typed. */
    LRESULT r = l->Notify ? notify(l, WM_MENUCHAR, MAKEWPARAM(ch, (l->Depth > 0 ? MF_POPUP : 0) | (system ? MF_SYSMENU : 0)),
                                   (LPARAM)menu)
                          : 0;
    /* the window may have changed the menus in its answer. */
    count = l->Depth > 0 ? (level < l->Depth ? l->Levels[level].Count : 0) : l->BarCount;
    LONG pick = (SHORT)LOWORD(r);
    switch (HIWORD(r)) {
    case MNC_CLOSE:
        end_loop(l);
        break;
    case MNC_EXECUTE:
        if (in_range(pick, count)) {
            if (l->Depth > 0) {
                select_level_item(l, level, pick, FALSE);
                activate_item(l, level);
            } else {
                select_bar(l, pick, FALSE, FALSE);
                activate_bar(l);
            }
        }
        break;
    case MNC_SELECT:
        if (in_range(pick, count)) {
            if (l->Depth > 0)
                select_level_item(l, level, pick, FALSE);
            else
                select_bar(l, pick, FALSE, FALSE);
        }
        break;
    default:
        HostBeep(MB_OK);
        if (l->Depth == 0 && !l->Track && l->BarSel == NO_ITEM)
            end_loop(l);
        break;
    }
}

static void show_cues(LOOP *l)
{
    if (l->Cues)
        return;
    l->Cues = TRUE;
    notify(l, WM_CHANGEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEACCEL | UISF_HIDEFOCUS), 0);
    for (LONG d = 0; d < l->Depth; d++)
        redraw_level(l, &l->Levels[d]);
}

static void key_down(LOOP *l, UINT vk)
{
    l->ByMouse = FALSE;
    show_cues(l);
    /* the two arrows change places where the submenus open at the left. */
    if ((vk == VK_LEFT || vk == VK_RIGHT) && (l->Depth > 0 ? l->Levels[l->Depth - 1].Rtl : l->Rtl))
        vk = vk == VK_LEFT ? VK_RIGHT : VK_LEFT;
    switch (vk) {
    case VK_ESCAPE:
        if (l->Depth > 0) {
            close_to_depth(l, l->Depth - 1);
            if (l->Depth == 0 && !l->BarWindow)
                end_loop(l);
            else if (l->Depth == 0) {
                l->Dropped = FALSE;
                set_bar_state(l);
            }
        } else {
            end_loop(l);
        }
        break;
    case VK_UP:
    case VK_DOWN: {
        LONG step = vk == VK_DOWN ? 1 : -1;
        if (l->Depth > 0) {
            move_hot(l, l->Depth - 1, step);
        } else if (l->BarWindow && (l->BarSel == SYSTEM_ICON || in_range(l->BarSel, l->BarCount))) {
            bar_to(l, l->BarSel, TRUE);
            if (step < 0 && l->Depth > 0) {
                LEVEL *lv = &l->Levels[0];
                LONG last = first_valid(lv->Items, lv->Count, lv->Count - 1, -1);
                if (last != NO_ITEM)
                    select_level_item(l, 0, last, FALSE);
            }
        }
        break;
    }
    case VK_LEFT:
        if (l->Depth > 1) {
            close_to_depth(l, l->Depth - 1);
        } else if (l->BarWindow) {
            bar_to(l, bar_step(l, l->BarSel, -1), l->Depth > 0);
        }
        break;
    case VK_RIGHT: {
        LEVEL *lv = l->Depth > 0 ? &l->Levels[l->Depth - 1] : nullptr;
        if (lv && in_range(lv->Hot, lv->Count) && lv->Items[lv->Hot].I.SubMenu)
            open_submenu(l, l->Depth - 1, lv->Hot, TRUE);
        else if (l->BarWindow)
            bar_to(l, bar_step(l, l->BarSel, 1), l->Depth > 0);
        break;
    }
    case VK_RETURN:
        if (l->Depth > 0)
            activate_item(l, l->Depth - 1);
        else if (l->BarWindow)
            activate_bar(l);
        break;
    case VK_MENU:
    case VK_F10:
        /* the key that ends the menu must not open it again when it comes up. */
        l->Thread->AltAlone = FALSE;
        end_loop(l);
        break;
    case VK_F1:
        /* the window is asked for help on the selected item. */
        if (l->Notify) {
            HMENU menu = l->Depth > 0 ? l->Levels[l->Depth - 1].Menu : l->BarMenu;
            LONG hot = l->Depth > 0 ? l->Levels[l->Depth - 1].Hot : l->BarSel;
            ITEM *items = l->Depth > 0 ? l->Levels[l->Depth - 1].Items : l->BarItems;
            LONG count = l->Depth > 0 ? l->Levels[l->Depth - 1].Count : l->BarCount;
            MENU *m = MenuLookup(menu);
            WND *owner = owner_of(l);
            if (m && owner && in_range(hot, count)) {
                HELPINFO help;
                memset(&help, 0, sizeof(help));
                help.cbSize = sizeof(help);
                help.iContextType = HELPINFO_MENUITEM;
                help.iCtrlId = (int)items[hot].I.Id;
                help.hItemHandle = (HANDLE)menu;
                help.dwContextId = m->HelpId;
                help.MousePos = InputCursorPos;
                UserReference(&owner->Header);
                MsgSendKernel(owner, WM_HELP, 0, (LPARAM)&help, MIME_LPARAM_IN, sizeof(help));
                UserDereference(&owner->Header);
            }
        }
        break;
    case VK_TAB:
    case VK_SHIFT:
    case VK_CONTROL:
        break;
    default: {
        WCHAR ch = (l->Thread->KeyState[VK_CONTROL] & 0x80) ? 0 : KeyboardChar(vk, nullptr);
        if (ch >= 0x20) {
            l->LastChar = ch;
            l->LastCharTick = W32TickCount();
            handle_char(l, ch);
        }
        break;
    }
    }
}

/* ------------------------------------------------------------------ the loop */

static void mouse_message(LOOP *l, const MSG *msg)
{
    POINT pt = msg->pt;
    LONG level, item;
    int hit = hit_test(l, pt, &level, &item);
    l->ByMouse = TRUE;
    switch (msg->message) {
    case WM_MOUSEMOVE:
    case WM_NCMOUSEMOVE: {
        if (pt.x == l->LastMouse.x && pt.y == l->LastMouse.y)
            return;
        l->LastMouse = pt;
        begin_drag(l, pt);
        if (l->Done)
            return;
        hit = hit_test(l, pt, &level, &item);
        if (hit == HIT_LEVEL) {
            LEVEL *lv = &l->Levels[level];
            LONG pick = in_range(item, lv->Count) && selectable(&lv->Items[item]) ? item : NO_ITEM;
            keep_parents(l, level);
            /* between the items of a popup whose child is open, the selection stays with the child. */
            if (pick == NO_ITEM && l->Depth > level + 1)
                break;
            select_level_item(l, level, pick, TRUE);
            if (item == ARROW_UP || item == ARROW_DOWN)
                start_scroll(l, level, item == ARROW_UP ? -1 : 1);
            else
                stop_scroll(l);
        } else if (hit == HIT_BAR && item != l->BarSel) {
            select_bar(l, item, l->Dropped, TRUE);
        } else if (hit == HIT_ICON && l->BarSel != SYSTEM_ICON) {
            select_bar(l, SYSTEM_ICON, l->Dropped, TRUE);
        } else if (hit == HIT_NONE && l->Depth > 0) {
            LEVEL *lv = &l->Levels[l->Depth - 1];
            if (lv->Hot != NO_ITEM && !(in_range(lv->Hot, lv->Count) && lv->Items[lv->Hot].I.SubMenu))
                select_level_item(l, l->Depth - 1, NO_ITEM, TRUE);
        }
        break;
    }
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
    case WM_NCRBUTTONDOWN:
        l->ButtonDown = TRUE;
        l->DownSeen = TRUE;
        l->Press = pt;
        l->PressLevel = level;
        l->PressItem = hit == HIT_LEVEL && in_range(item, l->Levels[level].Count) ? item : NO_ITEM;
        if (hit == HIT_NONE) {
            end_loop(l);
        } else if (hit == HIT_LEVEL) {
            LEVEL *lv = &l->Levels[level];
            if (in_range(item, lv->Count) && selectable(&lv->Items[item])) {
                select_level_item(l, level, item, TRUE);
                if (level < l->Depth && in_range(item, lv->Count) && lv->Items[item].I.SubMenu)
                    open_submenu(l, level, item, FALSE);
            }
        } else if (hit == HIT_BAR) {
            if (item == l->BarSel && l->Depth > 0)
                end_loop(l);
            else {
                select_bar(l, item, TRUE, TRUE);
                l->Dropped = l->Depth > 0;
                set_bar_state(l);
            }
        } else if (hit == HIT_ICON) {
            if (l->BarSel == SYSTEM_ICON && l->Depth > 0)
                end_loop(l);
            else
                select_bar(l, SYSTEM_ICON, TRUE, TRUE);
        }
        break;
    case WM_LBUTTONUP:
    case WM_NCLBUTTONUP:
    case WM_RBUTTONUP:
    case WM_NCRBUTTONUP: {
        BOOLEAN right = msg->message == WM_RBUTTONUP || msg->message == WM_NCRBUTTONUP;
        if (right && hit == HIT_LEVEL && l->Notify) {
            LEVEL *lv = &l->Levels[level];
            if (in_range(item, lv->Count))
                notify(l, WM_MENURBUTTONUP, (WPARAM)item, (LPARAM)lv->Menu);
        } else if (right && hit == HIT_BAR && l->Notify && in_range(item, l->BarCount)) {
            notify(l, WM_MENURBUTTONUP, (WPARAM)item, (LPARAM)l->BarMenu);
        }
        BOOLEAN was_down = l->ButtonDown;
        l->ButtonDown = FALSE;
        l->PressItem = NO_ITEM;
        if (!was_down || l->Done)
            break;
        /* measured on windows 11: the right button chooses only in a popup tracked with TPM_RIGHTBUTTON. */
        if (right && (!l->Track || !(l->Flags & TPM_RIGHTBUTTON)))
            break;
        if (hit == HIT_NONE) {
            /* the button that opened the menu comes up next to where it went down, which leaves the menu there. */
            LONG drag = MetricsGet(SM_CXDRAG, l->Dpi);
            BOOLEAN near_start = absl(pt.x - l->StartPoint.x) <= drag && absl(pt.y - l->StartPoint.y) <= drag;
            if (l->DownSeen || !(near_start || W32TickCount() - l->StartTick < DOUBLE_CLICK_MS))
                end_loop(l);
        } else if (hit == HIT_LEVEL && level < l->Depth) {
            LEVEL *lv = &l->Levels[level];
            if (in_range(item, lv->Count) && selectable(&lv->Items[item]) && !lv->Items[item].I.SubMenu &&
                enabled(&lv->Items[item]))
                execute(l, lv->Menu, item, &lv->Items[item], lv->System);
        } else if (hit == HIT_BAR && in_range(item, l->BarCount)) {
            ITEM *it = &l->BarItems[item];
            if (!it->I.SubMenu && enabled(it)) {
                if (item != l->BarSel)
                    select_bar(l, item, FALSE, TRUE);
                if (in_range(item, l->BarCount))
                    execute(l, l->BarMenu, item, &l->BarItems[item], FALSE);
            }
        }
        break;
    }
    }
}

/* the timers of the loop: the scrolling of a tall popup and the delay before a submenu opens or closes. */
static BOOLEAN loop_timer(LOOP *l, UINT_PTR id)
{
    if (id == SCROLL_TIMER) {
        if (l->ScrollLevel < l->Depth) {
            LEVEL *lv = &l->Levels[l->ScrollLevel];
            scroll_to(l, lv, lv->Scroll + l->ScrollDir * scale(12, l->Dpi));
        } else {
            stop_scroll(l);
        }
        return TRUE;
    }
    if (id == OPEN_TIMER) {
        LONG level = l->TimerLevel, item = l->TimerItem;
        kill_open_timer(l);
        if (level < l->Depth && l->Levels[level].Hot == item) {
            if (l->Depth > level + 1 && l->Levels[level + 1].ParentItem != item)
                close_to_depth(l, level + 1);
            open_submenu(l, level, item, FALSE);
        }
        return TRUE;
    }
    return FALSE;
}

/*
 * the button went down on an item of a menu that takes drops and the mouse left the drag rectangle: the window of
 * the menu is told with WM_MENUDRAG, and runs its drag before it answers. the capture the drag took comes back.
 */
static void begin_drag(LOOP *l, POINT pt)
{
    if (!l->ButtonDown || l->Dragging || l->PressItem == NO_ITEM || l->PressLevel >= l->Depth)
        return;
    LEVEL *lv = &l->Levels[l->PressLevel];
    if (!lv->DropTarget || !in_range(l->PressItem, lv->Count))
        return;
    LONG cx = MetricsGet(SM_CXDRAG, l->Dpi), cy = MetricsGet(SM_CYDRAG, l->Dpi);
    if (absl(pt.x - l->Press.x) <= cx && absl(pt.y - l->Press.y) <= cy)
        return;
    LONG item = l->PressItem;
    HMENU menu = lv->Menu;
    l->PressItem = NO_ITEM;
    l->Dragging = TRUE;
    LRESULT answer = notify(l, WM_MENUDRAG, (WPARAM)item, (LPARAM)menu);
    l->Dragging = FALSE;
    if (l->DragWindow) {
        LEVEL *over = nullptr;
        loop_matching(l->DragWindow, nullptr, &over);
        l->DragWindow = nullptr;
        l->DragItem = NO_ITEM;
        l->DragGap = 0;
        if (over)
            redraw_level(l, over);
    }
    if (answer == MND_ENDMENU || !owner_of(l)) {
        end_loop(l);
        return;
    }
    /* the drag ended with the button up, which the loop of the drag took. */
    if (!(InputAsyncKeys[VK_LBUTTON] & 0x80) && !(InputAsyncKeys[VK_RBUTTON] & 0x80))
        l->ButtonDown = FALSE;
    WND *capture = WndLookup(l->Capture);
    if (capture && l->Thread->Capture != l->Capture)
        InputSetCapture(l->Thread, capture, 0);
    /* the moves that waited through the drag are of before it. */
    MSG stale;
    while (MsgPeek(l->Thread, &stale, nullptr, WM_MOUSEMOVE, WM_MOUSEMOVE, PM_REMOVE, FALSE))
        ;
    l->LastMouse = InputCursorPos;
}

static BOOLEAN handle_message(LOOP *l, MSG *msg)
{
    switch (msg->message) {
    case WM_SYSTIMER:
        return msg->hwnd == l->TimerWindow && loop_timer(l, msg->wParam);
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
    case WM_NCMOUSEMOVE:
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONUP:
    case WM_NCLBUTTONDBLCLK:
    case WM_NCRBUTTONDOWN:
    case WM_NCRBUTTONUP:
        mouse_message(l, msg);
        return TRUE;
    case WM_MOUSEWHEEL: {
        /* the wheel scrolls the popup under the pointer, or the innermost one. */
        LONG level, item;
        if (hit_test(l, msg->pt, &level, &item) != HIT_LEVEL)
            level = l->Depth - 1;
        if (level >= 0 && level < l->Depth && l->Levels[level].Scrollable) {
            LEVEL *lv = &l->Levels[level];
            LONG notches = (SHORT)HIWORD(msg->wParam) / 120;
            scroll_to(l, lv, lv->Scroll - notches * scale(24, l->Dpi) * 3);
        }
        return TRUE;
    }
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:
    case WM_MOUSEHWHEEL:
        return TRUE;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if ((HIWORD(msg->lParam) & KF_REPEAT) && (msg->wParam == VK_MENU || msg->wParam == VK_F10))
            return TRUE;
        key_down(l, (UINT)msg->wParam);
        return TRUE;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        return TRUE;
    case WM_CHAR:
    case WM_SYSCHAR: {
        WCHAR ch = (WCHAR)msg->wParam;
        BOOLEAN seen = l->LastChar && W32TickCount() - l->LastCharTick < 1000 &&
                       RtlUpcaseUnicodeChar(ch) == RtlUpcaseUnicodeChar(l->LastChar);
        l->LastChar = 0;
        g_char_guard.Window = nullptr;
        if (!seen && ch >= 0x20)
            handle_char(l, ch);
        return TRUE;
    }
    }
    return FALSE;
}

static BOOLEAN outside_press(LOOP *l, const MSG *msg)
{
    switch (msg->message) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
    case WM_NCRBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK: {
        LONG level, item;
        return hit_test(l, msg->pt, &level, &item) == HIT_NONE;
    }
    }
    return FALSE;
}

static void run(LOOP *l)
{
    W32THREAD *t = l->Thread;
    WND *capture = WndLookup(l->Capture);
    if (!capture)
        return;
    InputSetCapture(t, capture, 0);
    while (!l->Done) {
        MSG msg;
        memset(&msg, 0, sizeof(msg));
        if (l->IdlePending && !MsgPeek(t, &msg, nullptr, 0, 0, PM_NOREMOVE, FALSE)) {
            l->IdlePending = FALSE;
            if (l->Notify)
                notify(l, WM_ENTERIDLE, MSGF_MENU, (LPARAM)(l->Depth > 0 ? l->Levels[l->Depth - 1].Window : l->Owner));
            continue;
        }
        /* the wait of a thread being ended returns at once with a WM_QUIT that is in no queue, so the loop ends. */
        if (l->Done || !MsgPeek(t, &msg, nullptr, 0, 0, PM_NOREMOVE, TRUE) || PsIsThreadTerminating(t->Thread))
            break;
        /* a press outside the menus closes them and stays in the queue, for the window it is on. */
        if (outside_press(l, &msg)) {
            l->Thread->AltAlone = FALSE;
            break;
        }
        if (!MsgPeek(t, &msg, nullptr, 0, 0, PM_REMOVE, FALSE))
            continue;
        if (msg.message == WM_QUIT) {
            /* WM_QUIT ends the menu and stays in the queue for the caller. */
            t->QuitPosted = TRUE;
            t->QuitCode = (int)msg.wParam;
            break;
        }
        if (l->Done)
            break;
        refresh(l);
        if (!l->Done && !handle_message(l, &msg)) {
            WND *target = WndLookup(msg.hwnd);
            if (target && target->Thread == t) {
                UserReference(&target->Header);
                MsgCallWindowProc(target, target->Proc, target->Ansi, msg.message, msg.wParam, msg.lParam,
                                  MIME_LPARAM_VALUE, 0);
                if (msg.message == WM_PAINT && !target->Header.Destroyed)
                    MsgPaintDispatched(target);
                UserDereference(&target->Header);
            }
        }
        l->IdlePending = TRUE;
        if (l->Done)
            break;
        if (!owner_of(l) || t->Capture != l->Capture)
            break;
        /* a window menu ends when another window becomes active. */
        if (!l->Track && t->Active != l->StartActive)
            break;
    }
    l->Done = TRUE;
    if (t->Capture == l->Capture && l->Capture)
        InputSetCapture(t, nullptr, 0);
}

/* ------------------------------------------------------------------ starting */

static void start_common(LOOP *l, W32THREAD *t, WND *owner, POINT at)
{
    memset(l, 0, sizeof(*l));
    l->Thread = t;
    l->Owner = WndHandle(owner);
    l->BarSel = NO_ITEM;
    RECT area;
    if (!monitor_area(at, FALSE, &area, &l->Dpi) || !l->Dpi)
        l->Dpi = WndFrameDpi(owner);
    l->Font = popup_font(l->Dpi, FALSE);
    l->BoldFont = popup_font(l->Dpi, TRUE);
    WND *top = WndTopLevel(owner);
    l->Dark = top ? FrameIsDark(top) : FALSE;
    l->Cues = top ? !(top->UiState & UISF_HIDEACCEL) : TRUE;
    l->ButtonDown = (InputAsyncKeys[VK_LBUTTON] & 0x80) || (InputAsyncKeys[VK_RBUTTON] & 0x80);
    l->StartActive = t->Active;
    CursorSet(CursorSystem(32512)); /* IDC_ARROW */
    l->StartTick = W32TickCount();
    l->StartPoint = InputCursorPos;
    l->LastMouse = l->StartPoint;
}

static void finish(LOOP *l)
{
    kill_open_timer(l);
    stop_scroll(l);
    close_to_depth(l, 0);
    l->BarSel = NO_ITEM;
    l->Dropped = FALSE;
    set_bar_state(l);
    if (l->Notify) {
        notify(l, WM_MENUSELECT, MAKEWPARAM(0, 0xFFFF), 0);
        notify(l, WM_EXITMENULOOP, l->Track ? TRUE : FALSE, 0);
    }
    free_items(l->BarItems, l->BarCount);
    l->BarItems = nullptr;
    l->BarCount = 0;
}

/* the command a closed menu leaves behind. */
static void post_command(LOOP *l)
{
    WND *owner = owner_of(l);
    if (!l->Selected || !owner || !owner->Thread)
        return;
    if (l->ResultSystem) {
        QueuePost(owner->Thread, l->Owner, WM_SYSCOMMAND, l->ResultId, MAKELPARAM(l->ResultPos.x, l->ResultPos.y));
        return;
    }
    /* measured on windows 11: the menu at the top, the one of the bar or the popup tracked, asks for the position. */
    MENU *m = MenuLookup(!l->Track && l->BarMenu ? l->BarMenu : l->Levels[0].Menu);
    if (m && (m->Style & MNS_NOTIFYBYPOS))
        QueuePost(owner->Thread, l->Owner, WM_MENUCOMMAND, (WPARAM)l->ResultIndex, (LPARAM)l->ResultMenu);
    else
        QueuePost(owner->Thread, l->Owner, WM_COMMAND, MAKEWPARAM(l->ResultId, 0), 0);
}

/*
 * when the desktop asked a notification icon for its menu, the desktop shows the menu the program pops up: the menu is
 * handed over and the choice comes back. the thread keeps handling its messages meanwhile.
 */
static BOOLEAN host_menu(LOOP *l, HMENU menu)
{
    W32THREAD *t = l->Thread;
    if (!TrayMenuOffer(t->Process, menu))
        return FALSE;
    for (;;) {
        ULONG answer = TrayMenuAnswer(t->Process);
        if (answer) {
            l->Selected = (answer & 0x80000000u) != 0;
            l->ResultId = answer & 0x7FFFFFFF;
            return TRUE;
        }
        MSG msg;
        memset(&msg, 0, sizeof(msg));
        /* the timer brings the thread back to ask again. */
        TimerSet(t, nullptr, OPEN_TIMER, 100, nullptr, TRUE);
        BOOLEAN got = MsgPeek(t, &msg, nullptr, 0, 0, PM_REMOVE, TRUE);
        TimerKill(t, nullptr, OPEN_TIMER, TRUE);
        if (!got)
            return TRUE;
        if (msg.message == WM_QUIT) {
            t->QuitPosted = TRUE;
            t->QuitCode = (int)msg.wParam;
            return TRUE;
        }
        WND *target = WndLookup(msg.hwnd);
        if (target && target->Thread == t) {
            UserReference(&target->Header);
            MsgCallWindowProc(target, target->Proc, target->Ansi, msg.message, msg.wParam, msg.lParam, MIME_LPARAM_VALUE, 0);
            if (msg.message == WM_PAINT && !target->Header.Destroyed)
                MsgPaintDispatched(target);
            UserDereference(&target->Header);
        }
    }
}

BOOL NTAPI NtUserTrackPopupMenuEx(HMENU menu, UINT flags, int x, int y, HWND hwnd, LPTPMPARAMS user_params)
{
    TPMPARAMS params;
    BOOLEAN has_params = user_params != nullptr;
    if (has_params && (!NT_SUCCESS(MimeCopyFromUser(&params, user_params, sizeof(params))) ||
                       params.cbSize != sizeof(params))) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    UserEnter();
    W32THREAD *t = W32GetThread();
    WND *owner = WndLookup(hwnd);
    MENU *m = MenuLookup(menu);
    ULONG error = 0;
    if (!m)
        error = ERROR_INVALID_MENU_HANDLE;
    else if (!owner || owner == WndDesktop() || !t)
        error = ERROR_INVALID_WINDOW_HANDLE;
    else if (owner->Thread != t)
        error = ERROR_ACCESS_DENIED;
    else if (thread_loop(t) && !(flags & TPM_RECURSE))
        error = ERROR_POPUP_ALREADY_ACTIVE;
    if (error) {
        UserLeave();
        W32SetLastError(error);
        return FALSE;
    }
    /* the point and the rectangle to keep clear are in the pixels the thread works in. */
    ULONG awareness = DpiThreadAwareness(t);
    POINT at = {x, y};
    DpiPixelConvert(&at, awareness, DPI_PHYSICAL);
    LOOP *l = W32Alloc(sizeof(LOOP));
    if (!l) {
        UserLeave();
        W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    UserReference(&owner->Header);
    start_common(l, t, owner, at);
    l->Track = TRUE;
    l->Flags = flags;
    l->Rtl = (flags & TPM_LAYOUTRTL) != 0;
    l->PressItem = l->DragItem = NO_ITEM;
    l->Notify = !(flags & TPM_NONOTIFY);
    l->TimerWindow = hwnd;
    l->ResultPos = (POINT){x, y};
    if (has_params) {
        POINT a = {params.rcExclude.left, params.rcExclude.top}, b = {params.rcExclude.right, params.rcExclude.bottom};
        DpiPixelConvert(&a, awareness, DPI_PHYSICAL);
        DpiPixelConvert(&b, awareness, DPI_PHYSICAL);
        l->Exclude = (RECT){a.x, a.y, b.x, b.y};
        l->HasExclude = TRUE;
    }
    BOOLEAN system = m->SystemOf != nullptr;
    if (system)
        MenuRefreshWindowState(m->SystemOf);
    BOOLEAN registered = loop_add(l);
    if (l->Notify) {
        notify(l, WM_ENTERMENULOOP, TRUE, 0);
        notify(l, WM_INITMENU, (WPARAM)menu, 0);
        notify(l, WM_INITMENUPOPUP, (WPARAM)menu, MAKELPARAM(0, system));
    }
    BOOL result = FALSE;
    if (!owner_of(l) || !is_menu(menu) || l->Done) {
    } else if (!system && host_menu(l, menu)) {
        result = TRUE;
    } else if (level_create(l, menu, system, NO_ITEM, at.x, at.y, l->HasExclude ? &l->Exclude : nullptr, flags, FALSE)) {
        l->Capture = l->Levels[0].Window;
        l->TimerWindow = l->Capture;
        run(l);
        result = TRUE;
    }
    finish(l);
    if (registered)
        loop_remove(l);
    if (result) {
        if (flags & TPM_RETURNCMD) {
            result = l->Selected ? (BOOL)l->ResultId : 0;
        } else if (l->Selected && !l->ResultMenu) {
            /* the answer of the desktop. */
            WND *o = owner_of(l);
            if (o && o->Thread)
                QueuePost(o->Thread, l->Owner, WM_COMMAND, MAKEWPARAM(l->ResultId, 0), 0);
        } else {
            post_command(l);
        }
    }
    UserDereference(&owner->Header);
    W32Free(l);
    UserLeave();
    return result;
}

static void end_thread_loops(W32THREAD *t)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_loops); i++)
        if (g_loops[i] && g_loops[i]->Thread == t && !g_loops[i]->Done) {
            g_loops[i]->Done = TRUE;
            QueuePost(t, nullptr, WM_NULL, 0, 0);
        }
}

BOOL NTAPI NtUserEndMenu(void)
{
    UserEnter();
    W32THREAD *t = W32GetThread();
    if (t)
        end_thread_loops(t);
    UserLeave();
    return TRUE;
}

/* WM_CANCELMODE reached DefWindowProc: the menus of the thread of the window close, as xxxEndMenu does there. */
void MenuCancel(WND *w)
{
    if (w->Thread)
        end_thread_loops(w->Thread);
}

/* a popup menu does not outlive the foreground of its thread. */
void MenuForegroundChanged(void)
{
    WND *fg = InputForeground;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_loops); i++) {
        LOOP *l = g_loops[i];
        if (l && !l->Done && l->Track && fg && fg->Thread != l->Thread) {
            l->Done = TRUE;
            QueuePost(l->Thread, nullptr, WM_NULL, 0, 0);
        }
    }
}

/* the thread of a loop goes away with the loop still on its stack. */
void MenuThreadGone(W32THREAD *t)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_loops); i++)
        if (g_loops[i] && g_loops[i]->Thread == t)
            g_loops[i] = nullptr;
}

/* ------------------------------------------------------------------ the menus of a window */

/*
 * the menu bar of a window and its system menu, run with the mouse or the keys. start is where the selection begins:
 * an item of the bar, SYSTEM_ICON, or NO_ITEM for the first one. a character is a mnemonic typed with Alt.
 */
static void run_window_menu(WND *w, LONG start, BOOLEAN open, WCHAR ch, BOOLEAN mouse, POINT pos)
{
    W32THREAD *t = W32GetThread();
    if (!t || w->Thread != t || thread_loop(t) || (w->Style & WS_CHILD))
        return;
    HMENU bar = (HMENU)w->Id;
    MENU *bar_menu = bar ? MenuLookup(bar) : nullptr;
    if (!bar_menu || !bar_menu->Count)
        bar = nullptr;
    HMENU system = (w->Style & WS_SYSMENU) ? NtUserGetSystemMenu(WndHandle(w), FALSE) : nullptr;
    if (!bar && !system)
        return;
    UserReference(&w->Header);
    if (!bar && ch) {
        /* nothing to look in: the window may still know the character, else it is a mistake. */
        LRESULT r = MsgSend(w, WM_MENUCHAR, MAKEWPARAM(ch, MF_SYSMENU), (LPARAM)system);
        if (!HIWORD(r))
            HostBeep(MB_OK);
        UserDereference(&w->Header);
        return;
    }
    LOOP *l = W32Alloc(sizeof(LOOP));
    if (!l) {
        UserDereference(&w->Header);
        return;
    }
    POINT at = {w->WindowRect.left, w->WindowRect.top};
    DpiPixelConvert(&at, w->Awareness, DPI_PHYSICAL);
    start_common(l, t, w, at);
    l->Notify = TRUE;
    l->Rtl = (w->ExStyle & WS_EX_LAYOUTRTL) != 0;
    l->PressItem = l->DragItem = NO_ITEM;
    l->BarWindow = WndHandle(w);
    l->BarMenu = bar;
    l->SystemMenu = system;
    l->Capture = WndHandle(w);
    l->TimerWindow = WndHandle(w);
    l->ResultPos = pos;
    if (!mouse) {
        l->Cues = TRUE;
        MsgSend(w, WM_CHANGEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEACCEL | UISF_HIDEFOCUS), 0);
        l->ButtonDown = FALSE;
    }
    BOOLEAN registered = loop_add(l);
    MenuRefreshWindowState(w);
    notify(l, WM_ENTERMENULOOP, FALSE, 0);
    BOOLEAN system_first = start == SYSTEM_ICON && system;
    notify(l, WM_INITMENU, (WPARAM)(system_first || !bar ? system : bar), 0);
    if (bar)
        l->BarItems = load_items(bar, &l->BarCount, &l->BarSerial);
    if (!bar && start != SYSTEM_ICON)
        start = SYSTEM_ICON;
    /* Alt alone selects the first item, Alt and a character looks for its item without selecting one. */
    if (start == NO_ITEM && bar && !ch)
        start = first_valid(l->BarItems, l->BarCount, 0, 1);
    if (owner_of(l) && start != NO_ITEM && !(start == SYSTEM_ICON && !system)) {
        select_bar(l, start, open, mouse);
        if (open && !mouse && l->Depth > 0) {
            LEVEL *lv = &l->Levels[0];
            LONG first = first_valid(lv->Items, lv->Count, 0, 1);
            if (first != NO_ITEM)
                select_level_item(l, 0, first, FALSE);
        }
    }
    if (ch) {
        l->LastChar = ch;
        l->LastCharTick = W32TickCount();
        handle_char(l, ch);
        /* a character that finds nothing leaves the menu. */
        if (!l->Done && l->BarSel == NO_ITEM && l->Depth == 0)
            end_loop(l);
    }
    if (!l->Done && owner_of(l))
        run(l);
    finish(l);
    if (registered)
        loop_remove(l);
    post_command(l);
    W32Free(l);
    UserDereference(&w->Header);
}

/* the system menu of a window at a point of the screen, as a click of the right button on its caption shows it. */
static void track_system_menu(WND *w, POINT screen)
{
    HMENU system = (w->Style & WS_SYSMENU) ? NtUserGetSystemMenu(WndHandle(w), FALSE) : nullptr;
    if (!system)
        return;
    MenuRefreshWindowState(w);
    UINT command = (UINT)NtUserTrackPopupMenuEx(system, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, WndHandle(w),
                                                nullptr);
    if (command && !w->Header.Destroyed)
        MsgSend(w, WM_SYSCOMMAND, command, MAKELPARAM(screen.x, screen.y));
}

/* the commands DefWindowProc turns into a menu. */
static BOOLEAN menu_command(WND *w, WPARAM command, LPARAM lparam)
{
    switch (command & 0xFFF0) {
    case SC_KEYMENU: {
        WCHAR ch = (WCHAR)lparam;
        POINT none = {0, 0};
        if (ch == L' ') {
            if (w->Style & WS_SYSMENU)
                run_window_menu(w, SYSTEM_ICON, TRUE, 0, FALSE, none);
        } else {
            run_window_menu(w, NO_ITEM, FALSE, ch, FALSE, none);
        }
        return TRUE;
    }
    case SC_MOUSEMENU: {
        POINT pt = {(SHORT)LOWORD(lparam), (SHORT)HIWORD(lparam)};
        RECT area;
        LONG start = NO_ITEM;
        if (MenuBarArea(w, &area) && RectContains(&area, pt.x, pt.y) && MenuBarHit(w, pt) >= 0)
            start = MenuBarHit(w, pt);
        else if ((command & 0xF) == HTSYSMENU)
            start = SYSTEM_ICON;
        else
            return TRUE;
        run_window_menu(w, start, TRUE, 0, TRUE, pt);
        return TRUE;
    }
    }
    return FALSE;
}

/* the parts of DefWindowProc that open the menus of a window. TRUE when the message was handled. */
BOOLEAN MenuDefault(WND *w, UINT msg, WPARAM wparam, LPARAM lparam, LRESULT *result)
{
    W32THREAD *t = w->Thread;
    /* the keys of a menu are the top level window's business, so a child gives them to its parent. */
    BOOLEAN keys = msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP || msg == WM_SYSCHAR ||
                   (msg == WM_KEYUP && (wparam == VK_MENU || wparam == VK_F10)) ||
                   (msg == WM_SYSCOMMAND && (wparam & 0xFFF0) == SC_KEYMENU);
    if (keys && (w->Style & WS_CHILD) && w->Parent && w->Parent != WndDesktop()) {
        /*
         * measured on windows 11: a child is sent the command of a mnemonic typed in it, and the menu of its top level
         * window opens for it. Alt and F10 go up to the parent.
         */
        *result = 0;
        if (msg == WM_SYSCOMMAND) {
            WND *top = WndTopLevel(w);
            if (top && top != w)
                return menu_command(top, wparam, lparam);
            return FALSE;
        }
        if (msg == WM_SYSCHAR) {
            WCHAR ch = (WCHAR)wparam;
            if (ch < 0x20 && ch != L' ')
                return FALSE;
            MsgSend(w, WM_SYSCOMMAND, SC_KEYMENU, (LPARAM)ch);
            return TRUE;
        }
        if (msg == WM_SYSKEYDOWN && wparam != VK_MENU && wparam != VK_F10)
            return FALSE;
        *result = MsgSend(w->Parent, msg, wparam, lparam);
        return TRUE;
    }
    *result = 0;
    switch (msg) {
    case WM_NCLBUTTONDOWN:
        if (wparam == HTMENU) {
            MsgSend(w, WM_SYSCOMMAND, SC_MOUSEMENU + wparam, lparam);
            return TRUE;
        }
        return FALSE;
    case WM_SYSCOMMAND:
        return menu_command(w, wparam, lparam);
    case WM_CONTEXTMENU: {
        /* on the caption of the window itself it is the system menu. */
        if ((HWND)wparam != WndHandle(w) || (w->Style & WS_CHILD) || lparam == -1)
            return FALSE;
        LRESULT hit = MsgSend(w, WM_NCHITTEST, 0, lparam);
        if (w->Header.Destroyed || (hit != HTCAPTION && hit != HTSYSMENU))
            return FALSE;
        track_system_menu(w, (POINT){(SHORT)LOWORD(lparam), (SHORT)HIWORD(lparam)});
        return TRUE;
    }
    case WM_SYSKEYDOWN: {
        BOOLEAN control = t && (t->KeyState[VK_CONTROL] & 0x80);
        /* Alt shows the mnemonics of the bar for as long as it is down. */
        if (wparam == VK_MENU && !(lparam & (1 << 30)) && !control) {
            if (!w->MenuCues) {
                w->MenuCues = TRUE;
                if (w->MenuBarHeight)
                    MenuBarRedraw(w);
            }
            return FALSE;
        }
        /* Shift and F10 are the menu key. */
        if (wparam == VK_F10 && t && (t->KeyState[VK_SHIFT] & 0x80)) {
            MsgSend(w, WM_CONTEXTMENU, (WPARAM)WndHandle(w), (LPARAM)-1);
            return TRUE;
        }
        /* a letter with Alt picks an item of the bar. the translated character that follows is not used again. */
        if (!(lparam & (1 << 29)) || control || wparam == VK_MENU)
            return FALSE;
        BOOLEAN space = wparam == VK_SPACE;
        WCHAR ch = (wparam >= '0' && wparam <= 'Z') || space || (wparam >= VK_OEM_1 && wparam <= VK_OEM_8)
                       ? KeyboardChar((UINT)wparam, nullptr)
                       : 0;
        if (!ch)
            return FALSE;
        g_char_guard.Window = WndHandle(w);
        g_char_guard.Char = RtlUpcaseUnicodeChar(ch);
        g_char_guard.Tick = W32TickCount();
        MsgSend(w, WM_SYSCOMMAND, SC_KEYMENU, (LPARAM)ch);
        return TRUE;
    }
    case WM_SYSCHAR: {
        WCHAR ch = (WCHAR)wparam;
        if (g_char_guard.Window == WndHandle(w) && W32TickCount() - g_char_guard.Tick < 2000 &&
            RtlUpcaseUnicodeChar(ch) == g_char_guard.Char) {
            g_char_guard.Window = nullptr;
            return TRUE;
        }
        if (ch == L'\r' && (w->Style & WS_MINIMIZE)) {
            if (t)
                QueuePost(t, WndHandle(w), WM_SYSCOMMAND, SC_RESTORE, 0);
            return TRUE;
        }
        if (ch < 0x20 && ch != L' ')
            return FALSE;
        MsgSend(w, WM_SYSCOMMAND, SC_KEYMENU, (LPARAM)ch);
        return TRUE;
    }
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (wparam == VK_MENU && w->MenuCues) {
            w->MenuCues = FALSE;
            if (w->MenuBarHeight)
                MenuBarRedraw(w);
        }
        /* Alt or F10 alone select the menu bar when they come up. */
        if ((wparam == VK_MENU || wparam == VK_F10) && t && t->AltAlone) {
            t->AltAlone = FALSE;
            MsgSend(w, WM_SYSCOMMAND, SC_KEYMENU, 0);
            return TRUE;
        }
        if (msg == WM_KEYUP && wparam == VK_APPS) {
            MsgSend(w, WM_CONTEXTMENU, (WPARAM)WndHandle(w), (LPARAM)-1);
            return TRUE;
        }
        return FALSE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------ questions about the menus on show */

/* measured on windows 11: the rectangle of an item is the one it has before the list scrolls. */
static RECT level_item_rect(const LEVEL *lv, LONG item)
{
    const ITEM *it = &lv->Items[item];
    LONG top = it->Top + lv->Arrow;
    return (RECT){lv->Left + it->Left, lv->Top + top, lv->Left + it->Left + it->Cx, lv->Top + top + it->Height};
}

/* a rectangle of the screen in the pixels the calling thread works in. */
static void rect_for_caller(RECT *r, ULONG from)
{
    ULONG to = DpiCurrentAwareness();
    POINT a = {r->left, r->top}, b = {r->right, r->bottom};
    DpiPixelConvert(&a, from, to);
    DpiPixelConvert(&b, from, to);
    *r = (RECT){a.x, a.y, b.x, b.y};
}

BOOL NTAPI NtUserGetMenuBarInfo(HWND hwnd, LONG object, LONG item, PMENUBARINFO user_info)
{
    MENUBARINFO info;
    if (!NT_SUCCESS(MimeCopyFromUser(&info.cbSize, &user_info->cbSize, sizeof(info.cbSize))) ||
        info.cbSize != sizeof(info)) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    UserEnter();
    WND *w = WndLookup(hwnd);
    BOOL ok = FALSE;
    ULONG error = 0;
    LEVEL *lv = nullptr;
    LOOP *l = w ? loop_matching(hwnd, nullptr, &lv) : nullptr;
    if (!w) {
        error = ERROR_INVALID_WINDOW_HANDLE;
    } else if (item < 0) {
        error = ERROR_INVALID_PARAMETER;
    } else if (object == OBJID_MENU) {
        MENU *m = (w->Style & WS_CHILD) ? nullptr : MenuLookup((HMENU)w->Id);
        if (m && (ULONG)item <= m->Count) {
            info.hMenu = (HMENU)m->Header.Handle;
            RECT r;
            if (MenuBarRect(w, item, &r)) {
                rect_for_caller(&r, w->Awareness);
                info.rcBar = r;
            }
            if (l && l->BarWindow == hwnd && l->BarSel != SYSTEM_ICON) {
                info.fBarFocused = TRUE;
                if (item == 0 || l->BarSel == item - 1) {
                    info.fFocused = TRUE;
                    if (item && l->Depth > 0)
                        info.hwndMenu = l->Levels[0].Window;
                }
            }
            ok = TRUE;
        }
    } else if (object == OBJID_SYSMENU) {
        MENU *m = (w->Style & WS_SYSMENU) ? MenuLookup(NtUserGetSystemMenu(hwnd, FALSE)) : nullptr;
        if (m && (ULONG)item <= m->Count) {
            info.hMenu = (HMENU)m->Header.Handle;
            if (item == 0 && (w->Style & WS_CAPTION) == WS_CAPTION) {
                UINT dpi = WndFrameDpi(w);
                LONG frame = (w->Style & WS_MAXIMIZE) ? 0 : MetricsGet(SM_CXSIZEFRAME, dpi) + MetricsGet(SM_CXPADDEDBORDER, dpi);
                RECT r = {w->WindowRect.left + frame, w->WindowRect.top + frame,
                          w->WindowRect.left + frame + MetricsGet(SM_CXSIZE, dpi),
                          w->WindowRect.top + frame + MetricsGet(SM_CYSIZE, dpi)};
                rect_for_caller(&r, w->Awareness);
                info.rcBar = r;
            }
            if (l && l->BarWindow == hwnd && l->BarSel == SYSTEM_ICON) {
                info.fBarFocused = TRUE;
                if (item == 0 || (l->Depth > 0 && l->Levels[0].Hot == item - 1))
                    info.fFocused = TRUE;
            }
            ok = TRUE;
        }
    } else if (object == OBJID_CLIENT) {
        /* a popup window of a loop. */
        if (l && lv && item <= lv->Count) {
            info.hMenu = lv->Menu;
            RECT r = item == 0 ? (RECT){lv->Left + lv->Border, lv->Top + lv->Border, lv->Left + lv->Width - lv->Border,
                                        lv->Top + lv->Height - lv->Border}
                               : level_item_rect(lv, item - 1);
            rect_for_caller(&r, DPI_PHYSICAL);
            info.rcBar = r;
            info.fBarFocused = lv == &l->Levels[l->Depth - 1];
            info.fFocused = item == 0 || lv->Hot == item - 1;
            ok = TRUE;
        }
    } else {
        error = ERROR_INVALID_PARAMETER;
    }
    UserLeave();
    if (ok && !NT_SUCCESS(MimeCopyToUser(user_info, &info, sizeof(info))))
        ok = FALSE;
    if (error)
        W32SetLastError(error);
    return ok;
}

BOOL NTAPI NtUserGetMenuItemRect(HWND hwnd, HMENU menu, UINT item, LPRECT user_rect)
{
    RECT r = {0, 0, 0, 0};
    BOOL ok = FALSE;
    UserEnter();
    MENU *m = MenuLookup(menu);
    WND *w = hwnd ? WndLookup(hwnd) : nullptr;
    LEVEL *lv = nullptr;
    if (!m) {
        W32SetLastError(ERROR_INVALID_MENU_HANDLE);
    } else if (loop_matching(nullptr, menu, &lv) && lv && item < (UINT)lv->Count) {
        r = level_item_rect(lv, (LONG)item);
        rect_for_caller(&r, DPI_PHYSICAL);
        ok = TRUE;
    } else if (w && !(w->Style & WS_CHILD) && (HMENU)w->Id == menu && item < m->Count && MenuBarRect(w, (LONG)item + 1, &r)) {
        rect_for_caller(&r, w->Awareness);
        ok = TRUE;
    }
    UserLeave();
    if (!NT_SUCCESS(MimeCopyToUser(user_rect, &r, sizeof(r))))
        return FALSE;
    return ok;
}

/* the item at a point of the screen, in the bar of the window or an open popup of the menu. */
/* the point comes as one POINT by value, its two coordinates in one register. */
int NTAPI NtUserMenuItemFromPoint(HWND hwnd, HMENU menu, ULONG64 packed)
{
    int result = -1;
    UserEnter();
    POINT pt = {(LONG)(ULONG)packed, (LONG)(ULONG)(packed >> 32)};
    WND *w = hwnd ? WndLookup(hwnd) : nullptr;
    LEVEL *lv = nullptr;
    if (loop_matching(nullptr, menu, &lv) && lv) {
        LONG item;
        DpiPixelConvert(&pt, DpiCurrentAwareness(), DPI_PHYSICAL);
        if (screen_point_in_level(lv, pt, &item) && item >= 0)
            result = item;
    } else if (w && !(w->Style & WS_CHILD) && (HMENU)w->Id == menu && MenuLookup(menu)) {
        RECT area;
        DpiPixelConvert(&pt, DpiCurrentAwareness(), w->Awareness);
        if (MenuBarArea(w, &area) && RectContains(&area, pt.x, pt.y))
            result = MenuBarHit(w, pt);
    }
    UserLeave();
    return result;
}

/* the highlight of a bar item, drawn by the frame. */
BOOL NTAPI NtUserHiliteMenuItem(HWND hwnd, HMENU menu, UINT item, UINT flags)
{
    BOOL ok = FALSE;
    UserEnter();
    WND *w = WndLookup(hwnd);
    if (!w)
        W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    else if (MenuSetItemHilite(menu, item, (flags & MF_BYPOSITION) != 0, (flags & MF_HILITE) != 0)) {
        if (!(w->Style & WS_CHILD) && (HMENU)w->Id == menu && w->MenuBarHeight)
            MenuBarRedraw(w);
        ok = TRUE;
    }
    UserLeave();
    return ok;
}

/*
 * the drop target user32 gives a popup of a menu with MNS_DRAGDROP asks what a drag is over: the item at the point,
 * whether the point is in the gap before or after it, and the window to ask for the drop target of the item with
 * WM_MENUGETOBJECT. bit 4 tells that the answer changed since the last call. the item is selected as the mouse
 * selects it, so its submenu opens after the delay. xxxMNDragOver of win32kfull.
 */
typedef struct MNDRAGOVERINFO {
    DWORD Flags;
    HMENU Menu;
    UINT Item;
    HWND Notify;
} MNDRAGOVERINFO;

BOOL NTAPI NtUserMNDragOver(POINT *user_point, PVOID user_info)
{
    POINT pt;
    if (!NT_SUCCESS(MimeCopyFromUser(&pt, user_point, sizeof(pt))))
        return FALSE;
    MNDRAGOVERINFO info;
    memset(&info, 0, sizeof(info));
    info.Item = (UINT)-1;
    BOOL ok = FALSE;
    UserEnter();
    W32THREAD *t = W32GetThread();
    LOOP *l = t ? thread_loop(t) : nullptr;
    if (l && !l->Done) {
        DpiPixelConvert(&pt, DpiThreadAwareness(t), DPI_PHYSICAL);
        LONG level, item;
        HWND window = nullptr;
        UINT gap = 0;
        if (hit_test(l, pt, &level, &item) == HIT_LEVEL) {
            LEVEL *lv = &l->Levels[level];
            window = lv->Window;
            info.Menu = lv->Menu;
            keep_parents(l, level);
            if (in_range(item, lv->Count)) {
                LONG top = lv->Top + item_top(lv, &lv->Items[item]), band = MetricsGet(SM_CYDRAG, l->Dpi);
                gap = pt.y < top + band ? MNGOF_TOPGAP : pt.y >= top + lv->Items[item].Height - band ? MNGOF_BOTTOMGAP : 0;
                if (selectable(&lv->Items[item]))
                    select_level_item(l, level, item, TRUE);
            } else {
                item = NO_ITEM;
            }
        } else {
            item = NO_ITEM;
        }
        /*
         * xxxMNUpdateDraggingInfo: the gap after an item and the gap before the next one are the same place, so going
         * from one to the other changes nothing. anything else is told as a change, bit 4.
         */
        LONG step = item - l->DragItem;
        /* measured on windows: the call after the one that came to a popup tells a change again. */
        BOOLEAN entered = window && window != l->DragWindow;
        BOOLEAN same = !l->DragStale && window == l->DragWindow &&
                       ((step == 0 && gap == l->DragGap) || (step == 1 && gap == MNGOF_TOPGAP && l->DragGap == MNGOF_BOTTOMGAP) ||
                        (step == -1 && gap == MNGOF_BOTTOMGAP && l->DragGap == MNGOF_TOPGAP));
        LEVEL *before = nullptr, *now = nullptr;
        loop_matching(l->DragWindow, nullptr, &before);
        BOOLEAN moved = window != l->DragWindow || item != l->DragItem || gap != l->DragGap;
        l->DragWindow = window;
        l->DragItem = item;
        l->DragGap = gap;
        l->DragStale = entered;
        loop_matching(window, nullptr, &now);
        if (moved && before)
            redraw_level(l, before);
        if (moved && now && now != before)
            redraw_level(l, now);
        if (window) {
            /* the gap after an item is told as the place of the next one. */
            info.Flags = gap | (same ? 0 : 4);
            info.Item = item == NO_ITEM ? (UINT)-1 : (UINT)item + (gap == MNGOF_BOTTOMGAP ? 1 : 0);
            info.Notify = l->Owner;
            ok = TRUE;
        }
    }
    UserLeave();
    if (ok && !NT_SUCCESS(MimeCopyToUser(user_info, &info, sizeof(info))))
        ok = FALSE;
    return ok;
}

BOOL NTAPI NtUserMNDragLeave(void)
{
    UserEnter();
    W32THREAD *t = W32GetThread();
    LOOP *l = t ? thread_loop(t) : nullptr;
    if (l && l->DragWindow) {
        LEVEL *lv = nullptr;
        loop_matching(l->DragWindow, nullptr, &lv);
        l->DragWindow = nullptr;
        l->DragItem = NO_ITEM;
        l->DragGap = 0;
        if (lv)
            redraw_level(l, lv);
    }
    UserLeave();
    return TRUE;
}
