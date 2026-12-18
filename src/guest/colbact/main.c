#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

typedef struct COL_GUID {
  DWORD Data1;
  WORD Data2;
  WORD Data3;
  BYTE Data4[8];
} COL_GUID;

static const COL_GUID g_base_partition_id = {
  0x41E90F3Eu, 0x56C1u, 0x4633u,
  { 0x81u, 0xC3u, 0x6Eu, 0x8Bu, 0xACu, 0x8Bu, 0xDDu, 0x70u }
};

__declspec(dllexport) HRESULT WINAPI GetDefaultPartitionForSid(
    PVOID sid, COL_GUID *partition_id) {
  (void)sid;

  if (!partition_id) {
    return (HRESULT)0x80070057u;
  }
  *partition_id = g_base_partition_id;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI PartitionAccessCheck(
    const COL_GUID *partition_id, BOOL *access_allowed) {
  if (!partition_id || !access_allowed) {
    return (HRESULT)0x80070057u;
  }

  *access_allowed =
      (memcmp(partition_id, &g_base_partition_id, sizeof(COL_GUID)) == 0);
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI GetClassInfoForCurrentUser(
    const COL_GUID *clsid, void **out_info) {
  if (!clsid || !out_info) {
    return (HRESULT)0x80070057u;
  }
  *out_info = NULL;
  return (HRESULT)0x80040154u;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
