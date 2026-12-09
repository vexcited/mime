/* system metrics, colors and SystemParametersInfo, using Windows 10 and 11 values scaled to the requested DPI. */
#include "win32k.h"

BRUSH *GdiCreateSystemBrush(COLORREF color, int sys_color);
BRUSH *GdiCreateGrayBrush(void);

W32_DISPLAY W32Display;

#define NUM_SYSCOLORS 31

/* the light colors of Windows 10 and 11. */
static const COLORREF g_default_colors[NUM_SYSCOLORS] = {
    RGB(0xC8, 0xC8, 0xC8), /* COLOR_SCROLLBAR */
    RGB(0x00, 0x00, 0x00), /* COLOR_BACKGROUND */
    RGB(0x99, 0xB4, 0xD1), /* COLOR_ACTIVECAPTION */
    RGB(0xBF, 0xCD, 0xDB), /* COLOR_INACTIVECAPTION */
    RGB(0xF0, 0xF0, 0xF0), /* COLOR_MENU */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_WINDOW */
    RGB(0x64, 0x64, 0x64), /* COLOR_WINDOWFRAME */
    RGB(0x00, 0x00, 0x00), /* COLOR_MENUTEXT */
    RGB(0x00, 0x00, 0x00), /* COLOR_WINDOWTEXT */
    RGB(0x00, 0x00, 0x00), /* COLOR_CAPTIONTEXT */
    RGB(0xB4, 0xB4, 0xB4), /* COLOR_ACTIVEBORDER */
    RGB(0xF4, 0xF7, 0xFC), /* COLOR_INACTIVEBORDER */
    RGB(0xAB, 0xAB, 0xAB), /* COLOR_APPWORKSPACE */
    RGB(0x00, 0x78, 0xD7), /* COLOR_HIGHLIGHT */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_HIGHLIGHTTEXT */
    RGB(0xF0, 0xF0, 0xF0), /* COLOR_BTNFACE */
    RGB(0xA0, 0xA0, 0xA0), /* COLOR_BTNSHADOW */
    RGB(0x6D, 0x6D, 0x6D), /* COLOR_GRAYTEXT */
    RGB(0x00, 0x00, 0x00), /* COLOR_BTNTEXT */
    RGB(0x00, 0x00, 0x00), /* COLOR_INACTIVECAPTIONTEXT */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_BTNHIGHLIGHT */
    RGB(0x69, 0x69, 0x69), /* COLOR_3DDKSHADOW */
    RGB(0xE3, 0xE3, 0xE3), /* COLOR_3DLIGHT */
    RGB(0x00, 0x00, 0x00), /* COLOR_INFOTEXT */
    RGB(0xFF, 0xFF, 0xE1), /* COLOR_INFOBK */
    RGB(0xB5, 0xB5, 0xB5), /* unused slot 25. */
    RGB(0x00, 0x66, 0xCC), /* COLOR_HOTLIGHT */
    RGB(0xB9, 0xD1, 0xEA), /* COLOR_GRADIENTACTIVECAPTION */
    RGB(0xD7, 0xE4, 0xF2), /* COLOR_GRADIENTINACTIVECAPTION */
    RGB(0x00, 0x78, 0xD7), /* COLOR_MENUHILIGHT */
    RGB(0xF0, 0xF0, 0xF0), /* COLOR_MENUBAR */
};

/*
 * the colors of the high contrast black scheme: white on black, the selection black on light blue, hot tracking in
 * yellow and disabled text in green. the values are what Windows 10 shows, from memory, none was read from a file.
 */
static const COLORREF g_high_contrast_colors[NUM_SYSCOLORS] = {
    RGB(0x00, 0x00, 0x00), /* COLOR_SCROLLBAR */
    RGB(0x00, 0x00, 0x00), /* COLOR_BACKGROUND */
    RGB(0x00, 0x00, 0x00), /* COLOR_ACTIVECAPTION */
    RGB(0x00, 0x00, 0x00), /* COLOR_INACTIVECAPTION */
    RGB(0x00, 0x00, 0x00), /* COLOR_MENU */
    RGB(0x00, 0x00, 0x00), /* COLOR_WINDOW */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_WINDOWFRAME */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_MENUTEXT */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_WINDOWTEXT */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_CAPTIONTEXT */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_ACTIVEBORDER */
    RGB(0x00, 0x00, 0x00), /* COLOR_INACTIVEBORDER */
    RGB(0x00, 0x00, 0x00), /* COLOR_APPWORKSPACE */
    RGB(0x1A, 0xEB, 0xFF), /* COLOR_HIGHLIGHT */
    RGB(0x00, 0x00, 0x00), /* COLOR_HIGHLIGHTTEXT */
    RGB(0x00, 0x00, 0x00), /* COLOR_BTNFACE */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_BTNSHADOW */
    RGB(0x3F, 0xF2, 0x3F), /* COLOR_GRAYTEXT */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_BTNTEXT */
    RGB(0x3F, 0xF2, 0x3F), /* COLOR_INACTIVECAPTIONTEXT */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_BTNHIGHLIGHT */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_3DDKSHADOW */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_3DLIGHT */
    RGB(0xFF, 0xFF, 0xFF), /* COLOR_INFOTEXT */
    RGB(0x00, 0x00, 0x00), /* COLOR_INFOBK */
    RGB(0x00, 0x00, 0x00), /* unused slot 25. */
    RGB(0xFF, 0xFF, 0x00), /* COLOR_HOTLIGHT */
    RGB(0x00, 0x00, 0x00), /* COLOR_GRADIENTACTIVECAPTION */
    RGB(0x00, 0x00, 0x00), /* COLOR_GRADIENTINACTIVECAPTION */
    RGB(0x1A, 0xEB, 0xFF), /* COLOR_MENUHILIGHT */
    RGB(0x00, 0x00, 0x00), /* COLOR_MENUBAR */
};

#define SPI_SETHIGHCONTRAST 0x0043
#define HCF_HIGHCONTRASTON 0x1
#define HCF_AVAILABLE 0x2
static DWORD g_high_contrast_flags;

BOOLEAN MetricsHighContrast(void)
{
    return (g_high_contrast_flags & HCF_HIGHCONTRASTON) != 0;
}

static COLORREF g_colors[NUM_SYSCOLORS];
static BRUSH *g_brushes[NUM_SYSCOLORS];
static BRUSH *g_gray;

/* read system DPI once from host boot information, as on Windows. */
static void read_display(void)
{
    const volatile MimeBootInfo *boot = HalMimeGetBootInfo();
    W32Display.Width = boot->display.width ? (LONG)boot->display.width : 1920;
    W32Display.Height = boot->display.height ? (LONG)boot->display.height : 1080;
    W32Display.Work = (RECT){(LONG)boot->display.work_x, (LONG)boot->display.work_y,
                             (LONG)(boot->display.work_x + boot->display.work_width),
                             (LONG)(boot->display.work_y + boot->display.work_height)};
    if (RectEmpty(&W32Display.Work))
        W32Display.Work = (RECT){0, 0, W32Display.Width, W32Display.Height};
    W32Display.RefreshHz = boot->display.refresh_hz ? boot->display.refresh_hz : 60;
    DisplayApplyMode();
    MonitorsRefresh();
}

void MetricsInitialize(void)
{
    const MimeBootInfo *boot = HalMimeGetBootInfo();
    /* wait for the host desktop connection while the guest boots. */
    LARGE_INTEGER began;
    KeQuerySystemTime(&began);
    while (!__atomic_load_n(&boot->display_ready, __ATOMIC_ACQUIRE)) {
        LARGE_INTEGER now;
        KeQuerySystemTime(&now);
        if (now.QuadPart - began.QuadPart > 10 * 10000000ll) {
            DbgPrint("win32k: the host did not report its display\n");
            break;
        }
#ifdef __x86_64__
        __asm__ volatile("pause");
#else
        __asm__ volatile("yield");
#endif
    }
    read_display();
    MonitorsTakeChanged();
    W32Display.Dpi = boot->display.dpi ? boot->display.dpi : 96;
    W32Display.Stretch = (boot->display.flags & MIME_DISPLAY_STRETCH) != 0;
    W32Display.NoMinimize = (boot->display.flags & MIME_DISPLAY_NO_MINIMIZE) != 0;
    for (int i = 0; i < NUM_SYSCOLORS; i++) {
        g_colors[i] = g_default_colors[i];
        g_brushes[i] = GdiCreateSystemBrush(g_colors[i], i);
    }
    g_gray = GdiCreateGrayBrush();
    W32SystemFont = W32MessageFontForDpi(W32Display.Dpi);
}

/* counts the changes of the display settings, which GdiEntry13 of gdi32 gives to programs that cache what they read of them. */
static ULONG g_display_uniqueness = 1;

ULONG MetricsDisplayUniqueness(void)
{
    return g_display_uniqueness;
}

void MetricsDisplayChanged(void)
{
    LONG width = W32Display.Width, height = W32Display.Height;
    RECT work = W32Display.Work;
    DWORD bits = W32Display.Bits;
    read_display();
    if (MonitorsTakeChanged() || width != W32Display.Width || height != W32Display.Height ||
        bits != W32Display.Bits || memcmp(&work, &W32Display.Work, sizeof(work))) {
        g_display_uniqueness++;
        WndDisplayChanged();
    }
}

UINT W32SystemDpi(void)
{
    return W32Display.Dpi ? W32Display.Dpi : 96;
}

COLORREF MetricsSysColor(int index)
{
    return index >= 0 && index < NUM_SYSCOLORS ? g_colors[index] : 0;
}

HBRUSH MetricsSysColorBrush(int index)
{
    return index >= 0 && index < NUM_SYSCOLORS && g_brushes[index] ? (HBRUSH)g_brushes[index]->Header.Handle : nullptr;
}

HBRUSH MetricsGrayBrush(void)
{
    return g_gray ? (HBRUSH)g_gray->Header.Handle : nullptr;
}

static int scale(int v, UINT dpi)
{
    return W32MulDiv(v, (LONG)dpi, 96);
}

/*
 * what SPI_SETNONCLIENTMETRICS set, in the pixels of 96 dpi. the menu font and sizes are those the menu bar draws
 * with, the rest is kept for SPI_GETNONCLIENTMETRICS.
 */
#define SPI_SETNONCLIENTMETRICS 0x002A
static NONCLIENTMETRICSW g_nonclient;
static BOOLEAN g_nonclient_set;
static ULONG g_menu_generation;

static LOGFONTW scaled_font(LOGFONTW lf, UINT dpi)
{
    lf.lfHeight = scale(lf.lfHeight, dpi);
    lf.lfWidth = scale(lf.lfWidth, dpi);
    return lf;
}

static int menu_height(UINT dpi)
{
    return g_nonclient_set ? scale(g_nonclient.iMenuHeight, dpi) : scale(19, dpi);
}

static int menu_width(UINT dpi)
{
    return g_nonclient_set ? scale(g_nonclient.iMenuWidth, dpi) : scale(19, dpi);
}

/* the font of menus at a dpi, and a number that changes whenever it does. */
LOGFONTW MetricsMenuFont(UINT dpi, ULONG *generation)
{
    if (generation)
        *generation = g_menu_generation;
    return g_nonclient_set ? scaled_font(g_nonclient.lfMenuFont, dpi) : W32MessageFontForDpi(dpi);
}

/* the sizes of the screen in the pixels of an awareness. */
static int screen(int v, ULONG awareness)
{
    return DpiScale(v, W32SystemDpi(), DpiScaleOf(awareness));
}

/* GetCharDimensions of user32: the average width of the 52 latin letters, the way dialog units are measured. */
static int font_char_width(const LOGFONTW *lf, UINT dpi)
{
    static const WCHAR letters[] = L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
    FONT_INSTANCE *font = FontRealize(lf, dpi);
    if (!font)
        return 0;
    if (!(font->Metrics.tmPitchAndFamily & TMPF_FIXED_PITCH))
        return font->Metrics.tmAveCharWidth;
    return (FontTextWidth(font, letters, 52, 0) / 26 + 1) / 2;
}

/* the menu check mark of win32kbase: the menu font with its leading, made odd. */
static int menu_check(UINT dpi)
{
    LOGFONTW lf = W32MessageFontForDpi(dpi);
    FONT_INSTANCE *font = FontRealize(&lf, dpi);
    if (!font)
        return scale(15, dpi);
    return ((font->Metrics.tmHeight + font->Metrics.tmExternalLeading + 1) & ~1) - 1;
}

/* GetCursorSizesIndexFromDpi and GetCursorSizeFromIndex of win32kfull: cursors come in five sizes. */
static int cursor_size(UINT dpi)
{
    return dpi < 144 ? 32 : dpi < 192 ? 48 : dpi < 288 ? 64 : dpi < 384 ? 96 : 128;
}

/*
 * a metric at a dpi, with screen sizes in the pixels of an awareness. the ones that depend on the dpi follow
 * ScaleSystemMetricForDPIWithoutCache of win32kfull 26300. the caption buttons are the square ones of windows without
 * a theme: the api hook of uxtheme widens them for the programs it themes, see FrameThemedButtonWidth.
 */
int MetricsGetFor(int index, UINT dpi, ULONG awareness)
{
    if (!dpi)
        dpi = DpiScaleOf(awareness);
    /* the sizing border is 3 fixed pixels plus the scaled border width, like Windows. */
    int frame = 3 + scale(1, dpi), padded = scale(4, dpi);
    switch (index) {
    case SM_CXSCREEN:
        return screen(W32Display.Width, awareness);
    case SM_CYSCREEN:
        return screen(W32Display.Height, awareness);
    case SM_CXVIRTUALSCREEN: {
        RECT all = DpiVirtualScreen(awareness);
        return all.right - all.left;
    }
    case SM_CYVIRTUALSCREEN: {
        RECT all = DpiVirtualScreen(awareness);
        return all.bottom - all.top;
    }
    case SM_XVIRTUALSCREEN:
        return DpiVirtualScreen(awareness).left;
    case SM_YVIRTUALSCREEN:
        return DpiVirtualScreen(awareness).top;
    case SM_CMONITORS:
        return (int)MonitorCount();
    case SM_CXVSCROLL:
    case SM_CYHSCROLL:
    case SM_CYVTHUMB:
    case SM_CXHTHUMB:
    case SM_CYVSCROLL:
    case SM_CXHSCROLL:
        return scale(17, dpi);
    case SM_CYCAPTION:
    case SM_CYSMCAPTION:
        return scale(22, dpi) + 1;
    case SM_CXBORDER:
    case SM_CYBORDER:
    case SM_CXFOCUSBORDER:
    case SM_CYFOCUSBORDER:
        return 1;
    case SM_CXDLGFRAME:
    case SM_CYDLGFRAME:
        return scale(3, dpi);
    case SM_CXICON:
    case SM_CYICON:
        return scale(32, dpi);
    case SM_CXCURSOR:
    case SM_CYCURSOR:
        return cursor_size(dpi);
    case SM_CYMENU:
        return menu_height(dpi) + 1;
    case SM_CXFULLSCREEN:
        return screen(W32Display.Work.right, awareness) - screen(W32Display.Work.left, awareness);
    case SM_CYFULLSCREEN:
        return screen(W32Display.Work.bottom, awareness) - screen(W32Display.Work.top, awareness) - scale(22, dpi) - 1;
    case SM_MOUSEPRESENT:
    case SM_MOUSEWHEELPRESENT:
    case SM_SAMEDISPLAYFORMAT:
        return 1;
    case SM_CMOUSEBUTTONS:
        return 5;
    case SM_CXMIN:
    case SM_CXMINTRACK: {
        /* three caption buttons of the width without the theme, the frame, two average letters and the icon. */
        LOGFONTW lf = W32MessageFontForDpi(dpi);
        return 3 * scale(22, dpi) + 2 * (frame + padded + 2 * font_char_width(&lf, dpi)) + scale(22, dpi) + 4;
    }
    case SM_CYMIN:
    case SM_CYMINTRACK:
        return 2 * (frame + padded) + scale(22, dpi) + 1;
    case SM_CXSIZE:
    case SM_CYSIZE:
    case SM_CXSMSIZE:
    case SM_CYSMSIZE:
        return scale(22, dpi);
    case SM_CXFRAME:
    case SM_CYFRAME:
        return frame;
    case SM_CXPADDEDBORDER:
        return padded;
    case SM_CXDOUBLECLK:
    case SM_CYDOUBLECLK:
    case SM_CXDRAG:
    case SM_CYDRAG:
        return scale(4, dpi);
    case SM_CXICONSPACING:
    case SM_CYICONSPACING:
        return scale(75, dpi);
    case SM_CXEDGE:
    case SM_CYEDGE:
        return scale(2, dpi);
    case SM_CXMINSPACING:
    case SM_CXMINIMIZED:
        return scale(160, dpi);
    case SM_CYMINSPACING:
    case SM_CYMINIMIZED:
        return scale(28, dpi);
    case SM_CXSMICON:
    case SM_CYSMICON:
        return scale(16, dpi);
    case SM_CXMENUSIZE:
        return menu_width(dpi);
    case SM_CYMENUSIZE:
        return menu_height(dpi);
    case SM_CXMENUCHECK:
    case SM_CYMENUCHECK:
        return menu_check(dpi);
    case SM_CXMAXTRACK:
        return screen(W32Display.Width, awareness) + 2 * (frame + padded);
    case SM_CYMAXTRACK:
        return screen(W32Display.Height, awareness) + 2 * (frame + padded);
    case SM_CXMAXIMIZED:
        return screen(W32Display.Work.right, awareness) - screen(W32Display.Work.left, awareness) + 2 * (frame + padded);
    case SM_CYMAXIMIZED:
        return screen(W32Display.Work.bottom, awareness) - screen(W32Display.Work.top, awareness) + 2 * (frame + padded);
    case SM_ARRANGE:
        return 8;
    default:
        return 0;
    }
}

int MetricsGet(int index, UINT dpi)
{
    return MetricsGetFor(index, dpi, DpiCurrentAwareness());
}

static void fill_nonclient(NONCLIENTMETRICSW *m, UINT dpi)
{
    UINT size = m->cbSize;
    memset(m, 0, sizeof(*m));
    m->cbSize = size;
    m->iBorderWidth = 1;
    m->iScrollWidth = scale(17, dpi);
    m->iScrollHeight = scale(17, dpi);
    m->iCaptionWidth = scale(22, dpi);
    m->iCaptionHeight = scale(22, dpi);
    m->lfCaptionFont = W32CaptionFontForDpi(dpi);
    m->iSmCaptionWidth = scale(22, dpi);
    m->iSmCaptionHeight = scale(22, dpi);
    m->lfSmCaptionFont = W32CaptionFontForDpi(dpi);
    m->iMenuWidth = scale(19, dpi);
    m->iMenuHeight = scale(19, dpi);
    m->lfMenuFont = W32MessageFontForDpi(dpi);
    m->lfStatusFont = W32MessageFontForDpi(dpi);
    m->lfMessageFont = W32MessageFontForDpi(dpi);
    if (size >= sizeof(NONCLIENTMETRICSW))
        m->iPaddedBorderWidth = scale(4, dpi);
    if (g_nonclient_set) {
        const NONCLIENTMETRICSW *n = &g_nonclient;
        m->iBorderWidth = n->iBorderWidth;
        m->iScrollWidth = scale(n->iScrollWidth, dpi);
        m->iScrollHeight = scale(n->iScrollHeight, dpi);
        m->iCaptionWidth = scale(n->iCaptionWidth, dpi);
        m->iCaptionHeight = scale(n->iCaptionHeight, dpi);
        m->lfCaptionFont = scaled_font(n->lfCaptionFont, dpi);
        m->iSmCaptionWidth = scale(n->iSmCaptionWidth, dpi);
        m->iSmCaptionHeight = scale(n->iSmCaptionHeight, dpi);
        m->lfSmCaptionFont = scaled_font(n->lfSmCaptionFont, dpi);
        m->iMenuWidth = menu_width(dpi);
        m->iMenuHeight = menu_height(dpi);
        m->lfMenuFont = scaled_font(n->lfMenuFont, dpi);
        m->lfStatusFont = scaled_font(n->lfStatusFont, dpi);
        m->lfMessageFont = scaled_font(n->lfMessageFont, dpi);
        if (size >= sizeof(NONCLIENTMETRICSW))
            m->iPaddedBorderWidth = scale(n->iPaddedBorderWidth, dpi);
    }
}

/*
 * SPI_SETNONCLIENTMETRICS, as measured on windows 11: the menu is at least 2 pixels taller than its font, the sizes
 * are otherwise taken as given.
 */
static BOOL set_nonclient(PVOID data, UINT dpi)
{
    NONCLIENTMETRICSW m;
    memset(&m, 0, sizeof(m));
    if (!NT_SUCCESS(MimeCopyFromUser(&m.cbSize, data, sizeof(UINT))))
        return FALSE;
    if (m.cbSize != sizeof(NONCLIENTMETRICSW) && m.cbSize != sizeof(NONCLIENTMETRICSW) - sizeof(int))
        return FALSE;
    if (!NT_SUCCESS(MimeCopyFromUser(&m, data, m.cbSize)))
        return FALSE;
    if (m.cbSize < sizeof(NONCLIENTMETRICSW))
        m.iPaddedBorderWidth = scale(4, dpi);
    FONT_INSTANCE *fi = FontRealize(&m.lfMenuFont, dpi);
    if (fi && m.iMenuHeight < fi->Metrics.tmHeight + 2)
        m.iMenuHeight = fi->Metrics.tmHeight + 2;
    /* kept at 96 dpi. */
    NONCLIENTMETRICSW base = m;
    base.cbSize = sizeof(base);
    LOGFONTW *fonts[] = {&base.lfCaptionFont, &base.lfSmCaptionFont, &base.lfMenuFont, &base.lfStatusFont,
                         &base.lfMessageFont};
    for (ULONG i = 0; i < RTL_NUMBER_OF(fonts); i++) {
        fonts[i]->lfHeight = W32MulDiv(fonts[i]->lfHeight, 96, (LONG)dpi);
        fonts[i]->lfWidth = W32MulDiv(fonts[i]->lfWidth, 96, (LONG)dpi);
    }
    int *sizes[] = {&base.iScrollWidth, &base.iScrollHeight, &base.iCaptionWidth, &base.iCaptionHeight,
                    &base.iSmCaptionWidth, &base.iSmCaptionHeight, &base.iMenuWidth, &base.iMenuHeight,
                    &base.iPaddedBorderWidth};
    for (ULONG i = 0; i < RTL_NUMBER_OF(sizes); i++)
        *sizes[i] = W32MulDiv(*sizes[i], 96, (LONG)dpi);
    g_nonclient = base;
    g_nonclient_set = TRUE;
    g_menu_generation++;
    UserSharedMetricsChanged();
    return TRUE;
}

/* data is a user pointer; the caller holds the user lock. */
/* SPI_SETKEYBOARDCUES: the mnemonics and focus rectangles show without the keyboard having been used. */
static BOOLEAN g_keyboard_cues;

BOOLEAN MetricsKeyboardCues(void)
{
    return g_keyboard_cues;
}

/* font smoothing: on, the kind (1 standard, 2 ClearType), the gamma as thousandths and the stripe order (0 BGR, 1 RGB). */
#define SPI_SETFONTSMOOTHING 0x004B
#define SPI_SETFONTSMOOTHINGTYPE 0x200B
#define SPI_SETFONTSMOOTHINGCONTRAST 0x200D
#define SPI_SETFONTSMOOTHINGORIENTATION 0x2013

static BOOLEAN g_font_smoothing = TRUE;
/*
 * the user preferences of win32kbase 26300 that are one value each: action 0x2000 + 2n reads value n into the
 * buffer and the action after it takes the new value in place of the buffer. these are the values of a new account,
 * the wheel routing among them: 2 gives the wheel to the window under the pointer. the first is the foreground lock
 * timeout, which LoadCPUserPreferences of win32kfull sets to the largest time whatever the account says.
 */
#define PREFERENCE_FIRST 0x2000
#define PREFERENCE_LAST 0x2039
static UINT g_preferences[] = {
    0x7FFFFFFF, 0, 7, 1, 1200, 2, 1200, 1, 1, 1, 0, 5, 1, 31, 2, 35, 3, 5000, 0, 0, 32, 0, 0, 0, 1, 1, 0, 0, 0,
};
static_assert(RTL_NUMBER_OF(g_preferences) == (PREFERENCE_LAST + 1 - PREFERENCE_FIRST) / 2);
#define PREFERENCE(get) g_preferences[((get) - PREFERENCE_FIRST) / 2]
#define SPI_SETMOUSEWHEELROUTING 0x201D
#define g_smoothing_type PREFERENCE(0x200A)
#define g_smoothing_contrast PREFERENCE(0x200C)
#define g_smoothing_orientation PREFERENCE(0x2012)

/* SPI_GETMOUSEWHEELROUTING: 2 gives the wheel to the window under the pointer, 0 and 1 to the focus. */
UINT MetricsWheelRouting(void)
{
    return PREFERENCE(0x201C);
}

BOOLEAN MetricsFontSmoothing(UINT *type, UINT *contrast, UINT *orientation)
{
    *type = g_smoothing_type;
    *contrast = g_smoothing_contrast;
    *orientation = g_smoothing_orientation;
    return g_font_smoothing;
}

/*
 * the accessibility features, none of which acts. each is a structure of 32-bit values that starts with its size, set
 * by the action after the one that gets it. the values are those of a new account's Control Panel\Accessibility key:
 * a program that turns the shortcuts off reads the flags first and puts them back when it ends.
 */
static struct {
    UINT Get;
    UINT Size;
    UINT Values[14];
} g_access[] = {
    {0x0032, 24, {24, 126, 1000, 1000, 500, 0}}, /* FILTERKEYS: flags, wait, delay, repeat, bounce. */
    {0x0034, 8, {8, 62}},                        /* TOGGLEKEYS */
    {0x0036, 28, {28, 62, 80, 3000, 0, 0, 0}},   /* MOUSEKEYS: flags, top speed, time to reach it, speed with control. */
    {0x003A, 8, {8, 510}},                       /* STICKYKEYS */
    {0x003C, 12, {12, 2, 300000}},               /* ACCESSTIMEOUT: flags, time. */
    {0x0040, 56, {56, 2}},                       /* SOUNDSENTRY: the name of its library is a pointer, the 11th value. */
};

static BOOL access_feature(UINT action, PVOID data, BOOL *done)
{
    for (ULONG i = 0; i < sizeof(g_access) / sizeof(g_access[0]); i++) {
        UINT values[14];
        *done = TRUE;
        if (action == g_access[i].Get) {
            /* a structure of another size is left as it is. */
            if (!NT_SUCCESS(MimeCopyFromUser(values, data, sizeof(UINT))) || values[0] != g_access[i].Size)
                return FALSE;
            return NT_SUCCESS(MimeCopyToUser(data, g_access[i].Values, g_access[i].Size));
        }
        if (action == g_access[i].Get + 1) {
            if (!NT_SUCCESS(MimeCopyFromUser(values, data, g_access[i].Size)) || values[0] != g_access[i].Size)
                return FALSE;
            memcpy(g_access[i].Values, values, g_access[i].Size);
            /* the name belongs to the memory of whoever set it. */
            if (g_access[i].Get == 0x0040)
                g_access[i].Values[10] = g_access[i].Values[11] = 0;
            return TRUE;
        }
    }
    *done = FALSE;
    return FALSE;
}

BOOL MetricsParametersInfo(UINT action, UINT param, PVOID data, UINT ini, UINT dpi)
{
    if (!dpi)
        dpi = DpiScaleOf(DpiCurrentAwareness());
    BOOL b;
    UINT u;
    if (action >= 0x0032 && action <= 0x0041) {
        BOOL result = access_feature(action, data, &b);
        if (b)
            return result;
    }
    if (action >= PREFERENCE_FIRST && action <= PREFERENCE_LAST) {
        /* NtUserSystemParametersInfo of win32kbase 26300 refuses a second parameter and the values out of range. */
        ULONG_PTR value = (ULONG_PTR)data;
        if (param || (action == SPI_SETFONTSMOOTHINGTYPE && (value & ~(ULONG_PTR)3)) ||
            (action == SPI_SETFONTSMOOTHINGORIENTATION && (value & ~(ULONG_PTR)1)) ||
            (action == SPI_SETMOUSEWHEELROUTING && value > 2)) {
            W32SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        if (!(action & 1)) {
            if (NT_SUCCESS(MimeCopyToUser(data, &PREFERENCE(action), sizeof(UINT))))
                return TRUE;
            W32SetLastError(ERROR_NOACCESS);
            return FALSE;
        }
    } else if (action > PREFERENCE_LAST) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    switch (action) {
    case SPI_SETNONCLIENTMETRICS:
        return set_nonclient(data, dpi);
    case SPI_GETNONCLIENTMETRICS: {
        NONCLIENTMETRICSW m;
        if (!NT_SUCCESS(MimeCopyFromUser(&m.cbSize, data, sizeof(UINT))))
            return FALSE;
        if (m.cbSize != sizeof(NONCLIENTMETRICSW) && m.cbSize != sizeof(NONCLIENTMETRICSW) - sizeof(int))
            return FALSE;
        fill_nonclient(&m, dpi);
        return NT_SUCCESS(MimeCopyToUser(data, &m, m.cbSize));
    }
    case SPI_GETICONMETRICS: {
        ICONMETRICSW m;
        if (!NT_SUCCESS(MimeCopyFromUser(&m.cbSize, data, sizeof(UINT))) || m.cbSize != sizeof(m))
            return FALSE;
        m.iHorzSpacing = scale(75, dpi);
        m.iVertSpacing = scale(75, dpi);
        m.iTitleWrap = 1;
        m.lfFont = W32MessageFontForDpi(dpi);
        return NT_SUCCESS(MimeCopyToUser(data, &m, sizeof(m)));
    }
    case SPI_GETICONTITLELOGFONT: {
        LOGFONTW lf = W32MessageFontForDpi(dpi);
        return NT_SUCCESS(MimeCopyToUser(data, &lf, sizeof(lf)));
    }
    case SPI_GETWORKAREA: {
        RECT work = DpiWorkArea(DpiCurrentAwareness());
        return NT_SUCCESS(MimeCopyToUser(data, &work, sizeof(RECT)));
    }
    case SPI_GETBEEP:
    case SPI_GETFONTSMOOTHING:
        b = g_font_smoothing;
        return NT_SUCCESS(MimeCopyToUser(data, &b, sizeof(b)));
    case SPI_SETFONTSMOOTHING:
        g_font_smoothing = param != 0;
        return TRUE;
    case SPI_SETFONTSMOOTHINGTYPE:
        if ((ULONG_PTR)data != 1 && (ULONG_PTR)data != 2)
            return FALSE;
        g_smoothing_type = (UINT)(ULONG_PTR)data;
        return TRUE;
    case SPI_SETFONTSMOOTHINGCONTRAST:
        if ((ULONG_PTR)data < 1000 || (ULONG_PTR)data > 2200)
            return FALSE;
        g_smoothing_contrast = (UINT)(ULONG_PTR)data;
        return TRUE;
    case SPI_SETFONTSMOOTHINGORIENTATION:
        if ((ULONG_PTR)data > 1)
            return FALSE;
        g_smoothing_orientation = (UINT)(ULONG_PTR)data;
        return TRUE;
    case SPI_GETDRAGFULLWINDOWS:
    case SPI_GETMENUANIMATION:
    case SPI_GETCOMBOBOXANIMATION:
    case SPI_GETLISTBOXSMOOTHSCROLLING:
    case SPI_GETGRADIENTCAPTIONS:
    case SPI_GETHOTTRACKING:
    case SPI_GETMENUFADE:
    case SPI_GETSELECTIONFADE:
    case SPI_GETTOOLTIPANIMATION:
    case SPI_GETTOOLTIPFADE:
    case SPI_GETCURSORSHADOW:
    case SPI_GETUIEFFECTS:
    case SPI_GETCLIENTAREAANIMATION:
    case SPI_GETICONTITLEWRAP:
    case 0x1022: /* SPI_GETFLATMENU */
    case 0x1024: /* SPI_GETDROPSHADOW */
    case SPI_GETSHOWIMEUI:
        b = TRUE;
        return NT_SUCCESS(MimeCopyToUser(data, &b, sizeof(b)));
    case SPI_GETKEYBOARDCUES:
        b = g_keyboard_cues;
        return NT_SUCCESS(MimeCopyToUser(data, &b, sizeof(b)));
    case SPI_SETKEYBOARDCUES:
        g_keyboard_cues = data != nullptr;
        return TRUE;
    case SPI_GETSNAPTODEFBUTTON:
    case SPI_GETSCREENREADER:
    case SPI_GETSHOWSOUNDS:
    case SPI_GETSCREENSAVEACTIVE:
    case SPI_GETSCREENSAVERRUNNING:
    case SPI_GETLOWPOWERACTIVE:
    case SPI_GETPOWEROFFACTIVE:
    case SPI_GETACTIVEWINDOWTRACKING:
    case SPI_GETMENUDROPALIGNMENT:
    case SPI_GETKEYBOARDPREF:
        b = FALSE;
        return NT_SUCCESS(MimeCopyToUser(data, &b, sizeof(b)));
    case SPI_GETBORDER:
        u = 1;
        return NT_SUCCESS(MimeCopyToUser(data, &u, sizeof(u)));
    case SPI_GETWHEELSCROLLLINES: {
        /* the host's own count where its desktop has one. */
        const MimeBootInfo *boot = HalMimeGetBootInfo();
        u = boot && boot->wheel_lines ? boot->wheel_lines : 3;
        return NT_SUCCESS(MimeCopyToUser(data, &u, sizeof(u)));
    }
    case SPI_GETWHEELSCROLLCHARS:
        u = 3;
        return NT_SUCCESS(MimeCopyToUser(data, &u, sizeof(u)));
    case SPI_GETMENUSHOWDELAY:
    case SPI_GETMOUSEHOVERTIME:
        u = 400;
        return NT_SUCCESS(MimeCopyToUser(data, &u, sizeof(u)));
    case SPI_GETMOUSEHOVERWIDTH:
    case SPI_GETMOUSEHOVERHEIGHT:
        u = 4;
        return NT_SUCCESS(MimeCopyToUser(data, &u, sizeof(u)));
    case SPI_GETMOUSESPEED:
        u = 10;
        return NT_SUCCESS(MimeCopyToUser(data, &u, sizeof(u)));
    case SPI_GETKEYBOARDSPEED:
        u = 31;
        return NT_SUCCESS(MimeCopyToUser(data, &u, sizeof(u)));
    case SPI_GETKEYBOARDDELAY:
        u = 1;
        return NT_SUCCESS(MimeCopyToUser(data, &u, sizeof(u)));
    case SPI_GETSCREENSAVETIMEOUT:
        u = 0;
        return NT_SUCCESS(MimeCopyToUser(data, &u, sizeof(u)));
    case SPI_ICONHORIZONTALSPACING:
    case SPI_ICONVERTICALSPACING:
        u = (UINT)scale(75, dpi);
        return data ? NT_SUCCESS(MimeCopyToUser(data, &u, sizeof(u))) : TRUE;
    case SPI_GETMOUSE: {
        int v[3] = {6, 10, 1};
        return NT_SUCCESS(MimeCopyToUser(data, v, sizeof(v)));
    }
    case SPI_GETHIGHCONTRAST: {
        struct {
            UINT cbSize;
            DWORD dwFlags;
            LPWSTR lpszDefaultScheme;
        } hc;
        /* validate the size before writing; smaller buffers must fail. */
        if (!NT_SUCCESS(MimeCopyFromUser(&hc.cbSize, data, sizeof(UINT))) || hc.cbSize != sizeof(hc))
            return FALSE;
        hc.dwFlags = g_high_contrast_flags | HCF_AVAILABLE;
        hc.lpszDefaultScheme = nullptr;
        return NT_SUCCESS(MimeCopyToUser(data, &hc, sizeof(hc)));
    }
    case SPI_SETHIGHCONTRAST: {
        struct {
            UINT cbSize;
            DWORD dwFlags;
            LPWSTR lpszDefaultScheme;
        } hc;
        if (!NT_SUCCESS(MimeCopyFromUser(&hc, data, sizeof(hc))) || hc.cbSize != sizeof(hc))
            return FALSE;
        /* the scheme is always high contrast black, whatever name is given. */
        BOOLEAN was = MetricsHighContrast();
        g_high_contrast_flags = hc.dwFlags & HCF_HIGHCONTRASTON;
        if (was != MetricsHighContrast()) {
            for (int i = 0; i < NUM_SYSCOLORS; i++) {
                g_colors[i] = MetricsHighContrast() ? g_high_contrast_colors[i] : g_default_colors[i];
                if (g_brushes[i])
                    g_brushes[i]->Color = g_colors[i];
                UserSharedColor(i, g_colors[i], g_colors[i]);
            }
            WndSystemChanged(TRUE);
        }
        return TRUE;
    }
    case SPI_GETANIMATION: {
        struct {
            UINT cbSize;
            int iMinAnimate;
        } a = {sizeof(a), 1};
        UINT size;
        if (!NT_SUCCESS(MimeCopyFromUser(&size, data, sizeof(size))) || size != sizeof(a))
            return FALSE;
        return NT_SUCCESS(MimeCopyToUser(data, &a, sizeof(a)));
    }
    case SPI_GETDEFAULTINPUTLANG: {
        HKL hkl = LayoutDefaultHandle();
        return NT_SUCCESS(MimeCopyToUser(data, &hkl, sizeof(hkl)));
    }
    case SPI_GETDESKWALLPAPER:
        if (param && data) {
            WCHAR empty = 0;
            return NT_SUCCESS(MimeCopyToUser(data, &empty, sizeof(empty)));
        }
        return TRUE;
    default:
        /* the other preferences keep the value they are given. */
        if (action >= PREFERENCE_FIRST && (action & 1)) {
            PREFERENCE(action - 1) = (UINT)(ULONG_PTR)data;
            return TRUE;
        }
        /* setters succeed without effect; unknown getters fail. */
        return (action & 1) == 1 && action > 0x0001 ? FALSE : TRUE;
    }
}

/* from 0x1000 on the odd actions set. the older ones follow no rule, and these are the ones that set. */
/*
 * SetSysColors of user32, xxxSetSysColors and SetSysColor of win32kbase 26300: each index below 31 takes its
 * colour, the system brush with it, and nothing is saved. with SSCF_NOTIFY the strip is drawn again, the top level
 * windows get WM_SYSCOLORCHANGE and everything is repainted. it succeeds whatever the indices are.
 */
#define SSCF_NOTIFY 0x1

BOOL NTAPI NtUserSetSysColors(int count, const INT *indices, const COLORREF *colors, DWORD flags)
{
    ULONG n = (ULONG)count;
    if (n > 0x10000000)
        return FALSE;
    INT *index = n ? W32Alloc(n * sizeof(INT)) : nullptr;
    COLORREF *color = n ? W32Alloc(n * sizeof(COLORREF)) : nullptr;
    BOOL ok = !n || (index && color && NT_SUCCESS(MimeCopyFromUser(index, indices, n * sizeof(INT))) &&
                     NT_SUCCESS(MimeCopyFromUser(color, colors, n * sizeof(COLORREF))));
    if (ok) {
        UserEnter();
        for (ULONG i = 0; i < n; i++) {
            if ((ULONG)index[i] >= NUM_SYSCOLORS)
                continue;
            g_colors[index[i]] = color[i] & 0xFFFFFF;
            if (g_brushes[index[i]])
                g_brushes[index[i]]->Color = g_colors[index[i]];
            UserSharedColor(index[i], color[i], g_colors[index[i]]);
        }
        if (flags & SSCF_NOTIFY)
            WndSystemChanged(FALSE);
        UserLeave();
    }
    if (index)
        W32Free(index);
    if (color)
        W32Free(color);
    return ok;
}

static BOOL sets_parameter(UINT action)
{
    static const UCHAR setters[] = {0x02, 0x04, 0x06, 0x0B, 0x0F, 0x11, 0x13, 0x14, 0x15, 0x17, 0x1A, 0x1C, 0x1D, 0x1E, 0x20,
                                    0x21, 0x22, 0x24, 0x25, 0x2A, 0x2C, 0x2E, 0x2F, 0x31, 0x33, 0x35, 0x37, 0x39, 0x3B, 0x3D,
                                    0x3F, 0x41, 0x43, 0x45, 0x47, 0x49, 0x4B, 0x4C, 0x4D, 0x4E, 0x51, 0x52, 0x55, 0x56, 0x57,
                                    0x58, 0x5A, 0x5B, 0x5D, 0x61, 0x63, 0x65, 0x67, 0x69, 0x6B, 0x6D, 0x6F, 0x71, 0x75, 0x77};
    if (action >= 0x1000)
        return action & 1;
    for (ULONG i = 0; i < sizeof(setters); i++) {
        if (setters[i] == action)
            return TRUE;
    }
    return FALSE;
}

BOOL NTAPI NtUserSystemParametersInfo(UINT action, UINT param, PVOID data, UINT ini)
{
    if (sets_parameter(action) && W32UiLimited(W32_UILIMIT_SYSTEMPARAMETERS)) {
        W32SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    UserEnter();
    BOOL ok = MetricsParametersInfo(action, param, data, ini, 0);
    UserLeave();
    return ok;
}

BOOL NTAPI NtUserSystemParametersInfoForDpi(UINT action, UINT param, PVOID data, UINT ini, UINT dpi)
{
    if (sets_parameter(action) && W32UiLimited(W32_UILIMIT_SYSTEMPARAMETERS)) {
        W32SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    UserEnter();
    BOOL ok = MetricsParametersInfo(action, param, data, ini, dpi);
    UserLeave();
    return ok;
}
