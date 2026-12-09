#include <mime/win32/winbase.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>

static volatile LONG g_disable_rkh;

static BOOLEAN read_rkh_enabled(void)
{
  LONG state = g_disable_rkh;

  if (!state) {
    static WCHAR path[] =
      L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Lsa\\MSV1_0";
    UNICODE_STRING key_name = {
      (USHORT)(sizeof(path) - sizeof(WCHAR)),
      (USHORT)sizeof(path),
      path,
    };
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &key_name, OBJ_CASE_INSENSITIVE, nullptr,
                               nullptr);
    HANDLE key = nullptr;
    NTSTATUS status = NtOpenKey(&key, KEY_READ, &oa);

    if (!NT_SUCCESS(status)) {
      state = status == STATUS_OBJECT_NAME_NOT_FOUND ? 1 : 2;
    }
    else {
      static WCHAR val_buf[] = L"DisableHostToTarget";
      UNICODE_STRING val_name = {
        (USHORT)(sizeof(val_buf) - sizeof(WCHAR)),
        (USHORT)sizeof(val_buf),
        val_buf,
      };
      ULONG info[8];
      ULONG len = 0;
      status = NtQueryValueKey(key, &val_name, 2, info, sizeof(info), &len);
      NtClose(key);

      if (!NT_SUCCESS(status)) {
        state = status == STATUS_OBJECT_NAME_NOT_FOUND ? 1 : 2;
      }
      else if (info[1] == REG_DWORD && info[2] >= sizeof(ULONG)) {
        state = info[3] ? 2 : 1;
      }
      else {
        state = 2;
      }
    }

    g_disable_rkh = state;
  }

  return state == 1;
}

__declspec(dllexport) BOOLEAN WINAPI SspiGetComputerNameForSPN(
  PCWSTR target, PWSTR *computer_name)
{
  if (!target || !computer_name) {
    return FALSE;
  }

  *computer_name = nullptr;

  if (!read_rkh_enabled()) {
    return FALSE;
  }

  PCWSTR p = target;

  if (p[0] == L'\\' && p[1] == L'\\') {
    p += 2;
  }

  if (p[0] == L'.' && !p[1]) {
    PWSTR out = LocalAlloc(LMEM_ZEROINIT, 11 * sizeof(WCHAR));
    *computer_name = out;

    if (!out) {
      return FALSE;
    }

    wcscpy(out, L"localhost");
    return TRUE;
  }

  if (!p[0]) {
    return FALSE;
  }

  for (PCWSTR q = p; *q; q++) {
    if (*q == L'\\' || *q == L'/') {
      return FALSE;
    }
  }

  SIZE_T chars = wcslen(p);
  PWSTR out = LocalAlloc(LMEM_ZEROINIT, (chars + 1) * sizeof(WCHAR));
  *computer_name = out;

  if (!out) {
    return FALSE;
  }

  memcpy(out, p, chars * sizeof(WCHAR));
  return TRUE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  return TRUE;
}
