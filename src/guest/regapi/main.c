#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define TS_WINSTATIONS_KEY \
  L"SYSTEM\\CurrentControlSet\\Control\\Terminal Server\\WinStations"
#define TS_WDS_KEY \
  L"SYSTEM\\CurrentControlSet\\Control\\Terminal Server\\Wds"
#define TS_USERS_KEY \
  L"SYSTEM\\CurrentControlSet\\Control\\" \
  L"Terminal Server\\DefaultUserConfiguration"

#define WINSTATION_NAME_CHARS 33u
#define WINSTATION_CONFIG_SIZE 0x28E8u
#define USER_CONFIG_SIZE 0x9E8u
#define WD_CONFIG_SIZE 0xD48u
#define PD_CONFIG_SIZE 0x3C4u

#define REGAPI_MAX_STATIONS 32u
#define REGAPI_MAX_USERS 32u
#define REGAPI_MAX_EXT 64u
#define REGAPI_EXT_DATA_MAX 256u

typedef struct WINSTATION_RECORD {
  BOOLEAN Active;
  WCHAR Name[WINSTATION_NAME_CHARS];
  BYTE Config[WINSTATION_CONFIG_SIZE];
  ULONG ConfigLen;
  BYTE SecurityLayer;
  BYTE UserAuthentication;
  BYTE MinEncryptionLevel;
  BYTE Reserved;
} WINSTATION_RECORD;

typedef struct USER_CONFIG_RECORD {
  BOOLEAN Active;
  WCHAR UserName[128];
  BYTE Config[USER_CONFIG_SIZE];
  ULONG ConfigLen;
} USER_CONFIG_RECORD;

typedef struct EXT_SETTING_RECORD {
  BOOLEAN Active;
  WCHAR StationName[WINSTATION_NAME_CHARS];
  DWORD SettingId;
  BYTE Data[REGAPI_EXT_DATA_MAX];
  DWORD DataLen;
} EXT_SETTING_RECORD;

static SRWLOCK g_regapi_lock = SRWLOCK_INIT;
static BOOLEAN g_initialized = FALSE;
static WINSTATION_RECORD g_stations[REGAPI_MAX_STATIONS];
static USER_CONFIG_RECORD g_users[REGAPI_MAX_USERS];
static EXT_SETTING_RECORD g_ext[REGAPI_MAX_EXT];
static BYTE g_default_user_cfg[USER_CONFIG_SIZE];

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static void copy_wstr(PWSTR dst, ULONG cap, PCWSTR src)
{
  if (!cap) {
    return;
  }

  ULONG i = 0;
  while (src && i + 1 < cap && src[i]) {
    dst[i] = src[i];
    i++;
  }

  dst[i] = 0;
}

static BOOLEAN wcs_ieq(PCWSTR a, PCWSTR b)
{
  if (!a || !b) {
    return FALSE;
  }

  while (*a && *b) {
    WCHAR ca = *a++;
    WCHAR cb = *b++;
    if (ca >= L'A' && ca <= L'Z') {
      ca = (WCHAR)(ca + 32);
    }

    if (cb >= L'A' && cb <= L'Z') {
      cb = (WCHAR)(cb + 32);
    }

    if (ca != cb) {
      return FALSE;
    }
  }

  return *a == 0 && *b == 0;
}

static void read_station_security_from_reg(WINSTATION_RECORD *rec)
{
  WCHAR path[256];
  _snwprintf(
    path, RTL_NUMBER_OF(path), L"%ls\\%ls", TS_WINSTATIONS_KEY, rec->Name
  );

  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key) !=
      ERROR_SUCCESS) {
    return;
  }

  DWORD type = 0;
  DWORD val = 0;
  DWORD cb = sizeof(val);
  if (RegQueryValueExW(
        key, L"SecurityLayer", nullptr, &type, (BYTE *)&val, &cb
      ) == ERROR_SUCCESS) {
    rec->SecurityLayer = (BYTE)val;
  }

  cb = sizeof(val);
  if (RegQueryValueExW(
        key, L"UserAuthentication", nullptr, &type, (BYTE *)&val, &cb
      ) == ERROR_SUCCESS) {
    rec->UserAuthentication = (BYTE)val;
  }

  cb = sizeof(val);
  if (RegQueryValueExW(
        key, L"MinEncryptionLevel", nullptr, &type, (BYTE *)&val, &cb
      ) == ERROR_SUCCESS) {
    rec->MinEncryptionLevel = (BYTE)val;
  }

  RegCloseKey(key);
}

static void init_defaults_locked(void)
{
  if (g_initialized) {
    return;
  }

  g_initialized = TRUE;
  memset(g_stations, 0, sizeof(g_stations));
  memset(g_users, 0, sizeof(g_users));
  memset(g_ext, 0, sizeof(g_ext));
  memset(g_default_user_cfg, 0, sizeof(g_default_user_cfg));

  g_stations[0].Active = TRUE;
  copy_wstr(g_stations[0].Name, WINSTATION_NAME_CHARS, L"Console");
  g_stations[0].ConfigLen = WINSTATION_CONFIG_SIZE;
  g_stations[0].SecurityLayer = 0;
  g_stations[0].UserAuthentication = 0;
  g_stations[0].MinEncryptionLevel = 2;
  read_station_security_from_reg(&g_stations[0]);

  g_stations[1].Active = TRUE;
  copy_wstr(g_stations[1].Name, WINSTATION_NAME_CHARS, L"RDP-Tcp");
  g_stations[1].ConfigLen = WINSTATION_CONFIG_SIZE;
  g_stations[1].SecurityLayer = 2;
  g_stations[1].UserAuthentication = 1;
  g_stations[1].MinEncryptionLevel = 2;
  read_station_security_from_reg(&g_stations[1]);

  HKEY root = nullptr;
  if (RegOpenKeyExW(
        HKEY_LOCAL_MACHINE, TS_WINSTATIONS_KEY, 0, KEY_READ, &root
      ) == ERROR_SUCCESS) {
    ULONG next_slot = 2;
    for (DWORD i = 0; next_slot < REGAPI_MAX_STATIONS; i++) {
      WCHAR sub[WINSTATION_NAME_CHARS];
      DWORD cch = RTL_NUMBER_OF(sub);
      if (RegEnumKeyExW(
            root, i, sub, &cch, nullptr, nullptr, nullptr, nullptr
          ) != ERROR_SUCCESS) {
        break;
      }

      if (wcs_ieq(sub, L"Console") || wcs_ieq(sub, L"RDP-Tcp")) {
        continue;
      }

      WINSTATION_RECORD *r = &g_stations[next_slot++];
      r->Active = TRUE;
      copy_wstr(r->Name, WINSTATION_NAME_CHARS, sub);
      r->ConfigLen = WINSTATION_CONFIG_SIZE;
      r->SecurityLayer = 1;
      r->MinEncryptionLevel = 2;
      read_station_security_from_reg(r);
    }

    RegCloseKey(root);
  }
}

static WINSTATION_RECORD *find_station_locked(PCWSTR name)
{
  if (!name || !*name) {
    return &g_stations[0];
  }

  for (ULONG i = 0; i < REGAPI_MAX_STATIONS; i++) {
    if (g_stations[i].Active && wcs_ieq(g_stations[i].Name, name)) {
      return &g_stations[i];
    }
  }

  return nullptr;
}

DECLSPEC_EXPORT LONG WINAPI RegDefaultUserConfigQueryW(
  PCWSTR server,
  PVOID user_config,
  ULONG buf_len,
  ULONG *ret_len
) {
  (void)server;
  if (ret_len) {
    *ret_len = USER_CONFIG_SIZE;
  }

  if (!user_config || buf_len < USER_CONFIG_SIZE) {
    return ERROR_INSUFFICIENT_BUFFER;
  }

  AcquireSRWLockExclusive(&g_regapi_lock);
  init_defaults_locked();
  memcpy(user_config, g_default_user_cfg, USER_CONFIG_SIZE);
  ReleaseSRWLockExclusive(&g_regapi_lock);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT LONG WINAPI RegUserConfigQuery(
  PCWSTR server,
  PCWSTR user_name,
  PVOID user_config,
  ULONG buf_len,
  ULONG *ret_len
) {
  (void)server;
  if (ret_len) {
    *ret_len = USER_CONFIG_SIZE;
  }

  if (!user_config || buf_len < USER_CONFIG_SIZE) {
    return ERROR_INSUFFICIENT_BUFFER;
  }

  AcquireSRWLockExclusive(&g_regapi_lock);
  init_defaults_locked();
  if (user_name && *user_name) {
    for (ULONG i = 0; i < REGAPI_MAX_USERS; i++) {
      if (g_users[i].Active && wcs_ieq(g_users[i].UserName, user_name)) {
        memcpy(user_config, g_users[i].Config, USER_CONFIG_SIZE);
        ReleaseSRWLockExclusive(&g_regapi_lock);
        return ERROR_SUCCESS;
      }
    }
  }

  memcpy(user_config, g_default_user_cfg, USER_CONFIG_SIZE);
  ReleaseSRWLockExclusive(&g_regapi_lock);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT LONG WINAPI RegUserConfigSet(
  PCWSTR server,
  PCWSTR user_name,
  const void *user_config,
  ULONG buf_len
) {
  (void)server;
  if (!user_config || buf_len == 0) {
    return ERROR_INVALID_PARAMETER;
  }

  ULONG copy_len = buf_len < USER_CONFIG_SIZE ? buf_len : USER_CONFIG_SIZE;
  AcquireSRWLockExclusive(&g_regapi_lock);
  init_defaults_locked();

  if (!user_name || !*user_name) {
    memcpy(g_default_user_cfg, user_config, copy_len);
    ReleaseSRWLockExclusive(&g_regapi_lock);
    return ERROR_SUCCESS;
  }

  ULONG slot = REGAPI_MAX_USERS;
  for (ULONG i = 0; i < REGAPI_MAX_USERS; i++) {
    if (g_users[i].Active && wcs_ieq(g_users[i].UserName, user_name)) {
      slot = i;
      break;
    }

    if (!g_users[i].Active && slot == REGAPI_MAX_USERS) {
      slot = i;
    }
  }

  if (slot == REGAPI_MAX_USERS) {
    ReleaseSRWLockExclusive(&g_regapi_lock);
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  g_users[slot].Active = TRUE;
  copy_wstr(
    g_users[slot].UserName, RTL_NUMBER_OF(g_users[slot].UserName), user_name
  );
  memcpy(g_users[slot].Config, user_config, copy_len);
  g_users[slot].ConfigLen = copy_len;
  ReleaseSRWLockExclusive(&g_regapi_lock);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT LONG WINAPI RegWdQueryW(
  HANDLE server,
  PCWSTR wd_name,
  PVOID wd_config,
  ULONG buf_len,
  ULONG *ret_len
) {
  (void)server;
  (void)wd_name;
  if (ret_len) {
    *ret_len = WD_CONFIG_SIZE;
  }

  if (!wd_config || buf_len < WD_CONFIG_SIZE) {
    return ERROR_INSUFFICIENT_BUFFER;
  }

  memset(wd_config, 0, WD_CONFIG_SIZE);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT LONG WINAPI RegPdQueryW(
  HANDLE server,
  PCWSTR wd_name,
  BOOLEAN b_pd,
  PCWSTR pd_name,
  PVOID pd_config,
  ULONG buf_len,
  ULONG *ret_len
) {
  (void)server;
  (void)wd_name;
  (void)b_pd;
  (void)pd_name;
  if (ret_len) {
    *ret_len = PD_CONFIG_SIZE;
  }

  if (!pd_config || buf_len < PD_CONFIG_SIZE) {
    return ERROR_INSUFFICIENT_BUFFER;
  }

  memset(pd_config, 0, PD_CONFIG_SIZE);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT LONG WINAPI RegWinStationCreateW(
  HANDLE server,
  PCWSTR ws_name,
  BOOLEAN create_new,
  const void *ws_config,
  ULONG buf_len
) {
  (void)server;
  if (!ws_name || !*ws_name || !ws_config) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_regapi_lock);
  init_defaults_locked();
  WINSTATION_RECORD *existing = find_station_locked(ws_name);
  if (existing && create_new) {
    ReleaseSRWLockExclusive(&g_regapi_lock);
    return ERROR_ALREADY_EXISTS;
  }

  WINSTATION_RECORD *target = existing;
  if (!target) {
    for (ULONG i = 0; i < REGAPI_MAX_STATIONS; i++) {
      if (!g_stations[i].Active) {
        target = &g_stations[i];
        break;
      }
    }
  }

  if (!target) {
    ReleaseSRWLockExclusive(&g_regapi_lock);
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  ULONG copy_len =
    buf_len < WINSTATION_CONFIG_SIZE ? buf_len : WINSTATION_CONFIG_SIZE;
  target->Active = TRUE;
  copy_wstr(target->Name, WINSTATION_NAME_CHARS, ws_name);
  memcpy(target->Config, ws_config, copy_len);
  target->ConfigLen = copy_len;
  ReleaseSRWLockExclusive(&g_regapi_lock);

  WCHAR path[256];
  _snwprintf(
    path, RTL_NUMBER_OF(path), L"%ls\\%ls", TS_WINSTATIONS_KEY, ws_name
  );
  HKEY key = nullptr;
  if (RegCreateKeyExW(
        HKEY_LOCAL_MACHINE, path, 0, nullptr, 0, KEY_SET_VALUE, nullptr,
        &key, nullptr
      ) == ERROR_SUCCESS) {
    RegCloseKey(key);
  }

  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT LONG WINAPI RegWinStationEnumerateW(
  HANDLE server,
  ULONG *index_inout,
  ULONG *count_inout,
  PVOID names_buf,
  ULONG *byte_count_inout
) {
  (void)server;
  if (!index_inout || !count_inout) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_regapi_lock);
  init_defaults_locked();

  ULONG start = *index_inout;
  ULONG total = 0;
  for (ULONG i = 0; i < REGAPI_MAX_STATIONS; i++) {
    if (g_stations[i].Active) {
      total++;
    }
  }

  if (start >= total) {
    *count_inout = 0;
    if (byte_count_inout) {
      *byte_count_inout = 0;
    }

    ReleaseSRWLockExclusive(&g_regapi_lock);
    return ERROR_NO_MORE_ITEMS;
  }

  ULONG entry_bytes = WINSTATION_NAME_CHARS * sizeof(WCHAR);
  ULONG avail = total - start;
  ULONG cap_entries = avail;
  if (names_buf && byte_count_inout && *byte_count_inout > 0) {
    cap_entries = *byte_count_inout / entry_bytes;
    if (cap_entries > avail) {
      cap_entries = avail;
    }
  }

  ULONG emitted = 0;
  ULONG seen = 0;
  BYTE *dst = (BYTE *)names_buf;
  for (ULONG i = 0; i < REGAPI_MAX_STATIONS && emitted < cap_entries; i++) {
    if (!g_stations[i].Active) {
      continue;
    }

    if (seen++ < start) {
      continue;
    }

    if (dst) {
      memcpy(dst + emitted * entry_bytes, g_stations[i].Name, entry_bytes);
    }

    emitted++;
  }

  *index_inout = start + emitted;
  *count_inout = emitted;
  if (byte_count_inout) {
    *byte_count_inout = emitted * entry_bytes;
  }

  LONG ret = (*index_inout >= total) ? ERROR_NO_MORE_ITEMS : ERROR_SUCCESS;
  ReleaseSRWLockExclusive(&g_regapi_lock);
  return ret;
}

DECLSPEC_EXPORT LONG WINAPI RegWinStationQueryW(
  HANDLE server,
  PCWSTR ws_name,
  PVOID ws_config,
  ULONG buf_len,
  ULONG *ret_len
) {
  (void)server;
  if (ret_len) {
    *ret_len = WINSTATION_CONFIG_SIZE;
  }

  if (!ws_config || buf_len < WINSTATION_CONFIG_SIZE) {
    return ERROR_INSUFFICIENT_BUFFER;
  }

  AcquireSRWLockExclusive(&g_regapi_lock);
  init_defaults_locked();
  WINSTATION_RECORD *rec = find_station_locked(ws_name);
  if (!rec) {
    ReleaseSRWLockExclusive(&g_regapi_lock);
    return ERROR_FILE_NOT_FOUND;
  }

  memcpy(ws_config, rec->Config, WINSTATION_CONFIG_SIZE);
  ReleaseSRWLockExclusive(&g_regapi_lock);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT LONG WINAPI RegWinStationQueryExNew(
  HANDLE server,
  PVOID pd_params,
  PCWSTR ws_name,
  PVOID ws_config,
  ULONG buf_len,
  ULONG *ret_len,
  BOOLEAN b_new
) {
  (void)pd_params;
  (void)b_new;
  return RegWinStationQueryW(server, ws_name, ws_config, buf_len, ret_len);
}

DECLSPEC_EXPORT LONG WINAPI RegWinStationQueryExtendedSettingsW(
  PCWSTR ws_name,
  DWORD setting_id,
  PVOID buf,
  DWORD *buf_len_inout
) {
  if (!buf_len_inout) {
    return ERROR_INVALID_PARAMETER;
  }

  PCWSTR name = (ws_name && *ws_name) ? ws_name : L"Console";
  AcquireSRWLockExclusive(&g_regapi_lock);
  init_defaults_locked();

  for (ULONG i = 0; i < REGAPI_MAX_EXT; i++) {
    if (g_ext[i].Active &&
        g_ext[i].SettingId == setting_id &&
        wcs_ieq(g_ext[i].StationName, name)) {
      DWORD need = g_ext[i].DataLen;
      if (!buf || *buf_len_inout < need) {
        *buf_len_inout = need;
        ReleaseSRWLockExclusive(&g_regapi_lock);
        return ERROR_INSUFFICIENT_BUFFER;
      }

      memcpy(buf, g_ext[i].Data, need);
      *buf_len_inout = need;
      ReleaseSRWLockExclusive(&g_regapi_lock);
      return ERROR_SUCCESS;
    }
  }

  ReleaseSRWLockExclusive(&g_regapi_lock);
  *buf_len_inout = 0;
  return ERROR_FILE_NOT_FOUND;
}

DECLSPEC_EXPORT LONG WINAPI RegWinStationSetExtendedSettingsW(
  PCWSTR ws_name,
  DWORD setting_id,
  const void *buf,
  DWORD buf_len
) {
  if (!buf && buf_len > 0) {
    return ERROR_INVALID_PARAMETER;
  }

  PCWSTR name = (ws_name && *ws_name) ? ws_name : L"Console";
  AcquireSRWLockExclusive(&g_regapi_lock);
  init_defaults_locked();

  ULONG slot = REGAPI_MAX_EXT;
  for (ULONG i = 0; i < REGAPI_MAX_EXT; i++) {
    if (g_ext[i].Active &&
        g_ext[i].SettingId == setting_id &&
        wcs_ieq(g_ext[i].StationName, name)) {
      slot = i;
      break;
    }

    if (!g_ext[i].Active && slot == REGAPI_MAX_EXT) {
      slot = i;
    }
  }

  if (slot == REGAPI_MAX_EXT) {
    ReleaseSRWLockExclusive(&g_regapi_lock);
    return ERROR_NOT_ENOUGH_MEMORY;
  }

  DWORD copy_len =
    buf_len < REGAPI_EXT_DATA_MAX ? buf_len : REGAPI_EXT_DATA_MAX;
  g_ext[slot].Active = TRUE;
  copy_wstr(g_ext[slot].StationName, WINSTATION_NAME_CHARS, name);
  g_ext[slot].SettingId = setting_id;
  if (buf && copy_len) {
    memcpy(g_ext[slot].Data, buf, copy_len);
  }

  g_ext[slot].DataLen = copy_len;
  ReleaseSRWLockExclusive(&g_regapi_lock);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT LONG WINAPI RegWinStationSetSecurityW(
  HANDLE server,
  PCWSTR ws_name,
  const void *sec_desc,
  ULONG sec_desc_len
) {
  (void)server;
  (void)sec_desc;
  (void)sec_desc_len;
  if (!ws_name || !*ws_name) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_regapi_lock);
  init_defaults_locked();
  WINSTATION_RECORD *rec = find_station_locked(ws_name);
  ReleaseSRWLockExclusive(&g_regapi_lock);
  return rec ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND;
}

DECLSPEC_EXPORT LONG WINAPI RegWinstationQuerySecurityConfig_Machine(
  PCWSTR ws_name,
  PVOID sec_cfg_out
) {
  if (!sec_cfg_out) {
    return ERROR_INVALID_PARAMETER;
  }

  AcquireSRWLockExclusive(&g_regapi_lock);
  init_defaults_locked();
  WINSTATION_RECORD *rec = find_station_locked(ws_name);
  if (!rec) {
    ReleaseSRWLockExclusive(&g_regapi_lock);
    return ERROR_FILE_NOT_FOUND;
  }

  BYTE *out = (BYTE *)sec_cfg_out;
  out[0] = rec->SecurityLayer;
  out[1] = rec->UserAuthentication;
  ReleaseSRWLockExclusive(&g_regapi_lock);
  return ERROR_SUCCESS;
}

DECLSPEC_EXPORT LONG WINAPI RegWinstationSetSecurityConfig(
  PCWSTR ws_name,
  const void *sec_cfg
) {
  if (!sec_cfg) {
    return ERROR_INVALID_PARAMETER;
  }

  const BYTE *in = (const BYTE *)sec_cfg;
  AcquireSRWLockExclusive(&g_regapi_lock);
  init_defaults_locked();
  WINSTATION_RECORD *rec = find_station_locked(ws_name);
  if (!rec) {
    ReleaseSRWLockExclusive(&g_regapi_lock);
    return ERROR_FILE_NOT_FOUND;
  }

  rec->SecurityLayer = in[0];
  rec->UserAuthentication = in[1];
  WCHAR name_copy[WINSTATION_NAME_CHARS];
  copy_wstr(name_copy, WINSTATION_NAME_CHARS, rec->Name);
  ReleaseSRWLockExclusive(&g_regapi_lock);

  WCHAR path[256];
  _snwprintf(
    path, RTL_NUMBER_OF(path), L"%ls\\%ls", TS_WINSTATIONS_KEY, name_copy
  );
  HKEY key = nullptr;
  if (RegCreateKeyExW(
        HKEY_LOCAL_MACHINE, path, 0, nullptr, 0, KEY_SET_VALUE, nullptr,
        &key, nullptr
      ) == ERROR_SUCCESS) {
    DWORD sl = in[0];
    DWORD ua = in[1];
    RegSetValueExW(
      key, L"SecurityLayer", 0, REG_DWORD, (const BYTE *)&sl, sizeof(sl)
    );
    RegSetValueExW(
      key, L"UserAuthentication", 0, REG_DWORD, (const BYTE *)&ua, sizeof(ua)
    );
    RegCloseKey(key);
  }

  return ERROR_SUCCESS;
}
