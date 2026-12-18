#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <mime/win32/objbase.h>

typedef void(WINAPI *APPSTATE_CHANGE_ROUTINE)(BOOLEAN quiesced, PVOID context);
typedef void(WINAPI *APPCONSTRAIN_CHANGE_ROUTINE)(BOOLEAN constrained, PVOID context);

typedef struct APPSTATE_REGISTRATION {
    APPSTATE_CHANGE_ROUTINE routine;
    PVOID context;
} APPSTATE_REGISTRATION;

static INIT_ONCE connect_once = INIT_ONCE_STATIC_INIT;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, PVOID reserved)
{
    return TRUE;
}

/*
 * windows asks the process state manager about the caller once, over rpc, and the manager refuses a program without
 * package identity. the registration still succeeds and its routine never runs, which is all mime has: no process
 * lifetime manager ever suspends a program here. the first registration leaves the last error at 0 as that rpc
 * exchange does.
 */
static BOOL CALLBACK connect(PINIT_ONCE once, PVOID parameter, PVOID *context)
{
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

ULONG WINAPI RegisterAppStateChangeNotification(APPSTATE_CHANGE_ROUTINE routine, PVOID context,
                                                APPSTATE_REGISTRATION **registration)
{
    APPSTATE_REGISTRATION *r = HeapAlloc(GetProcessHeap(), 0, sizeof(*r));
    if (!r)
        return ERROR_NOT_ENOUGH_MEMORY;
    r->routine = routine;
    r->context = context;
    InitOnceExecuteOnce(&connect_once, connect, nullptr, nullptr);
    *registration = r;
    return ERROR_SUCCESS;
}

BOOLEAN WINAPI UnregisterAppStateChangeNotification(APPSTATE_REGISTRATION *registration)
{
    return HeapFree(GetProcessHeap(), 0, registration) != FALSE;
}

typedef struct APPCONSTRAIN_REGISTRATION {
  APPCONSTRAIN_CHANGE_ROUTINE Routine;
  PVOID Context;
} APPCONSTRAIN_REGISTRATION;

ULONG WINAPI RegisterAppConstrainedChangeNotification(
  APPCONSTRAIN_CHANGE_ROUTINE routine, PVOID context, PVOID *registration)
{
  if (!routine || !registration) {
    return ERROR_INVALID_PARAMETER;
  }

  APPCONSTRAIN_REGISTRATION *entry =
    HeapAlloc(GetProcessHeap(), 0, sizeof(*entry));
  if (!entry) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  entry->Routine = routine;
  entry->Context = context;
  *registration = entry;
  return ERROR_SUCCESS;
}

void WINAPI UnregisterAppConstrainedChangeNotification(PVOID registration)
{
  if (registration) {
    HeapFree(GetProcessHeap(), 0, registration);
  }
}

typedef struct PSM_APPSTATE_REGISTRATION {
  struct PSM_APPSTATE_REGISTRATION *Next;
  struct PSM_APPSTATE_REGISTRATION *Prev;
  PVOID Routine;
  PVOID Context;
  ULONG Priority;
  ULONG Flags;
} PSM_APPSTATE_REGISTRATION;

static SRWLOCK g_psm_lock = SRWLOCK_INIT;
static PSM_APPSTATE_REGISTRATION *g_psm_head;

NTSTATUS WINAPI PsmRegisterAppStateChangeNotification(
  PVOID routine, ULONG priority, ULONG flags, PVOID context,
  PBOOLEAN quiesced, PVOID *registration)
{
  if (!routine || priority > 3 || (flags & ~7u) || !registration) {
    return STATUS_INVALID_PARAMETER;
  }

  PSM_APPSTATE_REGISTRATION *entry =
    HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*entry));
  if (!entry) {
    return STATUS_NO_MEMORY;
  }

  entry->Routine = routine;
  entry->Context = context;
  entry->Priority = priority;
  entry->Flags = flags;

  AcquireSRWLockExclusive(&g_psm_lock);
  entry->Next = g_psm_head;
  if (g_psm_head) {
    g_psm_head->Prev = entry;
  }
  g_psm_head = entry;
  ReleaseSRWLockExclusive(&g_psm_lock);

  if (quiesced) {
    *quiesced = FALSE;
  }
  *registration = entry;
  return STATUS_SUCCESS;
}

BOOLEAN WINAPI PsmUnregisterAppStateChangeNotification(PVOID registration)
{
  if (!registration) {
    return FALSE;
  }

  PSM_APPSTATE_REGISTRATION *entry = (PSM_APPSTATE_REGISTRATION *)registration;
  BOOL found = FALSE;

  AcquireSRWLockExclusive(&g_psm_lock);
  for (PSM_APPSTATE_REGISTRATION *cur = g_psm_head; cur; cur = cur->Next) {
    if (cur == entry) {
      if (cur->Prev) {
        cur->Prev->Next = cur->Next;
      }
      else {
        g_psm_head = cur->Next;
      }
      if (cur->Next) {
        cur->Next->Prev = cur->Prev;
      }
      found = TRUE;
      break;
    }
  }
  ReleaseSRWLockExclusive(&g_psm_lock);

  if (!found) {
    return FALSE;
  }

  return HeapFree(GetProcessHeap(), 0, entry) != FALSE;
}

typedef struct VIEW_SERVICE_ENTRY {
  struct VIEW_SERVICE_ENTRY *Next;
  ULONG ViewId;
  GUID ServiceId;
  IUnknown *Object;
} VIEW_SERVICE_ENTRY;

static SRWLOCK g_view_service_lock = SRWLOCK_INIT;
static VIEW_SERVICE_ENTRY *g_view_services;

HRESULT WINAPI GetViewServiceForWindow(
  ULONG view_id, const GUID *service_id, const GUID *riid, void **object)
{
  if (!object) {
    return E_POINTER;
  }
  *object = nullptr;
  if (!service_id || !riid) {
    return E_INVALIDARG;
  }

  IUnknown *found = nullptr;
  AcquireSRWLockShared(&g_view_service_lock);
  for (VIEW_SERVICE_ENTRY *cur = g_view_services; cur; cur = cur->Next) {
    if (cur->ViewId == view_id &&
        memcmp(&cur->ServiceId, service_id, sizeof(GUID)) == 0) {
      found = cur->Object;
      if (found) {
        found->lpVtbl->AddRef(found);
      }
      break;
    }
  }
  ReleaseSRWLockShared(&g_view_service_lock);

  if (!found) {
    return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
  }

  HRESULT hr = found->lpVtbl->QueryInterface(found, riid, object);
  found->lpVtbl->Release(found);
  return hr;
}

HRESULT WINAPI RevokeViewServiceForWindow(
  ULONG view_id, const GUID *service_id)
{
  if (!service_id) {
    return E_INVALIDARG;
  }

  VIEW_SERVICE_ENTRY *removed = nullptr;
  AcquireSRWLockExclusive(&g_view_service_lock);
  for (VIEW_SERVICE_ENTRY **p = &g_view_services; *p; p = &(*p)->Next) {
    if ((*p)->ViewId == view_id &&
        memcmp(&(*p)->ServiceId, service_id, sizeof(GUID)) == 0) {
      removed = *p;
      *p = removed->Next;
      break;
    }
  }
  ReleaseSRWLockExclusive(&g_view_service_lock);

  if (!removed) {
    return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
  }

  if (removed->Object) {
    removed->Object->lpVtbl->Release(removed->Object);
  }
  HeapFree(GetProcessHeap(), 0, removed);
  return S_OK;
}
