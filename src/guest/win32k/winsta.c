/*
 * window stations live under \Sessions\1\Windows\WindowStations and contain desktops. each process has a station and
 * each thread a desktop, inherited from the requested winsta\desktop or WinSta0\Default. all desktops share the host
 * display; only namespace, handle and access rules differ.
 */
#include "win32k.h"

#define WINSTA_ROOT_S0 L"\\Sessions\\0\\Windows\\WindowStations\\"
#define WINSTA_ROOT L"\\Sessions\\1\\Windows\\WindowStations\\"

NTKERNELAPI ULONG NTAPI PsGetProcessSessionId(PEPROCESS process);
NTKERNELAPI PVOID NTAPI PsReferencePrimaryToken(PEPROCESS process);
NTKERNELAPI void NTAPI PsDereferencePrimaryToken(PVOID token);
#ifdef __x86_64__
NTKERNELAPI NTSTATUS NTAPI SeQuerySessionIdToken(PVOID token, PULONG session);
NTKERNELAPI NTSTATUS NTAPI SeQueryAuthenticationIdToken(PVOID token, PLUID id);
NTKERNELAPI NTSTATUS NTAPI ZwCreateDirectoryObject(
  PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
#else
NTKERNELAPI NTSTATUS NTAPI ObCreateDirectory(PCWSTR path);
#endif
#ifndef WINSTA_ALL_ACCESS
#define WINSTA_ALL_ACCESS 0x37F
#endif
#ifndef DESKTOP_ALL_ACCESS
#define DESKTOP_ALL_ACCESS 0x1FF
#endif
#ifndef CWF_CREATE_ONLY
#define CWF_CREATE_ONLY 0x1
#endif
#ifndef WSF_VISIBLE
#define WSF_VISIBLE 0x1
#endif
#ifndef UOI_FLAGS
#define UOI_FLAGS 1
#endif
#ifndef UOI_NAME
#define UOI_NAME 2
#endif
#ifndef UOI_TYPE
#define UOI_TYPE 3
#endif
#ifndef UOI_USER_SID
#define UOI_USER_SID 4
#endif
#ifndef UOI_HEAPSIZE
#define UOI_HEAPSIZE 5
#endif
#ifndef UOI_IO
#define UOI_IO 6
#endif
#ifndef UOI_TIMERPROC_EXCEPTION_SUPPRESSION
#define UOI_TIMERPROC_EXCEPTION_SUPPRESSION 7
#endif
#define DESKTOP_HEAP_KB 20480

typedef struct W32WINSTA {
    LIST_ENTRY Links;
    LIST_ENTRY Desktops;
    ULONG Flags;
    ULONG SessionId;
    WCHAR Name[64];
} W32WINSTA;

typedef struct W32DESKTOP {
    LIST_ENTRY Links;
    W32WINSTA *WinSta; /* referenced. */
    ULONG Flags;
    ULONG HeapKb;
    WCHAR Name[64];
} W32DESKTOP;

static POBJECT_TYPE g_winsta_type;

static ULONG status_error(NTSTATUS status)
{
    switch (status) {
    case STATUS_OBJECT_NAME_INVALID:
        return ERROR_INVALID_NAME;
    case STATUS_OBJECT_NAME_NOT_FOUND:
        return ERROR_FILE_NOT_FOUND;
    case STATUS_OBJECT_PATH_NOT_FOUND:
        return ERROR_PATH_NOT_FOUND;
    case STATUS_ACCESS_VIOLATION:
        return ERROR_NOACCESS;
    case STATUS_INSUFFICIENT_RESOURCES:
    case STATUS_NO_MEMORY:
        return ERROR_NOT_ENOUGH_MEMORY;
    case STATUS_INVALID_HANDLE:
        return ERROR_INVALID_HANDLE;
    default:
        return ERROR_INVALID_PARAMETER;
    }
}
static POBJECT_TYPE g_desktop_type;
static LIST_ENTRY g_winstas = {&g_winstas, &g_winstas};
static W32WINSTA *g_winsta0;
static W32DESKTOP *g_default;

static void delete_desktop(PVOID object)
{
    W32DESKTOP *d = object;
    if (d->WinSta) {
        UserEnter();
        RemoveEntryList(&d->Links);
        UserLeave();
        ObDereferenceObject(d->WinSta);
    }
}

static void types(void)
{
    if (g_winsta_type)
        return;
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = STANDARD_RIGHTS_REQUIRED | WINSTA_ALL_ACCESS;
    ObSetGenericMapping(&init, 0x20303, 0x2001C, 0x20060, 0xF037F);
    g_winsta_type = ObCreateObjectType(L"WindowStation", &init);
    init.ValidAccessMask = STANDARD_RIGHTS_REQUIRED | DESKTOP_ALL_ACCESS;
    init.DeleteProcedure = delete_desktop;
    ObSetGenericMapping(&init, 0x20041, 0x200BE, 0x20100, 0xF01FF);
    g_desktop_type = ObCreateObjectType(L"Desktop", &init);
}

static void copy_name(WCHAR *out, const WCHAR *name, ULONG chars)
{
    if (chars > 63)
        chars = 63;
    memcpy(out, name, chars * sizeof(WCHAR));
    out[chars] = 0;
}

static BOOLEAN g_session0_dirs_ready;

static void ensure_session0_dir(void)
{
  if (g_session0_dirs_ready)
    return;
  static const PCWSTR dirs[] = {
    L"\\Sessions\\0",
    L"\\Sessions\\0\\Windows",
    L"\\Sessions\\0\\Windows\\WindowStations",
  };
  for (ULONG i = 0; i < RTL_NUMBER_OF(dirs); i++) {
#ifdef __x86_64__
    UNICODE_STRING us;
    RtlInitUnicodeString(&us, dirs[i]);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(
      &oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE | OBJ_PERMANENT,
      nullptr, nullptr);
    HANDLE h = nullptr;
    if (NT_SUCCESS(ZwCreateDirectoryObject(&h, 0xF000Fu, &oa)))
      ZwClose(h);
#else
    ObCreateDirectory(dirs[i]);
#endif
  }
  g_session0_dirs_ready = TRUE;
}

static void process_session_and_luid(PEPROCESS proc, PULONG session_out,
                                     PULONG luid_low_out)
{
  ULONG session = 1;
  ULONG luid_low = 0x3e7u;
  if (!proc)
    proc = PsGetCurrentProcess();
  if (proc) {
#ifdef __x86_64__
    PVOID token = PsReferencePrimaryToken(proc);
    if (token) {
      ULONG tok_sess = 1;
      if (NT_SUCCESS(SeQuerySessionIdToken(token, &tok_sess)))
        session = tok_sess;
      LUID auth = {};
      if (NT_SUCCESS(SeQueryAuthenticationIdToken(token, &auth)))
        luid_low = auth.LowPart;
      PsDereferencePrimaryToken(token);
    }
    else {
      session = PsGetProcessSessionId(proc);
    }
#else
    session = PsGetProcessSessionId(proc);
#endif
  }
  if (session_out)
    *session_out = session;
  if (luid_low_out)
    *luid_low_out = luid_low;
}

static NTSTATUS winsta_by_name_in(ULONG session, PCWSTR name, ULONG chars,
                                  BOOLEAN create, BOOLEAN create_only,
                                  W32WINSTA **out, BOOLEAN *created)
{
    types();
    PCWSTR root = session == 0 ? WINSTA_ROOT_S0 : WINSTA_ROOT;
    if (session == 0)
      ensure_session0_dir();
    WCHAR path[160];
    ULONG prefix = (ULONG)wcslen(root);
    if (!chars || chars > 63)
        return STATUS_OBJECT_NAME_INVALID;
    memcpy(path, root, prefix * sizeof(WCHAR));
    memcpy(path + prefix, name, chars * sizeof(WCHAR));
    path[prefix + chars] = 0;
    UNICODE_STRING us;
    RtlInitUnicodeString(&us, path);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE h;
    NTSTATUS status = ObOpenObjectByName(&oa, g_winsta_type, KernelMode, nullptr, WINSTA_ALL_ACCESS, nullptr, &h);
    if (NT_SUCCESS(status)) {
        if (create_only) {
            ZwClose(h);
            return STATUS_OBJECT_NAME_COLLISION;
        }
        status = ObReferenceHandle(h, g_winsta_type, KernelMode, (PVOID *)out, nullptr);
        ZwClose(h);
        if (created)
            *created = FALSE;
        return status;
    }
    if (!create)
        return status;
    W32WINSTA *w;
    status = ObCreateObject(g_winsta_type, nullptr, KernelMode, sizeof(*w), (PVOID *)&w);
    if (!NT_SUCCESS(status))
        return status;
    memset(w, 0, sizeof(*w));
    InitializeListHead(&w->Desktops);
    w->SessionId = session;
    copy_name(w->Name, name, chars);
    UserEnter();
    InsertTailList(&g_winstas, &w->Links);
    UserLeave();
    oa.Attributes |= OBJ_PERMANENT;
    ObReferenceObject(w);
    status = ObInsertObjectNamed(w, &oa, WINSTA_ALL_ACCESS, KernelMode, &h);
    if (!NT_SUCCESS(status))
        return status;
    ZwClose(h);
    *out = w;
    if (created)
        *created = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS winsta_by_name(PCWSTR name, ULONG chars, BOOLEAN create,
                               BOOLEAN create_only, W32WINSTA **out,
                               BOOLEAN *created)
{
  return winsta_by_name_in(1, name, chars, create, create_only, out, created);
}

static W32DESKTOP *find_desktop(W32WINSTA *w, PCWSTR name, ULONG chars)
{
    for (PLIST_ENTRY l = w->Desktops.Flink; l != &w->Desktops; l = l->Flink) {
        W32DESKTOP *d = CONTAINING_RECORD(l, W32DESKTOP, Links);
        if (wcslen(d->Name) == chars && !_wcsnicmp(d->Name, name, chars))
            return d;
    }
    return nullptr;
}

/* create a missing desktop and return a reference. */
static NTSTATUS desktop_in(W32WINSTA *w, PCWSTR name, ULONG chars, BOOLEAN create, W32DESKTOP **out,
                           BOOLEAN *created)
{
    if (!chars || chars > 63)
        return STATUS_OBJECT_NAME_INVALID;
    UserEnter();
    W32DESKTOP *d = find_desktop(w, name, chars);
    if (d)
        ObReferenceObject(d);
    UserLeave();
    if (created)
        *created = FALSE;
    if (d || !create) {
        *out = d;
        return d ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
    }
    NTSTATUS status = ObCreateObject(g_desktop_type, nullptr, KernelMode, sizeof(*d), (PVOID *)&d);
    if (!NT_SUCCESS(status))
        return status;
    memset(d, 0, sizeof(*d));
    copy_name(d->Name, name, chars);
    d->HeapKb = DESKTOP_HEAP_KB;
    ObReferenceObject(w);
    d->WinSta = w;
    UserEnter();
    InsertTailList(&w->Desktops, &d->Links);
    UserLeave();
    *out = d;
    if (created)
        *created = TRUE;
    return STATUS_SUCCESS;
}

/* retain WinSta0 and its Default and Winlogon desktops for the session. */
static void interactive(void)
{
    if (g_winsta0)
        return;
    W32WINSTA *w;
    if (!NT_SUCCESS(winsta_by_name(L"WinSta0", 7, TRUE, FALSE, &w, nullptr)))
        return;
    w->Flags = WSF_VISIBLE;
    W32DESKTOP *d, *logon;
    /* console users share the station and default desktop; the logon desktop belongs to the system. */
    ObSetInteractiveSecurity(w, TRUE);
    if (NT_SUCCESS(desktop_in(w, L"Default", 7, TRUE, &d, nullptr))) {
        ObSetInteractiveSecurity(d, TRUE);
        g_default = d;
    }
    if (NT_SUCCESS(desktop_in(w, L"Winlogon", 8, TRUE, &logon, nullptr))) {
        ObSetInteractiveSecurity(logon, FALSE);
        ObDereferenceObject(logon);
    }
    g_winsta0 = w;
}

static void start_objects(W32PROCESS *p, W32WINSTA **winsta, W32DESKTOP **desktop)
{
  interactive();
  *winsta = nullptr;
  *desktop = nullptr;
  ULONG session = 1;
  ULONG luid_low = 0x3e7u;
  process_session_and_luid(p ? p->Process : nullptr, &session, &luid_low);
  PCWSTR info = p->DesktopInfo, slash = wcschr(info, L'\\');
  if (info[0] && slash) {
    W32WINSTA *w;
    if (NT_SUCCESS(winsta_by_name_in(session, info, (ULONG)(slash - info),
                                     FALSE, FALSE, &w, nullptr))) {
      W32DESKTOP *d;
      if (NT_SUCCESS(desktop_in(w, slash + 1, (ULONG)wcslen(slash + 1), FALSE,
                                &d, nullptr))) {
        *winsta = w;
        *desktop = d;
        return;
      }
      ObDereferenceObject(w);
    }
  }
  if (session == 0) {
    WCHAR svc_name[48] = {};
    _snwprintf(svc_name, RTL_NUMBER_OF(svc_name) - 1, L"Service-0x0-%x$",
               luid_low);
    W32WINSTA *w = nullptr;
    BOOLEAN created = FALSE;
    if (NT_SUCCESS(winsta_by_name_in(0, svc_name, (ULONG)wcslen(svc_name), TRUE,
                                     FALSE, &w, &created))) {
      if (created) {
        w->Flags = 0;
      }
      W32DESKTOP *d = nullptr;
      if (NT_SUCCESS(desktop_in(w, L"Default", 7, TRUE, &d, nullptr))) {
        *winsta = w;
        *desktop = d;
        return;
      }
      ObDereferenceObject(w);
    }
  }
  if (g_winsta0 && g_default) {
    ObReferenceObject(g_winsta0);
    ObReferenceObject(g_default);
    *winsta = g_winsta0;
    *desktop = g_default;
  }
}

static W32WINSTA *process_winsta(W32PROCESS *p)
{
    if (!p->WinSta) {
        W32WINSTA *w;
        W32DESKTOP *d;
        start_objects(p, &w, &d);
        p->WinSta = w;
        if (d)
            ObDereferenceObject(d);
    }
    return p->WinSta;
}

static W32DESKTOP *thread_desktop(W32THREAD *t)
{
    if (!t->Desktop) {
        W32WINSTA *w;
        W32DESKTOP *d;
        start_objects(t->Process, &w, &d);
        if (w)
            ObDereferenceObject(w);
        t->Desktop = d;
    }
    return t->Desktop;
}

/* input is assigned to WinSta0\Default. */
BOOLEAN WinStaOnInputDesktop(void)
{
    W32THREAD *t = W32GetThread();
    W32DESKTOP *d = t ? thread_desktop(t) : nullptr;
    return !d || !g_default || d == g_default;
}

void WinStaFreeProcess(W32PROCESS *p)
{
    if (p->WinSta)
        ObDereferenceObject(p->WinSta);
    p->WinSta = nullptr;
}

void WinStaFreeThread(W32THREAD *t)
{
    if (t->Desktop)
        ObDereferenceObject(t->Desktop);
    t->Desktop = nullptr;
}

/* use the leaf name of either a relative or full path. */
static NTSTATUS capture_name(POBJECT_ATTRIBUTES user, OBJECT_ATTRIBUTES *oa, UNICODE_STRING *name, PCWSTR *leaf,
                             ULONG *chars)
{
    NTSTATUS status = ObCaptureObjectAttributes(user, oa, name);
    if (!NT_SUCCESS(status))
        return status;
    PCWSTR s = name->Buffer;
    ULONG n = name->Length / sizeof(WCHAR);
    for (ULONG i = n; i > 0; i--) {
        if (s[i - 1] == L'\\') {
            s += i;
            n -= i;
            break;
        }
    }
    *leaf = s;
    *chars = n;
    return STATUS_SUCCESS;
}

static void free_name(UNICODE_STRING *name)
{
    if (name->Buffer)
        ExFreePool(name->Buffer);
}

/* Windows generic-rights mappings for stations and desktops. */
static ACCESS_MASK map_access(PVOID object, ACCESS_MASK access)
{
    BOOLEAN station = ObGetObjectType(object) == g_winsta_type;
    ACCESS_MASK all = station ? WINSTA_ALL_ACCESS : DESKTOP_ALL_ACCESS;
    if (access & (MAXIMUM_ALLOWED | GENERIC_ALL))
        return all | 0xF0000;
    ACCESS_MASK mapped = access & (all | 0x1F0000);
    if (access & GENERIC_READ)
        mapped |= 0x20000 | (station ? 0x1 | 0x2 | 0x100 | 0x200 : 0x1 | 0x40);
    if (access & GENERIC_WRITE)
        mapped |= 0x20000 | (station ? 0x4 | 0x8 | 0x10 : 0x2 | 0x4 | 0x8 | 0x10 | 0x20 | 0x80);
    if (access & GENERIC_EXECUTE)
        mapped |= 0x20000 | (station ? 0x20 | 0x40 : 0x100);
    return mapped;
}

static HANDLE insert(PVOID object, ACCESS_MASK access, ULONG attributes)
{
    HANDLE h = nullptr;
    ObReferenceObject(object);
    NTSTATUS status = ObInsertObject(object, map_access(object, access), attributes & OBJ_INHERIT, &h);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(status_error(status));
        return nullptr;
    }
    return h;
}

/* check the existing object's descriptor before granting a handle. */
static HANDLE insert_open(PVOID object, ACCESS_MASK access, ULONG attributes)
{
    ACCESS_MASK granted;
    NTSTATUS status = ObCheckOpenAccess(object, access, UserMode, &granted);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(status_error(status));
        return nullptr;
    }
    return insert(object, granted, attributes);
}

/* build a new object descriptor from the caller's security attributes. */
static BOOL assign_new(PVOID object, OBJECT_ATTRIBUTES *oa)
{
    NTSTATUS status = ObAssignSecurity(object, oa, nullptr, UserMode);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(status_error(status));
        return FALSE;
    }
    return TRUE;
}

HWINSTA NTAPI NtUserCreateWindowStation(POBJECT_ATTRIBUTES attributes, ACCESS_MASK access, HANDLE keyboard,
                                        DWORD offset, PVOID table, PUNICODE_STRING klid, DWORD locale)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name = {};
    PCWSTR leaf;
    ULONG chars;
    NTSTATUS status = capture_name(attributes, &oa, &name, &leaf, &chars);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(status_error(status));
        return nullptr;
    }
    ULONG session = 1;
    ULONG luid_low = 0x3e8d2u;
    process_session_and_luid(PsGetCurrentProcess(), &session, &luid_low);
    WCHAR service[48] = {};
    if (!chars) {
      _snwprintf(service, RTL_NUMBER_OF(service) - 1, L"Service-0x0-%x$",
                 luid_low);
      leaf = service;
      chars = (ULONG)wcslen(service);
    }
    W32WINSTA *w;
    BOOLEAN created;
    status = winsta_by_name_in(
      session, leaf, chars, TRUE,
      (oa.Attributes & OBJ_OPENIF) == 0 && (locale & CWF_CREATE_ONLY),
      &w, &created);
    free_name(&name);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(status == STATUS_OBJECT_NAME_COLLISION ? ERROR_ALREADY_EXISTS : status_error(status));
        return nullptr;
    }
    /* apply caller-supplied security attributes to a new station. */
    if (created && oa.SecurityDescriptor) {
        status = ObReplaceSecurity(w, &oa, UserMode);
        if (!NT_SUCCESS(status)) {
            W32SetLastError(status_error(status));
            ObDereferenceObject(w);
            return nullptr;
        }
    }
    HANDLE h = created ? insert(w, access, oa.Attributes) : insert_open(w, access, oa.Attributes);
    ObDereferenceObject(w);
    if (h)
        W32SetLastError(created ? ERROR_SUCCESS : ERROR_ALREADY_EXISTS);
    return (HWINSTA)h;
}

HWINSTA NTAPI NtUserCreateWindowStationEx(POBJECT_ATTRIBUTES attributes, ACCESS_MASK access, HANDLE keyboard,
                                          DWORD offset, PVOID table, PUNICODE_STRING klid, DWORD locale)
{
    return NtUserCreateWindowStation(attributes, access, keyboard, offset, table, klid, locale);
}

HWINSTA NTAPI NtUserOpenWindowStation(POBJECT_ATTRIBUTES attributes, ACCESS_MASK access)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name = {};
    PCWSTR leaf;
    ULONG chars;
    NTSTATUS status = capture_name(attributes, &oa, &name, &leaf, &chars);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(status_error(status));
        return nullptr;
    }
    interactive();
    ULONG session = 1;
    process_session_and_luid(PsGetCurrentProcess(), &session, nullptr);
    W32WINSTA *w;
    status = winsta_by_name_in(session, leaf, chars, FALSE, FALSE, &w, nullptr);
    if (!NT_SUCCESS(status) && session == 0)
      status = winsta_by_name_in(1, leaf, chars, FALSE, FALSE, &w, nullptr);
    free_name(&name);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(ERROR_FILE_NOT_FOUND);
        return nullptr;
    }
    HANDLE h = insert_open(w, access, oa.Attributes);
    ObDereferenceObject(w);
    return (HWINSTA)h;
}

/* use the supplied root station handle, or the caller's station. */
static W32WINSTA *root_winsta(HANDLE root)
{
    W32WINSTA *w = nullptr;
    if (root && NT_SUCCESS(ObReferenceHandle(root, g_winsta_type, UserMode, (PVOID *)&w, nullptr)))
        return w;
    UserEnter();
    w = process_winsta(W32GetProcess());
    if (w)
        ObReferenceObject(w);
    UserLeave();
    return w;
}

HDESK NTAPI NtUserCreateDesktopEx(POBJECT_ATTRIBUTES attributes, PUNICODE_STRING device, PVOID devmode, DWORD flags,
                                  ACCESS_MASK access, ULONG heap_kb)
{
    if (W32UiLimited(W32_UILIMIT_DESKTOP)) {
        W32SetLastError(ERROR_ACCESS_DENIED);
        return nullptr;
    }
    types();
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name = {};
    PCWSTR leaf;
    ULONG chars;
    NTSTATUS status = capture_name(attributes, &oa, &name, &leaf, &chars);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(status_error(status));
        return nullptr;
    }
    W32WINSTA *w = root_winsta(oa.RootDirectory);
    W32DESKTOP *d = nullptr;
    BOOLEAN created = FALSE;
    status = w ? desktop_in(w, leaf, chars, TRUE, &d, &created) : STATUS_INVALID_HANDLE;
    free_name(&name);
    if (w)
        ObDereferenceObject(w);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(status_error(status));
        return nullptr;
    }
    if (created) {
        d->Flags = flags;
        if (heap_kb)
            d->HeapKb = heap_kb;
        /* apply the supplied desktop descriptor; remove the desktop on access denial. */
        if (!assign_new(d, &oa)) {
            ObDereferenceObject(d);
            return nullptr;
        }
    }
    HANDLE h = created ? insert(d, access, oa.Attributes) : insert_open(d, access, oa.Attributes);
    ObDereferenceObject(d);
    if (h)
        W32SetLastError(created ? ERROR_SUCCESS : ERROR_ALREADY_EXISTS);
    return (HDESK)h;
}

HDESK NTAPI NtUserOpenDesktop(POBJECT_ATTRIBUTES attributes, DWORD flags, ACCESS_MASK access)
{
    types();
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name = {};
    PCWSTR leaf;
    ULONG chars;
    NTSTATUS status = capture_name(attributes, &oa, &name, &leaf, &chars);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(status_error(status));
        return nullptr;
    }
    W32WINSTA *w = root_winsta(oa.RootDirectory);
    W32DESKTOP *d = nullptr;
    status = w ? desktop_in(w, leaf, chars, FALSE, &d, nullptr) : STATUS_INVALID_HANDLE;
    free_name(&name);
    if (w)
        ObDereferenceObject(w);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(ERROR_FILE_NOT_FOUND);
        return nullptr;
    }
    HANDLE h = insert_open(d, access, oa.Attributes);
    ObDereferenceObject(d);
    return (HDESK)h;
}

HDESK NTAPI NtUserOpenInputDesktop(DWORD flags, BOOL inherit, ACCESS_MASK access)
{
    types();
    interactive();
    if (!g_default) {
        W32SetLastError(ERROR_ACCESS_DENIED);
        return nullptr;
    }
    return (HDESK)insert_open(g_default, access, inherit ? OBJ_INHERIT : 0);
}

NTKERNELAPI void NTAPI PsSetProcessWindowStation(PEPROCESS process, HANDLE station);

HWINSTA NTAPI NtUserGetProcessWindowStation(void)
{
    types();
    UserEnter();
    W32PROCESS *p = W32GetProcess();
    W32WINSTA *w = p ? process_winsta(p) : nullptr;
    if (w && !p->WinStaHandle)
        p->WinStaHandle = insert(w, 0xF0000 | WINSTA_ALL_ACCESS, 0);
    HANDLE h = p ? p->WinStaHandle : nullptr;
    UserLeave();
    return (HWINSTA)h;
}

BOOL NTAPI NtUserSetProcessWindowStation(HWINSTA handle)
{
    types();
    W32WINSTA *w;
    NTSTATUS status = ObReferenceHandle(handle, g_winsta_type, UserMode, (PVOID *)&w, nullptr);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    UserEnter();
    W32PROCESS *p = W32GetProcess();
    if (p->WinSta)
        ObDereferenceObject(p->WinSta);
    p->WinSta = w;
    p->WinStaHandle = handle;
    PsSetProcessWindowStation(PsGetCurrentProcess(), handle);
    UserLeave();
    return TRUE;
}

HDESK NTAPI NtUserGetThreadDesktop(DWORD tid, HDESK console)
{
    types();
    UserEnter();
    W32THREAD *t = tid ? W32LookupThread((HANDLE)(ULONG_PTR)tid) : nullptr;
    HANDLE h = nullptr;
    if (!t || t->Process != W32GetProcess()) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
    } else {
        W32DESKTOP *d = thread_desktop(t);
        if (d && !t->DesktopHandle)
            t->DesktopHandle = insert(d, 0xF0000 | DESKTOP_ALL_ACCESS, 0);
        h = t->DesktopHandle;
    }
    UserLeave();
    return (HDESK)h;
}

/* threads with windows or hooks cannot change desktop, as on Windows. */
BOOL NTAPI NtUserSetThreadDesktop(HDESK handle)
{
    types();
    W32DESKTOP *d;
    NTSTATUS status = ObReferenceHandle(handle, g_desktop_type, UserMode, (PVOID *)&d, nullptr);
    if (!NT_SUCCESS(status)) {
        W32SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    UserEnter();
    W32THREAD *t = W32GetThread();
    BOOL ok = TRUE;
    if (t->Desktop != d && WndThreadHasWindows(t)) {
        ok = FALSE;
    } else {
        if (t->Desktop)
            ObDereferenceObject(t->Desktop);
        t->Desktop = d;
        t->DesktopHandle = handle;
        d = nullptr;
    }
    UserLeave();
    if (d)
        ObDereferenceObject(d);
    if (!ok)
        W32SetLastError(ERROR_BUSY);
    return ok;
}

BOOL NTAPI NtUserCloseWindowStation(HWINSTA handle)
{
    types();
    UserEnter();
    W32PROCESS *p = W32GetProcess();
    BOOL current = p && p->WinStaHandle == (HANDLE)handle;
    UserLeave();
    if (current) {
        W32SetLastError(ERROR_BUSY);
        return FALSE;
    }
    W32WINSTA *w;
    if (!NT_SUCCESS(ObReferenceHandle(handle, g_winsta_type, UserMode, (PVOID *)&w, nullptr))) {
        W32SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    ObDereferenceObject(w);
    return NT_SUCCESS(ZwClose(handle));
}

BOOL NTAPI NtUserCloseDesktop(HDESK handle)
{
    types();
    UserEnter();
    BOOL current = W32GetThread()->DesktopHandle == (HANDLE)handle;
    UserLeave();
    if (current) {
        W32SetLastError(ERROR_BUSY);
        return FALSE;
    }
    W32DESKTOP *d;
    if (!NT_SUCCESS(ObReferenceHandle(handle, g_desktop_type, UserMode, (PVOID *)&d, nullptr))) {
        W32SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    ObDereferenceObject(d);
    return NT_SUCCESS(ZwClose(handle));
}

BOOL NTAPI NtUserSwitchDesktop(HDESK handle, DWORD flags, DWORD fade)
{
    if (W32UiLimited(W32_UILIMIT_DESKTOP)) {
        W32SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    types();
    W32DESKTOP *d;
    if (!NT_SUCCESS(ObReferenceHandle(handle, g_desktop_type, UserMode, (PVOID *)&d, nullptr))) {
        W32SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    BOOL ok = d->WinSta == g_winsta0;
    ObDereferenceObject(d);
    if (!ok)
        W32SetLastError(ERROR_ACCESS_DENIED);
    return ok;
}

static BOOL copy_out(PVOID info, DWORD length, const void *data, DWORD size, PDWORD needed)
{
    if (needed && !NT_SUCCESS(MimeCopyToUser(needed, &size, sizeof(size)))) {
        W32SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    if (length < size) {
        W32SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    if (size && !NT_SUCCESS(MimeCopyToUser(info, data, size))) {
        W32SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    return TRUE;
}

BOOL NTAPI NtUserGetObjectInformation(HANDLE handle, DWORD index, PVOID info, DWORD length, PDWORD needed)
{
    types();
    PVOID object;
    W32WINSTA *w = nullptr;
    W32DESKTOP *d = nullptr;
    if (NT_SUCCESS(ObReferenceHandle(handle, g_winsta_type, UserMode, &object, nullptr)))
        w = object;
    else if (NT_SUCCESS(ObReferenceHandle(handle, g_desktop_type, UserMode, &object, nullptr)))
        d = object;
    else {
        W32SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    BOOL ok;
    switch (index) {
    case UOI_FLAGS: {
        ULONG flags[3] = {FALSE, FALSE, w ? w->Flags : d->Flags};
        ok = copy_out(info, length, flags, sizeof(flags), needed);
        break;
    }
    case UOI_NAME: {
        PCWSTR name = w ? w->Name : d->Name;
        ok = copy_out(info, length, name, (DWORD)(wcslen(name) + 1) * sizeof(WCHAR), needed);
        break;
    }
    case UOI_TYPE: {
        PCWSTR type = w ? L"WindowStation" : L"Desktop";
        ok = copy_out(info, length, type, (DWORD)(wcslen(type) + 1) * sizeof(WCHAR), needed);
        break;
    }
    case UOI_USER_SID:
        /* no user is logged on to a private window station here. */
        ok = copy_out(info, length, nullptr, 0, needed);
        break;
    case UOI_HEAPSIZE: {
        ULONG kb = d ? d->HeapKb : 0;
        ok = copy_out(info, length, &kb, sizeof(kb), needed);
        break;
    }
    case UOI_IO: {
        BOOL io = d ? d == g_default : w == g_winsta0;
        ok = copy_out(info, length, &io, sizeof(io), needed);
        break;
    }
    case UOI_TIMERPROC_EXCEPTION_SUPPRESSION: {
        BOOL suppress = TRUE;
        ok = copy_out(info, length, &suppress, sizeof(suppress), needed);
        break;
    }
    default:
        W32SetLastError(ERROR_INVALID_PARAMETER);
        ok = FALSE;
        break;
    }
    ObDereferenceObject(object);
    return ok;
}

BOOL NTAPI NtUserSetObjectInformation(HANDLE handle, DWORD index, PVOID info, DWORD length)
{
    types();
    PVOID object;
    BOOL winsta = FALSE;
    if (NT_SUCCESS(ObReferenceHandle(handle, g_winsta_type, UserMode, &object, nullptr)))
        winsta = TRUE;
    else if (!NT_SUCCESS(ObReferenceHandle(handle, g_desktop_type, UserMode, &object, nullptr))) {
        W32SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    BOOL ok = FALSE;
    ULONG flags[3];
    if (index == UOI_FLAGS && length >= sizeof(flags) && NT_SUCCESS(MimeCopyFromUser(flags, info, sizeof(flags)))) {
        if (winsta)
            ((W32WINSTA *)object)->Flags = flags[2];
        else
            ((W32DESKTOP *)object)->Flags = flags[2];
        ok = TRUE;
    } else if (index == UOI_TIMERPROC_EXCEPTION_SUPPRESSION) {
        ok = TRUE;
    } else {
        W32SetLastError(ERROR_INVALID_PARAMETER);
    }
    ObDereferenceObject(object);
    return ok;
}

/* serialize a byte count, name count and consecutive station or desktop names. */
NTSTATUS NTAPI NtUserBuildNameList(HWINSTA handle, ULONG length, PVOID buffer, PULONG needed)
{
    types();
    interactive();
    W32WINSTA *w = nullptr;
    if (handle && !NT_SUCCESS(ObReferenceHandle(handle, g_winsta_type, UserMode, (PVOID *)&w, nullptr)))
        return STATUS_INVALID_HANDLE;
    ULONG size, count = 0;
    BYTE *list = W32Alloc(4096);
    if (!list) {
        if (w)
            ObDereferenceObject(w);
        return STATUS_NO_MEMORY;
    }
    WCHAR *names = (WCHAR *)(list + 8);
    ULONG at = 0;
    UserEnter();
    if (w) {
        for (PLIST_ENTRY l = w->Desktops.Flink; l != &w->Desktops; l = l->Flink) {
            W32DESKTOP *d = CONTAINING_RECORD(l, W32DESKTOP, Links);
            ULONG n = (ULONG)wcslen(d->Name) + 1;
            if ((at + n + 1) * sizeof(WCHAR) + 8 <= 4096) {
                memcpy(names + at, d->Name, n * sizeof(WCHAR));
                at += n;
                count++;
            }
        }
    } else {
        ULONG session = 1;
        process_session_and_luid(PsGetCurrentProcess(), &session, nullptr);
        for (PLIST_ENTRY l = g_winstas.Flink; l != &g_winstas; l = l->Flink) {
            W32WINSTA *each = CONTAINING_RECORD(l, W32WINSTA, Links);
            if (each->SessionId != session)
              continue;
            ULONG n = (ULONG)wcslen(each->Name) + 1;
            if ((at + n + 1) * sizeof(WCHAR) + 8 <= 4096) {
                memcpy(names + at, each->Name, n * sizeof(WCHAR));
                at += n;
                count++;
            }
        }
    }
    UserLeave();
    names[at] = 0;
    size = 8 + (at + 1) * sizeof(WCHAR);
    ((ULONG *)list)[0] = size;
    ((ULONG *)list)[1] = count;
    NTSTATUS status = STATUS_SUCCESS;
    if (needed)
        status = MimeCopyToUser(needed, &size, sizeof(size));
    if (NT_SUCCESS(status))
        status = length < size ? STATUS_BUFFER_TOO_SMALL : MimeCopyToUser(buffer, list, size);
    W32Free(list);
    if (w)
        ObDereferenceObject(w);
    return status;
}

#define GR_GDIOBJECTS 0
#define GR_USEROBJECTS 1
#define GR_GDIOBJECTS_PEAK 2
#define GR_USEROBJECTS_PEAK 4

/*
 * count process GDI and USER objects; GR_GLOBAL uses the caller. peaks are the highest queried counts, a guess at
 * Windows tracking.
 */
DWORD NTAPI NtUserGetGuiResources(HANDLE process, DWORD flags)
{
    static ULONG peaks[2];
    HANDLE pid = PsGetCurrentProcessId();
    if (process != (HANDLE)(LONG_PTR)-2) {
        PEPROCESS target;
        if (!NT_SUCCESS(ObReferenceObjectByHandle(process, 0x1000, PsProcessType, UserMode, (PVOID *)&target,
                                                  nullptr))) {
            W32SetLastError(ERROR_INVALID_HANDLE);
            return 0;
        }
        pid = PsGetProcessId(target);
        ObDereferenceObject(target);
    }
    if (flags != GR_GDIOBJECTS && flags != GR_USEROBJECTS && flags != GR_GDIOBJECTS_PEAK &&
        flags != GR_USEROBJECTS_PEAK) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    UserEnter();
    ULONG n = 0;
    if (flags == GR_GDIOBJECTS || flags == GR_GDIOBJECTS_PEAK) {
        n = GdiCountProcessObjects(pid);
        if (n > peaks[0])
            peaks[0] = n;
        if (flags == GR_GDIOBJECTS_PEAK)
            n = peaks[0];
    } else {
        for (PLIST_ENTRY l = W32Processes.Flink; l != &W32Processes; l = l->Flink) {
            W32PROCESS *p = CONTAINING_RECORD(l, W32PROCESS, Links);
            if (p->Pid == pid)
                n = WndCountProcessObjects(p);
        }
        if (n > peaks[1])
            peaks[1] = n;
        if (flags == GR_USEROBJECTS_PEAK)
            n = peaks[1];
    }
    UserLeave();
    return n;
}

HDESK NTAPI NtUserGetInputDesktop(void)
{
  types();
  interactive();
  W32DESKTOP *d = g_default;
  if (!d) {
    return nullptr;
  }

  HANDLE h = nullptr;
  if (!NT_SUCCESS(ObOpenObjectByPointer(d, 0, nullptr, DESKTOP_ALL_ACCESS,
                                        g_desktop_type, UserMode, &h))) {
    return nullptr;
  }

  return (HDESK)h;
}

BOOL NTAPI NtUserGetDesktopID(DWORD sid, ULONG_PTR *user_id)
{
  (void)sid;
  if (!user_id) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  types();
  interactive();
  ULONG_PTR id = (ULONG_PTR)g_default;
  return NT_SUCCESS(MimeCopyToUser(user_id, &id, sizeof(id)));
}

BOOL NTAPI NtUserLockWindowStation(HWINSTA handle)
{
  types();
  W32WINSTA *w = nullptr;
  if (!NT_SUCCESS(ObReferenceHandle(handle, g_winsta_type, UserMode,
                                    (PVOID *)&w, nullptr))) {
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  w->Flags |= 0x8000u;
  ObDereferenceObject(w);
  return TRUE;
}

BOOL NTAPI NtUserUnlockWindowStation(HWINSTA handle)
{
  types();
  W32WINSTA *w = nullptr;
  if (!NT_SUCCESS(ObReferenceHandle(handle, g_winsta_type, UserMode,
                                    (PVOID *)&w, nullptr))) {
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  w->Flags &= ~0x8000u;
  ObDereferenceObject(w);
  return TRUE;
}

HDESK NTAPI NtUserOpenThreadDesktop(DWORD tid, DWORD flags, BOOL inherit,
                                    ACCESS_MASK access)
{
  (void)flags;
  types();
  interactive();

  UserEnter();
  W32THREAD *t =
      tid ? W32LookupThread((HANDLE)(ULONG_PTR)tid) : W32GetThread();
  W32DESKTOP *d = t && t->Desktop ? t->Desktop : g_default;
  if (d) {
    ObReferenceObject(d);
  }
  UserLeave();

  if (!d) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return nullptr;
  }

  HANDLE h = nullptr;
  NTSTATUS st = ObOpenObjectByPointer(d, inherit ? OBJ_INHERIT : 0, nullptr,
                                      access ? access : DESKTOP_ALL_ACCESS,
                                      g_desktop_type, UserMode, &h);
  ObDereferenceObject(d);
  if (!NT_SUCCESS(st)) {
    W32SetLastError(ERROR_ACCESS_DENIED);
    return nullptr;
  }

  return (HDESK)h;
}

BOOL NTAPI NtUserGetWinStationInfo(PVOID user_info)
{
  if (!user_info) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  ULONG info[8] = {0};
  return NT_SUCCESS(MimeCopyToUser(user_info, info, sizeof(info)));
}

BOOL NTAPI NtUserLockWorkStation(void)
{
  return TRUE;
}

BOOL NTAPI NtUserIsUtilitySession(void)
{
  return FALSE;
}

static BOOLEAN g_remote_connected;
static BOOLEAN g_remote_passthru;
static BOOLEAN g_remote_shadowing;
static BOOLEAN g_screen_updates_stopped;
static ULONG g_remote_redraws;
static UCHAR g_winsta_user_sid[64];
ULONG g_winsta_user_sid_len;

NTSTATUS NTAPI NtUserRemoteConnect(PVOID user_info, ULONG len, PVOID user_out)
{
  (void)user_info;
  (void)len;
  g_remote_connected = TRUE;
  if (user_out) {
    ULONG zero = 0u;
    MimeCopyToUser(user_out, &zero, sizeof(zero));
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserRemoteDisconnect(void)
{
  g_remote_connected = FALSE;
  return STATUS_SUCCESS;
}

BOOL NTAPI NtUserRemoteReconnect(PVOID user_info)
{
  (void)user_info;
  g_remote_connected = TRUE;
  return TRUE;
}

BOOL NTAPI NtUserRemoteNotify(PVOID user_info)
{
  if (!user_info) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  return TRUE;
}

NTSTATUS NTAPI NtUserRemotePassthruEnable(void)
{
  g_remote_passthru = TRUE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserRemotePassthruDisable(void)
{
  g_remote_passthru = FALSE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserRemoteRedrawRectangle(ULONG left, ULONG top, ULONG right,
                                           ULONG bottom)
{
  (void)left;
  (void)top;
  (void)right;
  (void)bottom;
  g_remote_redraws++;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserRemoteRedrawScreen(void)
{
  g_remote_redraws++;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserRemoteShadowSetup(void)
{
  g_remote_shadowing = TRUE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserRemoteShadowStart(PVOID buf, ULONG len)
{
  (void)buf;
  (void)len;
  g_remote_shadowing = TRUE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserRemoteShadowStop(void)
{
  g_remote_shadowing = FALSE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserRemoteShadowCleanup(PVOID buf, ULONG len)
{
  (void)buf;
  (void)len;
  g_remote_shadowing = FALSE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserRemoteConsoleShadowStop(void)
{
  g_remote_shadowing = FALSE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUserRemoteStopScreenUpdates(void)
{
  g_screen_updates_stopped = TRUE;
  return STATUS_SUCCESS;
}

BOOL NTAPI NtUserRemoteThinwireStats(PVOID user_stats)
{
  if (!user_stats) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  ULONG stats[4] = {g_remote_connected, g_remote_passthru, g_remote_shadowing,
                    g_remote_redraws + g_screen_updates_stopped};
  return NT_SUCCESS(MimeCopyToUser(user_stats, stats, sizeof(stats)));
}

NTSTATUS NTAPI NtUserCtxDisplayIOCtl(ULONG flags, PVOID buf, ULONG len)
{
  (void)flags;
  if (len && !buf) {
    return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

BOOL NTAPI NtUserSetWindowStationUser(HWINSTA winsta, PLUID user_luid,
                                      PVOID user_sid, ULONG sid_len)
{
  (void)user_luid;
  types();
  W32WINSTA *w = nullptr;
  if (!NT_SUCCESS(ObReferenceHandle(winsta, g_winsta_type, UserMode,
                                    (PVOID *)&w, nullptr))) {
    W32SetLastError(ERROR_INVALID_HANDLE);
    return FALSE;
  }

  if (user_sid && sid_len && sid_len <= sizeof(g_winsta_user_sid)) {
    if (NT_SUCCESS(MimeCopyFromUser(g_winsta_user_sid, user_sid, sid_len))) {
      g_winsta_user_sid_len = sid_len;
    }
  }
  else if (!user_sid) {
    g_winsta_user_sid_len = 0u;
  }

  ObDereferenceObject(w);
  return TRUE;
}

NTSTATUS NTAPI NtUserResolveDesktopForWOW(PUNICODE_STRING desktop_name)
{
  if (!desktop_name) {
    return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

PVOID NTAPI NtUserGetWOWClass(HINSTANCE inst, PUNICODE_STRING name)
{
  (void)inst;
  (void)name;
  return nullptr;
}

static ULONG g_user_init_version;
static HANDLE g_user_power_event;

BOOL NTAPI NtUserInitialize(ULONG version, HANDLE power_event)
{
  UserEnter();
  if (version && g_user_init_version != version) {
    g_user_init_version = version;
  }
  if (power_event && g_user_power_event != power_event) {
    g_user_power_event = power_event;
  }
  BOOL ok = g_user_init_version != 0 || version == 0;
  UserLeave();
  return ok;
}

BOOL NTAPI NtUserInitAnsiOem(PVOID ansi_tbl, PVOID oem_tbl)
{
  (void)ansi_tbl;
  (void)oem_tbl;
  return TRUE;
}

BOOL NTAPI NtUserCreateSystemThreads(void)
{
  return TRUE;
}

BOOL NTAPI NtUserHandleSystemThreadCreationFailure(void)
{
  return TRUE;
}

BOOL NTAPI NtUserLW_LoadFonts(BOOL remote)
{
  (void)remote;
  return TRUE;
}

BOOL NTAPI NtUserLoadCursorsAndIcons(void)
{
  return TRUE;
}

BOOL NTAPI NtUserInitializeUserModeMenus(void)
{
  return TRUE;
}
