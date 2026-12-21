#include <mime/abi.h>
#include <mime/ntuser.h>
#include <mime/traydata.h>
#include <mime/win32/winbase.h>
#include <mime/win32/winuser.h>
#include <mime/win32/objbase.h>
#include <mime/win32/shellapi.h>
#include <mime/win32/commctrl.h>
#include <mime/win32/rpc.h>
#include <mime/win32/rpcndr.h>
#include <rtl.h>

#define MAX_ICONS 256
#define ICON_SIDE 16
#define WM_QUERY_NOTIFICATION_STATE (WM_USER + 0x3EF)
#define QUNS_ACCEPTS_NOTIFICATIONS 5

typedef struct ICON {
    BOOL Used;
    HWND Window;
    DWORD Thread;
    UINT Id;
    GUID Guid;
    BOOL HasGuid;
    UINT Callback;
    ULONG Icon;
    ULONG State;
    UINT Version;
} ICON;

static ICON g_icons[MAX_ICONS];

/* the window of an icon is gone, or its handle went to a window of another thread. */
static BOOL stale(const ICON *icon)
{
    return !IsWindow(icon->Window) || GetWindowThreadProcessId(icon->Window, nullptr) != icon->Thread;
}

static ICON *find_icon(HWND window, UINT id, const GUID *guid)
{
    for (int i = 0; i < MAX_ICONS; i++) {
        ICON *icon = &g_icons[i];
        if (!icon->Used)
            continue;
        if (guid ? icon->HasGuid && !memcmp(&icon->Guid, guid, sizeof(GUID))
                 : !icon->HasGuid && icon->Window == window && icon->Id == id)
            return icon;
    }
    return nullptr;
}

static void apply(ICON *icon, const TRAY_DATA *data)
{
    if (data->Flags & NIF_MESSAGE)
        icon->Callback = data->Callback;
    if (data->Flags & NIF_ICON)
        icon->Icon = data->Icon;
    if (data->Flags & NIF_STATE)
        icon->State = (icon->State & ~data->StateMask) | (data->State & data->StateMask);
}

static void copy_text(WCHAR *out, SIZE_T room, const WCHAR *text, SIZE_T chars)
{
    SIZE_T n = 0;
    for (; n < chars && n + 1 < room && text[n]; n++)
        out[n] = text[n];
    out[n] = 0;
}

/* win32k keeps the icon for the host under the number it has here. */
static void mirror(ULONG op, const ICON *icon, const TRAY_DATA *data)
{
    static MIME_TRAY_REQUEST r;
    memset(&r, 0, sizeof(r));
    r.Window = (ULONG)(ULONG_PTR)icon->Window;
    r.Key = (ULONG)(icon - g_icons) + 1;
    r.Id = icon->Id;
    r.Callback = icon->Callback;
    r.Icon = icon->Icon;
    r.State = icon->State;
    r.Version = icon->Version;
    if (data) {
        r.Flags = data->Flags;
        if (data->Flags & NIF_TIP)
            copy_text(r.Tip, RTL_NUMBER_OF(r.Tip), data->Tip, RTL_NUMBER_OF(data->Tip));
        if (data->Flags & NIF_INFO) {
            copy_text(r.Info, RTL_NUMBER_OF(r.Info), data->Info, RTL_NUMBER_OF(data->Info));
            copy_text(r.InfoTitle, RTL_NUMBER_OF(r.InfoTitle), data->InfoTitle, RTL_NUMBER_OF(data->InfoTitle));
            r.InfoFlags = data->InfoFlags;
            r.Timeout = data->Version;
            r.BalloonIcon = data->BalloonIcon;
        }
    }
    NtUserMimeTray(op, (PUCHAR)&r, sizeof(r));
}

static LRESULT tray_request(const COPYDATASTRUCT *copy)
{
    const TRAY_DATA *data = copy->lpData;
    if (copy->cbData < offsetof(TRAY_DATA, Path) || data->Signature != TRAY_SIGNATURE)
        return FALSE;
    HWND window = (HWND)(ULONG_PTR)data->Window;
    const GUID *guid = data->Flags & NIF_GUID ? &data->Guid : nullptr;
    ICON *icon = find_icon(window, data->Id, guid);
    switch (data->Message) {
    case NIM_ADD:
        /*
         * the taskbar of Windows keeps the icon of a window that is gone until it looks at it, so a request for it
         * still succeeds. a new icon takes its place.
         */
        if (!IsWindow(window) || (icon && !stale(icon)))
            return FALSE;
        for (int i = 0; i < MAX_ICONS && !icon; i++)
            if (!g_icons[i].Used || stale(&g_icons[i]))
                icon = &g_icons[i];
        if (!icon)
            return FALSE;
        memset(icon, 0, sizeof(*icon));
        icon->Used = TRUE;
        icon->Window = window;
        icon->Thread = GetWindowThreadProcessId(window, nullptr);
        icon->Id = data->Id;
        if (guid) {
            icon->Guid = *guid;
            icon->HasGuid = TRUE;
        }
        apply(icon, data);
        mirror(MIME_TRAYOP_ADD, icon, data);
        return TRUE;
    case NIM_MODIFY:
        if (!icon)
            return FALSE;
        apply(icon, data);
        mirror(MIME_TRAYOP_MODIFY, icon, data);
        return TRUE;
    case NIM_DELETE:
        if (!icon)
            return FALSE;
        mirror(MIME_TRAYOP_DELETE, icon, nullptr);
        memset(icon, 0, sizeof(*icon));
        return TRUE;
    case NIM_SETFOCUS:
        return icon != nullptr;
    case NIM_SETVERSION:
        if (!icon || data->Version > NOTIFYICON_VERSION_4)
            return FALSE;
        icon->Version = data->Version;
        mirror(MIME_TRAYOP_MODIFY, icon, nullptr);
        return TRUE;
    }
    return FALSE;
}

/*
 * the taskbar is the strip the host keeps outside the work area of the first monitor, or its bottom edge. the
 * icons have no place of their own: each is said to be a square at the end of the strip, or in the corner of
 * the work area.
 */
static BOOL taskbar_strip(RECT *strip, RECT *icon)
{
    POINT origin = {0, 0};
    MONITORINFO info = {sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY), &info))
        return FALSE;
    RECT m = info.rcMonitor, w = info.rcWork, r = m;
    BOOL along = TRUE, reserved = TRUE;
    if (w.bottom < m.bottom) {
        r.top = w.bottom;
    } else if (w.top > m.top) {
        r.bottom = w.top;
    } else if (w.left > m.left) {
        r.right = w.left;
        along = FALSE;
    } else if (w.right < m.right) {
        r.left = w.right;
        along = FALSE;
    } else {
        r.top = m.bottom;
        reserved = FALSE;
    }
    *strip = r;
    if (!reserved) {
        icon->left = w.right - 4 - ICON_SIDE;
        icon->top = w.bottom - 4 - ICON_SIDE;
    } else if (along) {
        icon->left = r.right - 4 - ICON_SIDE;
        icon->top = (r.top + r.bottom - ICON_SIDE) / 2;
    } else {
        icon->left = (r.left + r.right - ICON_SIDE) / 2;
        icon->top = r.bottom - 4 - ICON_SIDE;
    }
    icon->right = icon->left + ICON_SIDE;
    icon->bottom = icon->top + ICON_SIDE;
    return TRUE;
}

static void place(HWND window)
{
    RECT r, icon;
    if (taskbar_strip(&r, &icon))
        SetWindowPos(window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

/* Shell_NotifyIconGetRect asks the size of an icon, then its place. 0 is an icon that is not shown. */
static LRESULT rect_request(const COPYDATASTRUCT *copy)
{
    static const GUID none;
    const TRAY_RECT_DATA *data = copy->lpData;
    RECT strip, at;
    if (copy->cbData < sizeof(*data) || data->Signature != TRAY_SIGNATURE)
        return 0;
    ICON *icon = find_icon((HWND)(ULONG_PTR)data->Window, data->Id, memcmp(&data->Guid, &none, sizeof(GUID)) ? &data->Guid : nullptr);
    if (!icon || (icon->State & NIS_HIDDEN) || !taskbar_strip(&strip, &at))
        return 0;
    return data->Kind == TRAY_RECT_SIZE ? MAKELONG(ICON_SIDE, ICON_SIDE) : MAKELONG(at.left, at.top);
}

static LRESULT CALLBACK taskbar_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_COPYDATA: {
        const COPYDATASTRUCT *copy = (const COPYDATASTRUCT *)lparam;
        if (!copy || !copy->lpData)
            return FALSE;
        return copy->dwData == TRAY_COPYDATA_NOTIFY ? tray_request(copy)
               : copy->dwData == TRAY_COPYDATA_RECT ? rect_request(copy)
                                                   : FALSE;
    }
    case WM_QUERY_NOTIFICATION_STATE:
        return QUNS_ACCEPTS_NOTIFICATIONS;
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        place(window);
        break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

__declspec(dllimport) BOOL WINAPI SetShellWindow(HWND window);

static void cover_virtual_screen(HWND window)
{
    SetWindowPos(window, nullptr, GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                 GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN),
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

/* the desktop draws itself: the shell window and its view paint nothing. */
static LRESULT CALLBACK desktop_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(window, &ps);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_DISPLAYCHANGE:
        if (!GetParent(window)) {
            cover_virtual_screen(window);
            RECT r;
            GetClientRect(window, &r);
            HWND view = FindWindowExW(window, nullptr, L"SHELLDLL_DefView", nullptr);
            if (view)
                SetWindowPos(view, nullptr, 0, 0, r.right, r.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

/*
 * the shell window of the desktop, which GetShellWindow answers and programs take the token of the user from: Progman,
 * "Program Manager", over the whole virtual screen at the bottom of the windows, with the view of the desktop in it, in
 * the styles of windows 11. measured on windows.
 */
static void make_desktop(HINSTANCE instance)
{
    WNDCLASSEXW progman = {.cbSize = sizeof(progman), .lpfnWndProc = desktop_proc, .hInstance = instance,
                           .lpszClassName = L"Progman"};
    WNDCLASSEXW view = {.cbSize = sizeof(view), .lpfnWndProc = desktop_proc, .hInstance = instance,
                        .lpszClassName = L"SHELLDLL_DefView"};
    if (!RegisterClassExW(&progman) || !RegisterClassExW(&view))
        return;
    HWND shell = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, progman.lpszClassName, L"Program Manager",
                                 WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0, nullptr, nullptr, instance,
                                 nullptr);
    if (!shell)
        return;
    cover_virtual_screen(shell);
    if (!SetShellWindow(shell)) {
        DestroyWindow(shell);
        return;
    }
    RECT r;
    GetClientRect(shell, &r);
    HWND folder = CreateWindowExW(WS_EX_LAYERED, view.lpszClassName, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN |
                                  WS_CLIPSIBLINGS | WS_TABSTOP, 0, 0, r.right, r.bottom, shell, nullptr, instance, nullptr);
    /* the list view of the desktop, which programs look for under the view, with the header it makes. */
    typedef BOOL(WINAPI * INIT)(const INITCOMMONCONTROLSEX *);
    HMODULE controls = LoadLibraryW(L"comctl32.dll");
    INIT init = controls ? (INIT)GetProcAddress(controls, "InitCommonControlsEx") : nullptr;
    INITCOMMONCONTROLSEX classes = {sizeof(classes), ICC_LISTVIEW_CLASSES};
    if (folder && init && init(&classes)) {
        HWND list = CreateWindowExW(0, L"SysListView32", L"FolderView", 0x56003A40, 0, 0, r.right, r.bottom, folder,
                                    (HMENU)1, instance, nullptr);
        /* the view gives it its columns, the name first, which make its header. */
        LVCOLUMNW name = {.mask = LVCF_TEXT | LVCF_WIDTH, .cx = 200, .pszText = (LPWSTR)L"Name"};
        HWND header = nullptr;
        if (list && SendMessageW(list, LVM_INSERTCOLUMNW, 0, (LPARAM)&name) >= 0)
            header = (HWND)SendMessageW(list, LVM_GETHEADER, 0, 0);
        /* the columns of the desktop keep their width and the header takes the tab, as explorer has them. */
        if (header)
            SetWindowLongW(header, GWL_STYLE, GetWindowLongW(header, GWL_STYLE) | WS_TABSTOP | HDS_NOSIZING);
    }
    ShowWindow(shell, SW_SHOWNA);
}

/*
 * ShellServiceHostBrokerProvider ({3480A401-BDE9-4407-BC02-798A866AC051}): windows.storage.dll!GetUserChoiceForUrl
 * queries this broker for AppUriHandler registrations on http/https URLs before falling back to HKCR\{http,https}.
 * Returning an empty IVectorView lets the shell fall through cleanly to HKCR\{http,https}\shell\open\command.
 */
static const CLSID CLSID_ShellServiceHostBrokerProvider = {
    0x3480A401, 0xBDE9, 0x4407, {0xBC, 0x02, 0x79, 0x8A, 0x86, 0x6A, 0xC0, 0x51}};
static const IID IID_IServiceHostBrokerProvider = {
    0x0F4ACCB1, 0xD8F9, 0x4011, {0xBA, 0x37, 0x25, 0x57, 0x92, 0x5A, 0x78, 0xCF}};
static const GUID SID_AppUriHandlerQuery = {
    0x9089C807, 0xD432, 0x4025, {0xB7, 0xAB, 0x62, 0x2B, 0x7A, 0x25, 0x3E, 0xB3}};
static const IID IID_IAppUriHandlerQuery = {
    0x5CB6A5E8, 0xDFA2, 0x599C, {0xBB, 0xCB, 0x5C, 0xDF, 0xB4, 0x01, 0x64, 0x9F}};
static const IID IID_IVectorView_AppUriHandler = {
    0xFA7937E4, 0xAABA, 0x5DC9, {0xBE, 0x17, 0x0D, 0x54, 0x95, 0x5A, 0xA9, 0xB3}};
static const IID IID_IInspectable_Local = {
    0xAF86E2E0, 0xB12D, 0x4C6A, {0x9C, 0x5A, 0xD7, 0xAA, 0x65, 0x10, 0x1E, 0x90}};

static ULONG STDMETHODCALLTYPE static_addref(void *self) { (void)self; return 2; }
static ULONG STDMETHODCALLTYPE static_release(void *self) { (void)self; return 1; }

static HRESULT STDMETHODCALLTYPE insp_get_iids(void *self, ULONG *count, IID **iids)
{
    (void)self;
    if (count)
        *count = 0;
    if (iids)
        *iids = nullptr;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE insp_get_name(void *self, void **name)
{
    (void)self;
    if (name)
        *name = nullptr;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE insp_get_trust(void *self, ULONG *level)
{
    (void)self;
    if (level)
        *level = 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE empty_view_qi(void *self, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable_Local) ||
        IsEqualIID(riid, &IID_IVectorView_AppUriHandler)) {
        *out = self;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE empty_view_get_at(void *self, UINT index, void *value)
{
    (void)self;
    (void)index;
    (void)value;
    return (HRESULT)0x8000000B; /* E_BOUNDS */
}

static HRESULT STDMETHODCALLTYPE empty_view_get_size(void *self, UINT *size)
{
    (void)self;
    if (!size)
        return E_POINTER;
    *size = 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE empty_view_index_of(void *self, void *value, UINT *index, unsigned char *found)
{
    (void)self;
    (void)value;
    if (index)
        *index = 0;
    if (found)
        *found = 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE empty_view_get_many(void *self, UINT start, UINT capacity, void *items, UINT *actual)
{
    (void)self;
    (void)start;
    (void)capacity;
    (void)items;
    if (actual)
        *actual = 0;
    return S_OK;
}

static void *const g_empty_view_vtbl[] = {
    empty_view_qi,    static_addref,       static_release,   insp_get_iids,       insp_get_name,
    insp_get_trust,   empty_view_get_at,   empty_view_get_size, empty_view_index_of, empty_view_get_many,
};
static struct { void *const *lpVtbl; } g_empty_view = {g_empty_view_vtbl};

static HRESULT STDMETHODCALLTYPE app_uri_qi(void *self, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IInspectable_Local) ||
        IsEqualIID(riid, &IID_IAppUriHandlerQuery)) {
        *out = self;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE app_uri_notimpl(void *self)
{
    (void)self;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE app_uri_find_handlers(void *self, void *url, void *user, void **out)
{
    (void)self;
    (void)url;
    (void)user;
    if (!out)
        return E_POINTER;
    *out = &g_empty_view;
    return S_OK;
}

static void *const g_app_uri_vtbl[18] = {
    app_uri_qi,       static_addref,    static_release,   insp_get_iids,    insp_get_name,
    insp_get_trust,   app_uri_notimpl,  app_uri_notimpl,  app_uri_notimpl,  app_uri_notimpl,
    app_uri_notimpl,  app_uri_notimpl,  app_uri_notimpl,  app_uri_notimpl,  app_uri_find_handlers,
    app_uri_notimpl,  app_uri_notimpl,  app_uri_notimpl,
};
static struct { void *const *lpVtbl; } g_app_uri_query = {g_app_uri_vtbl};

static HRESULT STDMETHODCALLTYPE broker_qi(void *self, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IServiceHostBrokerProvider)) {
        *out = self;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE broker_query_service(void *self, REFGUID sid, REFIID riid, void **out)
{
    (void)self;
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (sid && IsEqualGUID(sid, &SID_AppUriHandlerQuery))
        return app_uri_qi(&g_app_uri_query, riid, out);
    return E_NOINTERFACE;
}

static void *const g_broker_vtbl[] = {broker_qi, static_addref, static_release, broker_query_service};
static struct { void *const *lpVtbl; } g_broker = {g_broker_vtbl};

static HRESULT STDMETHODCALLTYPE factory_qi(IClassFactory *self, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory)) {
        *out = self;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE factory_create(IClassFactory *self, IUnknown *outer, REFIID riid, void **out)
{
    (void)self;
    if (!out)
        return E_POINTER;
    *out = nullptr;
    if (outer)
        return CLASS_E_NOAGGREGATION;
    return broker_qi(&g_broker, riid, out);
}

static HRESULT STDMETHODCALLTYPE factory_lock(IClassFactory *self, BOOL lock)
{
    (void)self;
    (void)lock;
    return S_OK;
}

static const IClassFactoryVtbl g_broker_factory_vtbl = {
    factory_qi, (ULONG(STDMETHODCALLTYPE *)(IClassFactory *))static_addref,
    (ULONG(STDMETHODCALLTYPE *)(IClassFactory *))static_release, factory_create, factory_lock};
static IClassFactory g_broker_factory = {&g_broker_factory_vtbl};

static DWORD WINAPI broker_thread(void *unused)
{
    (void)unused;
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 0;
    DWORD cookie = 0;
    for (int i = 0; i < 150; i++) {
        if (SUCCEEDED(CoRegisterClassObject(&CLSID_ShellServiceHostBrokerProvider, (IUnknown *)&g_broker_factory,
                                            CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &cookie)))
            break;
        Sleep(200);
    }
    Sleep(INFINITE);
    return 0;
}

WINUSERAPI int WINAPI MessageBoxTimeoutW(
  HWND owner,
  LPCWSTR text,
  LPCWSTR caption,
  UINT style,
  WORD language,
  DWORD timeout
);

#define WTS_MSG_MAGIC 0x5754534Du
#define WTS_MSG_MAX_TEXT (64u * 1024u)
#define WTS_IDASYNC 32001u

typedef struct WTS_MSG_REQ {
  DWORD Magic;
  DWORD Style;
  DWORD TimeoutMs;
  DWORD Wait;
  DWORD TitleBytes;
  DWORD TextBytes;
} WTS_MSG_REQ;

typedef struct WTS_MSG_RESP {
  DWORD Magic;
  DWORD Result;
  DWORD Error;
} WTS_MSG_RESP;

typedef struct WTS_ASYNC_MSG {
  DWORD Style;
  DWORD TimeoutMs;
  PWSTR Title;
  PWSTR Text;
} WTS_ASYNC_MSG;

typedef RPC_STATUS(RPC_ENTRY *RPC_USE_PROTSEQ_EP_W)(
  RPC_WSTR protseq,
  unsigned int max_calls,
  RPC_WSTR endpoint,
  void *sd
);
typedef RPC_STATUS(RPC_ENTRY *RPC_REGISTER_IF3)(
  RPC_IF_HANDLE if_spec,
  UUID *type_uuid,
  RPC_MGR_EPV *epv,
  unsigned int flags,
  unsigned int max_calls,
  unsigned int max_rpc_size,
  RPC_IF_CALLBACK_FN *callback,
  void *sd
);
typedef RPC_STATUS(RPC_ENTRY *RPC_INQ_PID)(
  RPC_BINDING_HANDLE binding,
  unsigned long *pid
);
typedef RPC_STATUS(RPC_ENTRY *RPC_IMPERSONATE)(RPC_BINDING_HANDLE binding);
typedef RPC_STATUS(RPC_ENTRY *RPC_REVERT)(void);
typedef RPC_STATUS(RPC_ENTRY *RPC_GET_BUFFER)(RPC_MESSAGE *msg);
typedef BOOL(WINAPI *ADV_OPEN_PROC_TOKEN)(HANDLE proc, DWORD access, PHANDLE tok);
typedef BOOL(WINAPI *ADV_OPEN_THREAD_TOKEN)(
  HANDLE thread,
  DWORD access,
  BOOL open_as_self,
  PHANDLE tok
);
typedef BOOL(WINAPI *ADV_GET_TOKEN_INFO)(
  HANDLE tok,
  DWORD klass,
  LPVOID info,
  DWORD len,
  PDWORD ret
);
typedef BOOL(WINAPI *ADV_SID_TO_STR_W)(PSID sid, LPWSTR *out);
typedef BOOL(WINAPI *ADV_SDDL_TO_SD_W)(
  LPCWSTR sddl,
  DWORD rev,
  PSECURITY_DESCRIPTOR *sd,
  PULONG size
);

static DWORD g_wmsg_session_id;
static RPC_INQ_PID g_wmsg_inq_pid;
static RPC_IMPERSONATE g_wmsg_impersonate;
static RPC_REVERT g_wmsg_revert;
static RPC_GET_BUFFER g_wmsg_get_buffer;
static ADV_OPEN_THREAD_TOKEN g_wmsg_open_thread_token;
static ADV_GET_TOKEN_INFO g_wmsg_get_token_info;

static DWORD WINAPI wmsg_async_thread(void *param)
{
  WTS_ASYNC_MSG *m = (WTS_ASYNC_MSG *)param;
  MessageBoxTimeoutW(nullptr, m->Text, m->Title, m->Style, 0, m->TimeoutMs);
  HeapFree(GetProcessHeap(), 0, m);
  return 0;
}

static BOOL wmsg_sid_is_system(const BYTE *sid)
{
  static const BYTE k_system[12] = {
    0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x12, 0x00, 0x00, 0x00,
  };
  return sid && memcmp(sid, k_system, sizeof(k_system)) == 0;
}

static BOOL wmsg_sid_is_admins(const BYTE *sid)
{
  static const BYTE k_admins[16] = {
    0x01, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05,
    0x20, 0x00, 0x00, 0x00, 0x20, 0x02, 0x00, 0x00,
  };
  return sid && memcmp(sid, k_admins, sizeof(k_admins)) == 0;
}

static RPC_STATUS RPC_ENTRY wmsg_allow_caller(RPC_IF_HANDLE iface, void *ctx)
{
  (void)iface;
  if (!g_wmsg_inq_pid) {
    return ERROR_ACCESS_DENIED;
  }
  unsigned long client_pid = 0;
  if (g_wmsg_inq_pid(ctx, &client_pid) != RPC_S_OK || !client_pid) {
    return ERROR_ACCESS_DENIED;
  }
  DWORD client_sid = 0;
  if (ProcessIdToSessionId(client_pid, &client_sid) &&
      client_sid == g_wmsg_session_id) {
    return RPC_S_OK;
  }
  if (!g_wmsg_impersonate || !g_wmsg_revert || !g_wmsg_open_thread_token ||
      !g_wmsg_get_token_info) {
    return ERROR_ACCESS_DENIED;
  }
  if (g_wmsg_impersonate(ctx) != RPC_S_OK) {
    return ERROR_ACCESS_DENIED;
  }
  HANDLE tok = nullptr;
  BOOL opened = g_wmsg_open_thread_token(
    GetCurrentThread(), 0x0008, TRUE, &tok
  );
  g_wmsg_revert();
  if (!opened || !tok) {
    return ERROR_ACCESS_DENIED;
  }

  BOOL allowed = FALSE;
  BYTE ubuf[128] = {};
  DWORD uret = 0;
  if (g_wmsg_get_token_info(tok, 1, ubuf, sizeof(ubuf), &uret) &&
      uret >= sizeof(PVOID)) {
    const BYTE *sid = *(const BYTE *const *)ubuf;
    if (wmsg_sid_is_system(sid)) {
      allowed = TRUE;
    }
  }
  if (!allowed) {
    DWORD gret = 0;
    g_wmsg_get_token_info(tok, 2, nullptr, 0, &gret);
    if (gret >= sizeof(DWORD)) {
      BYTE *gbuf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, gret);
      if (gbuf && g_wmsg_get_token_info(tok, 2, gbuf, gret, &gret)) {
        DWORD count = *(const DWORD *)gbuf;
        typedef struct {
          const BYTE *Sid;
          DWORD Attributes;
        } SID_ATTR_;
        const SID_ATTR_ *groups =
          (const SID_ATTR_ *)(gbuf + sizeof(ULONG_PTR));
        for (DWORD i = 0; i < count; i++) {
          if ((groups[i].Attributes & 0x04) &&
              !(groups[i].Attributes & 0x10) &&
              wmsg_sid_is_admins(groups[i].Sid)) {
            allowed = TRUE;
            break;
          }
        }
      }
      if (gbuf) {
        HeapFree(GetProcessHeap(), 0, gbuf);
      }
    }
  }
  CloseHandle(tok);
  return allowed ? RPC_S_OK : ERROR_ACCESS_DENIED;
}

static void __RPC_STUB wmsg_dispatch(PRPC_MESSAGE msg)
{
  WTS_MSG_RESP resp = {WTS_MSG_MAGIC, 0, ERROR_INVALID_PARAMETER};
  if (msg && msg->Buffer && msg->BufferLength >= sizeof(WTS_MSG_REQ)) {
    const WTS_MSG_REQ *req = (const WTS_MSG_REQ *)msg->Buffer;
    SIZE_T need = sizeof(WTS_MSG_REQ) + (SIZE_T)req->TitleBytes +
                  (SIZE_T)req->TextBytes;
    if (req->Magic == WTS_MSG_MAGIC && !(req->TitleBytes & 1) &&
        !(req->TextBytes & 1) && req->TitleBytes <= WTS_MSG_MAX_TEXT &&
        req->TextBytes <= WTS_MSG_MAX_TEXT && need <= msg->BufferLength) {
      SIZE_T alloc_sz = sizeof(WTS_ASYNC_MSG) + (SIZE_T)req->TitleBytes +
                        (SIZE_T)req->TextBytes + 4;
      WTS_ASYNC_MSG *m = HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, alloc_sz
      );
      if (!m) {
        resp.Error = ERROR_NOT_ENOUGH_MEMORY;
      }
      else {
        m->Style = req->Style;
        m->TimeoutMs = req->TimeoutMs;
        m->Title = (PWSTR)(m + 1);
        m->Text = m->Title + req->TitleBytes / sizeof(WCHAR) + 1;
        const BYTE *payload = (const BYTE *)(req + 1);
        if (req->TitleBytes) {
          memcpy(m->Title, payload, req->TitleBytes);
        }
        if (req->TextBytes) {
          memcpy(m->Text, payload + req->TitleBytes, req->TextBytes);
        }
        if (!req->Wait) {
          HANDLE t = CreateThread(
            nullptr, 0, wmsg_async_thread, m, 0, nullptr
          );
          if (t) {
            CloseHandle(t);
            resp.Result = WTS_IDASYNC;
            resp.Error = ERROR_SUCCESS;
          }
          else {
            resp.Error = GetLastError();
            HeapFree(GetProcessHeap(), 0, m);
          }
        }
        else {
          int res = MessageBoxTimeoutW(
            nullptr, m->Text, m->Title, m->Style, 0, m->TimeoutMs
          );
          resp.Result = (DWORD)res;
          resp.Error = res ? ERROR_SUCCESS : GetLastError();
          HeapFree(GetProcessHeap(), 0, m);
        }
      }
    }
  }
  if (msg && g_wmsg_get_buffer) {
    msg->BufferLength = sizeof(resp);
    if (g_wmsg_get_buffer(msg) == RPC_S_OK && msg->Buffer) {
      memcpy(msg->Buffer, &resp, sizeof(resp));
    }
  }
}

static RPC_DISPATCH_FUNCTION g_wmsg_dispatch_fns[1] = {wmsg_dispatch};
static RPC_DISPATCH_TABLE g_wmsg_dispatch = {1, g_wmsg_dispatch_fns, 0};

static RPC_SERVER_INTERFACE g_wmsg_ifspec = {
  sizeof(RPC_SERVER_INTERFACE),
  {
    {0x29770a8f, 0x829b, 0x4158, {0x90, 0xa2, 0x78, 0xcd, 0x48, 0x85, 0x01, 0xf7}},
    {1, 0},
  },
  {
    {0x8A885D04, 0x1CEB, 0x11C9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}},
    {2, 0},
  },
  &g_wmsg_dispatch,
  0,
  0,
  0,
  nullptr,
  0,
};

static PSECURITY_DESCRIPTOR build_wmsg_sd(HMODULE advapi32)
{
  ADV_SDDL_TO_SD_W sddl_to_sd = advapi32
    ? (ADV_SDDL_TO_SD_W)(void *)GetProcAddress(
        advapi32, "ConvertStringSecurityDescriptorToSecurityDescriptorW"
      )
    : nullptr;
  if (!sddl_to_sd) {
    return nullptr;
  }
  ADV_OPEN_PROC_TOKEN open_proc = (ADV_OPEN_PROC_TOKEN)(void *)GetProcAddress(
    advapi32, "OpenProcessToken"
  );
  ADV_SID_TO_STR_W sid_to_str = (ADV_SID_TO_STR_W)(void *)GetProcAddress(
    advapi32, "ConvertSidToStringSidW"
  );
  WCHAR sddl[256] = L"D:(A;;GRGW;;;SY)(A;;GRGW;;;BA)";
  if (open_proc && g_wmsg_get_token_info && sid_to_str) {
    HANDLE tok = nullptr;
    if (open_proc(GetCurrentProcess(), 0x0008, &tok)) {
      BYTE ubuf[128] = {};
      DWORD ret = 0;
      if (g_wmsg_get_token_info(tok, 1, ubuf, sizeof(ubuf), &ret) &&
          ret >= sizeof(PVOID)) {
        LPWSTR user_sid = nullptr;
        if (sid_to_str(*(PSID *)ubuf, &user_sid) && user_sid) {
          _snwprintf(
            sddl, RTL_NUMBER_OF(sddl) - 1,
            L"D:(A;;GRGW;;;SY)(A;;GRGW;;;BA)(A;;GRGW;;;%ls)", user_sid
          );
          sddl[RTL_NUMBER_OF(sddl) - 1] = 0;
          LocalFree(user_sid);
        }
      }
      CloseHandle(tok);
    }
  }
  PSECURITY_DESCRIPTOR sd = nullptr;
  return sddl_to_sd(sddl, 1, &sd, nullptr) ? sd : nullptr;
}

static DWORD WINAPI wts_msg_server_thread(void *unused)
{
  (void)unused;
  ProcessIdToSessionId(GetCurrentProcessId(), &g_wmsg_session_id);
  HMODULE rpcrt4 = LoadLibraryW(L"rpcrt4.dll");
  HMODULE advapi32 = LoadLibraryW(L"advapi32.dll");
  if (!rpcrt4 || !advapi32) {
    return 0;
  }

  RPC_USE_PROTSEQ_EP_W use_ep = (RPC_USE_PROTSEQ_EP_W)(void *)GetProcAddress(
    rpcrt4, "RpcServerUseProtseqEpW"
  );
  RPC_REGISTER_IF3 reg_if = (RPC_REGISTER_IF3)(void *)GetProcAddress(
    rpcrt4, "RpcServerRegisterIf3"
  );
  g_wmsg_inq_pid = (RPC_INQ_PID)(void *)GetProcAddress(
    rpcrt4, "I_RpcBindingInqLocalClientPID"
  );
  g_wmsg_impersonate = (RPC_IMPERSONATE)(void *)GetProcAddress(
    rpcrt4, "RpcImpersonateClient"
  );
  g_wmsg_revert = (RPC_REVERT)(void *)GetProcAddress(
    rpcrt4, "RpcRevertToSelf"
  );
  g_wmsg_get_buffer = (RPC_GET_BUFFER)(void *)GetProcAddress(
    rpcrt4, "I_RpcGetBuffer"
  );
  g_wmsg_open_thread_token = (ADV_OPEN_THREAD_TOKEN)(void *)GetProcAddress(
    advapi32, "OpenThreadToken"
  );
  g_wmsg_get_token_info = (ADV_GET_TOKEN_INFO)(void *)GetProcAddress(
    advapi32, "GetTokenInformation"
  );
  if (!use_ep || !reg_if || !g_wmsg_get_buffer) {
    return 0;
  }

  WCHAR endpoint[32];
  _snwprintf(
    endpoint, RTL_NUMBER_OF(endpoint) - 1, L"WMsgKRpc%02lx",
    (unsigned long)g_wmsg_session_id
  );
  endpoint[RTL_NUMBER_OF(endpoint) - 1] = 0;

  PSECURITY_DESCRIPTOR sd = build_wmsg_sd(advapi32);
  if (!sd) {
    return 0;
  }
  RPC_STATUS st = use_ep(
    (RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
    (RPC_WSTR)endpoint, sd
  );
  if (st == RPC_S_DUPLICATE_ENDPOINT) {
    st = RPC_S_OK;
  }
  if (st == RPC_S_OK) {
    reg_if(
      (RPC_IF_HANDLE)&g_wmsg_ifspec, nullptr, nullptr,
      RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_LOCAL_ONLY |
        RPC_IF_ALLOW_CALLBACKS_WITH_NO_AUTH | RPC_IF_SEC_NO_CACHE,
      RPC_C_LISTEN_MAX_CALLS_DEFAULT, (unsigned int)-1,
      wmsg_allow_caller, sd
    );
  }
  return 0;
}

void ShellStartStartup(HWND tray_window);

/* the explorer.exe that starts with the session is its shell and owns the taskbar, which the machine does not show. */
void ShellRun(void)
{
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW class = {.cbSize = sizeof(class), .lpfnWndProc = taskbar_proc, .hInstance = instance,
                         .lpszClassName = L"Shell_TrayWnd"};
    /* the shell is among the last programs a shutdown ends, as Windows' is. */
    SetProcessShutdownParameters(2, 0);
    if (!RegisterClassExW(&class))
        ExitProcess(1);
    make_desktop(instance);
    HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, class.lpszClassName, nullptr,
                                  WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0, nullptr, nullptr, instance,
                                  nullptr);
    if (!window)
        ExitProcess(1);
    place(window);
    HANDLE broker = CreateThread(nullptr, 0, broker_thread, nullptr, 0, nullptr);
    if (broker)
        CloseHandle(broker);
    HANDLE wts_srv = CreateThread(
      nullptr, 0, wts_msg_server_thread, nullptr, 0, nullptr
    );
    if (wts_srv) {
      CloseHandle(wts_srv);
    }
    /* programs put their icons back when a taskbar appears. */
    SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
    ShellStartStartup(window);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        DispatchMessageW(&msg);
    ExitProcess(0);
}
