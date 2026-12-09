/*
 * the file dialog window, after the one of Windows 10: a row with the arrows, the address bar and the search box, the
 * bar of the commands, the folder tree on the left and the files of the folder on the right, then the band with the
 * file name, the file type and the buttons.
 *
 * it is a user32 modal dialog whose controls are made in code and laid out again on resize, in pixels of 96 dpi scaled
 * to the screen. the bars are windows of fdchrome.c.
 */
#include "filedlg.h"
#include "fdchrome.h"
#include <mime/win32/uxtheme.h>
#include <mime/win32/ole2.h>
#include <mime/win32/shlobj.h>
#include <mime/win32/commctrl.h>
#include <mime/win32/shellapi.h>
#include <mime/win32/commdlg.h>
#include <mime/win32/shlwapi.h>
#include <mime/win32/winnls.h>

#define IDC_BACK 1001
#define IDC_UP 1002
#define IDC_NEWFOLDER 1003
#define IDC_ADDRESS 1004
#define IDC_TREE 1005
#define IDC_LIST 1006
#define IDC_NAMELABEL 1007
#define IDC_NAME 1008
#define IDC_TYPELABEL 1009
#define IDC_TYPE 1010
#define IDC_READONLY 1011
#define IDC_FORWARD 1012
#define IDC_RECENT 1013
#define IDC_SEARCH 1014
#define IDC_ORGANIZE 1015
#define IDC_VIEW 1016
#define IDC_VIEWMENU 1017
#define IDC_PREVIEWPANE 1018
#define IDC_PREVIEW 1019
#define IDC_HIDEFOLDERS 1020
#define IDC_CUSTOM_BASE 2000

#define WM_FD_CLOSE (WM_APP + 0x40)
#define WM_FD_NAVIGATE (WM_APP + 0x41)

#define MAX_HISTORY 32
#define TIMER_THUMBNAILS 1

/* how the list shows the files. the icon views have the size of their pictures. */
enum {
    VIEW_EXTRA,
    VIEW_LARGE,
    VIEW_MEDIUM,
    VIEW_SMALL,
    VIEW_LIST,
    VIEW_DETAILS,
    VIEW_COUNT,
};

static const struct {
    LPCWSTR Name;
    UINT Mode;
    int Size;
} g_views[VIEW_COUNT] = {
    {L"E&xtra large icons", LV_VIEW_ICON, 256}, {L"La&rge icons", LV_VIEW_ICON, 96}, {L"&Medium icons", LV_VIEW_ICON, 48},
    {L"S&mall icons", LV_VIEW_SMALLICON, 0},    {L"&List", LV_VIEW_LIST, 0},         {L"&Details", LV_VIEW_DETAILS, 0},
};

/* what the menus of the dialog ask for. */
enum {
    CMD_CUT = 1,
    CMD_COPY,
    CMD_PASTE,
    CMD_SELECT_ALL,
    CMD_TREE_PANE,
    CMD_PREVIEW_PANE,
    CMD_DELETE,
    CMD_RENAME,
    CMD_PROPERTIES,
    CMD_CLOSE,
    CMD_OPEN,
    CMD_REFRESH,
    CMD_NEW_FOLDER,
    CMD_ASCENDING,
    CMD_DESCENDING,
    CMD_HIDDEN_ITEMS,
    CMD_VIEW = 100,
    CMD_SORT = 200,
};

/* image list icons for the lists and the tree. */
enum {
    ICON_FOLDER,
    ICON_FILE,
    ICON_DRIVE,
    ICON_COMPUTER,
    ICON_DESKTOP,
    ICON_DOCUMENTS,
    ICON_DOWNLOADS,
    ICON_PICTURES,
    ICON_MUSIC,
    ICON_VIDEOS,
    ICON_COUNT,
};

typedef struct _FD_NODE {
    WCHAR Path[MAX_PATH];
    /* 0 a heading, 1 the computer, 2 a folder or drive. */
    int Kind;
    BOOL Filled;
} FD_NODE;

typedef struct _FD_ENTRY {
    WCHAR Name[MAX_PATH];
    /* the first column's text when it is not the name, for drives. */
    WCHAR Label[MAX_PATH];
    BOOL Folder;
    BOOL Drive;
    DWORD Attributes;
    ULONGLONG Size;
    FILETIME Time;
    int Icon;
} FD_ENTRY;

typedef struct _FD_CONTROL {
    struct _FD_CONTROL *Next;
    FD_CONTROL_KIND Kind;
    DWORD Id;
    HWND Window;
    LPWSTR Text;
    /* an edit box's content. Text is its label. */
    LPWSTR Content;
    int State;
    BOOL Checked;
    DWORD Selected;
    BOOL HasSelection;
    BOOL Prominent;
    struct _FD_ITEM {
        struct _FD_ITEM *Next;
        DWORD Id;
        LPWSTR Text;
        int State;
        HWND Window;
    } *Items;
    HWND Label;
    /* a group heading boxes the controls that follow it, up to the next one. */
    BOOL Ended;
} FD_CONTROL;

struct _FILEDLG {
    BOOL Save;
    DWORD Options;
    FILEDLG_EVENTS Events;
    void *Context;

    LPWSTR Title, OkLabel, CancelLabel, NameLabel, DefaultExt;
    LPWSTR InitialName;
    WCHAR InitialFolder[MAX_PATH], DefaultFolder[MAX_PATH];
    LPWSTR *Places;
    UINT PlaceCount;
    UINT TypeCount, TypeIndex;
    LPWSTR *TypeNames, *TypeSpecs;
    BOOL (*Filter)(void *context, LPCWSTR path, BOOL folder);
    void *FilterContext;
    BOOL ReadOnlyShown, ReadOnlyChecked;

    HWND Hwnd, Owner, Back, Forward, Recent, Up, NewFolder, Address, Search, Bar, Organize, ViewButton, ViewMenu,
        PreviewButton, Tree, List, Preview, NameLabelWindow, NameCombo, NameEdit, TypeLabel, TypeCombo, OkButton,
        CancelButton, ReadOnlyBox, HideFolders, Rename;
    HIMAGELIST Images, LargeImages;
    /* shell icons seen so far: their index in the shell's list and the slot in Images each was added at. */
    int ShellKeys[96], ShellSlots[96], ShellCount;
    /* the large picture of a small one, by its slot, for the icon views. */
    int LargeSize, LargeSlots[ICON_COUNT + 96];
    HFONT Font;
    int UnitX, UnitY, Dpi;
    /* the widths the panes were dragged to, the top of the band below the list, and the divider being dragged. */
    int TreeWidth, PreviewWidth, BandTop, Dragging, FullHeight;
    BOOL PreviewShown, TreeHidden, FoldersHidden, ComInitialized;
    UINT View;
    /* what was typed in the search box, the places of the address bar, and the name being edited in the list. */
    WCHAR Find[MAX_PATH];
    FDC_PLACE *Crumbs;
    UINT CrumbCount;
    WNDPROC RenameProc;
    WCHAR Renaming[MAX_PATH], RenamingExtension[MAX_PATH];
    /* whether the shell shows the names of an extension without it, asked once for each. */
    struct {
        WCHAR Extension[16];
        BOOL Hidden;
    } Shown[64];
    UINT ShownCount;
    UINT NextThumbnail;
    BOOL Showing;
    /* Close asked for an end with CloseResult, and Closed says the dialog ended for it. */
    BOOL ClosePending, Closed;
    HRESULT Result, CloseResult;
    BOOL GroupOpen, HasProminent, HasOpenDrop;
    DWORD ThreadId;

    WCHAR Folder[MAX_PATH];
    BOOL AtComputer;
    LPWSTR History[MAX_HISTORY];
    int HistoryCount, HistoryPos;
    FD_ENTRY *Entries;
    UINT EntryCount;
    int SortColumn;
    BOOL SortDescending;
    /* a typed wildcard replaces the file type's filter until the folder changes. */
    WCHAR Wildcard[MAX_PATH];
    BOOL Syncing, SyncingName, Navigating;
    /* the name box holds a folder picked in the list, which names it in the folder shown and no other. */
    BOOL NameFromList;
    int Busy;

    LPWSTR *Results;
    UINT ResultCount;

    FD_CONTROL *Controls;
    void (*ControlHandler)(FILEDLG *, void *, int, DWORD, DWORD, BOOL);
    void *ControlContext;
    int CustomHeight;
};

/* the folder the last dialog ended in, for the next one that has no better idea. */
static WCHAR g_last_folder[MAX_PATH];
/* how the last dialog showed its files and laid out its panes, and the files the dialogs of this process ended with. */
static UINT g_last_view = VIEW_DETAILS;
static BOOL g_preview_shown;
static WCHAR g_recent_names[8][MAX_PATH];
static UINT g_recent_count;

/* ------------------------------------------------------------------ strings */

HRESULT FdDuplicate(LPCWSTR text, LPWSTR *copy)
{
    *copy = nullptr;
    if (!text)
        return S_OK;
    SIZE_T bytes = (wcslen(text) + 1) * sizeof(WCHAR);
    *copy = HeapAlloc(GetProcessHeap(), 0, bytes);
    if (!*copy)
        return E_OUTOFMEMORY;
    memcpy(*copy, text, bytes);
    return S_OK;
}

static void fd_free(void *p)
{
    if (p)
        HeapFree(GetProcessHeap(), 0, p);
}

static HRESULT set_text(LPWSTR *field, LPCWSTR text)
{
    LPWSTR copy;
    HRESULT hr = FdDuplicate(text, &copy);
    if (FAILED(hr))
        return hr;
    fd_free(*field);
    *field = copy;
    return S_OK;
}

/* the caller frees it with CoTaskMemFree, which is the process heap in mime. */
static HRESULT task_copy(LPCWSTR text, LPWSTR *out)
{
    return FdDuplicate(text, out);
}

/* ------------------------------------------------------------------ creating and configuring */

FILEDLG *FdCreate(BOOL save)
{
    FILEDLG *dialog = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*dialog));
    if (!dialog)
        return nullptr;
    dialog->Save = save;
    dialog->Options = save ? (FOS_OVERWRITEPROMPT | FOS_NOCHANGEDIR | FOS_NOREADONLYRETURN | FOS_PATHMUSTEXIST)
                           : (FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
    dialog->TypeIndex = 1;
    dialog->Result = E_UNEXPECTED;
    return dialog;
}

static void free_entries(FILEDLG *dialog)
{
    fd_free(dialog->Entries);
    dialog->Entries = nullptr;
    dialog->EntryCount = 0;
}

static void free_results(FILEDLG *dialog)
{
    FdFreePaths(dialog->Results, dialog->ResultCount);
    dialog->Results = nullptr;
    dialog->ResultCount = 0;
}

static void free_types(FILEDLG *dialog)
{
    for (UINT i = 0; i < dialog->TypeCount; i++) {
        fd_free(dialog->TypeNames[i]);
        fd_free(dialog->TypeSpecs[i]);
    }
    fd_free(dialog->TypeNames);
    fd_free(dialog->TypeSpecs);
    dialog->TypeNames = dialog->TypeSpecs = nullptr;
    dialog->TypeCount = 0;
}

static void free_controls(FILEDLG *dialog)
{
    while (dialog->Controls) {
        FD_CONTROL *c = dialog->Controls;
        dialog->Controls = c->Next;
        while (c->Items) {
            struct _FD_ITEM *item = c->Items;
            c->Items = item->Next;
            fd_free(item->Text);
            fd_free(item);
        }
        fd_free(c->Text);
        fd_free(c->Content);
        fd_free(c);
    }
}

void FdFree(FILEDLG *dialog)
{
    if (!dialog)
        return;
    free_entries(dialog);
    free_results(dialog);
    free_types(dialog);
    free_controls(dialog);
    fd_free(dialog->Title);
    fd_free(dialog->OkLabel);
    fd_free(dialog->CancelLabel);
    fd_free(dialog->NameLabel);
    fd_free(dialog->DefaultExt);
    fd_free(dialog->InitialName);
    for (UINT i = 0; i < dialog->PlaceCount; i++)
        fd_free(dialog->Places[i]);
    fd_free(dialog->Places);
    for (int i = 0; i < dialog->HistoryCount; i++)
        fd_free(dialog->History[i]);
    fd_free(dialog->Crumbs);
    fd_free(dialog);
}

void FdSetEvents(FILEDLG *dialog, const FILEDLG_EVENTS *events, void *context)
{
    if (events)
        dialog->Events = *events;
    else
        memset(&dialog->Events, 0, sizeof(dialog->Events));
    dialog->Context = context;
}

HRESULT FdSetTitle(FILEDLG *dialog, LPCWSTR text)
{
    HRESULT hr = set_text(&dialog->Title, text);
    if (SUCCEEDED(hr) && dialog->Hwnd)
        SetWindowTextW(dialog->Hwnd, dialog->Title && dialog->Title[0] ? dialog->Title : (dialog->Save ? L"Save As" : L"Open"));
    return hr;
}

HRESULT FdSetOkLabel(FILEDLG *dialog, LPCWSTR text)
{
    HRESULT hr = set_text(&dialog->OkLabel, text);
    if (SUCCEEDED(hr) && dialog->OkButton)
        SetWindowTextW(dialog->OkButton, dialog->OkLabel);
    return hr;
}

HRESULT FdSetCancelLabel(FILEDLG *dialog, LPCWSTR text)
{
    HRESULT hr = set_text(&dialog->CancelLabel, text);
    if (SUCCEEDED(hr) && dialog->CancelButton)
        SetWindowTextW(dialog->CancelButton, dialog->CancelLabel);
    return hr;
}

HRESULT FdSetNameLabel(FILEDLG *dialog, LPCWSTR text)
{
    HRESULT hr = set_text(&dialog->NameLabel, text);
    if (SUCCEEDED(hr) && dialog->NameLabelWindow)
        SetWindowTextW(dialog->NameLabelWindow, dialog->NameLabel);
    return hr;
}

HRESULT FdSetDefaultExtension(FILEDLG *dialog, LPCWSTR text)
{
    /* a leading dot is not part of it. */
    if (text && text[0] == L'.')
        text++;
    return set_text(&dialog->DefaultExt, text);
}

HRESULT FdSetTypes(FILEDLG *dialog, UINT count, const COMDLG_FILTERSPEC *types)
{
    free_types(dialog);
    if (!count)
        return S_OK;
    dialog->TypeNames = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof(LPWSTR));
    dialog->TypeSpecs = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof(LPWSTR));
    if (!dialog->TypeNames || !dialog->TypeSpecs) {
        fd_free(dialog->TypeNames);
        fd_free(dialog->TypeSpecs);
        dialog->TypeNames = dialog->TypeSpecs = nullptr;
        return E_OUTOFMEMORY;
    }
    dialog->TypeCount = count;
    for (UINT i = 0; i < count; i++) {
        HRESULT hr = FdDuplicate(types[i].pszName, &dialog->TypeNames[i]);
        if (SUCCEEDED(hr))
            hr = FdDuplicate(types[i].pszSpec, &dialog->TypeSpecs[i]);
        if (FAILED(hr)) {
            free_types(dialog);
            return hr;
        }
    }
    if (dialog->TypeIndex < 1 || dialog->TypeIndex > count)
        dialog->TypeIndex = 1;
    return S_OK;
}

UINT FdTypeCount(const FILEDLG *dialog)
{
    return dialog->TypeCount;
}

void FdSetTypeIndex(FILEDLG *dialog, UINT index)
{
    if (index > dialog->TypeCount)
        index = dialog->TypeCount;
    if (index < 1)
        index = 1;
    dialog->TypeIndex = index;
    if (dialog->TypeCombo)
        SendMessageW(dialog->TypeCombo, CB_SETCURSEL, index - 1, 0);
}

UINT FdTypeIndex(const FILEDLG *dialog)
{
    return dialog->TypeIndex;
}

void FdSetOptions(FILEDLG *dialog, DWORD options)
{
    dialog->Options = options;
}

DWORD FdOptions(const FILEDLG *dialog)
{
    return dialog->Options;
}

BOOL FdIsSave(const FILEDLG *dialog)
{
    return dialog->Save;
}

BOOL FdIsShowing(const FILEDLG *dialog)
{
    return dialog->Showing;
}

HWND FdWindow(const FILEDLG *dialog)
{
    return dialog->Hwnd;
}

HRESULT FdSetFileName(FILEDLG *dialog, LPCWSTR text)
{
    HRESULT hr = set_text(&dialog->InitialName, text);
    if (SUCCEEDED(hr))
        dialog->NameFromList = FALSE;
    if (SUCCEEDED(hr) && dialog->NameEdit) {
        dialog->SyncingName = TRUE;
        SetWindowTextW(dialog->NameEdit, text ? text : L"");
        dialog->SyncingName = FALSE;
    }
    return hr;
}

HRESULT FdGetFileName(FILEDLG *dialog, LPWSTR *text)
{
    if (dialog->NameEdit) {
        int length = GetWindowTextLengthW(dialog->NameEdit);
        WCHAR *buffer = HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)length + 1) * sizeof(WCHAR));
        if (!buffer)
            return E_OUTOFMEMORY;
        GetWindowTextW(dialog->NameEdit, buffer, length + 1);
        *text = buffer;
        return S_OK;
    }
    *text = nullptr;
    if (!dialog->InitialName)
        return E_FAIL;
    return task_copy(dialog->InitialName, text);
}

static void copy_path(WCHAR *to, LPCWSTR path)
{
    to[0] = 0;
    if (path && wcslen(path) < MAX_PATH)
        wcscpy(to, path);
}

HRESULT FdSetFolder(FILEDLG *dialog, LPCWSTR path)
{
    if (dialog->Hwnd && dialog->Showing) {
        if (!path)
            return E_INVALIDARG;
        WCHAR *copy = HeapAlloc(GetProcessHeap(), 0, (wcslen(path) + 1) * sizeof(WCHAR));
        if (!copy)
            return E_OUTOFMEMORY;
        wcscpy(copy, path);
        /* the window's own thread owns the controls, so it handles this. */
        if (GetCurrentThreadId() == dialog->ThreadId) {
            SendMessageW(dialog->Hwnd, WM_FD_NAVIGATE, 0, (LPARAM)copy);
            fd_free(copy);
        } else {
            PostMessageW(dialog->Hwnd, WM_FD_NAVIGATE, 1, (LPARAM)copy);
        }
        return S_OK;
    }
    copy_path(dialog->InitialFolder, path);
    return S_OK;
}

HRESULT FdSetDefaultFolder(FILEDLG *dialog, LPCWSTR path)
{
    copy_path(dialog->DefaultFolder, path);
    return S_OK;
}

HRESULT FdSetClientGuid(FILEDLG *dialog, const GUID *guid)
{
    return S_OK;
}

HRESULT FdAddPlace(FILEDLG *dialog, LPCWSTR path, BOOL top)
{
    LPWSTR copy;
    HRESULT hr = FdDuplicate(path, &copy);
    if (FAILED(hr))
        return hr;
    LPWSTR *places = HeapReAlloc(GetProcessHeap(), 0, dialog->Places, (dialog->PlaceCount + 1) * sizeof(LPWSTR));
    if (!places) {
        fd_free(copy);
        return E_OUTOFMEMORY;
    }
    dialog->Places = places;
    if (top) {
        memmove(places + 1, places, dialog->PlaceCount * sizeof(LPWSTR));
        places[0] = copy;
    } else {
        places[dialog->PlaceCount] = copy;
    }
    dialog->PlaceCount++;
    return S_OK;
}

void FdSetCustomFilter(FILEDLG *dialog, BOOL (*filter)(void *context, LPCWSTR path, BOOL folder), void *context)
{
    dialog->Filter = filter;
    dialog->FilterContext = context;
}

void FdSetReadOnlyBox(FILEDLG *dialog, BOOL shown, BOOL checked)
{
    dialog->ReadOnlyShown = shown;
    dialog->ReadOnlyChecked = checked;
}

BOOL FdReadOnlyChecked(const FILEDLG *dialog)
{
    return dialog->ReadOnlyChecked;
}

void FdSetControlHandler(FILEDLG *dialog, void (*handler)(FILEDLG *, void *, int, DWORD, DWORD, BOOL), void *context)
{
    dialog->ControlHandler = handler;
    dialog->ControlContext = context;
}

UINT FdResultCount(const FILEDLG *dialog)
{
    return dialog->ResultCount;
}

LPCWSTR FdResultPath(const FILEDLG *dialog, UINT index)
{
    return index < dialog->ResultCount ? dialog->Results[index] : nullptr;
}

void FdFreePaths(LPWSTR *paths, UINT count)
{
    if (!paths)
        return;
    for (UINT i = 0; i < count; i++)
        fd_free(paths[i]);
    fd_free(paths);
}

/*
 * windows only notes the request and its result. the dialog looks at the note when it has laid itself out after a
 * change it tells its listeners of: the first folder, a folder, a selection or a type. so a Close before Show or from a
 * listener ends the dialog with the result, and one from another thread waits for the next such change; a dialog the
 * user cancels first answers the cancel.
 */
void FdClose(FILEDLG *dialog, HRESULT result)
{
    dialog->CloseResult = result;
    dialog->ClosePending = TRUE;
}

void FdEnd(FILEDLG *dialog, HRESULT result)
{
    dialog->CloseResult = result;
    dialog->ClosePending = FALSE;
    if (dialog->Hwnd)
        PostMessageW(dialog->Hwnd, WM_FD_CLOSE, 0, 0);
}

static void look_for_close(FILEDLG *dialog)
{
    if (dialog->ClosePending && dialog->Hwnd) {
        dialog->ClosePending = FALSE;
        PostMessageW(dialog->Hwnd, WM_FD_CLOSE, 0, 0);
    }
}

/* ------------------------------------------------------------------ file system helpers */

static BOOL fd_path_exists(LPCWSTR path, BOOL *folder)
{
    DWORD attributes = GetFileAttributesW(path);
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return FALSE;
    if (folder)
        *folder = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    return TRUE;
}

/* the path of a known folder that exists. */
static BOOL known_path(const GUID *id, WCHAR *path)
{
    PWSTR text;
    path[0] = 0;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &text)))
        return FALSE;
    BOOL ok = wcslen(text) < MAX_PATH;
    if (ok)
        wcscpy(path, text);
    CoTaskMemFree(text);
    return ok && PathIsDirectoryW(path);
}

/* a file type's extension when it names exactly one, as "*.txt" does. */
static BOOL spec_extension(LPCWSTR spec, WCHAR *extension, UINT chars)
{
    if (!spec || spec[0] != L'*' || spec[1] != L'.')
        return FALSE;
    UINT n = 0;
    for (LPCWSTR p = spec + 2; *p && *p != L';'; p++) {
        if (*p == L'*' || *p == L'?' || n + 1 >= chars)
            return FALSE;
        extension[n++] = *p;
    }
    extension[n] = 0;
    return n != 0;
}

static LPCWSTR current_spec(const FILEDLG *dialog)
{
    if (dialog->Wildcard[0])
        return dialog->Wildcard;
    if (dialog->TypeCount && dialog->TypeIndex >= 1 && dialog->TypeIndex <= dialog->TypeCount)
        return dialog->TypeSpecs[dialog->TypeIndex - 1];
    return L"*.*";
}

static BOOL name_wanted(const FILEDLG *dialog, LPCWSTR name)
{
    LPCWSTR spec = current_spec(dialog);
    return !spec || !spec[0] || PathMatchSpecW(name, spec);
}

static BOOL has_wildcard(LPCWSTR text)
{
    return wcschr(text, L'*') || wcschr(text, L'?');
}

static void format_size(ULONGLONG size, WCHAR *out)
{
    ULONGLONG kb = (size + 1023) / 1024;
    WCHAR digits[32];
    wsprintfW(digits, L"%I64u", kb);
    int length = lstrlenW(digits), n = 0;
    for (int i = 0; i < length; i++) {
        if (i && (length - i) % 3 == 0)
            out[n++] = L',';
        out[n++] = digits[i];
    }
    out[n] = 0;
    lstrcatW(out, L" KB");
}

static void format_date(const FILETIME *time, WCHAR *out, int chars)
{
    FILETIME local;
    SYSTEMTIME st;
    out[0] = 0;
    if (!time->dwLowDateTime && !time->dwHighDateTime)
        return;
    if (!FileTimeToLocalFileTime(time, &local) || !FileTimeToSystemTime(&local, &st))
        return;
    int n = GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &st, nullptr, out, chars);
    if (n <= 0) {
        out[0] = 0;
        return;
    }
    n--;
    out[n++] = L' ';
    int t = GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, out + n, chars - n);
    if (t <= 0)
        out[n - 1] = 0;
}

/* names of the file types seen in this folder, so each is looked up once. */
typedef struct _TYPE_NAME {
    WCHAR Extension[16];
    WCHAR Name[64];
} TYPE_NAME;

static TYPE_NAME g_type_names[96];
static UINT g_type_name_count;

static LPCWSTR type_name(const FD_ENTRY *entry)
{
    if (entry->Drive)
        return entry->Icon == ICON_DRIVE ? L"Local Disk" : L"Drive";
    if (entry->Folder)
        return L"File folder";
    LPCWSTR extension = PathFindExtensionW(entry->Name);
    if (!extension[0] || wcslen(extension) >= 16)
        return L"File";
    for (UINT i = 0; i < g_type_name_count; i++)
        if (!_wcsicmp(g_type_names[i].Extension, extension))
            return g_type_names[i].Name;
    SHFILEINFOW info;
    memset(&info, 0, sizeof(info));
    WCHAR text[64] = L"File";
    if (SHGetFileInfoW(entry->Name, FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
                       SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES) &&
        info.szTypeName[0])
        lstrcpynW(text, info.szTypeName, 64);
    if (g_type_name_count >= RTL_NUMBER_OF(g_type_names))
        return L"File";
    TYPE_NAME *slot = &g_type_names[g_type_name_count++];
    wcscpy(slot->Extension, extension);
    wcscpy(slot->Name, text);
    return slot->Name;
}

static int compare_entries(const FILEDLG *dialog, const FD_ENTRY *a, const FD_ENTRY *b)
{
    if (a->Folder != b->Folder)
        return a->Folder ? -1 : 1;
    int result = 0;
    switch (dialog->SortColumn) {
    case 1: {
        LONG compare = CompareFileTime(&a->Time, &b->Time);
        result = compare;
        break;
    }
    case 2:
        result = StrCmpLogicalW(type_name(a), type_name(b));
        break;
    case 3:
        result = a->Size < b->Size ? -1 : a->Size > b->Size;
        break;
    }
    if (!result)
        result = StrCmpLogicalW(a->Drive ? a->Label : a->Name, b->Drive ? b->Label : b->Name);
    return dialog->SortDescending ? -result : result;
}

/* a merge sort of indices, so the entries stay in place. */
static void sort_indices(const FILEDLG *dialog, UINT *index, UINT *scratch, UINT count)
{
    if (count < 2)
        return;
    UINT half = count / 2;
    sort_indices(dialog, index, scratch, half);
    sort_indices(dialog, index + half, scratch, count - half);
    UINT i = 0, j = half, k = 0;
    while (i < half && j < count) {
        if (compare_entries(dialog, &dialog->Entries[index[j]], &dialog->Entries[index[i]]) < 0)
            scratch[k++] = index[j++];
        else
            scratch[k++] = index[i++];
    }
    while (i < half)
        scratch[k++] = index[i++];
    while (j < count)
        scratch[k++] = index[j++];
    memcpy(index, scratch, count * sizeof(UINT));
}

static BOOL entry_path(const FILEDLG *dialog, const FD_ENTRY *entry, WCHAR *path)
{
    if (entry->Drive) {
        wcscpy(path, entry->Name);
        return TRUE;
    }
    if (dialog->AtComputer || wcslen(dialog->Folder) + wcslen(entry->Name) + 2 >= MAX_PATH)
        return FALSE;
    wcscpy(path, dialog->Folder);
    PathAddBackslashW(path);
    wcscat(path, entry->Name);
    return TRUE;
}

static int shell_icon(FILEDLG *dialog, LPCWSTR path, DWORD attributes, BOOL by_attributes, int fallback);

static int drive_icon(UINT type)
{
    return type == DRIVE_REMOTE ? ICON_DRIVE : ICON_DRIVE;
}

static UINT add_entry(FILEDLG *dialog, UINT *capacity, const FD_ENTRY *entry)
{
    if (dialog->EntryCount == *capacity) {
        UINT grown = *capacity ? *capacity * 2 : 64;
        FD_ENTRY *entries = dialog->Entries ? HeapReAlloc(GetProcessHeap(), 0, dialog->Entries, grown * sizeof(*entries))
                                            : HeapAlloc(GetProcessHeap(), 0, grown * sizeof(*entries));
        if (!entries)
            return (UINT)-1;
        dialog->Entries = entries;
        *capacity = grown;
    }
    dialog->Entries[dialog->EntryCount] = *entry;
    return dialog->EntryCount++;
}

/* hidden items follow explorer's settings, protected system files need their own one too. */
static BOOL item_shown(FILEDLG *dialog, DWORD attributes)
{
    if (!(attributes & FILE_ATTRIBUTE_HIDDEN) || (dialog->Options & FOS_FORCESHOWHIDDEN))
        return TRUE;
    SHELLSTATEW state = {0};
    SHGetSetSettings(&state, SSF_SHOWALLOBJECTS | SSF_SHOWSUPERHIDDEN, FALSE);
    if (attributes & FILE_ATTRIBUTE_SYSTEM)
        return state.fShowAllObjects && state.fShowSuperHidden;
    return state.fShowAllObjects;
}

static BOOL hidden_shown(void)
{
    SHELLSTATEW state = {0};
    SHGetSetSettings(&state, SSF_SHOWALLOBJECTS, FALSE);
    return state.fShowAllObjects;
}

/* the shell names a file without the extension of a known type. it is asked once for each extension. */
static BOOL extension_hidden(FILEDLG *dialog, LPCWSTR name)
{
    LPCWSTR extension = PathFindExtensionW(name);
    if (!extension[0] || extension == name || wcslen(extension) >= 16)
        return FALSE;
    for (UINT i = 0; i < dialog->ShownCount; i++)
        if (!_wcsicmp(dialog->Shown[i].Extension, extension))
            return dialog->Shown[i].Hidden;
    WCHAR sample[24] = L"x";
    wcscat(sample, extension);
    SHFILEINFOW info;
    memset(&info, 0, sizeof(info));
    BOOL hidden = SHGetFileInfoW(sample, FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
                                 SHGFI_DISPLAYNAME | SHGFI_USEFILEATTRIBUTES) &&
                  !wcscmp(info.szDisplayName, L"x");
    if (dialog->ShownCount < RTL_NUMBER_OF(dialog->Shown)) {
        wcscpy(dialog->Shown[dialog->ShownCount].Extension, extension);
        dialog->Shown[dialog->ShownCount++].Hidden = hidden;
    }
    return hidden;
}

/* reads the folder, or the drives, into the entries. */
static void read_entries(FILEDLG *dialog)
{
    UINT capacity = 0;
    free_entries(dialog);
    if (dialog->AtComputer) {
        DWORD drives = GetLogicalDrives();
        for (int i = 0; i < 26; i++) {
            if (!(drives & (1u << i)))
                continue;
            FD_ENTRY entry;
            memset(&entry, 0, sizeof(entry));
            WCHAR root[4] = {(WCHAR)(L'A' + i), L':', L'\\', 0};
            wcscpy(entry.Name, root);
            entry.Folder = entry.Drive = TRUE;
            UINT type = GetDriveTypeW(root);
            entry.Icon = shell_icon(dialog, root, FILE_ATTRIBUTE_DIRECTORY, FALSE, drive_icon(type));
            WCHAR label[40] = L"";
            if (type != DRIVE_REMOVABLE && type != DRIVE_CDROM)
                GetVolumeInformationW(root, label, 32, nullptr, nullptr, nullptr, nullptr, 0);
            LPCWSTR kind = type == DRIVE_CDROM ? L"CD Drive" : type == DRIVE_REMOVABLE ? L"Removable Disk"
                         : type == DRIVE_REMOTE ? L"Network Drive" : L"Local Disk";
            wsprintfW(entry.Label, L"%s (%c:)", label[0] ? label : kind, (WCHAR)(L'A' + i));
            ULARGE_INTEGER total = {0}, available, free_bytes;
            if (type == DRIVE_FIXED && GetDiskFreeSpaceExW(root, &available, &total, &free_bytes))
                entry.Size = total.QuadPart;
            if (add_entry(dialog, &capacity, &entry) == (UINT)-1)
                return;
        }
        return;
    }
    WCHAR pattern[MAX_PATH];
    if (wcslen(dialog->Folder) + 3 >= MAX_PATH)
        return;
    wcscpy(pattern, dialog->Folder);
    PathAddBackslashW(pattern);
    wcscat(pattern, L"*");
    WIN32_FIND_DATAW find;
    HANDLE handle = FindFirstFileExW(pattern, FindExInfoBasic, &find, FindExSearchNameMatch, nullptr,
                                     FIND_FIRST_EX_LARGE_FETCH);
    if (handle == INVALID_HANDLE_VALUE)
        return;
    BOOL folders_only = (dialog->Options & FOS_PICKFOLDERS) != 0;
    do {
        if (!wcscmp(find.cFileName, L".") || !wcscmp(find.cFileName, L".."))
            continue;
        if (!item_shown(dialog, find.dwFileAttributes))
            continue;
        BOOL folder = (find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (!folder && (folders_only || !name_wanted(dialog, find.cFileName)))
            continue;
        if (dialog->Filter) {
            WCHAR path[MAX_PATH];
            if (wcslen(dialog->Folder) + wcslen(find.cFileName) + 2 < MAX_PATH) {
                wcscpy(path, dialog->Folder);
                PathAddBackslashW(path);
                wcscat(path, find.cFileName);
                if (!dialog->Filter(dialog->FilterContext, path, folder))
                    continue;
            }
        }
        FD_ENTRY entry;
        memset(&entry, 0, sizeof(entry));
        lstrcpynW(entry.Name, find.cFileName, MAX_PATH);
        entry.Folder = folder;
        entry.Attributes = find.dwFileAttributes;
        entry.Size = ((ULONGLONG)find.nFileSizeHigh << 32) | find.nFileSizeLow;
        entry.Time = find.ftLastWriteTime;
        entry.Icon = folder ? ICON_FOLDER : ICON_FILE;
        if (!folder && extension_hidden(dialog, entry.Name)) {
            wcscpy(entry.Label, entry.Name);
            *PathFindExtensionW(entry.Label) = 0;
        }
        WCHAR full[MAX_PATH];
        if (wcslen(dialog->Folder) + wcslen(find.cFileName) + 2 < MAX_PATH) {
            wcscpy(full, dialog->Folder);
            PathAddBackslashW(full);
            wcscat(full, find.cFileName);
            entry.Icon = shell_icon(dialog, full, find.dwFileAttributes, TRUE, entry.Icon);
        }
        if (add_entry(dialog, &capacity, &entry) == (UINT)-1)
            break;
    } while (FindNextFileW(handle, &find));
    FindClose(handle);
}

/* ------------------------------------------------------------------ file list */

static void list_set_columns(FILEDLG *dialog)
{
    static const struct {
        LPCWSTR Text;
        int Width;
        int Format;
    } columns[] = {
        {L"Name", 230, LVCFMT_LEFT}, {L"Date modified", 130, LVCFMT_LEFT}, {L"Type", 105, LVCFMT_LEFT},
        {L"Size", 75, LVCFMT_RIGHT},
    };
    for (int i = 0; i < 4; i++) {
        LVCOLUMNW column;
        memset(&column, 0, sizeof(column));
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT | LVCF_SUBITEM;
        column.pszText = (LPWSTR)columns[i].Text;
        column.cx = columns[i].Width;
        column.fmt = columns[i].Format;
        column.iSubItem = i;
        SendMessageW(dialog->List, LVM_INSERTCOLUMNW, i, (LPARAM)&column);
    }
}

/* ------------------------------------------------------------------ the pictures of the icon views */

/* a bitmap of the side asked for, with the picture in its middle, no larger than it is and scaled down to fit. */
static HBITMAP fit_bitmap(HBITMAP picture, HICON icon, int side)
{
    BITMAPINFO info;
    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = side;
    info.bmiHeader.biHeight = -side;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP out = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HDC to = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!out || !to) {
        if (out)
            DeleteObject(out);
        if (to)
            DeleteDC(to);
        return nullptr;
    }
    memset(bits, 0, (SIZE_T)side * side * 4);
    HGDIOBJ old = SelectObject(to, out);
    BITMAP shape;
    if (picture && GetObjectW(picture, sizeof(shape), &shape) && shape.bmWidth > 0 && shape.bmHeight > 0) {
        int width = shape.bmWidth, height = shape.bmHeight;
        if (width > side || height > side) {
            if (width >= height) {
                height = MulDiv(height, side, width);
                width = side;
            } else {
                width = MulDiv(width, side, height);
                height = side;
            }
        }
        HDC from = CreateCompatibleDC(to);
        HGDIOBJ kept = SelectObject(from, picture);
        BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        int x = (side - width) / 2, y = (side - height) / 2;
        SetStretchBltMode(to, HALFTONE);
        if (shape.bmBitsPixel != 32 || width < 1 || height < 1 ||
            !GdiAlphaBlend(to, x, y, width, height, from, 0, 0, shape.bmWidth, shape.bmHeight, blend)) {
            StretchBlt(to, x, y, width, height, from, 0, 0, shape.bmWidth, shape.bmHeight, SRCCOPY);
            /* a picture without transparency is opaque where it was drawn. */
            for (int row = y; row < y + height; row++)
                for (int column = x; column < x + width; column++)
                    ((DWORD *)bits)[row * side + column] |= 0xFF000000;
        }
        SelectObject(from, kept);
        DeleteDC(from);
    } else if (icon) {
        /* an icon is drawn at its own size, and at twice that where the square is that large. */
        ICONINFO shape;
        BITMAP color;
        int size = 32;
        if (GetIconInfo(icon, &shape)) {
            if (shape.hbmColor && GetObjectW(shape.hbmColor, sizeof(color), &color) && color.bmWidth > 0)
                size = color.bmWidth;
            if (shape.hbmColor)
                DeleteObject(shape.hbmColor);
            if (shape.hbmMask)
                DeleteObject(shape.hbmMask);
        }
        if (side >= size * 2)
            size *= 2;
        if (size > side)
            size = side;
        DrawIconEx(to, (side - size) / 2, (side - size) / 2, icon, size, size, 0, nullptr, DI_NORMAL);
    }
    SelectObject(to, old);
    DeleteDC(to);
    return out;
}

/* the icon the shell draws for a file at a size. */
static HBITMAP shell_picture(LPCWSTR path, int side)
{
    HBITMAP bitmap = nullptr;
    IShellItemImageFactory *factory = nullptr;
    if (FAILED(SHCreateItemFromParsingName(path, nullptr, &IID_IShellItemImageFactory, (void **)&factory)) || !factory)
        return nullptr;
    SIZE size = {side, side};
    if (FAILED(factory->lpVtbl->GetImage(factory, size, SIIGBF_ICONONLY, &bitmap)))
        bitmap = nullptr;
    factory->lpVtbl->Release(factory);
    return bitmap;
}

/* the icon of a file from the list of 48 pixel icons of the shell, the largest every type has. */
static HICON shell_icon_48(LPCWSTR path)
{
    SHFILEINFOW info;
    HIMAGELIST list = nullptr;
    memset(&info, 0, sizeof(info));
    if (!SHGetFileInfoW(path, 0, &info, sizeof(info), SHGFI_SYSICONINDEX) ||
        FAILED(SHGetImageList(SHIL_EXTRALARGE, &IID_IImageList, (void **)&list)) || !list)
        return nullptr;
    return ImageList_GetIcon(list, info.iIcon, ILD_TRANSPARENT);
}

static int add_large(FILEDLG *dialog, HBITMAP picture, HICON icon)
{
    HBITMAP fitted = fit_bitmap(picture, icon, dialog->LargeSize);
    int slot = fitted ? ImageList_Add(dialog->LargeImages, fitted, nullptr) : -1;
    if (fitted)
        DeleteObject(fitted);
    return slot;
}

/* the picture of an entry in the list of the large ones. entries that share a small picture share the large one. */
static int large_icon(FILEDLG *dialog, const FD_ENTRY *entry)
{
    if (!dialog->LargeImages || entry->Icon < 0 || entry->Icon >= (int)RTL_NUMBER_OF(dialog->LargeSlots))
        return 0;
    if (dialog->LargeSlots[entry->Icon])
        return dialog->LargeSlots[entry->Icon] - 1;
    WCHAR path[MAX_PATH] = L"";
    HBITMAP picture = entry_path(dialog, entry, path) ? shell_picture(path, dialog->LargeSize) : nullptr;
    HICON icon = nullptr;
    if (!picture && path[0])
        icon = shell_icon_48(path);
    if (!picture && !icon && path[0]) {
        SHFILEINFOW info;
        memset(&info, 0, sizeof(info));
        if (SHGetFileInfoW(path, 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON))
            icon = info.hIcon;
    }
    if (!picture && !icon)
        icon = ImageList_GetIcon(dialog->Images, entry->Icon, ILD_TRANSPARENT);
    int slot = add_large(dialog, picture, icon);
    if (picture)
        DeleteObject(picture);
    if (icon)
        DestroyIcon(icon);
    if (slot < 0)
        return 0;
    dialog->LargeSlots[entry->Icon] = slot + 1;
    return slot;
}

static BOOL holds_picture(const FD_ENTRY *entry)
{
    static const PCWSTR kinds[] = {L".png", L".jpg", L".jpeg", L".jpe", L".jfif", L".bmp", L".dib", L".gif", L".tif",
                                   L".tiff", L".ico", L".webp"};
    LPCWSTR extension = PathFindExtensionW(entry->Name);
    for (SIZE_T i = 0; !entry->Folder && i < RTL_NUMBER_OF(kinds); i++)
        if (!_wcsicmp(extension, kinds[i]))
            return TRUE;
    return FALSE;
}

/*
 * in the icon views a picture file shows what it holds. the pictures are read one at a time between the messages of the
 * dialog, so a folder of photographs opens at once and fills in.
 */
static void next_thumbnail(FILEDLG *dialog)
{
    int rows = (int)SendMessageW(dialog->List, LVM_GETITEMCOUNT, 0, 0);
    while ((int)dialog->NextThumbnail < rows && g_views[dialog->View].Size) {
        int row = (int)dialog->NextThumbnail++;
        LVITEMW item;
        memset(&item, 0, sizeof(item));
        item.mask = LVIF_PARAM;
        item.iItem = row;
        if (!SendMessageW(dialog->List, LVM_GETITEMW, 0, (LPARAM)&item) || (UINT)item.lParam >= dialog->EntryCount)
            continue;
        const FD_ENTRY *entry = &dialog->Entries[item.lParam];
        WCHAR path[MAX_PATH];
        if (!holds_picture(entry) || !entry_path(dialog, entry, path))
            continue;
        HBITMAP picture = FdcReadPicture(path, dialog->LargeSize);
        if (!picture)
            continue;
        int slot = add_large(dialog, picture, nullptr);
        DeleteObject(picture);
        if (slot >= 0) {
            item.mask = LVIF_IMAGE;
            item.iImage = slot;
            SendMessageW(dialog->List, LVM_SETITEMW, 0, (LPARAM)&item);
        }
        return;
    }
    KillTimer(dialog->Hwnd, TIMER_THUMBNAILS);
}

/* the arrow of the column the list is sorted by. */
static void mark_sort(FILEDLG *dialog)
{
    HWND header = (HWND)SendMessageW(dialog->List, LVM_GETHEADER, 0, 0);
    for (int i = 0; header && i < 4; i++) {
        HDITEMW item;
        memset(&item, 0, sizeof(item));
        item.mask = HDI_FORMAT;
        if (!SendMessageW(header, HDM_GETITEMW, i, (LPARAM)&item))
            continue;
        item.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if (i == dialog->SortColumn)
            item.fmt |= dialog->SortDescending ? HDF_SORTDOWN : HDF_SORTUP;
        SendMessageW(header, HDM_SETITEMW, i, (LPARAM)&item);
    }
}

static void list_fill(FILEDLG *dialog)
{
    UINT count = dialog->EntryCount;
    UINT *index = nullptr, *scratch = nullptr;
    BOOL large = g_views[dialog->View].Size != 0;
    KillTimer(dialog->Hwnd, TIMER_THUMBNAILS);
    SendMessageW(dialog->List, WM_SETREDRAW, FALSE, 0);
    SendMessageW(dialog->List, LVM_DELETEALLITEMS, 0, 0);
    if (count) {
        index = HeapAlloc(GetProcessHeap(), 0, count * 2 * sizeof(UINT));
        if (index) {
            scratch = index + count;
            for (UINT i = 0; i < count; i++)
                index[i] = i;
            sort_indices(dialog, index, scratch, count);
        }
    }
    SendMessageW(dialog->List, LVM_SETITEMCOUNT, count, 0);
    int row = 0;
    for (UINT i = 0; i < count && index; i++) {
        const FD_ENTRY *entry = &dialog->Entries[index[i]];
        LPCWSTR shown = entry->Label[0] ? entry->Label : entry->Name;
        /* the search box keeps the entries whose name holds what was typed. */
        if (dialog->Find[0] && !StrStrIW(entry->Name, dialog->Find) && !StrStrIW(shown, dialog->Find))
            continue;
        WCHAR text[80];
        LVITEMW item;
        memset(&item, 0, sizeof(item));
        item.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
        item.iItem = row;
        item.pszText = (LPWSTR)shown;
        item.iImage = large ? large_icon(dialog, entry) : entry->Icon;
        item.lParam = (LPARAM)index[i];
        if (entry->Attributes & FILE_ATTRIBUTE_HIDDEN) {
            item.mask |= LVIF_STATE;
            item.stateMask = item.state = LVIS_CUT;
        }
        SendMessageW(dialog->List, LVM_INSERTITEMW, 0, (LPARAM)&item);
        item.mask = LVIF_TEXT;
        item.iItem = row++;
        if (!entry->Drive) {
            format_date(&entry->Time, text, 80);
            item.iSubItem = 1;
            item.pszText = text;
            SendMessageW(dialog->List, LVM_SETITEMW, 0, (LPARAM)&item);
        }
        item.iSubItem = 2;
        item.pszText = (LPWSTR)type_name(entry);
        SendMessageW(dialog->List, LVM_SETITEMW, 0, (LPARAM)&item);
        if (!entry->Folder) {
            format_size(entry->Size, text);
            item.iSubItem = 3;
            item.pszText = text;
            SendMessageW(dialog->List, LVM_SETITEMW, 0, (LPARAM)&item);
        } else if (entry->Drive && entry->Size) {
            StrFormatByteSizeW((LONGLONG)entry->Size, text, 80);
            item.iSubItem = 3;
            item.pszText = text;
            SendMessageW(dialog->List, LVM_SETITEMW, 0, (LPARAM)&item);
        }
    }
    fd_free(index);
    mark_sort(dialog);
    SendMessageW(dialog->List, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(dialog->List, nullptr, TRUE);
    if (large) {
        dialog->NextThumbnail = 0;
        SetTimer(dialog->Hwnd, TIMER_THUMBNAILS, 15, nullptr);
    }
}

static const FD_ENTRY *row_entry(FILEDLG *dialog, int row)
{
    LVITEMW item;
    memset(&item, 0, sizeof(item));
    item.mask = LVIF_PARAM;
    item.iItem = row;
    if (!SendMessageW(dialog->List, LVM_GETITEMW, 0, (LPARAM)&item) || (UINT)item.lParam >= dialog->EntryCount)
        return nullptr;
    return &dialog->Entries[item.lParam];
}

static int selected_count(FILEDLG *dialog)
{
    return (int)SendMessageW(dialog->List, LVM_GETSELECTEDCOUNT, 0, 0);
}

/* the selected entries, in list order. */
static UINT selected_entries(FILEDLG *dialog, const FD_ENTRY **entries, UINT max)
{
    UINT n = 0;
    int row = -1;
    while (n < max && (row = (int)SendMessageW(dialog->List, LVM_GETNEXTITEM, row, LVNI_SELECTED)) >= 0) {
        const FD_ENTRY *entry = row_entry(dialog, row);
        if (entry)
            entries[n++] = entry;
    }
    return n;
}

UINT FdGetSelection(FILEDLG *dialog, LPWSTR **paths)
{
    *paths = nullptr;
    if (!dialog->List)
        return 0;
    UINT count = (UINT)selected_count(dialog);
    if (!count)
        return 0;
    const FD_ENTRY **entries = HeapAlloc(GetProcessHeap(), 0, count * sizeof(*entries));
    LPWSTR *list = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof(LPWSTR));
    if (!entries || !list) {
        fd_free(entries);
        fd_free(list);
        return 0;
    }
    UINT n = selected_entries(dialog, entries, count), made = 0;
    for (UINT i = 0; i < n; i++) {
        WCHAR path[MAX_PATH];
        if (entry_path(dialog, entries[i], path) && SUCCEEDED(FdDuplicate(path, &list[made])))
            made++;
    }
    fd_free(entries);
    if (!made) {
        fd_free(list);
        return 0;
    }
    *paths = list;
    return made;
}

/* where a dialog starts: the folder it was told, the last one a dialog ended in, the default, then documents. */
static BOOL starting_folder(FILEDLG *dialog, LPWSTR path)
{
    path[0] = 0;
    if (dialog->InitialFolder[0] && PathIsDirectoryW(dialog->InitialFolder))
        wcscpy(path, dialog->InitialFolder);
    else if (g_last_folder[0] && PathIsDirectoryW(g_last_folder))
        wcscpy(path, g_last_folder);
    else if (dialog->DefaultFolder[0] && PathIsDirectoryW(dialog->DefaultFolder))
        wcscpy(path, dialog->DefaultFolder);
    else
        known_path(&FOLDERID_Documents, path);
    return path[0] != 0;
}

BOOL FdGetFolder(FILEDLG *dialog, LPWSTR path)
{
    if (dialog->Showing) {
        if (dialog->AtComputer)
            return FALSE;
        wcscpy(path, dialog->Folder);
        return TRUE;
    }
    return starting_folder(dialog, path);
}

/* ------------------------------------------------------------------ icons */

/*
 * tree and list icons are drawn here as 16 by 16 palette pictures, since imageres on a machine without Windows'
 * own artwork has none for folders and files.
 */
static const char g_art[ICON_COUNT][16][17] = {
    /* folder. */
    {
        "................",
        "................",
        ".ooooo..........",
        ".oyyyyoooooooo..",
        ".oyyyyyyyyyyyyo.",
        ".oyyyyyyyyyyyyo.",
        ".oYYYYYYYYYYYYo.",
        ".oYYYYYYYYYYYYo.",
        ".oYYYYYYYYYYYYo.",
        ".oYYYYYYYYYYYYo.",
        ".oYYYYYYYYYYYYo.",
        ".oYYYYYYYYYYYYo.",
        ".oYYYYYYYYYYYYo.",
        ".oooooooooooooo.",
        "................",
        "................",
    },
    /* file. */
    {
        "................",
        "...kkkkkkk......",
        "...kwwwwwkk.....",
        "...kwwwwwkwk....",
        "...kwwwwwkkkk...",
        "...kwwwwwwwwk...",
        "...kwccccccwk...",
        "...kwwwwwwwwk...",
        "...kwggggggwk...",
        "...kwwwwwwwwk...",
        "...kwggggggwk...",
        "...kwwwwwwwwk...",
        "...kwggggggwk...",
        "...kwwwwwwwwk...",
        "...kkkkkkkkkk...",
        "................",
    },
    /* drive. */
    {
        "................",
        "................",
        "................",
        "................",
        "..kkkkkkkkkkkk..",
        ".kllllllllllllk.",
        ".kllllllllllllk.",
        ".kggggggggggggk.",
        ".kGGGGGGGGGGGGk.",
        ".kGGGGGGGGGnGGk.",
        ".kGGGGGGGGGGGGk.",
        "..kkkkkkkkkkkk..",
        "................",
        "................",
        "................",
        "................",
    },
    /* computer. */
    {
        "................",
        "..kkkkkkkkkkkk..",
        ".kllllllllllllk.",
        ".klbbbbbbbbbblk.",
        ".klbcccccccbblk.",
        ".klbcccccccbblk.",
        ".klbbbbbbbbbblk.",
        ".klbbbbbbbbbblk.",
        ".kllllllllllllk.",
        "..kkkkkkkkkkkk..",
        ".......kk.......",
        "......kllk......",
        "....kkkkkkkk....",
        "....kllllllk....",
        ".....kkkkkk.....",
        "................",
    },
    /* desktop. */
    {
        "................",
        "................",
        ".kkkkkkkkkkkkkk.",
        ".kBBBBBBBBBBBBk.",
        ".kBccccBBBBBBBk.",
        ".kBccccBBBBBBBk.",
        ".kBBBBBBBBBBBBk.",
        ".kBBBBBBBBBBBBk.",
        ".kBBBBBBBBBBBBk.",
        ".kBBBBBBBBBBBBk.",
        ".kBBBBBBBBBBBBk.",
        ".kkkkkkkkkkkkkk.",
        ".....kllllk.....",
        "....kkkkkkkk....",
        "................",
        "................",
    },
    /* documents. */
    {
        "................",
        "................",
        ".ooooo..........",
        ".oyyyyoooooooo..",
        ".oyyyyyyyyyyyyo.",
        ".oyyyyyyyyyyyyo.",
        ".oYYYYYYYYYYYYo.",
        ".oYYYYkkkkkkkYo.",
        ".oYYYYkwwwwwkYo.",
        ".oYYYYkwcccwkYo.",
        ".oYYYYkwwwwwkYo.",
        ".oYYYYkwcccwkYo.",
        ".oYYYYkwwwwwkYo.",
        ".oooookwcccwkoo.",
        "......kkkkkkk...",
        "................",
    },
    /* downloads. */
    {
        "................",
        "................",
        ".ooooo..........",
        ".oyyyyoooooooo..",
        ".oyyyyyyyyyyyyo.",
        ".oyyyyyyyyyyyyo.",
        ".oYYYYYYYYYYYYo.",
        ".oYYYYYYYnnYYYo.",
        ".oYYYYYYYnnYYYo.",
        ".oYYYYYYYnnYYYo.",
        ".oYYYYYnnnnnnYo.",
        ".oYYYYYYnnnnYYo.",
        ".oYYYYYYYnnYYYo.",
        ".oooooooooooooo.",
        "................",
        "................",
    },
    /* pictures. */
    {
        "................",
        "................",
        ".ooooo..........",
        ".oyyyyoooooooo..",
        ".oyyyyyyyyyyyyo.",
        ".oyyyyyyyyyyyyo.",
        ".oYYYYYYYYYYYYo.",
        ".oYYYYkkkkkkkko.",
        ".oYYYYkcccaacko.",
        ".oYYYYkccaaacko.",
        ".oYYYYkccccccko.",
        ".oYYYYknnccncko.",
        ".oYYYYknnnnnnko.",
        ".oooookkkkkkkko.",
        "................",
        "................",
    },
    /* music. */
    {
        "................",
        "................",
        ".ooooo..........",
        ".oyyyyoooooooo..",
        ".oyyyyyyyyyyyyo.",
        ".oyyyyyyyyyyyyo.",
        ".oYYYYYYYYYYYYo.",
        ".oYYYYYYYppppYo.",
        ".oYYYYYYYpYYpYo.",
        ".oYYYYYYYpYYpYo.",
        ".oYYYYYYYpYYpYo.",
        ".oYYYYYppppYpYo.",
        ".oYYYYppppYYppo.",
        ".ooooooppoooopo.",
        "................",
        "................",
    },
    /* videos. */
    {
        "................",
        "................",
        ".ooooo..........",
        ".oyyyyoooooooo..",
        ".oyyyyyyyyyyyyo.",
        ".oyyyyyyyyyyyyo.",
        ".oYYYYYYYYYYYYo.",
        ".oYYYYkkkkkkkko.",
        ".oYYYYkwkkkkwko.",
        ".oYYYYkkkkkkkko.",
        ".oYYYYkkYnnYkko.",
        ".oYYYYkkkkkkkko.",
        ".oYYYYkwkkkkwko.",
        ".oooookkkkkkkko.",
        "................",
        "................",
    },

};

static DWORD art_color(char c)
{
    switch (c) {
    case 'o':
        return 0xFFC69A1A;
    case 'y':
        return 0xFFFFE699;
    case 'Y':
        return 0xFFF7C948;
    case 'w':
        return 0xFFFFFFFF;
    case 'k':
        return 0xFF5A5A5A;
    case 'l':
        return 0xFFE6E6E6;
    case 'g':
        return 0xFFB4B4B4;
    case 'G':
        return 0xFF7A7A7A;
    case 'b':
        return 0xFF4A90D9;
    case 'B':
        return 0xFF1F5FA8;
    case 'c':
        return 0xFF8EC5F5;
    case 'n':
        return 0xFF3DA143;
    case 'r':
        return 0xFFD64545;
    case 'p':
        return 0xFF8A5CC2;
    case 'a':
        return 0xFFF2994A;
    }
    return 0;
}

/* each pixel of the picture is repeated to fill the size asked for. */
static HICON icon_from_art(const char rows[16][17], int size)
{
    int scale = size / 16 ? size / 16 : 1;
    int actual = 16 * scale;
    DWORD *pixels = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)actual * actual * sizeof(DWORD));
    int stride = (actual + 15) / 16;
    WORD *mask = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)stride * actual * sizeof(WORD));
    HICON icon = nullptr;
    if (pixels && mask) {
        for (int y = 0; y < actual; y++) {
            for (int x = 0; x < actual; x++) {
                DWORD color = art_color(rows[y / scale][x / scale]);
                pixels[y * actual + x] = color;
                if (!color) {
                    WORD bit = (WORD)(0x8000 >> (x & 15));
                    WORD *word = &mask[y * stride + x / 16];
                    *word |= (WORD)((bit >> 8) | (bit << 8));
                }
            }
        }
        ICONINFO info;
        memset(&info, 0, sizeof(info));
        info.fIcon = TRUE;
        info.hbmMask = CreateBitmap(actual, actual, 1, 1, mask);
        info.hbmColor = CreateBitmap(actual, actual, 1, 32, pixels);
        if (info.hbmMask && info.hbmColor)
            icon = CreateIconIndirect(&info);
        if (info.hbmMask)
            DeleteObject(info.hbmMask);
        if (info.hbmColor)
            DeleteObject(info.hbmColor);
    }
    fd_free(pixels);
    fd_free(mask);
    return icon;
}

/*
 * the slot in the dialog's images of the shell's icon for a path, added the first time. a path by attributes needs
 * no file, and a drive's type is asked of the drive. the art drawn here stands in when the shell has none.
 */
static int shell_icon(FILEDLG *dialog, LPCWSTR path, DWORD attributes, BOOL by_attributes, int fallback)
{
    if (!dialog->Images)
        return fallback;
    UINT flags = SHGFI_SMALLICON | (by_attributes ? SHGFI_USEFILEATTRIBUTES : 0);
    SHFILEINFOW info;
    memset(&info, 0, sizeof(info));
    if (!SHGetFileInfoW(path, attributes, &info, sizeof(info), flags | SHGFI_SYSICONINDEX))
        return fallback;
    int key = info.iIcon;
    for (int i = 0; i < dialog->ShellCount; i++)
        if (dialog->ShellKeys[i] == key)
            return dialog->ShellSlots[i];
    if (dialog->ShellCount == (int)(sizeof(dialog->ShellKeys) / sizeof(dialog->ShellKeys[0])))
        return fallback;
    memset(&info, 0, sizeof(info));
    if (!SHGetFileInfoW(path, attributes, &info, sizeof(info), flags | SHGFI_ICON) || !info.hIcon)
        return fallback;
    int slot = ImageList_ReplaceIcon(dialog->Images, -1, info.hIcon);
    DestroyIcon(info.hIcon);
    if (slot < 0)
        return fallback;
    dialog->ShellKeys[dialog->ShellCount] = key;
    dialog->ShellSlots[dialog->ShellCount++] = slot;
    return slot;
}

static void load_images(FILEDLG *dialog)
{
    int size = GetSystemMetrics(SM_CXSMICON);
    if (size < 16)
        size = 16;
    size = size / 16 * 16;
    dialog->Images = ImageList_Create(size, size, ILC_COLOR32 | ILC_MASK, ICON_COUNT, 4);
    if (!dialog->Images)
        return;
    for (int i = 0; i < ICON_COUNT; i++) {
        HICON icon = icon_from_art(g_art[i], size);
        ImageList_ReplaceIcon(dialog->Images, -1, icon);
        if (icon)
            DestroyIcon(icon);
    }
}

/* ------------------------------------------------------------------ folder tree */

static HTREEITEM tree_add(FILEDLG *dialog, HTREEITEM parent, LPCWSTR text, int icon, int kind, LPCWSTR path,
                          BOOL children)
{
    FD_NODE *node = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*node));
    if (!node)
        return nullptr;
    node->Kind = kind;
    if (path)
        lstrcpynW(node->Path, path, MAX_PATH);
    TVINSERTSTRUCTW insert;
    memset(&insert, 0, sizeof(insert));
    insert.hParent = parent;
    insert.hInsertAfter = TVI_LAST;
    insert.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_PARAM | TVIF_CHILDREN;
    insert.item.pszText = (LPWSTR)text;
    insert.item.iImage = insert.item.iSelectedImage = icon;
    insert.item.lParam = (LPARAM)node;
    insert.item.cChildren = children ? 1 : 0;
    HTREEITEM item = (HTREEITEM)SendMessageW(dialog->Tree, TVM_INSERTITEMW, 0, (LPARAM)&insert);
    if (!item)
        fd_free(node);
    return item;
}

static FD_NODE *tree_node(FILEDLG *dialog, HTREEITEM item)
{
    TVITEMW tv;
    memset(&tv, 0, sizeof(tv));
    tv.mask = TVIF_PARAM;
    tv.hItem = item;
    if (!SendMessageW(dialog->Tree, TVM_GETITEMW, 0, (LPARAM)&tv))
        return nullptr;
    return (FD_NODE *)tv.lParam;
}

static int icon_for_known(const GUID *id)
{
    if (IsEqualGUID(id, &FOLDERID_Desktop))
        return ICON_DESKTOP;
    if (IsEqualGUID(id, &FOLDERID_Downloads))
        return ICON_DOWNLOADS;
    if (IsEqualGUID(id, &FOLDERID_Documents))
        return ICON_DOCUMENTS;
    if (IsEqualGUID(id, &FOLDERID_Pictures))
        return ICON_PICTURES;
    if (IsEqualGUID(id, &FOLDERID_Music))
        return ICON_MUSIC;
    if (IsEqualGUID(id, &FOLDERID_Videos))
        return ICON_VIDEOS;
    return ICON_FOLDER;
}

/* the sorted subfolder names of a path. */
typedef struct _NAMES {
    WCHAR (*Names)[MAX_PATH];
    UINT Count, Capacity;
} NAMES;

static void names_sort(WCHAR (*names)[MAX_PATH], UINT count)
{
    /* binary insertion by shifting is enough for one level of folders. */
    for (UINT i = 1; i < count; i++) {
        WCHAR key[MAX_PATH];
        wcscpy(key, names[i]);
        UINT j = i;
        while (j > 0 && StrCmpLogicalW(names[j - 1], key) > 0) {
            wcscpy(names[j], names[j - 1]);
            j--;
        }
        wcscpy(names[j], key);
    }
}

static BOOL names_subfolders(FILEDLG *dialog, LPCWSTR path, NAMES *names)
{
    names->Names = nullptr;
    names->Count = names->Capacity = 0;
    WCHAR pattern[MAX_PATH];
    if (wcslen(path) + 3 >= MAX_PATH)
        return FALSE;
    wcscpy(pattern, path);
    PathAddBackslashW(pattern);
    wcscat(pattern, L"*");
    WIN32_FIND_DATAW find;
    HANDLE handle = FindFirstFileExW(pattern, FindExInfoBasic, &find, FindExSearchLimitToDirectories, nullptr,
                                     FIND_FIRST_EX_LARGE_FETCH);
    if (handle == INVALID_HANDLE_VALUE)
        return FALSE;
    do {
        if (!(find.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !wcscmp(find.cFileName, L".") ||
            !wcscmp(find.cFileName, L".."))
            continue;
        if (!item_shown(dialog, find.dwFileAttributes))
            continue;
        if (names->Count == names->Capacity) {
            UINT grown = names->Capacity ? names->Capacity * 2 : 32;
            void *memory = names->Names ? HeapReAlloc(GetProcessHeap(), 0, names->Names, grown * sizeof(*names->Names))
                                        : HeapAlloc(GetProcessHeap(), 0, grown * sizeof(*names->Names));
            if (!memory)
                break;
            names->Names = memory;
            names->Capacity = grown;
        }
        lstrcpynW(names->Names[names->Count++], find.cFileName, MAX_PATH);
    } while (FindNextFileW(handle, &find));
    FindClose(handle);
    names_sort(names->Names, names->Count);
    return TRUE;
}

static void tree_fill(FILEDLG *dialog, HTREEITEM item)
{
    FD_NODE *node = tree_node(dialog, item);
    if (!node || node->Filled)
        return;
    node->Filled = TRUE;
    if (node->Kind == 0)
        return;
    if (node->Kind == 1) {
        DWORD drives = GetLogicalDrives();
        for (int i = 0; i < 26; i++) {
            if (!(drives & (1u << i)))
                continue;
            WCHAR root[4] = {(WCHAR)(L'A' + i), L':', L'\\', 0};
            WCHAR label[32] = L"", text[64];
            UINT type = GetDriveTypeW(root);
            if (type != DRIVE_REMOVABLE && type != DRIVE_CDROM)
                GetVolumeInformationW(root, label, 32, nullptr, nullptr, nullptr, nullptr, 0);
            wsprintfW(text, L"%s (%c:)", label[0] ? label : (type == DRIVE_CDROM ? L"CD Drive" : L"Local Disk"),
                      (WCHAR)(L'A' + i));
            tree_add(dialog, item, text, shell_icon(dialog, root, FILE_ATTRIBUTE_DIRECTORY, FALSE, ICON_DRIVE), 2, root,
                     TRUE);
        }
        return;
    }
    NAMES names;
    WCHAR path[MAX_PATH];
    if (names_subfolders(dialog, node->Path, &names)) {
        for (UINT i = 0; i < names.Count; i++) {
            wcscpy(path, node->Path);
            PathAddBackslashW(path);
            if (wcslen(path) + wcslen(names.Names[i]) >= MAX_PATH)
                continue;
            wcscat(path, names.Names[i]);
            tree_add(dialog, item, names.Names[i], shell_icon(dialog, path, FILE_ATTRIBUTE_DIRECTORY, TRUE, ICON_FOLDER), 2,
                     path, TRUE);
        }
        fd_free(names.Names);
    }
    /* a folder with no subfolders loses its expander. */
    if (!SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)item)) {
        TVITEMW tv;
        memset(&tv, 0, sizeof(tv));
        tv.mask = TVIF_CHILDREN;
        tv.hItem = item;
        tv.cChildren = 0;
        SendMessageW(dialog->Tree, TVM_SETITEMW, 0, (LPARAM)&tv);
    }
}

static void tree_build(FILEDLG *dialog)
{
    static const struct {
        const GUID *Id;
        LPCWSTR Name;
    } quick[] = {
        {&FOLDERID_Desktop, L"Desktop"},   {&FOLDERID_Downloads, L"Downloads"}, {&FOLDERID_Documents, L"Documents"},
        {&FOLDERID_Pictures, L"Pictures"}, {&FOLDERID_Music, L"Music"},         {&FOLDERID_Videos, L"Videos"},
    };
    SendMessageW(dialog->Tree, TVM_SETIMAGELIST, TVSIL_NORMAL, (LPARAM)dialog->Images);
    SendMessageW(dialog->Tree, TVM_SETINDENT, 14, 0);
    HTREEITEM heading = tree_add(dialog, TVI_ROOT, L"Quick access", ICON_FOLDER, 0, nullptr, TRUE);
    WCHAR path[MAX_PATH];
    for (int i = 0; heading && i < 6; i++) {
        if (!known_path(quick[i].Id, path))
            continue;
        HTREEITEM item = tree_add(dialog, heading, quick[i].Name, icon_for_known(quick[i].Id), 2, path, TRUE);
        (void)item;
    }
    for (UINT i = 0; heading && i < dialog->PlaceCount; i++) {
        if (!PathIsDirectoryW(dialog->Places[i]))
            continue;
        LPCWSTR name = PathFindFileNameW(dialog->Places[i]);
        tree_add(dialog, heading, name, ICON_FOLDER, 2, dialog->Places[i], TRUE);
    }
    if (heading) {
        FD_NODE *node = tree_node(dialog, heading);
        if (node)
            node->Filled = TRUE;
        SendMessageW(dialog->Tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)heading);
    }
    HTREEITEM computer = tree_add(dialog, TVI_ROOT, L"This PC", ICON_COMPUTER, 1, nullptr, TRUE);
    (void)computer;
}

static HTREEITEM tree_child_named(FILEDLG *dialog, HTREEITEM parent, LPCWSTR name)
{
    for (HTREEITEM child = (HTREEITEM)SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)parent); child;
         child = (HTREEITEM)SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)child)) {
        FD_NODE *node = tree_node(dialog, child);
        if (!node || !node->Path[0])
            continue;
        LPCWSTR last = PathFindFileNameW(node->Path);
        if (!_wcsicmp(last, name) || (node->Path[1] == L':' && !node->Path[3] && !_wcsnicmp(node->Path, name, 2)))
            return child;
    }
    return nullptr;
}

/* selects the shown folder in the tree, expanding the way to it. */
static void tree_select_path(FILEDLG *dialog, LPCWSTR path)
{
    dialog->Syncing = TRUE;
    HTREEITEM target = nullptr;
    if (!path || !path[0]) {
        for (HTREEITEM root = (HTREEITEM)SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_ROOT, 0); root;
             root = (HTREEITEM)SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)root)) {
            FD_NODE *node = tree_node(dialog, root);
            if (node && node->Kind == 1)
                target = root;
        }
    } else {
        /* a quick access folder. */
        HTREEITEM root = (HTREEITEM)SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_ROOT, 0);
        for (HTREEITEM child = root ? (HTREEITEM)SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)root)
                                    : nullptr;
             child && !target; child = (HTREEITEM)SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)child)) {
            FD_NODE *node = tree_node(dialog, child);
            if (node && !_wcsicmp(node->Path, path))
                target = child;
        }
        if (!target) {
            HTREEITEM computer = nullptr;
            for (HTREEITEM r = root; r; r = (HTREEITEM)SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)r)) {
                FD_NODE *node = tree_node(dialog, r);
                if (node && node->Kind == 1)
                    computer = r;
            }
            if (computer) {
                tree_fill(dialog, computer);
                WCHAR copy[MAX_PATH];
                lstrcpynW(copy, path, MAX_PATH);
                HTREEITEM at = computer;
                WCHAR *p = copy;
                while (*p && at) {
                    WCHAR *end = p;
                    while (*end && *end != L'\\')
                        end++;
                    WCHAR saved = *end;
                    *end = 0;
                    if (end > p) {
                        FD_NODE *node = tree_node(dialog, at);
                        if (node && !node->Filled)
                            tree_fill(dialog, at);
                        HTREEITEM next = tree_child_named(dialog, at, p);
                        if (!next)
                            break;
                        at = next;
                    }
                    *end = saved;
                    p = saved ? end + 1 : end;
                }
                if (at != computer)
                    target = at;
                else if (path[1] != L':')
                    target = computer;
            }
        }
    }
    if (target) {
        SendMessageW(dialog->Tree, TVM_SELECTITEM, TVGN_CARET, (LPARAM)target);
        SendMessageW(dialog->Tree, TVM_ENSUREVISIBLE, 0, (LPARAM)target);
    }
    dialog->Syncing = FALSE;
}

/* ------------------------------------------------------------------ user messages */

static int fd_message(FILEDLG *dialog, LPCWSTR text, UINT flags)
{
    WCHAR title[128] = L"";
    if (dialog->Hwnd)
        GetWindowTextW(dialog->Hwnd, title, 128);
    return MessageBoxW(dialog->Hwnd, text, title[0] ? title : (dialog->Save ? L"Save As" : L"Open"), flags);
}

static void message_with_name(FILEDLG *dialog, LPCWSTR name, LPCWSTR text)
{
    WCHAR full[MAX_PATH + 160];
    wsprintfW(full, L"%s\n%s", name, text);
    fd_message(dialog, full, MB_OK | MB_ICONWARNING);
}

/* ------------------------------------------------------------------ navigation */

static void update_buttons(FILEDLG *dialog)
{
    EnableWindow(dialog->Back, dialog->HistoryPos > 0);
    EnableWindow(dialog->Forward, dialog->HistoryPos + 1 < dialog->HistoryCount);
    EnableWindow(dialog->Recent, dialog->HistoryCount > 1);
    EnableWindow(dialog->Up, !dialog->AtComputer);
    EnableWindow(dialog->NewFolder, !dialog->AtComputer);
}

/* the name a drive has in the tree, the list and the address bar. */
static void drive_text(WCHAR letter, LPWSTR text)
{
    WCHAR root[4] = {letter, L':', L'\\', 0}, label[40] = L"";
    UINT type = GetDriveTypeW(root);
    if (type != DRIVE_REMOVABLE && type != DRIVE_CDROM)
        GetVolumeInformationW(root, label, 32, nullptr, nullptr, nullptr, nullptr, 0);
    LPCWSTR kind = type == DRIVE_CDROM ? L"CD Drive" : type == DRIVE_REMOVABLE ? L"Removable Disk"
                 : type == DRIVE_REMOTE ? L"Network Drive" : L"Local Disk";
    wsprintfW(text, L"%s (%c:)", label[0] ? label : kind, letter);
}

/* the address bar shows the way to the folder: the computer, the drive or the share, then each folder. */
static void update_address(FILEDLG *dialog)
{
    UINT capacity = MAX_PATH / 2 + 4, count = 0;
    FDC_PLACE *places = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, capacity * sizeof(*places));
    if (!places)
        return;
    int icon = ICON_COMPUTER;
    wcscpy(places[count++].Label, L"This PC");
    if (!dialog->AtComputer) {
        WCHAR root[MAX_PATH], built[MAX_PATH];
        wcscpy(root, dialog->Folder);
        PathStripToRootW(root);
        if (root[0] && root[1] == L':') {
            drive_text(root[0], places[count].Label);
        } else {
            wcscpy(places[0].Label, L"Network");
            wcscpy(places[count].Label, root);
            PathRemoveBackslashW(places[count].Label);
        }
        wcscpy(places[count++].Path, root);
        wcscpy(built, root);
        LPCWSTR rest = dialog->Folder + wcslen(root);
        while (*rest == L'\\')
            rest++;
        while (*rest && count < capacity) {
            LPCWSTR end = wcschr(rest, L'\\');
            SIZE_T length = end ? (SIZE_T)(end - rest) : wcslen(rest);
            PathAddBackslashW(built);
            if (wcslen(built) + length >= MAX_PATH)
                break;
            SIZE_T end_of_built = wcslen(built);
            memcpy(built + end_of_built, rest, length * sizeof(WCHAR));
            built[end_of_built + length] = 0;
            lstrcpynW(places[count].Label, rest, (int)length + 1);
            wcscpy(places[count++].Path, built);
            rest += length;
            while (*rest == L'\\')
                rest++;
        }
        icon = shell_icon(dialog, dialog->Folder, FILE_ATTRIBUTE_DIRECTORY, !PathIsRootW(dialog->Folder), ICON_FOLDER);
    }
    fd_free(dialog->Crumbs);
    dialog->Crumbs = places;
    dialog->CrumbCount = count;
    FdcAddressSet(dialog->Address, dialog->AtComputer ? L"This PC" : dialog->Folder, places, count, dialog->Images, icon);
    WCHAR cue[MAX_PATH + 16];
    wsprintfW(cue, L"Search %s", places[count - 1].Label);
    FdcSearchCue(dialog->Search, cue);
}

static void history_push(FILEDLG *dialog, LPCWSTR where)
{
    if (dialog->HistoryPos + 1 < dialog->HistoryCount) {
        for (int i = dialog->HistoryPos + 1; i < dialog->HistoryCount; i++)
            fd_free(dialog->History[i]);
        dialog->HistoryCount = dialog->HistoryPos + 1;
    }
    if (dialog->HistoryCount && !_wcsicmp(dialog->History[dialog->HistoryCount - 1], where))
        return;
    if (dialog->HistoryCount == MAX_HISTORY) {
        fd_free(dialog->History[0]);
        memmove(dialog->History, dialog->History + 1, (MAX_HISTORY - 1) * sizeof(LPWSTR));
        dialog->HistoryCount--;
    }
    if (SUCCEEDED(FdDuplicate(where, &dialog->History[dialog->HistoryCount]))) {
        dialog->HistoryCount++;
        dialog->HistoryPos = dialog->HistoryCount - 1;
    }
}

/*
 * a folder picked in the list goes from the name box once the folder shown changes or nothing is picked anymore, else
 * accepting would name it under itself. a typed name and the name of an open or save dialog stay.
 */
static void forget_name_from_list(FILEDLG *dialog)
{
    if (!dialog->NameFromList)
        return;
    dialog->NameFromList = FALSE;
    dialog->SyncingName = TRUE;
    SetWindowTextW(dialog->NameEdit, L"");
    dialog->SyncingName = FALSE;
}

/* shows a folder, "" for the drives. FALSE when it cannot be shown. */
static BOOL navigate(FILEDLG *dialog, LPCWSTR where, BOOL record, BOOL sync_tree)
{
    WCHAR full[MAX_PATH];
    BOOL computer = !where || !where[0];
    if (!computer) {
        DWORD n = GetFullPathNameW(where, MAX_PATH, full, nullptr);
        if (!n || n >= MAX_PATH || !PathIsDirectoryW(full))
            return FALSE;
        /* a root keeps its separator, any other folder loses it. */
        if (!PathIsRootW(full))
            PathRemoveBackslashW(full);
        if (dialog->Events.FolderChanging && !dialog->Events.FolderChanging(dialog, dialog->Context, full))
            return FALSE;
    }
    dialog->Navigating = TRUE;
    forget_name_from_list(dialog);
    dialog->AtComputer = computer;
    if (computer)
        dialog->Folder[0] = 0;
    else
        wcscpy(dialog->Folder, full);
    dialog->Wildcard[0] = 0;
    /* a search is of one folder. */
    if (dialog->Find[0]) {
        dialog->Find[0] = 0;
        dialog->Busy++;
        SetWindowTextW(dialog->Search, L"");
        dialog->Busy--;
    }
    read_entries(dialog);
    list_fill(dialog);
    update_address(dialog);
    if (record)
        history_push(dialog, computer ? L"" : dialog->Folder);
    update_buttons(dialog);
    if (sync_tree)
        tree_select_path(dialog, computer ? nullptr : dialog->Folder);
    if (!computer)
        wcscpy(g_last_folder, dialog->Folder);
    dialog->Navigating = FALSE;
    if (dialog->Events.FolderChange)
        dialog->Events.FolderChange(dialog, dialog->Context);
    look_for_close(dialog);
    return TRUE;
}

static void go_up(FILEDLG *dialog)
{
    if (dialog->AtComputer)
        return;
    WCHAR parent[MAX_PATH];
    wcscpy(parent, dialog->Folder);
    if (PathIsRootW(parent)) {
        navigate(dialog, L"", TRUE, TRUE);
        return;
    }
    PathRemoveFileSpecW(parent);
    if (!parent[0])
        return;
    navigate(dialog, parent, TRUE, TRUE);
}

static void go_back(FILEDLG *dialog)
{
    if (dialog->HistoryPos <= 0)
        return;
    int target = dialog->HistoryPos - 1;
    if (navigate(dialog, dialog->History[target], FALSE, TRUE))
        dialog->HistoryPos = target;
    update_buttons(dialog);
}

static void go_forward(FILEDLG *dialog)
{
    if (dialog->HistoryPos + 1 >= dialog->HistoryCount)
        return;
    int target = dialog->HistoryPos + 1;
    if (navigate(dialog, dialog->History[target], FALSE, TRUE))
        dialog->HistoryPos = target;
    update_buttons(dialog);
}

static void refresh(FILEDLG *dialog)
{
    read_entries(dialog);
    list_fill(dialog);
}

/* ------------------------------------------------------------------ what was typed */

/* the file name box, trimmed. */
static void name_text(FILEDLG *dialog, WCHAR *text, int chars)
{
    text[0] = 0;
    GetWindowTextW(dialog->NameEdit, text, chars);
    WCHAR *start = text;
    while (*start == L' ')
        start++;
    if (start != text)
        memmove(text, start, (wcslen(start) + 1) * sizeof(WCHAR));
    int length = lstrlenW(text);
    while (length > 0 && text[length - 1] == L' ')
        text[--length] = 0;
}

static void name_from_selection(FILEDLG *dialog)
{
    if (dialog->Navigating || dialog->SyncingName)
        return;
    int count = selected_count(dialog);
    if (!count) {
        forget_name_from_list(dialog);
        return;
    }
    const FD_ENTRY *entries[64];
    UINT n = selected_entries(dialog, entries, 64);
    WCHAR text[MAX_PATH * 2];
    text[0] = 0;
    BOOL folders = (dialog->Options & FOS_PICKFOLDERS) != 0;
    UINT used = 0;
    for (UINT i = 0; i < n; i++) {
        if (entries[i]->Folder != folders || entries[i]->Drive)
            continue;
        used++;
    }
    if (!used) {
        forget_name_from_list(dialog);
        return;
    }
    for (UINT i = 0; i < n; i++) {
        if (entries[i]->Folder != folders || entries[i]->Drive)
            continue;
        if (used == 1) {
            wcscpy(text, entries[i]->Name);
            break;
        }
        if (wcslen(text) + wcslen(entries[i]->Name) + 4 >= RTL_NUMBER_OF(text))
            break;
        wcscat(text, text[0] ? L" \"" : L"\"");
        wcscat(text, entries[i]->Name);
        wcscat(text, L"\"");
    }
    dialog->SyncingName = TRUE;
    SetWindowTextW(dialog->NameEdit, text);
    dialog->SyncingName = FALSE;
    dialog->NameFromList = folders;
}

/* absolute as typed, otherwise relative to the folder shown. */
static BOOL resolve_name(FILEDLG *dialog, LPCWSTR text, WCHAR *full)
{
    WCHAR joined[MAX_PATH * 2];
    BOOL drive = ((text[0] >= L'A' && text[0] <= L'Z') || (text[0] >= L'a' && text[0] <= L'z')) && text[1] == L':';
    if ((drive && text[2] == L'\\') || (text[0] == L'\\' && text[1] == L'\\')) {
        lstrcpynW(joined, text, RTL_NUMBER_OF(joined));
    } else if (drive) {
        return FALSE;
    } else if (dialog->AtComputer) {
        return FALSE;
    } else if (text[0] == L'\\') {
        if (dialog->Folder[1] != L':')
            return FALSE;
        wsprintfW(joined, L"%c:%s", dialog->Folder[0], text);
    } else {
        if (wcslen(dialog->Folder) + wcslen(text) + 2 >= RTL_NUMBER_OF(joined))
            return FALSE;
        wcscpy(joined, dialog->Folder);
        PathAddBackslashW(joined);
        wcscat(joined, text);
    }
    DWORD n = GetFullPathNameW(joined, MAX_PATH, full, nullptr);
    return n && n < MAX_PATH;
}

static BOOL valid_name(LPCWSTR text)
{
    for (LPCWSTR p = text; *p; p++)
        if (*p == L'<' || *p == L'>' || *p == L'|' || *p == L'"' || *p < 0x20)
            return FALSE;
    return TRUE;
}

/* whether a pattern list such as "*.txt;*.log" has one for the extension, which includes its dot. */
static BOOL patterns_have_extension(LPCWSTR patterns, LPCWSTR extension)
{
    if (!patterns || !extension[0] || !extension[1])
        return FALSE;
    SIZE_T length = wcslen(extension + 1);
    for (LPCWSTR p = patterns; *p;) {
        LPCWSTR end = wcschr(p, L';');
        SIZE_T n = end ? (SIZE_T)(end - p) : wcslen(p);
        if (n == length + 2 && p[0] == L'*' && p[1] == L'.' && !_wcsnicmp(p + 2, extension + 1, length))
            return TRUE;
        p = end ? end + 1 : p + n;
    }
    return FALSE;
}

/* the extension for a name typed without one: the default, replaced by the file type's when the type does not list it. */
static BOOL extension_to_add(FILEDLG *dialog, WCHAR *extension, UINT chars)
{
    if (!dialog->DefaultExt || !dialog->DefaultExt[0])
        return FALSE;
    lstrcpynW(extension, dialog->DefaultExt, chars);
    if (!dialog->TypeCount || dialog->TypeIndex < 1 || dialog->TypeIndex > dialog->TypeCount)
        return TRUE;
    LPCWSTR spec = dialog->TypeSpecs[dialog->TypeIndex - 1];
    WCHAR dotted[40] = L".";
    lstrcpynW(dotted + 1, dialog->DefaultExt, RTL_NUMBER_OF(dotted) - 1);
    if (patterns_have_extension(spec, dotted))
        return TRUE;
    WCHAR first[32];
    LPCWSTR dot = wcschr(spec, L'.');
    if (dot) {
        UINT n = 0;
        for (LPCWSTR p = dot + 1; *p && *p != L';' && n + 1 < RTL_NUMBER_OF(first); p++)
            first[n++] = *p;
        first[n] = 0;
        if (n && !wcschr(first, L'*') && !wcschr(first, L'?'))
            lstrcpynW(extension, first, chars);
    }
    return TRUE;
}

/* a known extension means leaving the default off was not the user's slip. */
static BOOL known_extension(const FILEDLG *dialog, LPCWSTR extension, LPCWSTR default_extension)
{
    if (!extension[0])
        return FALSE;
    if (default_extension && !_wcsicmp(extension + 1, default_extension))
        return TRUE;
    if (dialog->Options & FOS_STRICTFILETYPES)
        return dialog->TypeCount && patterns_have_extension(current_spec(dialog), extension);
    if (!wcscmp(current_spec(dialog), L"*.*"))
        return TRUE;
    /* an extension with a registry key is a known file type. */
    HKEY key;
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, extension, 0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegCloseKey(key);
        return TRUE;
    }
    for (UINT i = 0; i < dialog->TypeCount; i++)
        if (patterns_have_extension(dialog->TypeSpecs[i], extension))
            return TRUE;
    return FALSE;
}

/*
 * a name typed for saving gets the default extension unless its own is known. a name that exists as typed or is
 * quoted is left alone, unless the file types are strict, which also puts the extension on a name of another type.
 */
static void add_extension(FILEDLG *dialog, WCHAR *path, BOOL exists, BOOL quoted)
{
    WCHAR extension[32];
    if (!extension_to_add(dialog, extension, 32))
        return;
    BOOL strict = (dialog->Options & FOS_STRICTFILETYPES) != 0;
    if (!strict && (exists || quoted))
        return;
    LPCWSTR dot = PathFindExtensionW(PathFindFileNameW(path));
    if (known_extension(dialog, dot, extension))
        return;
    SIZE_T length = wcslen(path);
    if (length + wcslen(extension) + 2 >= MAX_PATH)
        return;
    if (dot[0] == L'.' && !dot[1])
        path[length - 1] = 0;
    wcscat(path, L".");
    wcscat(path, extension);
}

static BOOL add_result(FILEDLG *dialog, LPCWSTR path)
{
    LPWSTR *grown = dialog->Results ? HeapReAlloc(GetProcessHeap(), 0, dialog->Results,
                                                  (dialog->ResultCount + 1) * sizeof(LPWSTR))
                                    : HeapAlloc(GetProcessHeap(), 0, sizeof(LPWSTR));
    if (!grown)
        return FALSE;
    dialog->Results = grown;
    if (FAILED(FdDuplicate(path, &grown[dialog->ResultCount])))
        return FALSE;
    dialog->ResultCount++;
    return TRUE;
}

/* the names in the file name box: one, or several in quotes. */
static UINT split_names(LPWSTR text, LPWSTR *names, UINT max)
{
    UINT n = 0;
    if (text[0] != L'"') {
        names[n++] = text;
        return n;
    }
    WCHAR *p = text;
    while (*p && n < max) {
        while (*p == L' ')
            p++;
        if (*p != L'"')
            break;
        names[n++] = ++p;
        while (*p && *p != L'"')
            p++;
        if (*p)
            *p++ = 0;
    }
    return n;
}

/* turns the name box and the selection into results, or says why not. TRUE when the dialog may end. */
static BOOL accept(FILEDLG *dialog)
{
    WCHAR text[MAX_PATH * 4];
    LPWSTR names[64];
    UINT name_count = 0;
    BOOL pick_folders = (dialog->Options & FOS_PICKFOLDERS) != 0;
    name_text(dialog, text, RTL_NUMBER_OF(text));
    free_results(dialog);

    if (!text[0]) {
        const FD_ENTRY *entries[64];
        UINT n = selected_entries(dialog, entries, 64);
        if (!n) {
            if (pick_folders && !dialog->AtComputer)
                return add_result(dialog, dialog->Folder);
            MessageBeep(MB_ICONASTERISK);
            return FALSE;
        }
        if (!pick_folders && n == 1 && entries[0]->Folder) {
            WCHAR path[MAX_PATH];
            if (entry_path(dialog, entries[0], path))
                navigate(dialog, path, TRUE, TRUE);
            return FALSE;
        }
        for (UINT i = 0; i < n; i++) {
            WCHAR path[MAX_PATH];
            if (entries[i]->Folder != pick_folders || entries[i]->Drive || !entry_path(dialog, entries[i], path))
                continue;
            if (!add_result(dialog, path))
                return FALSE;
        }
        if (!dialog->ResultCount)
            return FALSE;
    } else {
        name_count = split_names(text, names, 64);
        if (!name_count)
            return FALSE;
        if (name_count > 1 && !(dialog->Options & FOS_ALLOWMULTISELECT)) {
            message_with_name(dialog, text, L"Only one file can be chosen.");
            return FALSE;
        }
        for (UINT i = 0; i < name_count; i++) {
            WCHAR full[MAX_PATH];
            LPCWSTR name = names[i];
            if (!name[0])
                continue;
            if (!valid_name(name)) {
                message_with_name(dialog, name, L"The file name is not valid.\nCheck the name and try again.");
                free_results(dialog);
                return FALSE;
            }
            if (has_wildcard(name)) {
                if (name_count > 1 || PathIsDirectoryW(name)) {
                    message_with_name(dialog, name, L"The file name is not valid.\nCheck the name and try again.");
                    return FALSE;
                }
                lstrcpynW(dialog->Wildcard, name, MAX_PATH);
                refresh(dialog);
                return FALSE;
            }
            if (!resolve_name(dialog, name, full)) {
                message_with_name(dialog, name, L"The path does not exist.\nCheck the path and try again.");
                free_results(dialog);
                return FALSE;
            }
            BOOL folder = FALSE, exists = fd_path_exists(full, &folder);
            if (exists && folder) {
                if (pick_folders) {
                    add_result(dialog, full);
                    continue;
                }
                if (name_count == 1) {
                    if (navigate(dialog, full, TRUE, TRUE)) {
                        dialog->SyncingName = TRUE;
                        SetWindowTextW(dialog->NameEdit, L"");
                        dialog->SyncingName = FALSE;
                    }
                    return FALSE;
                }
                message_with_name(dialog, name, L"This is a folder.\nChoose a file and try again.");
                free_results(dialog);
                return FALSE;
            }
            if (pick_folders) {
                message_with_name(dialog, name, L"The folder does not exist.\nCheck the name and try again.");
                free_results(dialog);
                return FALSE;
            }
            if (dialog->Save) {
                add_extension(dialog, full, exists, text[0] == L'"');
                exists = fd_path_exists(full, &folder);
                if (exists && folder) {
                    if (navigate(dialog, full, TRUE, TRUE))
                        SetWindowTextW(dialog->NameEdit, L"");
                    return FALSE;
                }
            } else if (!exists && dialog->DefaultExt && dialog->DefaultExt[0]) {
                WCHAR with[MAX_PATH];
                if (wcslen(full) + wcslen(dialog->DefaultExt) + 2 < MAX_PATH) {
                    wcscpy(with, full);
                    wcscat(with, L".");
                    wcscat(with, dialog->DefaultExt);
                    if (fd_path_exists(with, &folder) && !folder) {
                        wcscpy(full, with);
                        exists = TRUE;
                    }
                }
            }
            WCHAR parent[MAX_PATH];
            wcscpy(parent, full);
            PathRemoveFileSpecW(parent);
            if (!exists || (dialog->Save && (dialog->Options & FOS_PATHMUSTEXIST))) {
                if ((dialog->Options & FOS_PATHMUSTEXIST) && parent[0] && !PathIsDirectoryW(parent) &&
                    !PathIsRootW(parent)) {
                    message_with_name(dialog, full, L"The path does not exist.\nCheck the path and try again.");
                    free_results(dialog);
                    return FALSE;
                }
            }
            if (!exists && !dialog->Save) {
                if (dialog->Options & FOS_CREATEPROMPT) {
                    WCHAR ask[MAX_PATH + 100];
                    wsprintfW(ask, L"%s does not exist.\nDo you want to create a new file?", full);
                    if (fd_message(dialog, ask, MB_YESNO | MB_ICONQUESTION) != IDYES) {
                        free_results(dialog);
                        return FALSE;
                    }
                } else if (dialog->Options & FOS_FILEMUSTEXIST) {
                    message_with_name(dialog, PathFindFileNameW(full), L"File not found.\nCheck the file name and try again.");
                    free_results(dialog);
                    return FALSE;
                }
            }
            if (exists && dialog->Save && (dialog->Options & FOS_OVERWRITEPROMPT)) {
                int answer = FDEOR_DEFAULT;
                if (dialog->Events.Overwrite)
                    answer = dialog->Events.Overwrite(dialog, dialog->Context, full);
                if (answer == FDEOR_REFUSE) {
                    free_results(dialog);
                    return FALSE;
                }
                if (answer == FDEOR_DEFAULT) {
                    WCHAR ask[MAX_PATH + 100];
                    wsprintfW(ask, L"%s already exists.\nDo you want to replace it?", PathFindFileNameW(full));
                    if (fd_message(dialog, ask, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
                        free_results(dialog);
                        return FALSE;
                    }
                }
            }
            if (!add_result(dialog, full)) {
                free_results(dialog);
                return FALSE;
            }
        }
        if (!dialog->ResultCount)
            return FALSE;
    }
    if (dialog->Events.FileOk && !dialog->Events.FileOk(dialog, dialog->Context)) {
        free_results(dialog);
        return FALSE;
    }
    return TRUE;
}

/* ------------------------------------------------------------------ owner controls */

static FD_CONTROL *find_control(FILEDLG *dialog, DWORD id)
{
    for (FD_CONTROL *c = dialog->Controls; c; c = c->Next)
        if (c->Id == id)
            return c;
    return nullptr;
}

static int control_command_id(FILEDLG *dialog, const FD_CONTROL *control)
{
    int n = 0;
    for (FD_CONTROL *c = dialog->Controls; c; c = c->Next, n++)
        if (c == control)
            return IDC_CUSTOM_BASE + n * 64;
    return 0;
}

static struct _FD_ITEM *find_item(FD_CONTROL *control, DWORD item)
{
    for (struct _FD_ITEM *i = control->Items; i; i = i->Next)
        if (i->Id == item)
            return i;
    return nullptr;
}

static void set_font(FILEDLG *dialog, HWND window)
{
    if (window && dialog->Font)
        SendMessageW(window, WM_SETFONT, (WPARAM)dialog->Font, FALSE);
}

static HWND make_child(FILEDLG *dialog, LPCWSTR class_name, LPCWSTR text, DWORD style, DWORD ex_style, int id)
{
    HWND window = CreateWindowExW(ex_style, class_name, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, dialog->Hwnd,
                                  (HMENU)(INT_PTR)id, nullptr, nullptr);
    set_font(dialog, window);
    return window;
}

/* creates the windows of one owner control, if the dialog is up. */
static void create_control_windows(FILEDLG *dialog, FD_CONTROL *control)
{
    if (!dialog->Hwnd || control->Window || control->Label)
        return;
    int id = control_command_id(dialog, control);
    switch (control->Kind) {
    case FDC_TEXT:
        control->Window = make_child(dialog, L"Static", control->Text ? control->Text : L"", SS_LEFT | SS_NOPREFIX, 0, id);
        break;
    case FDC_CHECK:
        control->Window = make_child(dialog, L"Button", control->Text ? control->Text : L"",
                                     BS_AUTOCHECKBOX | WS_TABSTOP, 0, id);
        SendMessageW(control->Window, BM_SETCHECK, control->Checked ? BST_CHECKED : BST_UNCHECKED, 0);
        break;
    case FDC_BUTTON:
    case FDC_MENU:
        control->Window = make_child(dialog, L"Button", control->Text ? control->Text : L"",
                                     BS_PUSHBUTTON | WS_TABSTOP, 0, id);
        break;
    case FDC_OPENDROP:
        break;
    case FDC_COMBO:
        control->Label = make_child(dialog, L"Static", control->Text ? control->Text : L"", SS_LEFT | SS_NOPREFIX, 0, -1);
        control->Window = make_child(dialog, L"ComboBox", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0, id);
        for (struct _FD_ITEM *item = control->Items; item; item = item->Next) {
            int at = (int)SendMessageW(control->Window, CB_ADDSTRING, 0, (LPARAM)(item->Text ? item->Text : L""));
            SendMessageW(control->Window, CB_SETITEMDATA, at, item->Id);
            if (control->HasSelection && item->Id == control->Selected)
                SendMessageW(control->Window, CB_SETCURSEL, at, 0);
        }
        break;
    case FDC_RADIO: {
        int n = 0;
        control->Label = make_child(dialog, L"Static", control->Text ? control->Text : L"", SS_LEFT | SS_NOPREFIX, 0, -1);
        for (struct _FD_ITEM *item = control->Items; item; item = item->Next, n++) {
            item->Window = make_child(dialog, L"Button", item->Text ? item->Text : L"",
                                      BS_AUTORADIOBUTTON | WS_TABSTOP | (n ? 0 : WS_GROUP), 0, id + 1 + n);
            if (control->HasSelection && item->Id == control->Selected)
                SendMessageW(item->Window, BM_SETCHECK, BST_CHECKED, 0);
        }
        break;
    }
    case FDC_EDIT:
        control->Label = make_child(dialog, L"Static", control->Text ? control->Text : L"", SS_LEFT | SS_NOPREFIX, 0, -1);
        control->Window = make_child(dialog, L"Edit", control->Content ? control->Content : L"",
                                     ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, id);
        break;
    case FDC_SEPARATOR:
        control->Window = make_child(dialog, L"Static", L"", SS_ETCHEDHORZ, 0, id);
        break;
    case FDC_GROUP:
        control->Window = make_child(dialog, L"Static", control->Text ? control->Text : L"", SS_LEFT | SS_NOPREFIX, 0, id);
        break;
    }
    if (control->State == 0 && control->Kind != FDC_SEPARATOR && control->Kind != FDC_GROUP && control->Kind != FDC_TEXT)
        control->State = CDCS_ENABLEDVISIBLE;
}

static void apply_control_state(FD_CONTROL *control)
{
    BOOL visible = (control->State & CDCS_VISIBLE) != 0, enabled = (control->State & CDCS_ENABLED) != 0;
    HWND windows[3] = {control->Window, control->Label, nullptr};
    for (int i = 0; i < 2; i++) {
        if (!windows[i])
            continue;
        ShowWindow(windows[i], visible ? SW_SHOWNA : SW_HIDE);
        EnableWindow(windows[i], enabled);
    }
    for (struct _FD_ITEM *item = control->Items; control->Kind == FDC_RADIO && item; item = item->Next) {
        if (!item->Window)
            continue;
        ShowWindow(item->Window, visible && (item->State & CDCS_VISIBLE) ? SW_SHOWNA : SW_HIDE);
        EnableWindow(item->Window, enabled && (item->State & CDCS_ENABLED));
    }
}

/*
 * what the customize calls answer, measured on windows 11: a control that is not there is E_INVALIDARG, as is an item
 * that is not; an identifier or a single thing used twice is E_UNEXPECTED; items asked of a control that holds none are
 * E_NOINTERFACE; the check and edit calls on another kind of control are E_NOTIMPL.
 */
static BOOL holds_items(const FD_CONTROL *control)
{
    return control->Kind == FDC_COMBO || control->Kind == FDC_RADIO || control->Kind == FDC_MENU ||
           control->Kind == FDC_OPENDROP;
}

static HRESULT item_holder(FILEDLG *dialog, DWORD id, FD_CONTROL **control)
{
    *control = find_control(dialog, id);
    if (!*control)
        return E_INVALIDARG;
    return holds_items(*control) ? S_OK : E_NOINTERFACE;
}

HRESULT FdAddControl(FILEDLG *dialog, FD_CONTROL_KIND kind, DWORD id, LPCWSTR text)
{
    if (find_control(dialog, id) || (kind == FDC_GROUP && dialog->GroupOpen) ||
        (kind == FDC_OPENDROP && dialog->HasOpenDrop))
        return E_UNEXPECTED;
    FD_CONTROL *control = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*control));
    if (!control)
        return E_OUTOFMEMORY;
    control->Kind = kind;
    control->Id = id;
    control->State = CDCS_ENABLEDVISIBLE;
    if (text && FAILED(FdDuplicate(text, kind == FDC_EDIT ? &control->Content : &control->Text))) {
        fd_free(control);
        return E_OUTOFMEMORY;
    }
    if (kind == FDC_GROUP)
        dialog->GroupOpen = TRUE;
    if (kind == FDC_OPENDROP)
        dialog->HasOpenDrop = TRUE;
    FD_CONTROL **tail = &dialog->Controls;
    while (*tail)
        tail = &(*tail)->Next;
    *tail = control;
    if (dialog->Hwnd) {
        create_control_windows(dialog, control);
        apply_control_state(control);
        SendMessageW(dialog->Hwnd, WM_SIZE, SIZE_RESTORED, 0);
    }
    return S_OK;
}

HRESULT FdEndGroup(FILEDLG *dialog)
{
    if (!dialog->GroupOpen)
        return E_UNEXPECTED;
    dialog->GroupOpen = FALSE;
    return S_OK;
}

/* one control may stand beside the buttons, which this dialog does not do: it stays in the column. */
HRESULT FdMakeProminent(FILEDLG *dialog, DWORD id)
{
    FD_CONTROL *control = find_control(dialog, id);
    if (!control)
        return E_INVALIDARG;
    if (dialog->HasProminent)
        return E_UNEXPECTED;
    dialog->HasProminent = control->Prominent = TRUE;
    return S_OK;
}

HRESULT FdAddControlItem(FILEDLG *dialog, DWORD id, DWORD item_id, LPCWSTR text)
{
    FD_CONTROL *control;
    HRESULT hr = item_holder(dialog, id, &control);
    if (FAILED(hr))
        return hr;
    if (find_item(control, item_id))
        return E_INVALIDARG;
    struct _FD_ITEM *item = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*item));
    if (!item)
        return E_OUTOFMEMORY;
    item->Id = item_id;
    item->State = CDCS_ENABLEDVISIBLE;
    if (text && FAILED(FdDuplicate(text, &item->Text))) {
        fd_free(item);
        return E_OUTOFMEMORY;
    }
    struct _FD_ITEM **tail = &control->Items;
    while (*tail)
        tail = &(*tail)->Next;
    *tail = item;
    if (dialog->Hwnd && control->Window && control->Kind == FDC_COMBO) {
        int at = (int)SendMessageW(control->Window, CB_ADDSTRING, 0, (LPARAM)(text ? text : L""));
        SendMessageW(control->Window, CB_SETITEMDATA, at, item_id);
    }
    if (dialog->Hwnd && control->Kind == FDC_RADIO) {
        int n = 0, id_base = control_command_id(dialog, control);
        for (struct _FD_ITEM *i = control->Items; i; i = i->Next)
            n++;
        item->Window = make_child(dialog, L"Button", text ? text : L"", BS_AUTORADIOBUTTON | WS_TABSTOP | (n == 1 ? WS_GROUP : 0),
                                  0, id_base + n);
        SendMessageW(dialog->Hwnd, WM_SIZE, SIZE_RESTORED, 0);
    }
    return S_OK;
}

static int combo_row(FD_CONTROL *control, DWORD item_id)
{
    int count = control->Window ? (int)SendMessageW(control->Window, CB_GETCOUNT, 0, 0) : 0;
    for (int i = 0; i < count; i++)
        if ((DWORD)SendMessageW(control->Window, CB_GETITEMDATA, i, 0) == item_id)
            return i;
    return -1;
}

HRESULT FdRemoveControlItem(FILEDLG *dialog, DWORD id, DWORD item_id)
{
    FD_CONTROL *control;
    HRESULT hr = item_holder(dialog, id, &control);
    if (FAILED(hr))
        return hr;
    struct _FD_ITEM **p = &control->Items;
    while (*p && (*p)->Id != item_id)
        p = &(*p)->Next;
    struct _FD_ITEM *item = *p;
    if (!item)
        return E_INVALIDARG;
    *p = item->Next;
    if (control->Kind == FDC_COMBO && combo_row(control, item_id) >= 0)
        SendMessageW(control->Window, CB_DELETESTRING, combo_row(control, item_id), 0);
    if (control->HasSelection && control->Selected == item_id)
        control->HasSelection = FALSE;
    if (item->Window)
        DestroyWindow(item->Window);
    fd_free(item->Text);
    fd_free(item);
    if (dialog->Hwnd)
        SendMessageW(dialog->Hwnd, WM_SIZE, SIZE_RESTORED, 0);
    return S_OK;
}

/* the items of a combo box keep the text they were added with, windows has no such call for them. */
HRESULT FdSetControlItemText(FILEDLG *dialog, DWORD id, DWORD item_id, LPCWSTR text)
{
    FD_CONTROL *control;
    HRESULT hr = item_holder(dialog, id, &control);
    if (FAILED(hr))
        return hr;
    if (control->Kind == FDC_COMBO)
        return E_NOTIMPL;
    struct _FD_ITEM *item = find_item(control, item_id);
    if (!item || !text)
        return E_INVALIDARG;
    hr = set_text(&item->Text, text);
    if (item->Window)
        SetWindowTextW(item->Window, text);
    return hr;
}

HRESULT FdGetControlItemState(FILEDLG *dialog, DWORD id, DWORD item_id, int *state)
{
    FD_CONTROL *control;
    HRESULT hr = item_holder(dialog, id, &control);
    if (FAILED(hr))
        return hr;
    struct _FD_ITEM *item = find_item(control, item_id);
    if (!item)
        return E_INVALIDARG;
    *state = item->State;
    return S_OK;
}

HRESULT FdSetControlItemState(FILEDLG *dialog, DWORD id, DWORD item_id, int state)
{
    FD_CONTROL *control;
    HRESULT hr = item_holder(dialog, id, &control);
    if (FAILED(hr))
        return hr;
    struct _FD_ITEM *item = find_item(control, item_id);
    if (!item)
        return E_INVALIDARG;
    item->State = state;
    apply_control_state(control);
    if (dialog->Hwnd)
        SendMessageW(dialog->Hwnd, WM_SIZE, SIZE_RESTORED, 0);
    return S_OK;
}

HRESULT FdSetControlLabel(FILEDLG *dialog, DWORD id, LPCWSTR text)
{
    FD_CONTROL *control = find_control(dialog, id);
    if (!control || !text)
        return E_INVALIDARG;
    if (control->Kind == FDC_OPENDROP)
        return E_NOTIMPL;
    HRESULT hr = set_text(&control->Text, text);
    if (control->Kind == FDC_COMBO || control->Kind == FDC_RADIO || control->Kind == FDC_EDIT) {
        if (control->Label)
            SetWindowTextW(control->Label, text);
    } else if (control->Window && control->Kind != FDC_SEPARATOR) {
        SetWindowTextW(control->Window, text);
    }
    if (dialog->Hwnd)
        SendMessageW(dialog->Hwnd, WM_SIZE, SIZE_RESTORED, 0);
    return hr;
}

HRESULT FdSetEditText(FILEDLG *dialog, DWORD id, LPCWSTR text)
{
    FD_CONTROL *control = find_control(dialog, id);
    if (!control || !text)
        return E_INVALIDARG;
    if (control->Kind != FDC_EDIT)
        return E_NOTIMPL;
    HRESULT hr = set_text(&control->Content, text);
    if (control->Window)
        SetWindowTextW(control->Window, text);
    return hr;
}

HRESULT FdGetControlText(FILEDLG *dialog, DWORD id, LPWSTR *text)
{
    FD_CONTROL *control = find_control(dialog, id);
    if (!control)
        return E_INVALIDARG;
    if (control->Kind != FDC_EDIT)
        return E_NOTIMPL;
    *text = nullptr;
    if (control->Window) {
        int length = GetWindowTextLengthW(control->Window);
        WCHAR *buffer = HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)length + 1) * sizeof(WCHAR));
        if (!buffer)
            return E_OUTOFMEMORY;
        GetWindowTextW(control->Window, buffer, length + 1);
        *text = buffer;
        return S_OK;
    }
    return FdDuplicate(control->Content ? control->Content : L"", text);
}

HRESULT FdSetControlState(FILEDLG *dialog, DWORD id, int state)
{
    FD_CONTROL *control = find_control(dialog, id);
    if (!control)
        return E_INVALIDARG;
    if (control->Kind == FDC_OPENDROP)
        return E_NOTIMPL;
    control->State = state;
    apply_control_state(control);
    if (dialog->Hwnd)
        SendMessageW(dialog->Hwnd, WM_SIZE, SIZE_RESTORED, 0);
    return S_OK;
}

HRESULT FdGetControlState(FILEDLG *dialog, DWORD id, int *state)
{
    FD_CONTROL *control = find_control(dialog, id);
    if (!control)
        return E_INVALIDARG;
    if (control->Kind == FDC_OPENDROP)
        return E_NOTIMPL;
    *state = control->State;
    return S_OK;
}

HRESULT FdSetControlChecked(FILEDLG *dialog, DWORD id, BOOL checked)
{
    FD_CONTROL *control = find_control(dialog, id);
    if (!control)
        return E_INVALIDARG;
    if (control->Kind != FDC_CHECK)
        return E_NOTIMPL;
    control->Checked = checked;
    if (control->Window)
        SendMessageW(control->Window, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
    return S_OK;
}

HRESULT FdGetControlChecked(FILEDLG *dialog, DWORD id, BOOL *checked)
{
    FD_CONTROL *control = find_control(dialog, id);
    if (!control)
        return E_INVALIDARG;
    if (control->Kind != FDC_CHECK)
        return E_NOTIMPL;
    if (control->Window)
        control->Checked = SendMessageW(control->Window, BM_GETCHECK, 0, 0) == BST_CHECKED;
    *checked = control->Checked;
    return S_OK;
}

/* a menu and the drop down of the Open button have no selected item. */
HRESULT FdSetControlSelection(FILEDLG *dialog, DWORD id, DWORD item_id)
{
    FD_CONTROL *control;
    HRESULT hr = item_holder(dialog, id, &control);
    if (FAILED(hr))
        return hr;
    if (control->Kind != FDC_COMBO && control->Kind != FDC_RADIO)
        return E_NOTIMPL;
    if (!find_item(control, item_id))
        return E_INVALIDARG;
    control->Selected = item_id;
    control->HasSelection = TRUE;
    if (control->Kind == FDC_COMBO && combo_row(control, item_id) >= 0)
        SendMessageW(control->Window, CB_SETCURSEL, combo_row(control, item_id), 0);
    if (control->Kind == FDC_RADIO)
        for (struct _FD_ITEM *item = control->Items; item; item = item->Next)
            if (item->Window)
                SendMessageW(item->Window, BM_SETCHECK, item->Id == item_id ? BST_CHECKED : BST_UNCHECKED, 0);
    return S_OK;
}

/*
 * nothing is selected until the program or the user selects, and then the call fails and leaves the answer alone. the
 * drop down of the Open button answers its first item, the one the button does.
 */
HRESULT FdGetControlSelection(FILEDLG *dialog, DWORD id, DWORD *item_id)
{
    FD_CONTROL *control;
    HRESULT hr = item_holder(dialog, id, &control);
    if (FAILED(hr))
        return hr;
    if (control->Kind == FDC_OPENDROP && control->Items) {
        *item_id = control->Items->Id;
        return S_OK;
    }
    if (control->Kind != FDC_COMBO && control->Kind != FDC_RADIO)
        return control->Kind == FDC_OPENDROP ? E_FAIL : E_NOTIMPL;
    if (control->Kind == FDC_COMBO && control->Window) {
        int at = (int)SendMessageW(control->Window, CB_GETCURSEL, 0, 0);
        if (at != CB_ERR) {
            control->Selected = (DWORD)SendMessageW(control->Window, CB_GETITEMDATA, at, 0);
            control->HasSelection = TRUE;
        }
    }
    if (control->Kind == FDC_RADIO)
        for (struct _FD_ITEM *item = control->Items; item; item = item->Next)
            if (item->Window && SendMessageW(item->Window, BM_GETCHECK, 0, 0) == BST_CHECKED) {
                control->Selected = item->Id;
                control->HasSelection = TRUE;
            }
    if (!control->HasSelection)
        return E_FAIL;
    *item_id = control->Selected;
    return S_OK;
}

/* owner controls in a column above the file name, as tall as they need. */
static int place_controls(FILEDLG *dialog, int x, int y, int width, BOOL move)
{
    int row = MulDiv(14, dialog->UnitY, 8), gap = MulDiv(2, dialog->UnitY, 8);
    int start = y, label_width = MulDiv(54, dialog->UnitX, 4);
    for (FD_CONTROL *c = dialog->Controls; c; c = c->Next) {
        if (!(c->State & CDCS_VISIBLE) || c->Kind == FDC_OPENDROP)
            continue;
        int height = row;
        switch (c->Kind) {
        case FDC_TEXT:
        case FDC_CHECK:
        case FDC_GROUP:
            if (move && c->Window)
                MoveWindow(c->Window, x, y, width, row, TRUE);
            break;
        case FDC_BUTTON:
        case FDC_MENU:
            if (move && c->Window)
                MoveWindow(c->Window, x, y, MulDiv(70, dialog->UnitX, 4), row, TRUE);
            break;
        case FDC_COMBO:
        case FDC_EDIT: {
            int lw = (c->Text && c->Text[0]) ? label_width : 0;
            if (move && c->Label)
                MoveWindow(c->Label, x, y + MulDiv(2, dialog->UnitY, 8), lw, row, TRUE);
            if (move && c->Window)
                MoveWindow(c->Window, x + lw, y, c->Kind == FDC_COMBO ? width - lw : width - lw, c->Kind == FDC_COMBO ? row * 8 : row, TRUE);
            break;
        }
        case FDC_RADIO: {
            int n = 0;
            for (struct _FD_ITEM *item = c->Items; item; item = item->Next) {
                if (!(item->State & CDCS_VISIBLE))
                    continue;
                if (move && item->Window)
                    MoveWindow(item->Window, x, y + n * row, width, row, TRUE);
                n++;
            }
            height = n ? n * row : row;
            break;
        }
        case FDC_SEPARATOR:
            height = MulDiv(4, dialog->UnitY, 8);
            if (move && c->Window)
                MoveWindow(c->Window, x, y, width, 2, TRUE);
            break;
        }
        y += height + gap;
    }
    return y - start;
}

/* ------------------------------------------------------------------ layout */

#define DX(n) MulDiv((n), dialog->UnitX, 4)
#define DY(n) MulDiv((n), dialog->UnitY, 8)
/* a length of the dialog of Windows 10 at 96 dpi, on this screen. */
#define P(n) MulDiv((n), dialog->Dpi, 96)

static int text_width(FILEDLG *dialog, LPCWSTR text)
{
    HDC dc = GetDC(dialog->Hwnd);
    HGDIOBJ old = dialog->Font ? SelectObject(dc, dialog->Font) : nullptr;
    RECT rect = {0, 0, 0, 0};
    DrawTextW(dc, text, -1, &rect, DT_CALCRECT | DT_SINGLELINE);
    if (old)
        SelectObject(dc, old);
    ReleaseDC(dialog->Hwnd, dc);
    return rect.right;
}

static int window_height(HWND window)
{
    RECT rect;
    GetWindowRect(window, &rect);
    return rect.bottom - rect.top;
}

/* the name column takes what the others leave. */
static void fit_columns(FILEDLG *dialog)
{
    RECT rect;
    if (dialog->View != VIEW_DETAILS)
        return;
    GetClientRect(dialog->List, &rect);
    int others = 0;
    for (int i = 1; i < 4; i++)
        others += (int)SendMessageW(dialog->List, LVM_GETCOLUMNWIDTH, i, 0);
    int width = rect.right - others - GetSystemMetrics(SM_CXVSCROLL);
    if (width < P(160))
        width = P(160);
    SendMessageW(dialog->List, LVM_SETCOLUMNWIDTH, 0, width);
}

/* the height of the band under the list: the name, the type, the controls of the owner and the buttons. */
static int band_height(FILEDLG *dialog)
{
    int combo = window_height(dialog->NameCombo), height = P(9) + combo;
    int custom = place_controls(dialog, 0, 0, 0, FALSE);
    if (dialog->ReadOnlyShown)
        custom += DY(14) + DY(2);
    if (dialog->Save && dialog->TypeCount)
        height += P(5) + combo;
    if (custom)
        height += P(6) + custom;
    return height + (dialog->Save ? P(14) : P(6)) + P(24) + P(13);
}

static void layout(FILEDLG *dialog)
{
    RECT client;
    if (!dialog->Hwnd || !dialog->Dpi)
        return;
    GetClientRect(dialog->Hwnd, &client);
    int w = client.right, h = client.bottom;
    if (w < 50 || h < 50)
        return;

    /* the arrows, the address and the search box. */
    MoveWindow(dialog->Back, P(7), P(5), P(25), P(26), TRUE);
    MoveWindow(dialog->Forward, P(33), P(5), P(25), P(26), TRUE);
    MoveWindow(dialog->Recent, P(61), P(5), P(21), P(26), TRUE);
    MoveWindow(dialog->Up, P(82), P(5), P(25), P(26), TRUE);
    int search_w = P(202);
    if (search_w > w / 3)
        search_w = w / 3;
    int search_x = w - P(13) - search_w;
    MoveWindow(dialog->Address, P(108), P(7), search_x - P(12) - P(108), P(22), TRUE);
    MoveWindow(dialog->Search, search_x, P(7), search_w, P(22), TRUE);

    /* the band at the bottom, which is all there is below the address while the folders are hidden. */
    int nav_h = P(37), band_h = band_height(dialog);
    int band_top = dialog->FoldersHidden ? nav_h : h - band_h;
    if (band_top < nav_h)
        band_top = nav_h;
    if (band_top != dialog->BandTop) {
        dialog->BandTop = band_top;
        InvalidateRect(dialog->Hwnd, nullptr, TRUE);
    }
    int combo = window_height(dialog->NameCombo), label_h = DY(8) + 2;
    int right = w - P(17), y = band_top + P(9);
    WCHAR text[128];
    GetWindowTextW(dialog->NameLabelWindow, text, 128);
    int label_w = text_width(dialog, text);
    int name_x;
    if (dialog->Save) {
        GetWindowTextW(dialog->TypeLabel, text, 128);
        if (dialog->TypeCount && text_width(dialog, text) > label_w)
            label_w = text_width(dialog, text);
        name_x = P(12) + label_w + P(6);
    } else {
        name_x = P(189);
        if (name_x < P(8) + label_w + P(6))
            name_x = P(8) + label_w + P(6);
    }
    if (name_x > w / 2)
        name_x = w / 2;
    int label_x = name_x - P(6) - label_w;
    if (label_x < 0)
        label_x = 0;
    int type_w = P(188), type_x = right - type_w;
    BOOL beside = !dialog->Save && dialog->TypeCount;
    MoveWindow(dialog->NameLabelWindow, label_x, y + (combo - label_h) / 2, name_x - P(6) - label_x, label_h, TRUE);
    MoveWindow(dialog->NameCombo, name_x, y, (beside ? type_x - P(12) : right) - name_x, combo * 12, TRUE);
    if (beside) {
        MoveWindow(dialog->TypeCombo, type_x, y, type_w, combo * 12, TRUE);
    } else if (dialog->TypeCount) {
        y += combo + P(5);
        MoveWindow(dialog->TypeLabel, label_x, y + (combo - label_h) / 2, name_x - P(6) - label_x, label_h, TRUE);
        MoveWindow(dialog->TypeCombo, name_x, y, right - name_x, combo * 12, TRUE);
    }
    ShowWindow(dialog->TypeLabel, dialog->Save && dialog->TypeCount ? SW_SHOWNA : SW_HIDE);
    y += combo + P(6);
    if (dialog->ReadOnlyShown) {
        MoveWindow(dialog->ReadOnlyBox, name_x, y, right - name_x, DY(14), TRUE);
        y += DY(14) + DY(2);
    }
    place_controls(dialog, name_x, y, right - name_x, TRUE);

    int button_w = P(86), button_y = band_top + band_h - P(13) - P(24);
    GetWindowTextW(dialog->OkButton, text, 128);
    if (text_width(dialog, text) + P(24) > button_w)
        button_w = text_width(dialog, text) + P(24);
    GetWindowTextW(dialog->CancelButton, text, 128);
    if (text_width(dialog, text) + P(24) > button_w)
        button_w = text_width(dialog, text) + P(24);
    int cancel_x = w - P(18) - button_w;
    MoveWindow(dialog->CancelButton, cancel_x, button_y, button_w, P(24), TRUE);
    MoveWindow(dialog->OkButton, cancel_x - P(14) - button_w, button_y, button_w, P(24), TRUE);
    if (dialog->HideFolders)
        MoveWindow(dialog->HideFolders, P(8), button_y, FdcButtonWidth(dialog->HideFolders), P(24), TRUE);

    /* the bar of the commands, the tree, the list and the preview. */
    BOOL folders = !dialog->FoldersHidden;
    ShowWindow(dialog->Bar, folders ? SW_SHOWNA : SW_HIDE);
    ShowWindow(dialog->Tree, folders && !dialog->TreeHidden ? SW_SHOWNA : SW_HIDE);
    ShowWindow(dialog->List, folders ? SW_SHOWNA : SW_HIDE);
    ShowWindow(dialog->Preview, folders && dialog->PreviewShown ? SW_SHOWNA : SW_HIDE);
    if (!folders)
        return;
    int bar_h = P(31);
    MoveWindow(dialog->Bar, 0, nav_h, w, bar_h, TRUE);
    int x = P(11);
    MoveWindow(dialog->Organize, x, P(4), FdcButtonWidth(dialog->Organize), P(22), TRUE);
    x += FdcButtonWidth(dialog->Organize) + P(17);
    MoveWindow(dialog->NewFolder, x, P(4), FdcButtonWidth(dialog->NewFolder), P(22), TRUE);
    x = w - P(12) - P(28);
    MoveWindow(dialog->PreviewButton, x, P(4), P(28), P(22), TRUE);
    x -= P(10) + P(17);
    MoveWindow(dialog->ViewMenu, x, P(4), P(17), P(22), TRUE);
    MoveWindow(dialog->ViewButton, x - P(28), P(4), P(28), P(22), TRUE);

    int top = nav_h + bar_h, height = band_top - top, gap = P(4);
    int tree_w = dialog->TreeHidden ? 0 : dialog->TreeWidth;
    if (tree_w > w - P(200))
        tree_w = w - P(200);
    if (!dialog->TreeHidden && tree_w < P(60))
        tree_w = P(60);
    int preview_w = dialog->PreviewShown ? dialog->PreviewWidth : 0;
    if (preview_w > w - tree_w - P(160))
        preview_w = w - tree_w - P(160);
    if (dialog->PreviewShown && preview_w < P(60))
        preview_w = P(60);
    if (!dialog->TreeHidden)
        MoveWindow(dialog->Tree, 0, top, tree_w, height, TRUE);
    int list_x = dialog->TreeHidden ? 0 : tree_w + gap;
    int list_right = dialog->PreviewShown ? w - preview_w - gap : w;
    MoveWindow(dialog->List, list_x, top, list_right - list_x, height, TRUE);
    if (dialog->PreviewShown)
        MoveWindow(dialog->Preview, w - preview_w, top, preview_w, height, TRUE);
    fit_columns(dialog);
}

/* which divider a point of the dialog is on: 1 the one after the tree, 2 the one before the preview. */
static int divider_at(FILEDLG *dialog, POINT point)
{
    RECT rect;
    if (dialog->FoldersHidden || point.y < P(68) || point.y >= dialog->BandTop)
        return 0;
    if (!dialog->TreeHidden && dialog->Tree) {
        GetWindowRect(dialog->Tree, &rect);
        MapWindowPoints(nullptr, dialog->Hwnd, (POINT *)&rect, 2);
        if (point.x >= rect.right && point.x < rect.right + P(4))
            return 1;
    }
    if (dialog->PreviewShown && dialog->Preview) {
        GetWindowRect(dialog->Preview, &rect);
        MapWindowPoints(nullptr, dialog->Hwnd, (POINT *)&rect, 2);
        if (point.x >= rect.left - P(4) && point.x < rect.left)
            return 2;
    }
    return 0;
}

/* ------------------------------------------------------------------ names edited in the list */

static int base_length(LPCWSTR name);
static void remember_selection(FILEDLG *dialog, WCHAR names[][MAX_PATH], UINT *count, UINT max);
static void restore_selection(FILEDLG *dialog, WCHAR names[][MAX_PATH], UINT count);

static int row_named(FILEDLG *dialog, LPCWSTR name)
{
    int rows = (int)SendMessageW(dialog->List, LVM_GETITEMCOUNT, 0, 0);
    for (int row = 0; row < rows; row++) {
        const FD_ENTRY *entry = row_entry(dialog, row);
        if (entry && !_wcsicmp(entry->Name, name))
            return row;
    }
    return -1;
}

static int select_named(FILEDLG *dialog, LPCWSTR name)
{
    int row = row_named(dialog, name);
    if (row < 0)
        return row;
    dialog->Busy++;
    LVITEMW item;
    memset(&item, 0, sizeof(item));
    item.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW(dialog->List, LVM_SETITEMSTATE, (WPARAM)-1, (LPARAM)&item);
    item.state = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW(dialog->List, LVM_SETITEMSTATE, row, (LPARAM)&item);
    SendMessageW(dialog->List, LVM_ENSUREVISIBLE, row, FALSE);
    dialog->Busy--;
    return row;
}

/* the node of the folder shown reads its folders again the next time it is opened. */
static void forget_tree_children(FILEDLG *dialog)
{
    HTREEITEM selected = (HTREEITEM)SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_CARET, 0);
    FD_NODE *node = selected ? tree_node(dialog, selected) : nullptr;
    if (!node || !node->Filled || node->Kind != 2 || _wcsicmp(node->Path, dialog->Folder))
        return;
    node->Filled = FALSE;
    while (SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)selected))
        SendMessageW(dialog->Tree, TVM_DELETEITEM, 0, SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_CHILD, (LPARAM)selected));
    TVITEMW tv;
    memset(&tv, 0, sizeof(tv));
    tv.mask = TVIF_CHILDREN;
    tv.hItem = selected;
    tv.cChildren = 1;
    SendMessageW(dialog->Tree, TVM_SETITEMW, 0, (LPARAM)&tv);
}

static void end_rename(FILEDLG *dialog, BOOL keep)
{
    HWND edit = dialog->Rename;
    if (!edit)
        return;
    WCHAR text[MAX_PATH], from[MAX_PATH], to[MAX_PATH];
    text[0] = 0;
    GetWindowTextW(edit, text, MAX_PATH);
    dialog->Rename = nullptr;
    BOOL focused = GetFocus() == edit;
    DestroyWindow(edit);
    if (focused)
        SetFocus(dialog->List);
    StrTrimW(text, L" ");
    if (!keep || !text[0] || wcslen(text) + wcslen(dialog->RenamingExtension) >= MAX_PATH)
        return;
    /* the part of the name the list hides stays as it was. */
    wcscat(text, dialog->RenamingExtension);
    if (!wcscmp(text, dialog->Renaming))
        return;
    if (!valid_name(text) || has_wildcard(text) || wcslen(dialog->Folder) + wcslen(text) + 2 >= MAX_PATH) {
        message_with_name(dialog, text, L"The file name is not valid.");
        return;
    }
    wcscpy(from, dialog->Folder);
    PathAddBackslashW(from);
    wcscpy(to, from);
    wcscat(from, dialog->Renaming);
    wcscat(to, text);
    if (!MoveFileW(from, to)) {
        message_with_name(dialog, text,
                          GetLastError() == ERROR_ALREADY_EXISTS ? L"A file or folder with this name already exists."
                                                                 : L"The item could not be renamed.");
        return;
    }
    refresh(dialog);
    select_named(dialog, text);
    name_from_selection(dialog);
    forget_tree_children(dialog);
}

static LRESULT CALLBACK rename_proc(HWND edit, UINT message, WPARAM wparam, LPARAM lparam)
{
    FILEDLG *dialog = (FILEDLG *)GetWindowLongPtrW(edit, GWLP_USERDATA);
    if (!dialog)
        return DefWindowProcW(edit, message, wparam, lparam);
    switch (message) {
    case WM_GETDLGCODE:
        return CallWindowProcW(dialog->RenameProc, edit, message, wparam, lparam) | DLGC_WANTALLKEYS;
    case WM_KEYDOWN:
        if (wparam == VK_RETURN || wparam == VK_ESCAPE) {
            end_rename(dialog, wparam == VK_RETURN);
            return 0;
        }
        break;
    case WM_CHAR:
        if (wparam == L'\r' || wparam == 27)
            return 0;
        break;
    case WM_KILLFOCUS: {
        LRESULT result = CallWindowProcW(dialog->RenameProc, edit, message, wparam, lparam);
        if (dialog->Rename == edit)
            end_rename(dialog, TRUE);
        return result;
    }
    }
    return CallWindowProcW(dialog->RenameProc, edit, message, wparam, lparam);
}

/* the name of a row becomes a box to type in, over its label, as in the list of Windows. */
static void begin_rename(FILEDLG *dialog, int row)
{
    const FD_ENTRY *entry = row < 0 ? nullptr : row_entry(dialog, row);
    if (!entry || entry->Drive || dialog->AtComputer || dialog->Rename)
        return;
    SendMessageW(dialog->List, LVM_ENSUREVISIBLE, row, FALSE);
    RECT label;
    label.left = LVIR_LABEL;
    if (!SendMessageW(dialog->List, LVM_GETITEMRECT, row, (LPARAM)&label))
        return;
    RECT list;
    GetClientRect(dialog->List, &list);
    int width = label.right - label.left + P(24);
    if (width < P(120))
        width = P(120);
    if (label.left + width > list.right)
        width = list.right - label.left;
    wcscpy(dialog->Renaming, entry->Name);
    dialog->RenamingExtension[0] = 0;
    if (entry->Label[0])
        wcscpy(dialog->RenamingExtension, entry->Name + wcslen(entry->Label));
    LPCWSTR shown = entry->Label[0] ? entry->Label : entry->Name;
    int height = label.bottom - label.top < DY(8) + 6 ? DY(8) + 6 : label.bottom - label.top;
    HWND edit = CreateWindowExW(0, L"Edit", shown, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, label.left - 2,
                                label.top + (label.bottom - label.top - height) / 2, width, height, dialog->List, nullptr,
                                nullptr, nullptr);
    if (!edit)
        return;
    set_font(dialog, edit);
    SetWindowLongPtrW(edit, GWLP_USERDATA, (LONG_PTR)dialog);
    dialog->RenameProc = (WNDPROC)SetWindowLongPtrW(edit, GWLP_WNDPROC, (LONG_PTR)rename_proc);
    dialog->Rename = edit;
    SendMessageW(edit, EM_SETSEL, 0, entry->Folder || entry->Label[0] ? -1 : base_length(entry->Name));
    SetFocus(edit);
}

/* a folder with the first free name is made at once, and its name is ready to be typed over. */
static void new_folder(FILEDLG *dialog)
{
    if (dialog->AtComputer)
        return;
    WCHAR name[64], path[MAX_PATH];
    for (int i = 1;; i++) {
        if (i == 1)
            wcscpy(name, L"New folder");
        else
            wsprintfW(name, L"New folder (%d)", i);
        if (i == 1000 || wcslen(dialog->Folder) + wcslen(name) + 2 >= MAX_PATH)
            return;
        wcscpy(path, dialog->Folder);
        PathAddBackslashW(path);
        wcscat(path, name);
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
            break;
    }
    if (!CreateDirectoryW(path, nullptr)) {
        message_with_name(dialog, name, L"The folder could not be created.");
        return;
    }
    if (dialog->Find[0])
        SetWindowTextW(dialog->Search, L"");
    refresh(dialog);
    forget_tree_children(dialog);
    begin_rename(dialog, select_named(dialog, name));
}

/* ------------------------------------------------------------------ the commands of the menus */

/* the selected paths as the list the shell's file operations take: each ends with a zero, and one more ends the list. */
static LPWSTR selected_list(FILEDLG *dialog, SIZE_T *chars)
{
    LPWSTR *paths, list = nullptr;
    UINT count = FdGetSelection(dialog, &paths);
    SIZE_T total = 1;
    for (UINT i = 0; i < count; i++)
        total += wcslen(paths[i]) + 1;
    if (count)
        list = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total * sizeof(WCHAR));
    LPWSTR at = list;
    for (UINT i = 0; list && i < count; i++) {
        wcscpy(at, paths[i]);
        at += wcslen(at) + 1;
    }
    if (count)
        FdFreePaths(paths, count);
    if (chars)
        *chars = total;
    return list;
}

static void copy_selection(FILEDLG *dialog, BOOL cut)
{
    SIZE_T chars;
    LPWSTR list = selected_list(dialog, &chars);
    if (!list)
        return;
    HGLOBAL files = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + chars * sizeof(WCHAR));
    HGLOBAL effect = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
    if (files && effect && OpenClipboard(dialog->Hwnd)) {
        DROPFILES *drop = GlobalLock(files);
        drop->pFiles = sizeof(DROPFILES);
        drop->fWide = TRUE;
        memcpy(drop + 1, list, chars * sizeof(WCHAR));
        GlobalUnlock(files);
        *(DWORD *)GlobalLock(effect) = cut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
        GlobalUnlock(effect);
        EmptyClipboard();
        if (SetClipboardData(CF_HDROP, files))
            files = nullptr;
        if (SetClipboardData(RegisterClipboardFormatW(L"Preferred DropEffect"), effect))
            effect = nullptr;
        CloseClipboard();
    }
    if (files)
        GlobalFree(files);
    if (effect)
        GlobalFree(effect);
    fd_free(list);
}

static BOOL can_paste(FILEDLG *dialog)
{
    return !dialog->AtComputer && IsClipboardFormatAvailable(CF_HDROP);
}

static void paste_files(FILEDLG *dialog)
{
    if (dialog->AtComputer || !OpenClipboard(dialog->Hwnd))
        return;
    LPWSTR list = nullptr;
    BOOL move = FALSE;
    HDROP drop = (HDROP)GetClipboardData(CF_HDROP);
    UINT count = drop ? DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0) : 0;
    SIZE_T total = 1;
    for (UINT i = 0; i < count; i++)
        total += DragQueryFileW(drop, i, nullptr, 0) + 1;
    if (count)
        list = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total * sizeof(WCHAR));
    LPWSTR at = list;
    for (UINT i = 0; list && i < count; i++)
        at += DragQueryFileW(drop, i, at, MAX_PATH) + 1;
    HANDLE effect = GetClipboardData(RegisterClipboardFormatW(L"Preferred DropEffect"));
    DWORD *wanted = effect ? GlobalLock(effect) : nullptr;
    if (wanted) {
        move = (*wanted & DROPEFFECT_MOVE) != 0;
        GlobalUnlock(effect);
    }
    if (list && move)
        EmptyClipboard();
    CloseClipboard();
    if (!list)
        return;
    WCHAR target[MAX_PATH + 1] = {};
    wcscpy(target, dialog->Folder);
    SHFILEOPSTRUCTW operation;
    memset(&operation, 0, sizeof(operation));
    operation.hwnd = dialog->Hwnd;
    operation.wFunc = move ? FO_MOVE : FO_COPY;
    operation.pFrom = list;
    operation.pTo = target;
    operation.fFlags = FOF_ALLOWUNDO | (move ? 0 : FOF_RENAMEONCOLLISION);
    SHFileOperationW(&operation);
    fd_free(list);
    refresh(dialog);
    forget_tree_children(dialog);
}

static void delete_selection(FILEDLG *dialog)
{
    LPWSTR list = selected_list(dialog, nullptr);
    if (!list)
        return;
    SHFILEOPSTRUCTW operation;
    memset(&operation, 0, sizeof(operation));
    operation.hwnd = dialog->Hwnd;
    operation.wFunc = FO_DELETE;
    operation.pFrom = list;
    operation.fFlags = FOF_ALLOWUNDO;
    SHFileOperationW(&operation);
    fd_free(list);
    refresh(dialog);
    forget_tree_children(dialog);
}

static void show_properties(FILEDLG *dialog)
{
    LPWSTR *paths;
    UINT count = FdGetSelection(dialog, &paths);
    WCHAR path[MAX_PATH] = L"";
    if (count)
        lstrcpynW(path, paths[0], MAX_PATH);
    else if (!dialog->AtComputer)
        wcscpy(path, dialog->Folder);
    if (count)
        FdFreePaths(paths, count);
    if (!path[0])
        return;
    SHELLEXECUTEINFOW run;
    memset(&run, 0, sizeof(run));
    run.cbSize = sizeof(run);
    run.fMask = SEE_MASK_INVOKEIDLIST;
    run.hwnd = dialog->Hwnd;
    run.lpVerb = L"properties";
    run.lpFile = path;
    run.nShow = SW_SHOW;
    ShellExecuteExW(&run);
}

static void select_all(FILEDLG *dialog)
{
    if (!(dialog->Options & FOS_ALLOWMULTISELECT))
        return;
    LVITEMW item;
    memset(&item, 0, sizeof(item));
    item.stateMask = item.state = LVIS_SELECTED;
    SendMessageW(dialog->List, LVM_SETITEMSTATE, (WPARAM)-1, (LPARAM)&item);
    SetFocus(dialog->List);
}

/* ------------------------------------------------------------------ views and panes */

static void set_view(FILEDLG *dialog, UINT view)
{
    if (view >= VIEW_COUNT)
        return;
    WCHAR names[16][MAX_PATH];
    UINT count;
    remember_selection(dialog, names, &count, 16);
    dialog->View = g_last_view = view;
    int size = g_views[view].Size ? P(g_views[view].Size) : 0;
    if (size && size != dialog->LargeSize) {
        HIMAGELIST images = ImageList_Create(size, size, ILC_COLOR32, 16, 16);
        if (images) {
            SendMessageW(dialog->List, LVM_SETIMAGELIST, LVSIL_NORMAL, (LPARAM)images);
            if (dialog->LargeImages)
                ImageList_Destroy(dialog->LargeImages);
            dialog->LargeImages = images;
            dialog->LargeSize = size;
            memset(dialog->LargeSlots, 0, sizeof(dialog->LargeSlots));
        }
    }
    SendMessageW(dialog->List, LVM_SETVIEW, g_views[view].Mode, 0);
    if (size)
        SendMessageW(dialog->List, LVM_SETICONSPACING, 0, MAKELPARAM(size + P(28), size + P(46)));
    dialog->Busy++;
    list_fill(dialog);
    restore_selection(dialog, names, count);
    dialog->Busy--;
    fit_columns(dialog);
}

/* the pane shows the one file that is selected. */
static void update_preview(FILEDLG *dialog)
{
    if (!dialog->PreviewShown || !dialog->Preview)
        return;
    const FD_ENTRY *entries[2];
    WCHAR path[MAX_PATH];
    UINT count = selected_entries(dialog, entries, 2);
    BOOL one = count == 1 && !entries[0]->Drive && entry_path(dialog, entries[0], path);
    FdcPreviewShow(dialog->Preview, one ? path : nullptr, one && holds_picture(entries[0]));
}

static void show_preview(FILEDLG *dialog, BOOL shown)
{
    dialog->PreviewShown = g_preview_shown = shown;
    FdcButtonCheck(dialog->PreviewButton, shown);
    layout(dialog);
    update_preview(dialog);
}

/* the save dialog can fold down to the address, the name and the type. */
static void hide_folders(FILEDLG *dialog, BOOL hidden)
{
    RECT window, client;
    if (dialog->FoldersHidden == hidden || !dialog->HideFolders)
        return;
    GetWindowRect(dialog->Hwnd, &window);
    GetClientRect(dialog->Hwnd, &client);
    int frame = (window.bottom - window.top) - client.bottom, height;
    if (hidden) {
        dialog->FullHeight = window.bottom - window.top;
        height = frame + P(37) + band_height(dialog);
    } else {
        height = dialog->FullHeight > frame + P(360) ? dialog->FullHeight : frame + P(520);
    }
    dialog->FoldersHidden = hidden;
    SetWindowTextW(dialog->HideFolders, hidden ? L"Browse Folders" : L"Hide Folders");
    FdcButtonCheck(dialog->HideFolders, hidden);
    SetWindowPos(dialog->Hwnd, nullptr, 0, 0, window.right - window.left, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    layout(dialog);
}

/* ------------------------------------------------------------------ menus */

static int popup(FILEDLG *dialog, HMENU menu, int x, int y)
{
    int picked = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON, x, y,
                                     0, dialog->Hwnd, nullptr);
    DestroyMenu(menu);
    return picked;
}

static void under(HWND window, POINT *point)
{
    RECT rect;
    GetWindowRect(window, &rect);
    point->x = rect.left;
    point->y = rect.bottom;
}

static void run_command(FILEDLG *dialog, int command)
{
    if (command >= CMD_SORT && command < CMD_SORT + 4) {
        dialog->SortColumn = command - CMD_SORT;
        command = CMD_ASCENDING;
    }
    if (command >= CMD_VIEW && command < CMD_VIEW + VIEW_COUNT) {
        set_view(dialog, (UINT)(command - CMD_VIEW));
        return;
    }
    switch (command) {
    case CMD_CUT:
    case CMD_COPY:
        copy_selection(dialog, command == CMD_CUT);
        break;
    case CMD_PASTE:
        paste_files(dialog);
        break;
    case CMD_SELECT_ALL:
        select_all(dialog);
        break;
    case CMD_HIDDEN_ITEMS: {
        SHELLSTATEW state = {0};
        state.fShowAllObjects = !hidden_shown();
        SHGetSetSettings(&state, SSF_SHOWALLOBJECTS, TRUE);
        forget_tree_children(dialog);
        refresh(dialog);
        break;
    }
    case CMD_TREE_PANE:
        dialog->TreeHidden = !dialog->TreeHidden;
        layout(dialog);
        break;
    case CMD_PREVIEW_PANE:
        show_preview(dialog, !dialog->PreviewShown);
        break;
    case CMD_DELETE:
        delete_selection(dialog);
        break;
    case CMD_RENAME:
        begin_rename(dialog, (int)SendMessageW(dialog->List, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED));
        break;
    case CMD_PROPERTIES:
        show_properties(dialog);
        break;
    case CMD_CLOSE:
        PostMessageW(dialog->Hwnd, WM_COMMAND, IDCANCEL, 0);
        break;
    case CMD_OPEN:
        PostMessageW(dialog->Hwnd, WM_COMMAND, IDOK, 0);
        break;
    case CMD_REFRESH:
        refresh(dialog);
        break;
    case CMD_NEW_FOLDER:
        new_folder(dialog);
        break;
    case CMD_ASCENDING:
    case CMD_DESCENDING: {
        WCHAR names[16][MAX_PATH];
        UINT count;
        remember_selection(dialog, names, &count, 16);
        dialog->SortDescending = command == CMD_DESCENDING;
        dialog->Busy++;
        list_fill(dialog);
        restore_selection(dialog, names, count);
        dialog->Busy--;
        break;
    }
    }
}

static HMENU view_items(FILEDLG *dialog)
{
    HMENU menu = CreatePopupMenu();
    for (UINT i = 0; menu && i < VIEW_COUNT; i++)
        AppendMenuW(menu, MF_STRING, CMD_VIEW + i, g_views[i].Name);
    if (!menu)
        return nullptr;
    CheckMenuRadioItem(menu, CMD_VIEW, CMD_VIEW + VIEW_COUNT - 1, CMD_VIEW + dialog->View, MF_BYCOMMAND);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (hidden_shown() ? MF_CHECKED : 0), CMD_HIDDEN_ITEMS, L"&Hidden items");
    return menu;
}

static void organize_menu(FILEDLG *dialog)
{
    HMENU menu = CreatePopupMenu(), panes = CreatePopupMenu();
    if (!menu || !panes)
        return;
    UINT some = selected_count(dialog) && !dialog->AtComputer ? 0 : MF_GRAYED;
    AppendMenuW(menu, MF_STRING | some, CMD_CUT, L"Cu&t");
    AppendMenuW(menu, MF_STRING | some, CMD_COPY, L"&Copy");
    AppendMenuW(menu, MF_STRING | (can_paste(dialog) ? 0 : MF_GRAYED), CMD_PASTE, L"&Paste");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | ((dialog->Options & FOS_ALLOWMULTISELECT) ? 0 : MF_GRAYED), CMD_SELECT_ALL, L"Select &all");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(panes, MF_STRING | (dialog->PreviewShown ? MF_CHECKED : 0), CMD_PREVIEW_PANE, L"&Preview pane");
    AppendMenuW(panes, MF_STRING | (dialog->TreeHidden ? 0 : MF_CHECKED), CMD_TREE_PANE, L"&Navigation pane");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)panes, L"&Layout");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | some, CMD_DELETE, L"&Delete");
    AppendMenuW(menu, MF_STRING | (selected_count(dialog) == 1 && !dialog->AtComputer ? 0 : MF_GRAYED), CMD_RENAME, L"Rena&me");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_PROPERTIES, L"P&roperties");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_CLOSE, L"&Close");
    POINT at;
    under(dialog->Organize, &at);
    run_command(dialog, popup(dialog, menu, at.x, at.y));
}

static void view_menu(FILEDLG *dialog)
{
    HMENU menu = view_items(dialog);
    POINT at;
    under(dialog->ViewButton, &at);
    if (menu)
        run_command(dialog, popup(dialog, menu, at.x, at.y));
}

/* the menu of a click with the other button in the list: of the files picked, or of the folder. */
static void list_menu(FILEDLG *dialog, int x, int y)
{
    static const PCWSTR columns[] = {L"Name", L"Date modified", L"Type", L"Size"};
    if (x == -1 && y == -1) {
        POINT at = {0, 0};
        ClientToScreen(dialog->List, &at);
        x = at.x + P(20);
        y = at.y + P(40);
    }
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    int count = selected_count(dialog);
    if (count) {
        AppendMenuW(menu, MF_STRING, CMD_OPEN,
                    (dialog->Options & FOS_PICKFOLDERS) ? L"&Select" : dialog->Save ? L"&Save" : L"&Open");
        SetMenuDefaultItem(menu, CMD_OPEN, FALSE);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        UINT files = dialog->AtComputer ? MF_GRAYED : 0;
        AppendMenuW(menu, MF_STRING | files, CMD_CUT, L"Cu&t");
        AppendMenuW(menu, MF_STRING | files, CMD_COPY, L"&Copy");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | files, CMD_DELETE, L"&Delete");
        AppendMenuW(menu, MF_STRING | (count == 1 ? files : MF_GRAYED), CMD_RENAME, L"Rena&me");
    } else {
        HMENU views = view_items(dialog), sort = CreatePopupMenu(), fresh = CreatePopupMenu();
        for (UINT i = 0; sort && i < 4; i++)
            AppendMenuW(sort, MF_STRING, CMD_SORT + i, columns[i]);
        if (sort) {
            CheckMenuRadioItem(sort, CMD_SORT, CMD_SORT + 3, CMD_SORT + (UINT)dialog->SortColumn, MF_BYCOMMAND);
            AppendMenuW(sort, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(sort, MF_STRING, CMD_ASCENDING, L"&Ascending");
            AppendMenuW(sort, MF_STRING, CMD_DESCENDING, L"&Descending");
            CheckMenuRadioItem(sort, CMD_ASCENDING, CMD_DESCENDING, dialog->SortDescending ? CMD_DESCENDING : CMD_ASCENDING,
                               MF_BYCOMMAND);
        }
        if (fresh)
            AppendMenuW(fresh, MF_STRING, CMD_NEW_FOLDER, L"&Folder");
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)views, L"&View");
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)sort, L"S&ort by");
        AppendMenuW(menu, MF_STRING, CMD_REFRESH, L"R&efresh");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (can_paste(dialog) ? 0 : MF_GRAYED), CMD_PASTE, L"&Paste");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_POPUP | (dialog->AtComputer ? MF_GRAYED : 0), (UINT_PTR)fresh, L"Ne&w");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (!count && dialog->AtComputer ? MF_GRAYED : 0), CMD_PROPERTIES, L"P&roperties");
    run_command(dialog, popup(dialog, menu, x, y));
}

/* a menu of folders to go to. the paths are kept beside the menu, the first at command 1. "" is the computer. */
typedef struct _PLACES_MENU {
    HMENU Menu;
    WCHAR (*Paths)[MAX_PATH];
    UINT Count, Capacity;
} PLACES_MENU;

static void places_add(PLACES_MENU *places, LPCWSTR label, LPCWSTR path, BOOL checked)
{
    if (places->Count == places->Capacity) {
        UINT grown = places->Capacity ? places->Capacity * 2 : 32;
        void *memory = places->Paths ? HeapReAlloc(GetProcessHeap(), 0, places->Paths, grown * sizeof(*places->Paths))
                                     : HeapAlloc(GetProcessHeap(), 0, grown * sizeof(*places->Paths));
        if (!memory)
            return;
        places->Paths = memory;
        places->Capacity = grown;
    }
    if (!places->Menu)
        places->Menu = CreatePopupMenu();
    if (!places->Menu || places->Count >= 400)
        return;
    lstrcpynW(places->Paths[places->Count++], path, MAX_PATH);
    AppendMenuW(places->Menu, MF_STRING | (checked ? MF_CHECKED : 0), places->Count, label);
}

/* shows the menu and goes where it says. the index of the place picked, or -1. */
static int places_go(FILEDLG *dialog, PLACES_MENU *places, int x, int y, BOOL record)
{
    int picked = places->Menu ? popup(dialog, places->Menu, x, y) : 0;
    WCHAR path[MAX_PATH] = L"";
    if (picked > 0 && (UINT)picked <= places->Count)
        wcscpy(path, places->Paths[picked - 1]);
    fd_free(places->Paths);
    if (picked <= 0)
        return -1;
    return navigate(dialog, path, record, TRUE) ? picked - 1 : -1;
}

static void place_label(LPCWSTR path, LPWSTR label)
{
    if (!path[0])
        wcscpy(label, L"This PC");
    else if (PathIsRootW(path) && path[1] == L':')
        drive_text(path[0], label);
    else
        lstrcpynW(label, PathIsRootW(path) ? path : PathFindFileNameW(path), MAX_PATH);
}

/* the folders of a place of the address bar, dropped under the arrow after it. */
static void crumb_menu(FILEDLG *dialog, UINT place)
{
    static const GUID *const known[] = {&FOLDERID_Desktop, &FOLDERID_Documents, &FOLDERID_Downloads, &FOLDERID_Music,
                                        &FOLDERID_Pictures, &FOLDERID_Videos};
    PLACES_MENU places = {};
    WCHAR path[MAX_PATH], label[MAX_PATH];
    if (place == (UINT)-1) {
        places_add(&places, L"This PC", L"", dialog->AtComputer);
        for (SIZE_T i = 0; i < RTL_NUMBER_OF(known); i++)
            if (known_path(known[i], path))
                places_add(&places, PathFindFileNameW(path), path, FALSE);
    } else if (place >= dialog->CrumbCount) {
        return;
    } else if (!dialog->Crumbs[place].Path[0]) {
        DWORD drives = GetLogicalDrives();
        for (int i = 0; i < 26; i++) {
            if (!(drives & (1u << i)))
                continue;
            WCHAR root[4] = {(WCHAR)(L'A' + i), L':', L'\\', 0};
            drive_text(root[0], label);
            places_add(&places, label, root, FALSE);
        }
    } else {
        NAMES names;
        LPCWSTR next = place + 1 < dialog->CrumbCount ? dialog->Crumbs[place + 1].Label : L"";
        if (!names_subfolders(dialog, dialog->Crumbs[place].Path, &names))
            return;
        for (UINT i = 0; i < names.Count; i++) {
            wcscpy(path, dialog->Crumbs[place].Path);
            PathAddBackslashW(path);
            if (wcslen(path) + wcslen(names.Names[i]) >= MAX_PATH)
                continue;
            wcscat(path, names.Names[i]);
            places_add(&places, names.Names[i], path, !_wcsicmp(names.Names[i], next));
        }
        fd_free(names.Names);
    }
    POINT at;
    FdcAddressDrop(dialog->Address, &at);
    places_go(dialog, &places, at.x, at.y, TRUE);
}

static void on_address(FILEDLG *dialog, int code)
{
    PLACES_MENU places = {};
    WCHAR text[MAX_PATH], path[MAX_PATH];
    POINT at;
    FdcAddressDrop(dialog->Address, &at);
    switch (code) {
    case FDAN_PLACE: {
        UINT place = FdcAddressPlace(dialog->Address);
        if (place < dialog->CrumbCount) {
            wcscpy(path, dialog->Crumbs[place].Path);
            navigate(dialog, path, TRUE, TRUE);
        }
        break;
    }
    case FDAN_AFTER:
        crumb_menu(dialog, FdcAddressPlace(dialog->Address));
        break;
    case FDAN_HIDDEN:
        for (UINT i = FdcAddressHidden(dialog->Address); i-- > 0 && i < dialog->CrumbCount;)
            places_add(&places, dialog->Crumbs[i].Label, dialog->Crumbs[i].Path, FALSE);
        places_go(dialog, &places, at.x, at.y, TRUE);
        break;
    case FDAN_HISTORY:
        for (int i = dialog->HistoryCount; i-- > 0;) {
            BOOL seen = FALSE;
            for (int j = dialog->HistoryCount - 1; j > i && !seen; j--)
                seen = !_wcsicmp(dialog->History[i], dialog->History[j]);
            if (!seen)
                places_add(&places, dialog->History[i][0] ? dialog->History[i] : L"This PC", dialog->History[i], FALSE);
        }
        places_go(dialog, &places, at.x, at.y, TRUE);
        break;
    case FDAN_REFRESH:
        refresh(dialog);
        break;
    case FDAN_TYPED:
        FdcAddressTyped(dialog->Address, text, MAX_PATH);
        StrTrimW(text, L" ");
        if (!_wcsicmp(text, L"This PC")) {
            navigate(dialog, L"", TRUE, TRUE);
        } else if (text[0]) {
            if (!ExpandEnvironmentStringsW(text, path, MAX_PATH))
                lstrcpynW(path, text, MAX_PATH);
            if (!navigate(dialog, path, TRUE, TRUE))
                message_with_name(dialog, text, L"The folder does not exist.\nCheck the path and try again.");
        }
        break;
    }
}

/* the places been to, newest first, with the one shown marked. going to one is going back or forward to it. */
static void recent_menu(FILEDLG *dialog)
{
    PLACES_MENU places = {};
    WCHAR label[MAX_PATH];
    for (int i = dialog->HistoryCount; i-- > 0;) {
        place_label(dialog->History[i], label);
        places_add(&places, label, dialog->History[i], i == dialog->HistoryPos);
    }
    POINT at;
    under(dialog->Back, &at);
    int count = dialog->HistoryCount, picked = places_go(dialog, &places, at.x, at.y, FALSE);
    if (picked >= 0 && picked < count)
        dialog->HistoryPos = count - 1 - picked;
    update_buttons(dialog);
}

/* ------------------------------------------------------------------ dialog procedure */

static FILEDLG *dialog_of(HWND hwnd)
{
    return (FILEDLG *)GetWindowLongPtrW(hwnd, DWLP_USER);
}

static void fill_types(FILEDLG *dialog)
{
    SendMessageW(dialog->TypeCombo, CB_RESETCONTENT, 0, 0);
    for (UINT i = 0; i < dialog->TypeCount; i++)
        SendMessageW(dialog->TypeCombo, CB_ADDSTRING, 0, (LPARAM)dialog->TypeNames[i]);
    if (dialog->TypeCount)
        SendMessageW(dialog->TypeCombo, CB_SETCURSEL, dialog->TypeIndex - 1, 0);
    BOOL shown = dialog->TypeCount != 0;
    ShowWindow(dialog->TypeCombo, shown ? SW_SHOWNA : SW_HIDE);
    layout(dialog);
}

static void create_controls(FILEDLG *dialog)
{
    HWND hwnd = dialog->Hwnd;
    DWORD list_style = WS_TABSTOP | WS_CLIPCHILDREN | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS | LVS_AUTOARRANGE;
    if (!(dialog->Options & FOS_ALLOWMULTISELECT))
        list_style |= LVS_SINGLESEL;
    dialog->Back = FdcCreateButton(hwnd, IDC_BACK, FDCP_BACK, L"", 0);
    dialog->Forward = FdcCreateButton(hwnd, IDC_FORWARD, FDCP_FORWARD, L"", 0);
    dialog->Recent = FdcCreateButton(hwnd, IDC_RECENT, FDCP_RECENT, L"", FDCB_DROP);
    dialog->Up = FdcCreateButton(hwnd, IDC_UP, FDCP_UP, L"", 0);
    dialog->Address = FdcCreateAddress(hwnd, IDC_ADDRESS);
    dialog->Search = FdcCreateSearch(hwnd, IDC_SEARCH);
    set_font(dialog, dialog->Address);
    set_font(dialog, dialog->Search);
    dialog->Bar = FdcCreateBar(hwnd);
    dialog->Organize = FdcCreateButton(dialog->Bar, IDC_ORGANIZE, 0, L"Organize", FDCB_BAR | FDCB_DROP | FDCB_ARROW);
    dialog->NewFolder = FdcCreateButton(dialog->Bar, IDC_NEWFOLDER, 0, L"New folder", FDCB_BAR);
    dialog->ViewButton = FdcCreateButton(dialog->Bar, IDC_VIEW, FDCP_VIEWS, L"", FDCB_BAR);
    dialog->ViewMenu = FdcCreateButton(dialog->Bar, IDC_VIEWMENU, 0, L"", FDCB_BAR | FDCB_DROP | FDCB_ARROW);
    dialog->PreviewButton = FdcCreateButton(dialog->Bar, IDC_PREVIEWPANE, FDCP_PANE, L"", FDCB_BAR);
    set_font(dialog, dialog->Organize);
    set_font(dialog, dialog->NewFolder);
    /* the tree and the list are drawn as explorer draws them: no lines, a row lit under the pointer, flat items. */
    dialog->Tree = make_child(dialog, L"SysTreeView32", L"",
                              TVS_HASBUTTONS | TVS_SHOWSELALWAYS | TVS_FULLROWSELECT | TVS_TRACKSELECT | WS_TABSTOP, 0,
                              IDC_TREE);
    SetWindowTheme(dialog->Tree, L"Explorer", nullptr);
    SendMessageW(dialog->Tree, TVM_SETITEMHEIGHT, P(24), 0);
    dialog->List = make_child(dialog, L"SysListView32", L"", list_style, 0, IDC_LIST);
    SetWindowTheme(dialog->List, L"Explorer", nullptr);
    HWND header = (HWND)SendMessageW(dialog->List, LVM_GETHEADER, 0, 0);
    if (header)
        SetWindowTheme(header, L"ItemsView", nullptr);
    SendMessageW(dialog->List, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
                 LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    SendMessageW(dialog->List, LVM_SETIMAGELIST, LVSIL_SMALL, (LPARAM)dialog->Images);
    list_set_columns(dialog);
    dialog->Preview = FdcCreatePreview(hwnd, IDC_PREVIEW);
    set_font(dialog, dialog->Preview);
    LPCWSTR label = dialog->NameLabel ? dialog->NameLabel : (dialog->Options & FOS_PICKFOLDERS) ? L"Folder:" : L"File &name:";
    dialog->NameLabelWindow = make_child(dialog, L"Static", label, SS_RIGHT, 0, IDC_NAMELABEL);
    /* the name is typed in a box that drops the files the dialogs of this process ended with. */
    dialog->NameCombo = make_child(dialog, L"ComboBox", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL | WS_TABSTOP, 0,
                                   IDC_NAME);
    COMBOBOXINFO combo;
    memset(&combo, 0, sizeof(combo));
    combo.cbSize = sizeof(combo);
    dialog->NameEdit = GetComboBoxInfo(dialog->NameCombo, &combo) && combo.hwndItem ? combo.hwndItem : dialog->NameCombo;
    for (UINT i = 0; i < g_recent_count; i++)
        SendMessageW(dialog->NameCombo, CB_ADDSTRING, 0, (LPARAM)g_recent_names[i]);
    dialog->TypeLabel = make_child(dialog, L"Static", L"Save as &type:", SS_RIGHT, 0, IDC_TYPELABEL);
    dialog->TypeCombo = make_child(dialog, L"ComboBox", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0, IDC_TYPE);
    dialog->ReadOnlyBox = make_child(dialog, L"Button", L"Open as &read-only", BS_AUTOCHECKBOX | WS_TABSTOP, 0,
                                     IDC_READONLY);
    ShowWindow(dialog->ReadOnlyBox, dialog->ReadOnlyShown ? SW_SHOWNA : SW_HIDE);
    SendMessageW(dialog->ReadOnlyBox, BM_SETCHECK, dialog->ReadOnlyChecked ? BST_CHECKED : BST_UNCHECKED, 0);
    LPCWSTR ok = dialog->OkLabel ? dialog->OkLabel
                 : (dialog->Options & FOS_PICKFOLDERS) ? L"Select Folder"
                 : dialog->Save ? L"&Save" : L"&Open";
    dialog->OkButton = make_child(dialog, L"Button", ok, BS_DEFPUSHBUTTON | WS_TABSTOP, 0, IDOK);
    dialog->CancelButton = make_child(dialog, L"Button", dialog->CancelLabel ? dialog->CancelLabel : L"Cancel",
                                      BS_PUSHBUTTON | WS_TABSTOP, 0, IDCANCEL);
    if (dialog->Save && !(dialog->Options & FOS_PICKFOLDERS)) {
        dialog->HideFolders = FdcCreateButton(hwnd, IDC_HIDEFOLDERS, FDCP_FOLD, L"Hide Folders", FDCB_BAR | FDCB_BAND);
        set_font(dialog, dialog->HideFolders);
    }
    for (FD_CONTROL *c = dialog->Controls; c; c = c->Next) {
        create_control_windows(dialog, c);
        apply_control_state(c);
    }
}

/* the length of a name without its extension, to select that part in the box. */
static int base_length(LPCWSTR name)
{
    LPCWSTR dot = wcsrchr(name, L'.');
    return dot && dot != name ? (int)(dot - name) : lstrlenW(name);
}

static void on_type_changed(FILEDLG *dialog)
{
    int sel = (int)SendMessageW(dialog->TypeCombo, CB_GETCURSEL, 0, 0);
    if (sel == CB_ERR)
        return;
    UINT previous = dialog->TypeIndex;
    dialog->TypeIndex = (UINT)sel + 1;
    dialog->Wildcard[0] = 0;
    /* a name saved with the old type's extension follows the new type. */
    if (dialog->Save && previous != dialog->TypeIndex && previous >= 1 && previous <= dialog->TypeCount) {
        WCHAR old_ext[32], new_ext[32], text[MAX_PATH];
        if (spec_extension(dialog->TypeSpecs[previous - 1], old_ext, 32) &&
            spec_extension(dialog->TypeSpecs[dialog->TypeIndex - 1], new_ext, 32)) {
            GetWindowTextW(dialog->NameEdit, text, MAX_PATH);
            LPWSTR dot = wcsrchr(text, L'.');
            if (dot && !_wcsicmp(dot + 1, old_ext) && (dot - text) + 2 + wcslen(new_ext) < MAX_PATH) {
                wcscpy(dot + 1, new_ext);
                dialog->SyncingName = TRUE;
                SetWindowTextW(dialog->NameEdit, text);
                dialog->SyncingName = FALSE;
            }
        }
    }
    refresh(dialog);
    if (dialog->Events.TypeChange)
        dialog->Events.TypeChange(dialog, dialog->Context);
    look_for_close(dialog);
}

/* the items of a menu drop under its button, and the one picked is told as a selected item. */
static void drop_menu(FILEDLG *dialog, FD_CONTROL *control)
{
    HMENU menu = CreatePopupMenu();
    if (!menu)
        return;
    UINT n = 0;
    for (struct _FD_ITEM *item = control->Items; item; item = item->Next) {
        n++;
        if (item->State & CDCS_VISIBLE)
            AppendMenuW(menu, MF_STRING | (item->State & CDCS_ENABLED ? 0 : MF_GRAYED), n, item->Text ? item->Text : L"");
    }
    RECT at;
    GetWindowRect(control->Window, &at);
    UINT picked = (UINT)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, at.left, at.bottom,
                                       0, dialog->Hwnd, nullptr);
    DestroyMenu(menu);
    n = 0;
    for (struct _FD_ITEM *item = control->Items; picked && item; item = item->Next)
        if (++n == picked) {
            dialog->ControlHandler(dialog, dialog->ControlContext, 2, control->Id, item->Id, FALSE);
            break;
        }
}

static void on_control_command(FILEDLG *dialog, int id, int code)
{
    int n = (id - IDC_CUSTOM_BASE) / 64, sub = (id - IDC_CUSTOM_BASE) % 64;
    FD_CONTROL *control = dialog->Controls;
    while (control && n--)
        control = control->Next;
    if (!control || !dialog->ControlHandler)
        return;
    switch (control->Kind) {
    case FDC_BUTTON:
        if (code == BN_CLICKED)
            dialog->ControlHandler(dialog, dialog->ControlContext, 0, control->Id, 0, FALSE);
        break;
    case FDC_MENU:
        if (code == BN_CLICKED)
            drop_menu(dialog, control);
        break;
    case FDC_CHECK:
        if (code == BN_CLICKED) {
            control->Checked = SendMessageW(control->Window, BM_GETCHECK, 0, 0) == BST_CHECKED;
            dialog->ControlHandler(dialog, dialog->ControlContext, 1, control->Id, 0, control->Checked);
        }
        break;
    case FDC_COMBO:
        if (code == CBN_SELCHANGE) {
            DWORD item = 0;
            FdGetControlSelection(dialog, control->Id, &item);
            dialog->ControlHandler(dialog, dialog->ControlContext, 2, control->Id, item, FALSE);
        }
        break;
    case FDC_RADIO:
        if (code == BN_CLICKED && sub >= 1) {
            int index = 1;
            for (struct _FD_ITEM *item = control->Items; item; item = item->Next, index++)
                if (index == sub) {
                    control->Selected = item->Id;
                    control->HasSelection = TRUE;
                    dialog->ControlHandler(dialog, dialog->ControlContext, 2, control->Id, item->Id, FALSE);
                    break;
                }
        }
        break;
    default:
        break;
    }
}

static void end_dialog(FILEDLG *dialog, HRESULT result, INT_PTR code)
{
    if (dialog->Closed)
        result = dialog->CloseResult;
    dialog->Result = result;
    EndDialog(dialog->Hwnd, code);
}

static void on_ok(FILEDLG *dialog)
{
    HWND focus = GetFocus();
    if (focus == dialog->Tree) {
        HTREEITEM item = (HTREEITEM)SendMessageW(dialog->Tree, TVM_GETNEXTITEM, TVGN_CARET, 0);
        if (item)
            SendMessageW(dialog->Tree, TVM_EXPAND, TVE_TOGGLE, (LPARAM)item);
        return;
    }
    if (accept(dialog)) {
        if (!dialog->AtComputer && !(dialog->Options & FOS_NOCHANGEDIR) && 0)
            SetCurrentDirectoryW(dialog->Folder);
        /* the names chosen are offered again by the name box, the newest first. */
        for (UINT i = 0; i < dialog->ResultCount && i < RTL_NUMBER_OF(g_recent_names); i++) {
            LPCWSTR name = PathFindFileNameW(dialog->Results[i]);
            UINT at = 0;
            while (at < g_recent_count && _wcsicmp(g_recent_names[at], name))
                at++;
            if (at == RTL_NUMBER_OF(g_recent_names))
                at--;
            else if (at == g_recent_count)
                g_recent_count++;
            memmove(g_recent_names + 1, g_recent_names, at * sizeof(g_recent_names[0]));
            lstrcpynW(g_recent_names[0], name, MAX_PATH);
        }
        end_dialog(dialog, S_OK, IDOK);
    }
}

static void remember_selection(FILEDLG *dialog, WCHAR names[][MAX_PATH], UINT *count, UINT max)
{
    const FD_ENTRY *entries[64];
    UINT n = selected_entries(dialog, entries, 64);
    *count = 0;
    for (UINT i = 0; i < n && *count < max; i++)
        wcscpy(names[(*count)++], entries[i]->Name);
}

static void restore_selection(FILEDLG *dialog, WCHAR names[][MAX_PATH], UINT count)
{
    int rows = (int)SendMessageW(dialog->List, LVM_GETITEMCOUNT, 0, 0);
    for (int row = 0; row < rows; row++) {
        const FD_ENTRY *entry = row_entry(dialog, row);
        if (!entry)
            continue;
        for (UINT i = 0; i < count; i++)
            if (!_wcsicmp(entry->Name, names[i])) {
                LVITEMW item;
                memset(&item, 0, sizeof(item));
                item.stateMask = LVIS_SELECTED;
                item.state = LVIS_SELECTED;
                SendMessageW(dialog->List, LVM_SETITEMSTATE, row, (LPARAM)&item);
            }
    }
}

static void on_list_notify(FILEDLG *dialog, NMHDR *header)
{
    switch (header->code) {
    case NM_DBLCLK: {
        NMITEMACTIVATE *activate = (NMITEMACTIVATE *)header;
        const FD_ENTRY *entry = row_entry(dialog, activate->iItem);
        if (!entry)
            break;
        WCHAR path[MAX_PATH];
        if (entry->Folder && entry_path(dialog, entry, path))
            navigate(dialog, path, TRUE, TRUE);
        else
            PostMessageW(dialog->Hwnd, WM_COMMAND, IDOK, 0);
        break;
    }
    case LVN_ITEMCHANGED: {
        NMLISTVIEW *change = (NMLISTVIEW *)header;
        if (dialog->Busy || !(change->uChanged & LVIF_STATE) || ((change->uNewState ^ change->uOldState) & LVIS_SELECTED) == 0)
            break;
        name_from_selection(dialog);
        update_preview(dialog);
        if (dialog->Events.SelectionChange && !dialog->Navigating)
            dialog->Events.SelectionChange(dialog, dialog->Context);
        look_for_close(dialog);
        break;
    }
    case LVN_COLUMNCLICK: {
        NMLISTVIEW *click = (NMLISTVIEW *)header;
        WCHAR names[16][MAX_PATH];
        UINT count;
        remember_selection(dialog, names, &count, 16);
        if (dialog->SortColumn == click->iSubItem)
            dialog->SortDescending = !dialog->SortDescending;
        else {
            dialog->SortColumn = click->iSubItem;
            dialog->SortDescending = FALSE;
        }
        dialog->Busy++;
        list_fill(dialog);
        restore_selection(dialog, names, count);
        dialog->Busy--;
        break;
    }
    case LVN_KEYDOWN: {
        NMLVKEYDOWN *key = (NMLVKEYDOWN *)header;
        BOOL alt = GetKeyState(VK_MENU) < 0, control = GetKeyState(VK_CONTROL) < 0 && !alt;
        if (key->wVKey == VK_BACK || (alt && key->wVKey == VK_UP))
            go_up(dialog);
        else if (key->wVKey == VK_F5)
            refresh(dialog);
        else if (key->wVKey == VK_F2)
            run_command(dialog, CMD_RENAME);
        else if (key->wVKey == VK_DELETE && selected_count(dialog) && !dialog->AtComputer)
            run_command(dialog, CMD_DELETE);
        else if (control && key->wVKey == 'A')
            run_command(dialog, CMD_SELECT_ALL);
        else if (control && (key->wVKey == 'C' || key->wVKey == 'X') && selected_count(dialog) && !dialog->AtComputer)
            run_command(dialog, key->wVKey == 'C' ? CMD_COPY : CMD_CUT);
        else if (control && key->wVKey == 'V' && can_paste(dialog))
            run_command(dialog, CMD_PASTE);
        else if (alt && key->wVKey == VK_LEFT)
            go_back(dialog);
        else if (alt && key->wVKey == VK_RIGHT)
            go_forward(dialog);
        break;
    }
    }
}

static void on_tree_notify(FILEDLG *dialog, NMHDR *header)
{
    NMTREEVIEWW *tv = (NMTREEVIEWW *)header;
    switch (header->code) {
    case TVN_SELCHANGEDW: {
        if (dialog->Syncing)
            break;
        FD_NODE *node = (FD_NODE *)tv->itemNew.lParam;
        if (!node)
            break;
        if (node->Kind == 1)
            navigate(dialog, L"", TRUE, FALSE);
        else if (node->Kind == 2)
            navigate(dialog, node->Path, TRUE, FALSE);
        break;
    }
    case TVN_ITEMEXPANDINGW:
        if (tv->action == TVE_EXPAND && tv->itemNew.hItem)
            tree_fill(dialog, tv->itemNew.hItem);
        break;
    case TVN_DELETEITEMW:
        fd_free((void *)tv->itemOld.lParam);
        break;
    }
}

static INT_PTR CALLBACK dialog_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    FILEDLG *dialog = message == WM_INITDIALOG ? (FILEDLG *)lparam : dialog_of(hwnd);
    if (!dialog)
        return FALSE;
    switch (message) {
    case WM_INITDIALOG: {
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)dialog);
        dialog->Hwnd = hwnd;
        RECT unit = {0, 0, 4, 8};
        MapDialogRect(hwnd, &unit);
        dialog->UnitX = unit.right ? unit.right : 6;
        dialog->UnitY = unit.bottom ? unit.bottom : 13;
        dialog->Font = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
        HDC screen = GetDC(hwnd);
        dialog->Dpi = screen ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
        if (screen)
            ReleaseDC(hwnd, screen);
        if (!dialog->Dpi)
            dialog->Dpi = 96;
        /* the pictures and the pane of the shell are asked through its objects. */
        dialog->ComInitialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        dialog->TreeWidth = P(222);
        dialog->PreviewWidth = P(260);
        dialog->PreviewShown = g_preview_shown;
        dialog->View = VIEW_DETAILS;
        dialog->TreeHidden = dialog->FoldersHidden = FALSE;
        dialog->BandTop = dialog->Dragging = 0;
        dialog->LargeSize = 0;
        dialog->ShownCount = 0;
        dialog->Find[0] = 0;
        /* an empty title, as Paint.NET sets it, leaves the default one. */
        SetWindowTextW(hwnd, dialog->Title && dialog->Title[0] ? dialog->Title
                             : (dialog->Options & FOS_PICKFOLDERS) ? L"Select Folder"
                             : dialog->Save ? L"Save As" : L"Open");
        load_images(dialog);
        create_controls(dialog);
        FdcButtonCheck(dialog->PreviewButton, dialog->PreviewShown);
        /* laid out before it has text, since a box that grows while holding text keeps it scrolled. */
        dialog->Showing = TRUE;
        layout(dialog);
        fill_types(dialog);
        tree_build(dialog);
        SendMessageW(hwnd, DM_SETDEFID, IDOK, 0);
        WCHAR start[MAX_PATH];
        dialog->Showing = FALSE;
        if (!starting_folder(dialog, start))
            start[0] = 0;
        dialog->Showing = TRUE;
        if (!navigate(dialog, start, TRUE, TRUE))
            navigate(dialog, L"", TRUE, TRUE);
        if (g_last_view != VIEW_DETAILS)
            set_view(dialog, g_last_view);
        if (dialog->InitialName) {
            dialog->SyncingName = TRUE;
            SetWindowTextW(dialog->NameEdit, dialog->InitialName);
            dialog->SyncingName = FALSE;
        }
        layout(dialog);
        if (dialog->Events.Initialized)
            dialog->Events.Initialized(dialog, dialog->Context);
        look_for_close(dialog);
        SetFocus(dialog->NameEdit);
        /* the box selects all of its text when it takes the focus. a name to save under has its extension left out. */
        if (dialog->InitialName && dialog->Save && dialog->NameEdit)
            SendMessageW(dialog->NameEdit, EM_SETSEL, 0, base_length(dialog->InitialName));
        return FALSE;
    }
    case WM_SIZE:
        layout(dialog);
        return FALSE;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *info = (MINMAXINFO *)lparam;
        if (!dialog->Dpi || !dialog->NameCombo)
            return FALSE;
        RECT frame = {0, 0, 0, 0};
        AdjustWindowRectEx(&frame, GetWindowLongW(hwnd, GWL_STYLE), FALSE, GetWindowLongW(hwnd, GWL_EXSTYLE));
        int band = P(37) + band_height(dialog) + (frame.bottom - frame.top);
        info->ptMinTrackSize.x = P(520) + (frame.right - frame.left);
        info->ptMinTrackSize.y = band + (dialog->FoldersHidden ? 0 : P(31) + P(140));
        /* folded down to its name, the dialog only grows sideways. */
        if (dialog->FoldersHidden)
            info->ptMaxTrackSize.y = band;
        return TRUE;
    }
    case WM_ERASEBKGND: {
        /* white behind the address and the panes, the face of a dialog behind the name and the buttons. */
        RECT client, band;
        GetClientRect(hwnd, &client);
        band = client;
        band.top = dialog->BandTop;
        client.bottom = band.top;
        FillRect((HDC)wparam, &client, (HBRUSH)GetStockObject(WHITE_BRUSH));
        FillRect((HDC)wparam, &band, GetSysColorBrush(COLOR_BTNFACE));
        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, 1);
        return TRUE;
    }
    case WM_TIMER:
        if (wparam == TIMER_THUMBNAILS)
            next_thumbnail(dialog);
        return TRUE;
    case WM_CONTEXTMENU:
        if ((HWND)wparam == dialog->List) {
            list_menu(dialog, (short)LOWORD(lparam), (short)HIWORD(lparam));
            return TRUE;
        }
        return FALSE;
    case WM_SETCURSOR: {
        POINT point;
        GetCursorPos(&point);
        ScreenToClient(hwnd, &point);
        if ((HWND)wparam != hwnd || LOWORD(lparam) != HTCLIENT || !divider_at(dialog, point))
            return FALSE;
        SetCursor(LoadCursorW(nullptr, (LPCWSTR)IDC_SIZEWE));
        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, TRUE);
        return TRUE;
    }
    case WM_LBUTTONDOWN: {
        POINT point = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
        dialog->Dragging = divider_at(dialog, point);
        if (dialog->Dragging)
            SetCapture(hwnd);
        return TRUE;
    }
    case WM_MOUSEMOVE:
        if (dialog->Dragging && GetCapture() == hwnd) {
            RECT client;
            GetClientRect(hwnd, &client);
            int x = (short)LOWORD(lparam);
            if (dialog->Dragging == 1)
                dialog->TreeWidth = x < P(60) ? P(60) : x;
            else
                dialog->PreviewWidth = client.right - x < P(60) ? P(60) : client.right - x;
            layout(dialog);
        }
        return TRUE;
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        if (dialog->Dragging) {
            dialog->Dragging = 0;
            if (message == WM_LBUTTONUP)
                ReleaseCapture();
        }
        return TRUE;
    case WM_COMMAND: {
        int id = LOWORD(wparam), code = HIWORD(wparam);
        switch (id) {
        case IDOK:
            on_ok(dialog);
            return TRUE;
        case IDCANCEL:
            end_dialog(dialog, HRESULT_FROM_WIN32(ERROR_CANCELLED), IDCANCEL);
            return TRUE;
        case IDC_BACK:
            go_back(dialog);
            return TRUE;
        case IDC_FORWARD:
            go_forward(dialog);
            return TRUE;
        case IDC_RECENT:
            recent_menu(dialog);
            return TRUE;
        case IDC_UP:
            go_up(dialog);
            return TRUE;
        case IDC_NEWFOLDER:
            new_folder(dialog);
            return TRUE;
        case IDC_ADDRESS:
            on_address(dialog, code);
            return TRUE;
        case IDC_SEARCH:
            if (code == EN_CHANGE && !dialog->Busy) {
                GetWindowTextW(dialog->Search, dialog->Find, MAX_PATH);
                StrTrimW(dialog->Find, L" ");
                dialog->Busy++;
                list_fill(dialog);
                dialog->Busy--;
            }
            return TRUE;
        case IDC_ORGANIZE:
            organize_menu(dialog);
            return TRUE;
        case IDC_VIEW:
            /* the button goes from the details to the large icons and back. */
            set_view(dialog, dialog->View == VIEW_DETAILS ? VIEW_LARGE : VIEW_DETAILS);
            return TRUE;
        case IDC_VIEWMENU:
            view_menu(dialog);
            return TRUE;
        case IDC_PREVIEWPANE:
            show_preview(dialog, !dialog->PreviewShown);
            return TRUE;
        case IDC_HIDEFOLDERS:
            hide_folders(dialog, !dialog->FoldersHidden);
            return TRUE;
        case IDC_NAME:
            if ((code == CBN_EDITCHANGE || code == CBN_SELCHANGE) && !dialog->SyncingName)
                dialog->NameFromList = FALSE;
            return FALSE;
        case IDC_TYPE:
            if (code == CBN_SELCHANGE)
                on_type_changed(dialog);
            return TRUE;
        case IDC_READONLY:
            if (code == BN_CLICKED)
                dialog->ReadOnlyChecked = SendMessageW(dialog->ReadOnlyBox, BM_GETCHECK, 0, 0) == BST_CHECKED;
            return TRUE;
        default:
            if (id >= IDC_CUSTOM_BASE)
                on_control_command(dialog, id, code);
            return FALSE;
        }
    }
    case WM_NOTIFY: {
        NMHDR *header = (NMHDR *)lparam;
        if (header->idFrom == IDC_LIST)
            on_list_notify(dialog, header);
        else if (header->idFrom == IDC_TREE)
            on_tree_notify(dialog, header);
        return FALSE;
    }
    case CDM_GETSPEC:
    case CDM_GETFILEPATH:
    case CDM_GETFOLDERPATH: {
        WCHAR text[MAX_PATH * 2];
        text[0] = 0;
        if (message == CDM_GETFOLDERPATH) {
            lstrcpynW(text, dialog->Folder, MAX_PATH);
        } else {
            name_text(dialog, text, RTL_NUMBER_OF(text));
            if (message == CDM_GETFILEPATH && text[0] != L'"') {
                WCHAR full[MAX_PATH];
                if (resolve_name(dialog, text, full))
                    lstrcpynW(text, full, RTL_NUMBER_OF(text));
            }
        }
        int needed = lstrlenW(text) + 1;
        if (lparam && (int)wparam >= needed)
            lstrcpyW((WCHAR *)lparam, text);
        SetWindowLongPtrW(hwnd, DWLP_MSGRESULT, needed);
        return TRUE;
    }
    case CDM_SETCONTROLTEXT:
    case CDM_HIDECONTROL: {
        /* the controls under their dlgs.h ids. */
        HWND control = nullptr;
        switch (wparam) {
        case IDOK:
            control = dialog->OkButton;
            break;
        case IDCANCEL:
            control = dialog->CancelButton;
            break;
        case 0x441:
            control = dialog->TypeLabel;
            break;
        case 0x442:
            control = dialog->NameLabelWindow;
            break;
        case 0x470:
            control = dialog->TypeCombo;
            break;
        case 0x480:
        case 0x47c:
            control = dialog->NameEdit;
            break;
        case 0x410:
            control = dialog->ReadOnlyBox;
            break;
        }
        if (control) {
            if (message == CDM_SETCONTROLTEXT)
                SetWindowTextW(control, (LPCWSTR)lparam);
            else
                ShowWindow(control == dialog->NameEdit ? dialog->NameCombo : control, SW_HIDE);
            layout(dialog);
        }
        return TRUE;
    }
    case CDM_SETDEFEXT:
        FdSetDefaultExtension(dialog, (LPCWSTR)lparam);
        return TRUE;
    case WM_FD_CLOSE:
        dialog->Closed = TRUE;
        end_dialog(dialog, dialog->CloseResult, IDABORT);
        return TRUE;
    case WM_FD_NAVIGATE:
        if (lparam) {
            navigate(dialog, (LPCWSTR)lparam, TRUE, TRUE);
            if (wparam)
                fd_free((void *)lparam);
        }
        return TRUE;
    case WM_DESTROY:
        if (dialog->Events.Closing)
            dialog->Events.Closing(dialog, dialog->Context);
        if (dialog->Tree)
            SendMessageW(dialog->Tree, TVM_DELETEITEM, 0, (LPARAM)TVI_ROOT);
        KillTimer(hwnd, TIMER_THUMBNAILS);
        dialog->Rename = nullptr;
        free_entries(dialog);
        return FALSE;
    case WM_NCDESTROY:
        if (dialog->Images)
            ImageList_Destroy(dialog->Images);
        if (dialog->LargeImages)
            ImageList_Destroy(dialog->LargeImages);
        dialog->Images = dialog->LargeImages = nullptr;
        dialog->Hwnd = dialog->Back = dialog->Forward = dialog->Recent = dialog->Up = dialog->NewFolder = dialog->Address =
            dialog->Search = dialog->Bar = dialog->Organize = dialog->ViewButton = dialog->ViewMenu = dialog->PreviewButton =
                dialog->Tree = dialog->List = dialog->Preview = dialog->NameLabelWindow = dialog->NameCombo =
                    dialog->NameEdit = dialog->TypeLabel = dialog->TypeCombo = dialog->OkButton = dialog->CancelButton =
                        dialog->ReadOnlyBox = dialog->HideFolders = dialog->Rename = nullptr;
        if (dialog->ComInitialized)
            CoUninitialize();
        dialog->ComInitialized = FALSE;
        for (FD_CONTROL *c = dialog->Controls; c; c = c->Next) {
            c->Window = c->Label = nullptr;
            for (struct _FD_ITEM *i = c->Items; i; i = i->Next)
                i->Window = nullptr;
        }
        return FALSE;
    }
    return FALSE;
}

/* ------------------------------------------------------------------ showing */

HRESULT FdShow(FILEDLG *dialog, HWND owner)
{
    static const INITCOMMONCONTROLSEX classes = {sizeof(INITCOMMONCONTROLSEX),
                                                  ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES};
    /* a captioned frame sized in dialog units, in Segoe UI 9. */
    static const WORD tmpl[] = {
        0, 0, 0, 0, 0, 0, 0, 480, 280, 0, 0, 0, 9, 'S', 'e', 'g', 'o', 'e', ' ', 'U', 'I', 0,
    };
    WORD *copy = HeapAlloc(GetProcessHeap(), 0, sizeof(tmpl));
    if (!copy)
        return E_OUTOFMEMORY;
    memcpy(copy, tmpl, sizeof(tmpl));
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN | DS_MODALFRAME | DS_SETFONT |
                  DS_CENTER | WS_VISIBLE;
    copy[0] = LOWORD(style);
    copy[1] = HIWORD(style);
    InitCommonControlsEx(&classes);
    if (!FdcRegister()) {
        HeapFree(GetProcessHeap(), 0, copy);
        return E_OUTOFMEMORY;
    }
    dialog->Owner = owner;
    dialog->ThreadId = GetCurrentThreadId();
    dialog->Closed = FALSE;
    dialog->Result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    free_results(dialog);
    ULONG_PTR controls = DlgActivateControls();
    INT_PTR answer = DialogBoxIndirectParamW(g_comdlg32, (LPCDLGTEMPLATEW)copy, owner, dialog_proc, (LPARAM)dialog);
    DlgDeactivateControls(controls);
    HeapFree(GetProcessHeap(), 0, copy);
    dialog->Showing = FALSE;
    if (answer == -1)
        return HRESULT_FROM_WIN32(GetLastError() ? GetLastError() : ERROR_INVALID_PARAMETER);
    return dialog->Result;
}
