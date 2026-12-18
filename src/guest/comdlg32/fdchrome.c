#include "fdchrome.h"
#include <mime/win32/commctrl.h>
#include <mime/win32/uxtheme.h>
#include <mime/win32/vssym32.h>
#include <mime/win32/shlobj.h>
#include <mime/win32/shlwapi.h>
#include <mime/win32/ole2.h>
#include <mime/win32/wincodec.h>

#define CLASS_BUTTON L"ComDlgFileDialogButton"
#define CLASS_BAR L"ComDlgFileDialogBar"
#define CLASS_ADDRESS L"ComDlgFileDialogAddress"
#define CLASS_SEARCH L"ComDlgFileDialogSearch"
#define CLASS_PREVIEW L"ComDlgFileDialogPreview"

/* parts of the visual style that belong to the file dialog, see the classes of the style. */
enum { NAV_BACK = 1, NAV_FORWARD, NAV_MENU, NAV_UP };
enum { CRUMB_PLACE = 1, CRUMB_AFTER, CRUMB_HISTORY, CRUMB_REFRESH };
enum { SEARCH_LENS = 1, SEARCH_CLEAR };
enum { BAR_BACK = 1, BAR_BUTTON = 3, BAR_ARROW = 6 };

static int window_dpi(HWND hwnd)
{
    HDC dc = GetDC(hwnd);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc)
        ReleaseDC(hwnd, dc);
    return dpi ? dpi : 96;
}

static void fill(HDC dc, const RECT *rect, COLORREF color)
{
    COLORREF old = SetBkColor(dc, color);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, rect, L"", 0, nullptr);
    SetBkColor(dc, old);
}

static COLORREF theme_color(HTHEME theme, int part, int property, COLORREF fallback)
{
    COLORREF color;
    return theme && SUCCEEDED(GetThemeColor(theme, part, 0, property, &color)) ? color : fallback;
}

/* a part that has a size of its own, in the middle of a rectangle. */
static void draw_centered(HTHEME theme, HDC dc, int part, int state, const RECT *rect)
{
    SIZE size = {0, 0};
    if (!theme || FAILED(GetThemePartSize(theme, dc, part, state, nullptr, TS_TRUE, &size)) || !size.cx)
        return;
    RECT at;
    at.left = rect->left + (rect->right - rect->left - size.cx) / 2;
    at.top = rect->top + (rect->bottom - rect->top - size.cy) / 2;
    at.right = at.left + size.cx;
    at.bottom = at.top + size.cy;
    DrawThemeBackground(theme, dc, part, state, &at, nullptr);
}

static int text_width(HWND hwnd, HFONT font, LPCWSTR text)
{
    HDC dc = GetDC(hwnd);
    HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
    SIZE size = {0, 0};
    GetTextExtentPoint32W(dc, text, lstrlenW(text), &size);
    if (old)
        SelectObject(dc, old);
    ReleaseDC(hwnd, dc);
    return size.cx;
}

static void track_leave(HWND hwnd)
{
    TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hwnd, 0};
    TrackMouseEvent(&track);
}

/* the picture is drawn off screen, so a control that changes under the pointer does not flicker. */
typedef struct _CANVAS {
    PAINTSTRUCT Paint;
    HDC Dc, Window;
    HBITMAP Bitmap;
    HGDIOBJ Old;
    RECT Client;
} CANVAS;

static HDC canvas_begin(HWND hwnd, CANVAS *canvas)
{
    canvas->Window = BeginPaint(hwnd, &canvas->Paint);
    GetClientRect(hwnd, &canvas->Client);
    canvas->Dc = CreateCompatibleDC(canvas->Window);
    canvas->Bitmap = CreateCompatibleBitmap(canvas->Window, canvas->Client.right, canvas->Client.bottom);
    canvas->Old = canvas->Dc && canvas->Bitmap ? SelectObject(canvas->Dc, canvas->Bitmap) : nullptr;
    return canvas->Old ? canvas->Dc : canvas->Window;
}

static void canvas_end(HWND hwnd, CANVAS *canvas)
{
    if (canvas->Old) {
        BitBlt(canvas->Window, 0, 0, canvas->Client.right, canvas->Client.bottom, canvas->Dc, 0, 0, SRCCOPY);
        SelectObject(canvas->Dc, canvas->Old);
    }
    if (canvas->Bitmap)
        DeleteObject(canvas->Bitmap);
    if (canvas->Dc)
        DeleteDC(canvas->Dc);
    EndPaint(hwnd, &canvas->Paint);
}

/* ------------------------------------------------------------------ buttons */

typedef struct _BUTTON {
    HTHEME Theme;
    int Part, Dpi;
    DWORD Flags;
    HFONT Font;
    BOOL Hot, Down, Checked;
} BUTTON;

typedef struct _BUTTON_INIT {
    int Part;
    DWORD Flags;
} BUTTON_INIT;

#define BS(n) MulDiv((n), button->Dpi, 96)

static void button_paint(HWND hwnd, BUTTON *button)
{
    CANVAS canvas;
    HDC dc = canvas_begin(hwnd, &canvas);
    RECT rect = canvas.Client;
    BOOL enabled = IsWindowEnabled(hwnd);
    if (!(button->Flags & FDCB_BAR)) {
        fill(dc, &rect, theme_color(button->Theme, 0, TMT_FILLCOLOR, RGB(255, 255, 255)));
        draw_centered(button->Theme, dc, button->Part, !enabled ? 4 : button->Down ? 3 : button->Hot ? 2 : 1, &rect);
        canvas_end(hwnd, &canvas);
        return;
    }
    BOOL band = (button->Flags & FDCB_BAND) != 0;
    fill(dc, &rect, band ? GetSysColor(COLOR_BTNFACE) : theme_color(button->Theme, 0, TMT_FILLCOLOR, RGB(245, 246, 247)));
    int state = (button->Checked && !band ? 4 : 1) + (button->Down ? 2 : button->Hot ? 1 : 0);
    if (button->Theme && state != 1)
        DrawThemeBackground(button->Theme, dc, BAR_BUTTON, state, &rect, nullptr);
    WCHAR text[96];
    int length = GetWindowTextW(hwnd, text, RTL_NUMBER_OF(text));
    int x = rect.left + BS(length ? 7 : 0);
    if (button->Part) {
        RECT glyph = rect;
        if (length || (button->Flags & FDCB_ARROW)) {
            glyph.left = x;
            glyph.right = x + BS(16);
            x = glyph.right + BS(4);
        }
        draw_centered(button->Theme, dc, button->Part, band && button->Checked ? 2 : 1, &glyph);
    }
    if (length) {
        HGDIOBJ old = button->Font ? SelectObject(dc, button->Font) : nullptr;
        RECT label = rect;
        label.left = x;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, !enabled ? GetSysColor(COLOR_GRAYTEXT)
                         : band ? GetSysColor(COLOR_BTNTEXT)
                                : theme_color(button->Theme, BAR_BUTTON, TMT_TEXTCOLOR, RGB(30, 57, 91)));
        DrawTextW(dc, text, length, &label, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        SIZE size = {0, 0};
        GetTextExtentPoint32W(dc, text, length, &size);
        x += size.cx + BS(6);
        if (old)
            SelectObject(dc, old);
    }
    if (button->Flags & FDCB_ARROW) {
        RECT arrow = rect;
        arrow.left = length || button->Part ? x : rect.left;
        arrow.right = length || button->Part ? x + BS(9) : rect.right;
        arrow.top += BS(1);
        draw_centered(button->Theme, dc, BAR_ARROW, 1, &arrow);
    }
    canvas_end(hwnd, &canvas);
}

static void button_click(HWND hwnd)
{
    SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(hwnd), BN_CLICKED), (LPARAM)hwnd);
}

static LRESULT CALLBACK button_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    BUTTON *button = (BUTTON *)GetWindowLongPtrW(hwnd, 0);
    switch (message) {
    case WM_NCCREATE: {
        const BUTTON_INIT *init = ((CREATESTRUCTW *)lparam)->lpCreateParams;
        button = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*button));
        if (!button)
            return FALSE;
        button->Part = init->Part;
        button->Flags = init->Flags;
        button->Dpi = window_dpi(hwnd);
        button->Theme = OpenThemeData(hwnd, (init->Flags & FDCB_BAR) ? L"CommandModule" : L"Navigation");
        SetWindowLongPtrW(hwnd, 0, (LONG_PTR)button);
        break;
    }
    case WM_NCDESTROY:
        if (button) {
            if (button->Theme)
                CloseThemeData(button->Theme);
            HeapFree(GetProcessHeap(), 0, button);
            SetWindowLongPtrW(hwnd, 0, 0);
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        if (button) {
            button_paint(hwnd, button);
            return 0;
        }
        break;
    case WM_SETFONT:
        if (button)
            button->Font = (HFONT)wparam;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_GETFONT:
        return button ? (LRESULT)button->Font : 0;
    case WM_ENABLE:
    case WM_SETTEXT: {
        LRESULT result = DefWindowProcW(hwnd, message, wparam, lparam);
        InvalidateRect(hwnd, nullptr, FALSE);
        return result;
    }
    case WM_MOUSEMOVE:
        if (button && !button->Hot) {
            button->Hot = TRUE;
            track_leave(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (button && button->Hot) {
            button->Hot = FALSE;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        if (!button)
            break;
        button->Down = TRUE;
        InvalidateRect(hwnd, nullptr, FALSE);
        if (button->Flags & FDCB_DROP) {
            UpdateWindow(hwnd);
            button_click(hwnd);
            if (!IsWindow(hwnd))
                return 0;
            button->Down = button->Hot = FALSE;
            InvalidateRect(hwnd, nullptr, FALSE);
        } else {
            SetCapture(hwnd);
        }
        return 0;
    case WM_LBUTTONUP:
        if (button && button->Down && GetCapture() == hwnd) {
            RECT rect;
            POINT point = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
            GetClientRect(hwnd, &rect);
            button->Down = FALSE;
            ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
            if (PtInRect(&rect, point))
                button_click(hwnd);
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (button && button->Down && !(button->Flags & FDCB_DROP)) {
            button->Down = FALSE;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

HWND FdcCreateButton(HWND parent, int id, int part, LPCWSTR text, DWORD flags)
{
    BUTTON_INIT init = {part, flags};
    return CreateWindowExW(0, CLASS_BUTTON, text, WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, parent, (HMENU)(INT_PTR)id,
                           g_comdlg32, &init);
}

int FdcButtonWidth(HWND hwnd)
{
    BUTTON *button = (BUTTON *)GetWindowLongPtrW(hwnd, 0);
    if (!button)
        return 0;
    WCHAR text[96];
    int length = GetWindowTextW(hwnd, text, RTL_NUMBER_OF(text));
    int width = length ? text_width(hwnd, button->Font, text) + BS(14) : 0;
    if (button->Part)
        width += length ? BS(20) : BS(26);
    if (button->Flags & FDCB_ARROW)
        width += length || button->Part ? BS(13) : BS(17);
    return width;
}

void FdcButtonCheck(HWND hwnd, BOOL checked)
{
    BUTTON *button = (BUTTON *)GetWindowLongPtrW(hwnd, 0);
    if (button && button->Checked != checked) {
        button->Checked = checked;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

/* ------------------------------------------------------------------ the command bar */

static LRESULT CALLBACK bar_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(hwnd, &paint);
        HTHEME theme = OpenThemeData(hwnd, L"CommandModule");
        RECT rect;
        GetClientRect(hwnd, &rect);
        RECT line = rect;
        line.top = --rect.bottom;
        fill(dc, &rect, theme_color(theme, 0, TMT_FILLCOLOR, RGB(245, 246, 247)));
        fill(dc, &line, theme_color(theme, 0, TMT_BORDERCOLOR, RGB(232, 233, 234)));
        if (theme)
            CloseThemeData(theme);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_COMMAND:
        return SendMessageW(GetParent(hwnd), message, wparam, lparam);
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

HWND FdcCreateBar(HWND parent)
{
    return CreateWindowExW(WS_EX_CONTROLPARENT, CLASS_BAR, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 0, 0,
                           parent, nullptr, g_comdlg32, nullptr);
}

/* ------------------------------------------------------------------ an edit box that keeps Enter and Escape */

/* in a dialog Enter and Escape go to the buttons unless the control that has the focus asks for them. */
static BOOL edit_wants(UINT message, WPARAM wparam, LPARAM lparam, LRESULT *result)
{
    if (message == WM_GETDLGCODE && lparam) {
        const MSG *msg = (const MSG *)lparam;
        if ((msg->message == WM_KEYDOWN || msg->message == WM_CHAR) && (msg->wParam == VK_RETURN || msg->wParam == VK_ESCAPE)) {
            *result = DLGC_WANTALLKEYS;
            return TRUE;
        }
    }
    if (message == WM_CHAR && (wparam == L'\r' || wparam == 27)) {
        *result = 0;
        return TRUE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------ the address bar */

enum {
    AT_NONE = -1,
    AT_BLANK = 0x10000,
    AT_ROOT,
    AT_HISTORY,
    AT_REFRESH,
};

typedef struct _ADDRESS {
    HTHEME Theme;
    HFONT Font;
    int Dpi;
    HWND Edit;
    WNDPROC EditProc;
    BOOL Leaving;
    HIMAGELIST Images;
    int Icon;
    FDC_PLACE *Places;
    RECT *Labels, *Afters;
    UINT Count, First;
    RECT Root, History, Refresh, Path;
    int Hot, Down;
    UINT Place;
    POINT Drop;
    WCHAR Typed[MAX_PATH];
} ADDRESS;

#define AS(n) MulDiv((n), address->Dpi, 96)

static void address_layout(HWND hwnd, ADDRESS *address)
{
    RECT client;
    GetClientRect(hwnd, &client);
    int top = client.top + 1, bottom = client.bottom - 1;
    SetRect(&address->Refresh, client.right - 1 - AS(19), top, client.right - 1, bottom);
    SetRect(&address->History, address->Refresh.left - 1 - AS(17), top, address->Refresh.left - 1, bottom);
    int icon = 16, icon_height = 16;
    if (address->Images)
        ImageList_GetIconSize(address->Images, &icon, &icon_height);
    int x = client.left + 1 + AS(4) + icon + AS(3);
    SetRect(&address->Path, x, top, address->History.left, bottom);
    int after = AS(15), available = address->History.left - x - after;
    HDC dc = GetDC(hwnd);
    HGDIOBJ old = address->Font ? SelectObject(dc, address->Font) : nullptr;
    int total = 0;
    address->First = address->Count;
    for (UINT i = address->Count; i-- > 0;) {
        SIZE size = {0, 0};
        GetTextExtentPoint32W(dc, address->Places[i].Label, lstrlenW(address->Places[i].Label), &size);
        int width = size.cx + AS(8) + after;
        if (total + width > available && i + 1 < address->Count)
            break;
        total += width;
        address->First = i;
        SetRect(&address->Labels[i], 0, top, size.cx + AS(8), bottom);
    }
    if (old)
        SelectObject(dc, old);
    ReleaseDC(hwnd, dc);
    SetRect(&address->Root, x, top, x + after, bottom);
    x += after;
    for (UINT i = address->First; i < address->Count; i++) {
        int width = address->Labels[i].right;
        if (x + width + after > address->History.left)
            width = address->History.left - after - x;
        if (width < 0)
            width = 0;
        SetRect(&address->Labels[i], x, top, x + width, bottom);
        x += width;
        SetRect(&address->Afters[i], x, top, x + after, bottom);
        x += after;
    }
}

static int address_hit(ADDRESS *address, POINT point)
{
    if (PtInRect(&address->Refresh, point))
        return AT_REFRESH;
    if (PtInRect(&address->History, point))
        return AT_HISTORY;
    if (address->Edit)
        return AT_NONE;
    if (PtInRect(&address->Root, point))
        return AT_ROOT;
    for (UINT i = address->First; i < address->Count; i++) {
        if (PtInRect(&address->Labels[i], point))
            return (int)(i * 2);
        if (PtInRect(&address->Afters[i], point))
            return (int)(i * 2 + 1);
    }
    return AT_BLANK;
}

static int crumb_state(const ADDRESS *address, int what)
{
    return address->Down == what ? 3 : address->Hot == what ? 2 : 1;
}

static void address_paint(HWND hwnd, ADDRESS *address)
{
    CANVAS canvas;
    HDC dc = canvas_begin(hwnd, &canvas);
    RECT client = canvas.Client;
    address_layout(hwnd, address);
    COLORREF border = theme_color(address->Theme, 0, TMT_BORDERCOLOR, RGB(217, 217, 217));
    fill(dc, &client, border);
    InflateRect(&client, -1, -1);
    fill(dc, &client, theme_color(address->Theme, 0, TMT_FILLCOLOR, RGB(255, 255, 255)));
    RECT line = {address->Refresh.left - 1, client.top, address->Refresh.left, client.bottom};
    fill(dc, &line, RGB(229, 229, 229));
    draw_centered(address->Theme, dc, CRUMB_HISTORY, crumb_state(address, AT_HISTORY), &address->History);
    draw_centered(address->Theme, dc, CRUMB_REFRESH, crumb_state(address, AT_REFRESH), &address->Refresh);
    if (address->Images && address->Icon >= 0) {
        int icon = 16, icon_height = 16;
        ImageList_GetIconSize(address->Images, &icon, &icon_height);
        ImageList_Draw(address->Images, address->Icon, dc, client.left + AS(4),
                       client.top + (client.bottom - client.top - icon_height) / 2, ILD_TRANSPARENT);
    }
    if (address->Edit) {
        canvas_end(hwnd, &canvas);
        return;
    }
    HGDIOBJ old = address->Font ? SelectObject(dc, address->Font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, theme_color(address->Theme, 0, TMT_TEXTCOLOR, RGB(0, 0, 0)));
    if (address->First > 0) {
        RECT cell = address->Root;
        if (address->Theme && crumb_state(address, AT_ROOT) != 1)
            DrawThemeBackground(address->Theme, dc, CRUMB_PLACE, crumb_state(address, AT_ROOT), &cell, nullptr);
        DrawTextW(dc, L"\x00AB", 1, &cell, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
    } else {
        if (address->Theme && crumb_state(address, AT_ROOT) != 1)
            DrawThemeBackground(address->Theme, dc, CRUMB_PLACE, crumb_state(address, AT_ROOT), &address->Root, nullptr);
        draw_centered(address->Theme, dc, CRUMB_AFTER, crumb_state(address, AT_ROOT), &address->Root);
    }
    for (UINT i = address->First; i < address->Count; i++) {
        int label = (int)(i * 2), after = label + 1;
        BOOL lit = address->Hot == label || address->Hot == after || address->Down == label || address->Down == after;
        if (address->Theme && lit) {
            DrawThemeBackground(address->Theme, dc, CRUMB_PLACE, address->Down == label ? 3 : 2, &address->Labels[i],
                                nullptr);
            DrawThemeBackground(address->Theme, dc, CRUMB_PLACE, address->Down == after ? 3 : 2, &address->Afters[i],
                                nullptr);
        }
        DrawTextW(dc, address->Places[i].Label, -1, &address->Labels[i],
                  DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        draw_centered(address->Theme, dc, CRUMB_AFTER, address->Down == after ? 3 : lit ? 2 : 1, &address->Afters[i]);
    }
    if (old)
        SelectObject(dc, old);
    canvas_end(hwnd, &canvas);
}

static void address_notify(HWND hwnd, int code)
{
    SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(hwnd), code), (LPARAM)hwnd);
}

static void address_end_edit(HWND hwnd, ADDRESS *address, BOOL enter)
{
    if (!address->Edit || address->Leaving)
        return;
    address->Leaving = TRUE;
    HWND edit = address->Edit;
    address->Typed[0] = 0;
    if (enter)
        GetWindowTextW(edit, address->Typed, MAX_PATH);
    BOOL focused = GetFocus() == edit;
    address->Edit = nullptr;
    DestroyWindow(edit);
    address->Leaving = FALSE;
    InvalidateRect(hwnd, nullptr, FALSE);
    if (focused)
        SetFocus(GetParent(hwnd));
    if (enter && address->Typed[0])
        address_notify(hwnd, FDAN_TYPED);
}

static LRESULT CALLBACK address_edit_proc(HWND edit, UINT message, WPARAM wparam, LPARAM lparam)
{
    HWND hwnd = GetParent(edit);
    ADDRESS *address = (ADDRESS *)GetWindowLongPtrW(hwnd, 0);
    WNDPROC next = address ? address->EditProc : DefWindowProcW;
    LRESULT result;
    if (edit_wants(message, wparam, lparam, &result))
        return result;
    if (message == WM_KEYDOWN && (wparam == VK_RETURN || wparam == VK_ESCAPE)) {
        address_end_edit(hwnd, address, wparam == VK_RETURN);
        return 0;
    }
    if (message == WM_KILLFOCUS) {
        result = CallWindowProcW(next, edit, message, wparam, lparam);
        if (address && address->Edit == edit)
            address_end_edit(hwnd, address, FALSE);
        return result;
    }
    return CallWindowProcW(next, edit, message, wparam, lparam);
}

static void address_begin_edit(HWND hwnd, ADDRESS *address)
{
    if (address->Edit)
        return;
    WCHAR path[MAX_PATH];
    GetWindowTextW(hwnd, path, MAX_PATH);
    address_layout(hwnd, address);
    TEXTMETRICW metrics = {};
    HDC dc = GetDC(hwnd);
    HGDIOBJ old = address->Font ? SelectObject(dc, address->Font) : nullptr;
    GetTextMetricsW(dc, &metrics);
    if (old)
        SelectObject(dc, old);
    ReleaseDC(hwnd, dc);
    int height = metrics.tmHeight ? metrics.tmHeight : AS(15);
    RECT at = address->Path;
    at.top += (at.bottom - at.top - height) / 2;
    address->Edit = CreateWindowExW(0, L"Edit", path, WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, at.left + AS(2), at.top,
                                    at.right - at.left - AS(4), height, hwnd, nullptr, g_comdlg32, nullptr);
    if (!address->Edit)
        return;
    SendMessageW(address->Edit, WM_SETFONT, (WPARAM)address->Font, FALSE);
    address->EditProc = (WNDPROC)SetWindowLongPtrW(address->Edit, GWLP_WNDPROC, (LONG_PTR)address_edit_proc);
    SendMessageW(address->Edit, EM_SETSEL, 0, -1);
    SetFocus(address->Edit);
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void address_press(HWND hwnd, ADDRESS *address, int what)
{
    RECT rect = {};
    int code;
    if (what == AT_BLANK) {
        address_begin_edit(hwnd, address);
        return;
    }
    if (what == AT_REFRESH) {
        address_notify(hwnd, FDAN_REFRESH);
        return;
    }
    if (what == AT_HISTORY) {
        GetClientRect(hwnd, &rect);
        code = FDAN_HISTORY;
    } else if (what == AT_ROOT) {
        rect = address->Root;
        address->Place = (UINT)-1;
        code = address->First > 0 ? FDAN_HIDDEN : FDAN_AFTER;
    } else {
        address->Place = (UINT)what / 2;
        if (!(what & 1)) {
            address_notify(hwnd, FDAN_PLACE);
            return;
        }
        rect = address->Afters[address->Place];
        code = FDAN_AFTER;
    }
    address->Drop.x = rect.left;
    address->Drop.y = rect.bottom + 1;
    ClientToScreen(hwnd, &address->Drop);
    address->Down = what;
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);
    address_notify(hwnd, code);
    if (!IsWindow(hwnd))
        return;
    address = (ADDRESS *)GetWindowLongPtrW(hwnd, 0);
    if (address) {
        address->Down = address->Hot = AT_NONE;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

static LRESULT CALLBACK address_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    ADDRESS *address = (ADDRESS *)GetWindowLongPtrW(hwnd, 0);
    switch (message) {
    case WM_NCCREATE:
        address = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*address));
        if (!address)
            return FALSE;
        address->Dpi = window_dpi(hwnd);
        address->Theme = OpenThemeData(hwnd, L"BreadcrumbBar");
        address->Hot = address->Down = AT_NONE;
        address->Icon = -1;
        SetWindowLongPtrW(hwnd, 0, (LONG_PTR)address);
        break;
    case WM_NCDESTROY:
        if (address) {
            if (address->Theme)
                CloseThemeData(address->Theme);
            HeapFree(GetProcessHeap(), 0, address->Places);
            HeapFree(GetProcessHeap(), 0, address->Labels);
            HeapFree(GetProcessHeap(), 0, address);
            SetWindowLongPtrW(hwnd, 0, 0);
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        if (address) {
            address_paint(hwnd, address);
            return 0;
        }
        break;
    case WM_SIZE:
        if (address && address->Edit)
            address_end_edit(hwnd, address, FALSE);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_SETFONT:
        if (address)
            address->Font = (HFONT)wparam;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_GETFONT:
        return address ? (LRESULT)address->Font : 0;
    case WM_CTLCOLOREDIT:
        SetBkColor((HDC)wparam, RGB(255, 255, 255));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    case WM_SETFOCUS:
        if (address)
            address_begin_edit(hwnd, address);
        return 0;
    case WM_MOUSEMOVE:
        if (address) {
            POINT point = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
            int hot = address_hit(address, point);
            if (hot == AT_BLANK)
                hot = AT_NONE;
            if (hot != address->Hot) {
                address->Hot = hot;
                track_leave(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        if (address && address->Hot != AT_NONE) {
            address->Hot = AT_NONE;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        if (address) {
            POINT point = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
            int what = address_hit(address, point);
            if (what != AT_NONE)
                address_press(hwnd, address, what);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

HWND FdcCreateAddress(HWND parent, int id)
{
    return CreateWindowExW(0, CLASS_ADDRESS, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 0, 0, parent,
                           (HMENU)(INT_PTR)id, g_comdlg32, nullptr);
}

void FdcAddressSet(HWND hwnd, LPCWSTR path, const FDC_PLACE *places, UINT count, HIMAGELIST images, int icon)
{
    ADDRESS *address = (ADDRESS *)GetWindowLongPtrW(hwnd, 0);
    if (!address)
        return;
    if (address->Edit)
        address_end_edit(hwnd, address, FALSE);
    FDC_PLACE *copy = count ? HeapAlloc(GetProcessHeap(), 0, count * sizeof(*copy)) : nullptr;
    RECT *rects = count ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, count * 2 * sizeof(RECT)) : nullptr;
    if (count && (!copy || !rects)) {
        HeapFree(GetProcessHeap(), 0, copy);
        HeapFree(GetProcessHeap(), 0, rects);
        return;
    }
    if (count)
        memcpy(copy, places, count * sizeof(*copy));
    HeapFree(GetProcessHeap(), 0, address->Places);
    HeapFree(GetProcessHeap(), 0, address->Labels);
    address->Places = copy;
    address->Labels = rects;
    address->Afters = rects ? rects + count : nullptr;
    address->Count = count;
    address->First = 0;
    address->Images = images;
    address->Icon = icon;
    address->Hot = address->Down = AT_NONE;
    SetWindowTextW(hwnd, path);
    InvalidateRect(hwnd, nullptr, FALSE);
}

UINT FdcAddressPlace(HWND hwnd)
{
    ADDRESS *address = (ADDRESS *)GetWindowLongPtrW(hwnd, 0);
    return address ? address->Place : 0;
}

UINT FdcAddressHidden(HWND hwnd)
{
    ADDRESS *address = (ADDRESS *)GetWindowLongPtrW(hwnd, 0);
    return address ? address->First : 0;
}

void FdcAddressDrop(HWND hwnd, POINT *screen)
{
    ADDRESS *address = (ADDRESS *)GetWindowLongPtrW(hwnd, 0);
    if (address)
        *screen = address->Drop;
}

void FdcAddressTyped(HWND hwnd, LPWSTR text, UINT chars)
{
    ADDRESS *address = (ADDRESS *)GetWindowLongPtrW(hwnd, 0);
    lstrcpynW(text, address ? address->Typed : L"", (int)chars);
}

void FdcAddressEdit(HWND hwnd)
{
    ADDRESS *address = (ADDRESS *)GetWindowLongPtrW(hwnd, 0);
    if (address)
        address_begin_edit(hwnd, address);
}

/* ------------------------------------------------------------------ the search box */

typedef struct _SEARCH {
    HTHEME Theme;
    HFONT Font;
    int Dpi;
    HWND Edit;
    WNDPROC EditProc;
    WCHAR Cue[MAX_PATH];
    BOOL Hot;
} SEARCH;

#define SS(n) MulDiv((n), search->Dpi, 96)

static void search_glyph(HWND hwnd, SEARCH *search, RECT *rect)
{
    GetClientRect(hwnd, rect);
    rect->left = rect->right - 1 - SS(24);
    rect->right -= 1;
    rect->top += 1;
    rect->bottom -= 1;
}

static LRESULT CALLBACK search_edit_proc(HWND edit, UINT message, WPARAM wparam, LPARAM lparam)
{
    HWND hwnd = GetParent(edit);
    SEARCH *search = (SEARCH *)GetWindowLongPtrW(hwnd, 0);
    WNDPROC next = search ? search->EditProc : DefWindowProcW;
    LRESULT result;
    if (edit_wants(message, wparam, lparam, &result))
        return result;
    if (message == WM_KEYDOWN && wparam == VK_ESCAPE) {
        SetWindowTextW(edit, L"");
        return 0;
    }
    if (message == WM_KEYDOWN && wparam == VK_RETURN)
        return 0;
    result = CallWindowProcW(next, edit, message, wparam, lparam);
    /* the words that say what the box is for, while it is empty and elsewhere is typed in. */
    if (search && (message == WM_PAINT || message == WM_SETFOCUS || message == WM_KILLFOCUS)) {
        if (message != WM_PAINT)
            InvalidateRect(edit, nullptr, TRUE);
        else if (GetFocus() != edit && !GetWindowTextLengthW(edit)) {
            HDC dc = GetDC(edit);
            RECT rect;
            GetClientRect(edit, &rect);
            HGDIOBJ old = search->Font ? SelectObject(dc, search->Font) : nullptr;
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, theme_color(search->Theme, 0, TMT_TEXTCOLOR, RGB(109, 109, 109)));
            DrawTextW(dc, search->Cue, -1, &rect, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
            if (old)
                SelectObject(dc, old);
            ReleaseDC(edit, dc);
        }
    }
    return result;
}

static LRESULT CALLBACK search_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    SEARCH *search = (SEARCH *)GetWindowLongPtrW(hwnd, 0);
    switch (message) {
    case WM_NCCREATE:
        search = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*search));
        if (!search)
            return FALSE;
        search->Dpi = window_dpi(hwnd);
        search->Theme = OpenThemeData(hwnd, L"SearchBox");
        SetWindowLongPtrW(hwnd, 0, (LONG_PTR)search);
        break;
    case WM_CREATE:
        search->Edit = CreateWindowExW(0, L"Edit", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd, nullptr,
                                       g_comdlg32, nullptr);
        if (search->Edit)
            search->EditProc = (WNDPROC)SetWindowLongPtrW(search->Edit, GWLP_WNDPROC, (LONG_PTR)search_edit_proc);
        return 0;
    case WM_NCDESTROY:
        if (search) {
            if (search->Theme)
                CloseThemeData(search->Theme);
            HeapFree(GetProcessHeap(), 0, search);
            SetWindowLongPtrW(hwnd, 0, 0);
        }
        break;
    case WM_SIZE:
        if (search && search->Edit) {
            RECT client;
            TEXTMETRICW metrics = {};
            HDC dc = GetDC(hwnd);
            HGDIOBJ old = search->Font ? SelectObject(dc, search->Font) : nullptr;
            GetTextMetricsW(dc, &metrics);
            if (old)
                SelectObject(dc, old);
            ReleaseDC(hwnd, dc);
            GetClientRect(hwnd, &client);
            int height = metrics.tmHeight ? metrics.tmHeight : SS(15);
            MoveWindow(search->Edit, SS(8), (client.bottom - height) / 2, client.right - SS(8) - SS(26), height, TRUE);
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        if (search) {
            PAINTSTRUCT paint;
            HDC dc = BeginPaint(hwnd, &paint);
            RECT client, glyph;
            GetClientRect(hwnd, &client);
            fill(dc, &client, theme_color(search->Theme, 0, TMT_BORDERCOLOR, RGB(217, 217, 217)));
            InflateRect(&client, -1, -1);
            fill(dc, &client, theme_color(search->Theme, 0, TMT_FILLCOLOR, RGB(255, 255, 255)));
            search_glyph(hwnd, search, &glyph);
            draw_centered(search->Theme, dc, GetWindowTextLengthW(search->Edit) ? SEARCH_CLEAR : SEARCH_LENS,
                          search->Hot ? 2 : 1, &glyph);
            EndPaint(hwnd, &paint);
            return 0;
        }
        break;
    case WM_SETFONT:
        if (search) {
            search->Font = (HFONT)wparam;
            SendMessageW(search->Edit, WM_SETFONT, wparam, lparam);
            SendMessageW(hwnd, WM_SIZE, 0, 0);
        }
        return 0;
    case WM_GETFONT:
        return search ? (LRESULT)search->Font : 0;
    case WM_CTLCOLOREDIT:
        SetBkColor((HDC)wparam, RGB(255, 255, 255));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    case WM_SETFOCUS:
        if (search)
            SetFocus(search->Edit);
        return 0;
    case WM_GETTEXT:
    case WM_GETTEXTLENGTH:
    case WM_SETTEXT:
        if (search && search->Edit)
            return SendMessageW(search->Edit, message, wparam, lparam);
        break;
    case WM_COMMAND:
        if (search && (HWND)lparam == search->Edit && HIWORD(wparam) == EN_CHANGE) {
            InvalidateRect(hwnd, nullptr, FALSE);
            SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(hwnd), EN_CHANGE), (LPARAM)hwnd);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (search) {
            RECT glyph;
            POINT point = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
            search_glyph(hwnd, search, &glyph);
            BOOL hot = PtInRect(&glyph, point);
            if (hot != search->Hot) {
                search->Hot = hot;
                track_leave(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        if (search && search->Hot) {
            search->Hot = FALSE;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (search) {
            RECT glyph;
            POINT point = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
            search_glyph(hwnd, search, &glyph);
            if (PtInRect(&glyph, point) && GetWindowTextLengthW(search->Edit))
                SetWindowTextW(search->Edit, L"");
            SetFocus(search->Edit);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

HWND FdcCreateSearch(HWND parent, int id)
{
    return CreateWindowExW(0, CLASS_SEARCH, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_TABSTOP, 0, 0, 0, 0, parent,
                           (HMENU)(INT_PTR)id, g_comdlg32, nullptr);
}

void FdcSearchCue(HWND hwnd, LPCWSTR cue)
{
    SEARCH *search = (SEARCH *)GetWindowLongPtrW(hwnd, 0);
    if (!search)
        return;
    lstrcpynW(search->Cue, cue, RTL_NUMBER_OF(search->Cue));
    if (search->Edit)
        InvalidateRect(search->Edit, nullptr, TRUE);
}

/* ------------------------------------------------------------------ the preview pane */

typedef struct _PREVIEW {
    HFONT Font;
    HBITMAP Bitmap;
    LPWSTR Text;
    LPCWSTR Message;
} PREVIEW;

static void preview_clear(PREVIEW *preview)
{
    if (preview->Bitmap)
        DeleteObject(preview->Bitmap);
    HeapFree(GetProcessHeap(), 0, preview->Text);
    preview->Bitmap = nullptr;
    preview->Text = nullptr;
}

/* the start of a file as text, when it reads as text: no zero bytes, or the mark of UTF-16. */
static LPWSTR read_text(LPCWSTR path)
{
    enum { LIMIT = 32 * 1024 };
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return nullptr;
    BYTE *bytes = HeapAlloc(GetProcessHeap(), 0, LIMIT);
    DWORD got = 0;
    BOOL ok = bytes && ReadFile(file, bytes, LIMIT, &got, nullptr) && got;
    CloseHandle(file);
    LPWSTR text = ok ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ((SIZE_T)got + 1) * sizeof(WCHAR)) : nullptr;
    BOOL binary = FALSE;
    for (DWORD i = 0; ok && i < got && !binary; i++)
        binary = !bytes[i];
    if (text) {
        if (got >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE) {
            memcpy(text, bytes + 2, (got - 2) & ~1u);
        } else if (binary) {
            HeapFree(GetProcessHeap(), 0, text);
            text = nullptr;
        } else {
            BOOL mark = got >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF;
            const char *start = (const char *)bytes + (mark ? 3 : 0);
            int count = (int)got - (mark ? 3 : 0);
            if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, start, count, text, (int)got))
                MultiByteToWideChar(CP_ACP, 0, start, count, text, (int)got);
        }
    }
    HeapFree(GetProcessHeap(), 0, bytes);
    return text;
}

/* the first frame of a picture file, decoded by the codecs of the system and scaled down to fit a square. */
static HBITMAP decode_picture(LPCWSTR path, int side)
{
    IWICImagingFactory *factory = nullptr;
    IWICBitmapDecoder *decoder = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICBitmapScaler *scaler = nullptr;
    IWICFormatConverter *converter = nullptr;
    HBITMAP bitmap = nullptr;
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(&CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
                                (void **)&factory)))
        return nullptr;
    if (SUCCEEDED(factory->lpVtbl->CreateDecoderFromFilename(factory, path, nullptr, GENERIC_READ,
                                                             WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(decoder->lpVtbl->GetFrame(decoder, 0, &frame)) &&
        SUCCEEDED(frame->lpVtbl->GetSize(frame, &width, &height)) && width && height &&
        SUCCEEDED(factory->lpVtbl->CreateBitmapScaler(factory, &scaler)) &&
        SUCCEEDED(factory->lpVtbl->CreateFormatConverter(factory, &converter))) {
        UINT fit_x = width, fit_y = height;
        if (width > (UINT)side || height > (UINT)side) {
            fit_x = width >= height ? (UINT)side : (UINT)MulDiv((int)width, side, (int)height);
            fit_y = width >= height ? (UINT)MulDiv((int)height, side, (int)width) : (UINT)side;
        }
        if (!fit_x)
            fit_x = 1;
        if (!fit_y)
            fit_y = 1;
        BITMAPINFO info;
        memset(&info, 0, sizeof(info));
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = (LONG)fit_x;
        info.bmiHeader.biHeight = -(LONG)fit_y;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void *bits = nullptr;
        if (SUCCEEDED(scaler->lpVtbl->Initialize(scaler, (IWICBitmapSource *)frame, fit_x, fit_y,
                                                 WICBitmapInterpolationModeFant)) &&
            SUCCEEDED(converter->lpVtbl->Initialize(converter, (IWICBitmapSource *)scaler, &GUID_WICPixelFormat32bppPBGRA,
                                                    WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
            bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (bitmap && FAILED(converter->lpVtbl->CopyPixels(converter, nullptr, fit_x * 4, fit_x * fit_y * 4, bits))) {
                DeleteObject(bitmap);
                bitmap = nullptr;
            }
        }
    }
    if (converter)
        converter->lpVtbl->Release(converter);
    if (scaler)
        scaler->lpVtbl->Release(scaler);
    if (frame)
        frame->lpVtbl->Release(frame);
    if (decoder)
        decoder->lpVtbl->Release(decoder);
    factory->lpVtbl->Release(factory);
    return bitmap;
}

/* what a picture file shows: the thumbnail of the shell, and where the shell has none, the picture decoded here. */
HBITMAP FdcReadPicture(LPCWSTR path, int side)
{
    HBITMAP bitmap = nullptr;
    IShellItemImageFactory *factory = nullptr;
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(SHCreateItemFromParsingName(path, nullptr, &IID_IShellItemImageFactory, (void **)&factory)) && factory) {
        SIZE size = {side, side};
        if (FAILED(factory->lpVtbl->GetImage(factory, size, SIIGBF_THUMBNAILONLY, &bitmap)))
            bitmap = nullptr;
        factory->lpVtbl->Release(factory);
    }
    if (!bitmap)
        bitmap = decode_picture(path, side);
    if (SUCCEEDED(init))
        CoUninitialize();
    return bitmap;
}

static void preview_paint(HWND hwnd, PREVIEW *preview)
{
    PAINTSTRUCT paint;
    HDC dc = BeginPaint(hwnd, &paint);
    RECT client;
    GetClientRect(hwnd, &client);
    fill(dc, &client, RGB(255, 255, 255));
    int pad = MulDiv(12, window_dpi(hwnd), 96);
    InflateRect(&client, -pad, -pad);
    HGDIOBJ old = preview->Font ? SelectObject(dc, preview->Font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    BITMAP info;
    if (preview->Bitmap && GetObjectW(preview->Bitmap, sizeof(info), &info) && info.bmWidth && info.bmHeight) {
        int width = info.bmWidth, height = info.bmHeight;
        int room_x = client.right - client.left, room_y = client.bottom - client.top;
        if (width > room_x || height > room_y) {
            if ((LONGLONG)width * room_y > (LONGLONG)height * room_x) {
                height = MulDiv(height, room_x, width);
                width = room_x;
            } else {
                width = MulDiv(width, room_y, height);
                height = room_y;
            }
        }
        HDC source = CreateCompatibleDC(dc);
        HGDIOBJ kept = SelectObject(source, preview->Bitmap);
        int x = client.left + (room_x - width) / 2, y = client.top + (room_y - height) / 2;
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        SetStretchBltMode(dc, HALFTONE);
        if (info.bmBitsPixel != 32 || width <= 0 || height <= 0 ||
            !GdiAlphaBlend(dc, x, y, width, height, source, 0, 0, info.bmWidth, info.bmHeight, blend))
            StretchBlt(dc, x, y, width, height, source, 0, 0, info.bmWidth, info.bmHeight, SRCCOPY);
        SelectObject(source, kept);
        DeleteDC(source);
    } else if (preview->Text) {
        SetTextColor(dc, RGB(0, 0, 0));
        DrawTextW(dc, preview->Text, -1, &client, DT_LEFT | DT_NOPREFIX | DT_EXPANDTABS | DT_WORDBREAK | DT_EDITCONTROL);
    } else if (preview->Message) {
        SetTextColor(dc, RGB(109, 109, 109));
        DrawTextW(dc, preview->Message, -1, &client, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    if (old)
        SelectObject(dc, old);
    EndPaint(hwnd, &paint);
}

static LRESULT CALLBACK preview_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    PREVIEW *preview = (PREVIEW *)GetWindowLongPtrW(hwnd, 0);
    switch (message) {
    case WM_NCCREATE:
        preview = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*preview));
        if (!preview)
            return FALSE;
        preview->Message = L"Select a file to preview.";
        SetWindowLongPtrW(hwnd, 0, (LONG_PTR)preview);
        break;
    case WM_NCDESTROY:
        if (preview) {
            preview_clear(preview);
            HeapFree(GetProcessHeap(), 0, preview);
            SetWindowLongPtrW(hwnd, 0, 0);
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        if (preview) {
            preview_paint(hwnd, preview);
            return 0;
        }
        break;
    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_SETFONT:
        if (preview)
            preview->Font = (HFONT)wparam;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

HWND FdcCreatePreview(HWND parent, int id)
{
    return CreateWindowExW(0, CLASS_PREVIEW, L"", WS_CHILD, 0, 0, 0, 0, parent, (HMENU)(INT_PTR)id, g_comdlg32, nullptr);
}

void FdcPreviewShow(HWND hwnd, LPCWSTR path, BOOL picture)
{
    PREVIEW *preview = (PREVIEW *)GetWindowLongPtrW(hwnd, 0);
    if (!preview)
        return;
    preview_clear(preview);
    preview->Message = L"Select a file to preview.";
    DWORD attributes = path ? GetFileAttributesW(path) : INVALID_FILE_ATTRIBUTES;
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        preview->Message = L"No preview available.";
        if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            RECT client;
            GetClientRect(hwnd, &client);
            int side = client.right > client.bottom ? client.right : client.bottom;
            if (picture)
                preview->Bitmap = FdcReadPicture(path, side > 64 ? side : 256);
            else
                preview->Text = read_text(path);
        }
    }
    InvalidateRect(hwnd, nullptr, FALSE);
}

/* ------------------------------------------------------------------ classes */

BOOL FdcRegister(void)
{
    static const struct {
        LPCWSTR Name;
        WNDPROC Proc;
        UINT Style;
    } classes[] = {
        {CLASS_BUTTON, button_proc, CS_DBLCLKS}, {CLASS_BAR, bar_proc, 0},         {CLASS_ADDRESS, address_proc, CS_DBLCLKS},
        {CLASS_SEARCH, search_proc, 0},          {CLASS_PREVIEW, preview_proc, 0},
    };
    for (SIZE_T i = 0; i < RTL_NUMBER_OF(classes); i++) {
        WNDCLASSEXW info = {sizeof(info)};
        if (GetClassInfoExW(g_comdlg32, classes[i].Name, &info))
            continue;
        memset(&info, 0, sizeof(info));
        info.cbSize = sizeof(info);
        info.style = classes[i].Style;
        info.lpfnWndProc = classes[i].Proc;
        info.cbWndExtra = sizeof(void *);
        info.hInstance = g_comdlg32;
        info.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
        info.lpszClassName = classes[i].Name;
        if (!RegisterClassExW(&info))
            return FALSE;
    }
    return TRUE;
}
