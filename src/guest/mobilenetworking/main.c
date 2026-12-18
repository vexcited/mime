#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define HT_MAGIC 0x4854424Cu
#define HT_CAPACITY 128u

typedef struct HT_ENTRY {
  BOOL InUse;
  LONG RefCount;
  DWORD Generation;
  PVOID Object;
} HT_ENTRY;

typedef struct HT_TABLE {
  DWORD Magic;
  SRWLOCK Lock;
  HT_ENTRY Entries[HT_CAPACITY];
} HT_TABLE;

__declspec(dllexport) PVOID WINAPI AllocateMemory(SIZE_T size) {
  if (size == 0) {
    size = 1u;
  }
  return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
}

__declspec(dllexport) void WINAPI FreeMemory(PVOID ptr) {
  if (!ptr) {
    return;
  }
  HeapFree(GetProcessHeap(), 0, ptr);
}

__declspec(dllexport) DWORD WINAPI GetAdapterConnectivity(
    const void *interface_guid, DWORD *connectivity) {
  if (!interface_guid || !connectivity) {
    return ERROR_INVALID_PARAMETER;
  }
  *connectivity = 0;
  return ERROR_SUCCESS;
}

__declspec(dllexport) HANDLE WINAPI HtCreateHandleTable(void) {
  HT_TABLE *tbl = (HT_TABLE *)HeapAlloc(
      GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(HT_TABLE));
  if (!tbl) {
    SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return NULL;
  }
  tbl->Magic = HT_MAGIC;
  InitializeSRWLock(&tbl->Lock);
  return (HANDLE)tbl;
}

__declspec(dllexport) BOOL WINAPI HtDestroyHandleTable(HANDLE table) {
  if (!table) {
    return FALSE;
  }
  HT_TABLE *tbl = (HT_TABLE *)table;
  if (tbl->Magic != HT_MAGIC) {
    return FALSE;
  }
  tbl->Magic = 0;
  HeapFree(GetProcessHeap(), 0, tbl);
  return TRUE;
}

__declspec(dllexport) HANDLE WINAPI HtNewHandle(
    HANDLE table, PVOID object, DWORD tag) {
  (void)tag;

  if (!table || !object) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return NULL;
  }
  HT_TABLE *tbl = (HT_TABLE *)table;
  if (tbl->Magic != HT_MAGIC) {
    SetLastError(ERROR_INVALID_HANDLE);
    return NULL;
  }

  AcquireSRWLockExclusive(&tbl->Lock);
  DWORD slot = HT_CAPACITY;
  for (DWORD i = 0; i < HT_CAPACITY; i++) {
    if (!tbl->Entries[i].InUse) {
      slot = i;
      break;
    }
  }
  if (slot == HT_CAPACITY) {
    ReleaseSRWLockExclusive(&tbl->Lock);
    SetLastError(ERROR_NO_SYSTEM_RESOURCES);
    return NULL;
  }

  tbl->Entries[slot].InUse = TRUE;
  tbl->Entries[slot].RefCount = 1;
  tbl->Entries[slot].Object = object;
  tbl->Entries[slot].Generation++;
  HANDLE h = (HANDLE)(ULONG_PTR)(0x48540000u |
      ((tbl->Entries[slot].Generation & 0xFFu) << 8) | (slot & 0xFFu));
  ReleaseSRWLockExclusive(&tbl->Lock);
  return h;
}

__declspec(dllexport) PVOID WINAPI HtReferenceHandleWithTag(
    HANDLE table, HANDLE handle, DWORD tag) {
  (void)tag;

  if (!table || !handle) {
    return NULL;
  }
  HT_TABLE *tbl = (HT_TABLE *)table;
  if (tbl->Magic != HT_MAGIC) {
    return NULL;
  }

  ULONG_PTR v = (ULONG_PTR)handle;
  if ((v & 0xFFFF0000u) != 0x48540000u) {
    return NULL;
  }
  DWORD slot = (DWORD)(v & 0xFFu);
  DWORD gen = (DWORD)((v >> 8) & 0xFFu);
  if (slot >= HT_CAPACITY) {
    return NULL;
  }

  AcquireSRWLockShared(&tbl->Lock);
  PVOID obj = NULL;
  if (tbl->Entries[slot].InUse &&
      (tbl->Entries[slot].Generation & 0xFFu) == gen) {
    InterlockedIncrement(&tbl->Entries[slot].RefCount);
    obj = tbl->Entries[slot].Object;
  }
  ReleaseSRWLockShared(&tbl->Lock);
  return obj;
}

__declspec(dllexport) LONG WINAPI HtDereferenceHandleWithTag(
    HANDLE table, HANDLE handle, DWORD tag) {
  (void)tag;

  if (!table || !handle) {
    return 0;
  }
  HT_TABLE *tbl = (HT_TABLE *)table;
  if (tbl->Magic != HT_MAGIC) {
    return 0;
  }

  ULONG_PTR v = (ULONG_PTR)handle;
  if ((v & 0xFFFF0000u) != 0x48540000u) {
    return 0;
  }
  DWORD slot = (DWORD)(v & 0xFFu);
  DWORD gen = (DWORD)((v >> 8) & 0xFFu);
  if (slot >= HT_CAPACITY) {
    return 0;
  }

  AcquireSRWLockExclusive(&tbl->Lock);
  LONG refs = 0;
  if (tbl->Entries[slot].InUse &&
      (tbl->Entries[slot].Generation & 0xFFu) == gen) {
    refs = InterlockedDecrement(&tbl->Entries[slot].RefCount);
    if (refs <= 0) {
      tbl->Entries[slot].InUse = FALSE;
      tbl->Entries[slot].Object = NULL;
      refs = 0;
    }
  }
  ReleaseSRWLockExclusive(&tbl->Lock);
  return refs;
}

__declspec(dllexport) DWORD WINAPI RaCreateWellKnownSid(
    DWORD well_known_sid_type, PVOID *out_sid) {
  if (!out_sid) {
    return ERROR_INVALID_PARAMETER;
  }
  *out_sid = NULL;

  BYTE *sid = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 16u);
  if (!sid) {
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  sid[0] = 1u;
  sid[1] = 1u;
  sid[7] = 5u;
  DWORD rid = 18u;
  if (well_known_sid_type == 1u) {
    sid[7] = 1u;
    rid = 0u;
  }
  else if (well_known_sid_type == 22u) {
    rid = 18u;
  }
  else if (well_known_sid_type == 23u) {
    rid = 19u;
  }
  else if (well_known_sid_type == 24u) {
    rid = 20u;
  }
  memcpy(sid + 8u, &rid, sizeof(rid));
  *out_sid = sid;
  return ERROR_SUCCESS;
}

__declspec(dllexport) void WINAPI RaDestroySid(PVOID sid) {
  if (!sid) {
    return;
  }
  HeapFree(GetProcessHeap(), 0, sid);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
