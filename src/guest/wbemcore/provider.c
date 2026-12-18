/* instances: where the instances of a class come from, the static ones of the repository and the providers of the machine. */
#include "wbemcore.h"
#include <mime/win32/winsvc.h>
#include <mime/win32/winspool.h>
#include <mime/win32/iphlpapi.h>
#include <mime/ntrtl.h>
#include <mime/ntapi.h>

DECLSPEC_IMPORT BOOL WINAPI GetUserNameW(LPWSTR buffer, LPDWORD size);

/* ------------------------------------------------------------------ helpers to fill an instance */

static void put_raw(WObj *o, const WCHAR *name, VARIANT *raw)
{
    WProp *p = wo_prop(o, name);
    if (!p)
        return;
    VARIANT v;
    wv_init(&v);
    if (SUCCEEDED(wv_coerce(&v, raw, p->type))) {
        VariantClear(&p->value);
        p->value = v;
    } else {
        VariantClear(&v);
    }
}

static void put_str(WObj *o, const WCHAR *name, const WCHAR *text)
{
    VARIANT v;
    VariantInit(&v);
    if (!text) {
        v.vt = VT_NULL;
    } else {
        v.vt = VT_BSTR;
        v.bstrVal = SysAllocString(text);
    }
    put_raw(o, name, &v);
    VariantClear(&v);
}

static void put_int(WObj *o, const WCHAR *name, LONGLONG n)
{
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I8;
    v.llVal = n;
    put_raw(o, name, &v);
}

static void put_uint(WObj *o, const WCHAR *name, ULONGLONG n)
{
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_UI8;
    v.ullVal = n;
    put_raw(o, name, &v);
}

static void put_bool(WObj *o, const WCHAR *name, BOOL b)
{
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_BOOL;
    v.boolVal = b ? VARIANT_TRUE : VARIANT_FALSE;
    put_raw(o, name, &v);
}

static void put_strings(WObj *o, const WCHAR *name, const WCHAR *const *list, UINT count)
{
    SAFEARRAY *array = SafeArrayCreateVector(VT_VARIANT, 0, count);
    for (UINT i = 0; array && i < count; i++) {
        LONG index = (LONG)i;
        VARIANT item;
        VariantInit(&item);
        item.vt = VT_BSTR;
        item.bstrVal = SysAllocString(list[i]);
        SafeArrayPutElement(array, &index, &item);
        VariantClear(&item);
    }
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_ARRAY | VT_VARIANT;
    v.parray = array;
    put_raw(o, name, &v);
    VariantClear(&v);
}

static void put_bytes(
  WObj *o, const WCHAR *name, const BYTE *data, ULONG len)
{
  SAFEARRAY *arr = SafeArrayCreateVector(VT_UI1, 0, len);
  if (!arr) {
    return;
  }
  void *dst = nullptr;
  if (len && SUCCEEDED(SafeArrayAccessData(arr, &dst))) {
    memcpy(dst, data, len);
    SafeArrayUnaccessData(arr);
  }
  VARIANT v;
  VariantInit(&v);
  v.vt = VT_ARRAY | VT_UI1;
  v.parray = arr;
  put_raw(o, name, &v);
  VariantClear(&v);
}

static void put_u32_array(
  WObj *o, const WCHAR *name, const ULONG *vals, UINT count)
{
  ULONG fallback = 0;
  if (!count) {
    vals = &fallback;
    count = 1;
  }
  SAFEARRAY *arr = SafeArrayCreateVector(VT_I4, 0, count);
  if (!arr) {
    return;
  }
  for (UINT i = 0; i < count; i++) {
    LONG idx = (LONG)i;
    LONG val = (LONG)vals[i];
    SafeArrayPutElement(arr, &idx, &val);
  }
  VARIANT v;
  VariantInit(&v);
  v.vt = VT_ARRAY | VT_I4;
  v.parray = arr;
  put_raw(o, name, &v);
  VariantClear(&v);
}

/* yyyymmddHHMMSS.mmmmmm+UUU */
static WCHAR *datetime_text(const FILETIME *utc, LONG bias_minutes)
{
    FILETIME local;
    LONGLONG t = ((LONGLONG)utc->dwHighDateTime << 32 | utc->dwLowDateTime) - (LONGLONG)bias_minutes * 60 * 10000000LL;
    local.dwLowDateTime = (DWORD)t;
    local.dwHighDateTime = (DWORD)(t >> 32);
    SYSTEMTIME st;
    FileTimeToSystemTime(&local, &st);
    return wb_format(L"%04d%02d%02d%02d%02d%02d.%06d%c%03d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                     st.wMilliseconds * 1000, bias_minutes > 0 ? '-' : '+', bias_minutes > 0 ? bias_minutes : -bias_minutes);
}

static LONG time_bias(void)
{
    TIME_ZONE_INFORMATION tz;
    DWORD id = GetTimeZoneInformation(&tz);
    return -(tz.Bias + (id == TIME_ZONE_ID_DAYLIGHT ? tz.DaylightBias : tz.StandardBias));
}

static void put_datetime(WObj *o, const WCHAR *name, const FILETIME *utc)
{
    LONG offset = time_bias();
    WCHAR *text = datetime_text(utc, -offset);
    put_str(o, name, text);
    wb_free(text);
}

static WCHAR *registry_text(HKEY root, const WCHAR *path, const WCHAR *name)
{
    HKEY key;
    if (RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE, &key))
        return nullptr;
    WCHAR value[512];
    DWORD size = sizeof(value) - sizeof(WCHAR), type;
    LONG error = RegQueryValueExW(key, name, nullptr, &type, (BYTE *)value, &size);
    RegCloseKey(key);
    if (error || (type != REG_SZ && type != REG_EXPAND_SZ))
        return nullptr;
    value[size / sizeof(WCHAR)] = 0;
    return wb_wcsdup(value);
}

static BOOL registry_dword(HKEY root, const WCHAR *path, const WCHAR *name, DWORD *out)
{
    HKEY key;
    if (RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE, &key))
        return FALSE;
    DWORD size = sizeof(*out), type;
    LONG error = RegQueryValueExW(key, name, nullptr, &type, (BYTE *)out, &size);
    RegCloseKey(key);
    return !error && type == REG_DWORD;
}

static BOOL registry_qword(
  HKEY root, const WCHAR *path, const WCHAR *name, ULONGLONG *out)
{
  HKEY key;
  if (RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE, &key)) {
    return FALSE;
  }
  BYTE buf[8] = {};
  DWORD size = sizeof(buf);
  DWORD type = 0;
  LONG error = RegQueryValueExW(key, name, nullptr, &type, buf, &size);
  RegCloseKey(key);
  if (error) {
    return FALSE;
  }
  if ((type == REG_QWORD || type == REG_BINARY) && size == 8) {
    memcpy(out, buf, 8);
    return TRUE;
  }
  if ((type == REG_DWORD || type == REG_BINARY) && size == 4) {
    DWORD d = 0;
    memcpy(&d, buf, 4);
    *out = d;
    return TRUE;
  }
  return FALSE;
}

static WCHAR *registry_bin_wstr(
  HKEY root, const WCHAR *path, const WCHAR *name)
{
  HKEY key;
  if (RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE, &key)) {
    return nullptr;
  }
  BYTE buf[512];
  DWORD size = sizeof(buf) - sizeof(WCHAR);
  DWORD type = 0;
  LONG error = RegQueryValueExW(key, name, nullptr, &type, buf, &size);
  RegCloseKey(key);
  if (error || !size || (type != REG_SZ && type != REG_EXPAND_SZ &&
                         type != REG_BINARY)) {
    return nullptr;
  }
  WCHAR *wide = (WCHAR *)buf;
  wide[size / sizeof(WCHAR)] = 0;
  return wide[0] ? wb_wcsdup(wide) : nullptr;
}

static WCHAR *registry_multi_join(
  HKEY root, const WCHAR *path, const WCHAR *name, WCHAR sep)
{
  HKEY key;
  if (RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE, &key)) {
    return nullptr;
  }
  DWORD size = 0;
  DWORD type = 0;
  if (RegQueryValueExW(key, name, nullptr, &type, nullptr, &size) || !size ||
      (type != REG_MULTI_SZ && type != REG_SZ && type != REG_EXPAND_SZ)) {
    RegCloseKey(key);
    return nullptr;
  }
  WCHAR *raw = wb_alloc(size + sizeof(WCHAR) * 2);
  if (!raw) {
    RegCloseKey(key);
    return nullptr;
  }
  LONG error = RegQueryValueExW(key, name, nullptr, &type, (BYTE *)raw, &size);
  RegCloseKey(key);
  if (error) {
    wb_free(raw);
    return nullptr;
  }
  if (type != REG_MULTI_SZ) {
    raw[size / sizeof(WCHAR)] = 0;
    return raw;
  }
  WBuf out = {};
  const WCHAR *end = raw + size / sizeof(WCHAR);
  for (const WCHAR *p = raw; p < end && *p;) {
    if (out.length) {
      wb_buf_addc(&out, sep);
    }
    wb_buf_add(&out, p);
    p += wcslen(p) + 1;
  }
  wb_free(raw);
  return wb_buf_take(&out);
}

static const WCHAR *computer_name(void)
{
  static WCHAR name[MAX_COMPUTERNAME_LENGTH + 1];
  if (!name[0]) {
    DWORD size = RTL_NUMBER_OF(name);
    if (!GetComputerNameW(name, &size) || !name[0]) {
      WCHAR *reg = registry_text(
        HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Control\\ComputerName\\"
        L"ActiveComputerName",
        L"ComputerName");
      if (!reg || !reg[0]) {
        wb_free(reg);
        reg = registry_text(
          HKEY_LOCAL_MACHINE,
          L"SYSTEM\\CurrentControlSet\\Control\\ComputerName\\"
          L"ComputerName",
          L"ComputerName");
      }
      if (reg && reg[0]) {
        _snwprintf(name, RTL_NUMBER_OF(name) - 1, L"%ls", reg);
        name[RTL_NUMBER_OF(name) - 1] = 0;
      }
      wb_free(reg);
    }
  }
  return name;
}

#define NT_VERSION_KEY L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"

/* ------------------------------------------------------------------ Win32_OperatingSystem */

static BOOL os_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
    WObj *o = wo_spawn(c);
    RTL_OSVERSIONINFOEXW version;
    memset(&version, 0, sizeof(version));
    version.dwOSVersionInfoSize = sizeof(version);
    RtlGetVersion(&version);
    WCHAR *product = registry_text(HKEY_LOCAL_MACHINE, NT_VERSION_KEY, L"ProductName");
    WCHAR caption[160];
    const WCHAR *base = product ? product : L"Windows";
    if (version.dwBuildNumber >= 22000 && !_wcsnicmp(base, L"Windows 10", 10))
        _snwprintf(caption, RTL_NUMBER_OF(caption) - 1, L"Microsoft Windows 11%s", base + 10);
    else
        _snwprintf(caption, RTL_NUMBER_OF(caption) - 1, L"Microsoft %s", base);
    caption[RTL_NUMBER_OF(caption) - 1] = 0;
    WCHAR windows[MAX_PATH], system[MAX_PATH];
    GetSystemWindowsDirectoryW(windows, MAX_PATH);
    GetSystemDirectoryW(system, MAX_PATH);
    DWORD disk_num = 0, part_num = 1;
    WCHAR vol_path[8] = {
      L'\\', L'\\', L'.', L'\\', windows[0] ? windows[0] : L'C', L':', 0
    };
    HANDLE vh = CreateFileW(
      vol_path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
      0, nullptr);
    if (vh != INVALID_HANDLE_VALUE) {
      struct {
        DWORD DeviceType;
        DWORD DeviceNumber;
        DWORD PartitionNumber;
      } sdn = {};
      DWORD got = 0;
      if (DeviceIoControl(
            vh, 0x002D1080u, nullptr, 0, &sdn, sizeof(sdn), &got, nullptr) &&
          got >= sizeof(sdn)) {
        disk_num = sdn.DeviceNumber;
        part_num = sdn.PartitionNumber;
      }
      CloseHandle(vh);
    }
    WCHAR *name = wb_format(
      L"%s|%s|\\Device\\Harddisk%u\\Partition%u", caption, windows, disk_num,
      part_num);
    WCHAR build[16], full[48];
    _snwprintf(build, RTL_NUMBER_OF(build), L"%u", version.dwBuildNumber);
    _snwprintf(full, RTL_NUMBER_OF(full), L"%u.%u.%u", version.dwMajorVersion, version.dwMinorVersion, version.dwBuildNumber);
    put_str(o, L"Caption", caption);
    put_str(o, L"Name", name);
    put_str(o, L"Description", caption);
    put_str(o, L"CreationClassName", L"Win32_OperatingSystem");
    put_str(o, L"CSCreationClassName", L"Win32_ComputerSystem");
    put_str(o, L"CSName", computer_name());
    put_str(o, L"Version", full);
    put_str(o, L"BuildNumber", build);
    put_str(o, L"BuildType", L"Multiprocessor Free");
    put_str(o, L"Manufacturer", L"Microsoft Corporation");
    put_str(o, L"Status", L"OK");
    put_str(o, L"WindowsDirectory", windows);
    put_str(o, L"SystemDirectory", system);
    WCHAR drive[3] = {windows[0], ':', 0};
    WCHAR sys_dev[128] = L"\\Device\\HarddiskVolume1";
    QueryDosDeviceW(drive, sys_dev, RTL_NUMBER_OF(sys_dev));
    WCHAR *boot_part = registry_text(
      HKEY_LOCAL_MACHINE, L"SYSTEM\\Setup", L"SystemPartition");
    put_str(o, L"SystemDrive", drive);
    put_str(o, L"BootDevice",
      (boot_part && boot_part[0]) ? boot_part : sys_dev);
    put_str(o, L"SystemDevice", sys_dev);
    wb_free(boot_part);
    put_str(o, L"CSDVersion", version.szCSDVersion[0] ? version.szCSDVersion : nullptr);
    put_int(o, L"ServicePackMajorVersion", version.wServicePackMajor);
    put_int(o, L"ServicePackMinorVersion", version.wServicePackMinor);
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    put_str(o, L"OSArchitecture", si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ||
                                          si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64
                                      ? L"64-bit"
                                      : L"32-bit");
    put_uint(o, L"OSType", 18);
    put_uint(o, L"ProductType", version.wProductType);
    put_uint(o, L"OperatingSystemSKU", 48);
    put_uint(o, L"SuiteMask", version.wSuiteMask);
    put_bool(o, L"Primary", TRUE);
    put_bool(o, L"PortableOperatingSystem", FALSE);
    put_bool(o, L"Distributed", FALSE);
    put_uint(o, L"NumberOfUsers", 1);
    put_uint(o, L"NumberOfLicensedUsers", 0);
    put_uint(o, L"MaxNumberOfProcesses", 0xFFFFFFFF);
    put_uint(o, L"MaxProcessMemorySize", 137438953344ULL);
    put_uint(o, L"EncryptionLevel", 256);
    put_uint(o, L"ForegroundApplicationBoost", 2);
    typedef UINT (WINAPI *GET_DEP_POLICY)(void);
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    GET_DEP_POLICY dep_fn = k32
      ? (GET_DEP_POLICY)(void *)GetProcAddress(k32, "GetSystemDEPPolicy")
      : nullptr;
    ULONG dep_policy = dep_fn ? dep_fn() : 2;
    put_bool(o, L"DataExecutionPrevention_Available", TRUE);
    put_bool(o, L"DataExecutionPrevention_32BitApplications", TRUE);
    put_bool(o, L"DataExecutionPrevention_Drivers", TRUE);
    put_uint(o, L"DataExecutionPrevention_SupportPolicy", dep_policy);
    LCID lcid = GetSystemDefaultLCID();
    WCHAR locale[8], language[16], country[16], codeset[16];
    _snwprintf(locale, RTL_NUMBER_OF(locale), L"%04x", lcid & 0xFFFF);
    _snwprintf(language, RTL_NUMBER_OF(language), L"%u", lcid & 0xFFFF);
    GetLocaleInfoW(lcid, LOCALE_ICOUNTRY, country, RTL_NUMBER_OF(country));
    GetLocaleInfoW(lcid, LOCALE_IDEFAULTANSICODEPAGE, codeset, RTL_NUMBER_OF(codeset));
    put_str(o, L"Locale", locale);
    put_uint(o, L"OSLanguage", lcid & 0xFFFF);
    put_str(o, L"CountryCode", country);
    put_str(o, L"CodeSet", codeset);
    WCHAR mui_buf[256] = {};
    const WCHAR *mui[16];
    UINT mui_count = 0;
    ULONG lang_count = 0;
    ULONG lang_chars = RTL_NUMBER_OF(mui_buf);
    if (GetSystemPreferredUILanguages(
          MUI_LANGUAGE_NAME, &lang_count, mui_buf, &lang_chars)) {
      for (const WCHAR *p = mui_buf; *p && mui_count < RTL_NUMBER_OF(mui);) {
        mui[mui_count++] = p;
        p += wcslen(p) + 1;
      }
    }
    if (!mui_count) {
      if (GetSystemDefaultLocaleName(mui_buf, RTL_NUMBER_OF(mui_buf)) > 0 &&
          mui_buf[0]) {
        mui[mui_count++] = mui_buf;
      }
      else if (GetLocaleInfoW(
                 lcid, LOCALE_SNAME, mui_buf, RTL_NUMBER_OF(mui_buf)) > 0 &&
               mui_buf[0]) {
        mui[mui_count++] = mui_buf;
      }
    }
    if (mui_count) {
      put_strings(o, L"MUILanguages", mui, mui_count);
    }
    put_int(o, L"CurrentTimeZone", time_bias());
    MEMORYSTATUSEX memory;
    memory.dwLength = sizeof(memory);
    GlobalMemoryStatusEx(&memory);
    put_uint(o, L"TotalVisibleMemorySize", memory.ullTotalPhys / 1024);
    put_uint(o, L"FreePhysicalMemory", memory.ullAvailPhys / 1024);
    put_uint(o, L"TotalVirtualMemorySize", memory.ullTotalPageFile / 1024);
    put_uint(o, L"FreeVirtualMemory", memory.ullAvailPageFile / 1024);
    put_uint(o, L"SizeStoredInPagingFiles", (memory.ullTotalPageFile - memory.ullTotalPhys) / 1024);
    put_uint(o, L"FreeSpaceInPagingFiles", (memory.ullAvailPageFile - memory.ullAvailPhys) / 1024);
    put_uint(o, L"TotalSwapSpaceSize", 0);
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    put_datetime(o, L"LocalDateTime", &now);
    ULONGLONG ticks = GetTickCount64();
    LONGLONG boot = ((LONGLONG)now.dwHighDateTime << 32 | now.dwLowDateTime) - (LONGLONG)ticks * 10000;
    FILETIME boot_time = {(DWORD)boot, (DWORD)(boot >> 32)};
    put_datetime(o, L"LastBootUpTime", &boot_time);
    DWORD installed;
    if (registry_dword(HKEY_LOCAL_MACHINE, NT_VERSION_KEY, L"InstallDate", &installed)) {
        LONGLONG t = ((LONGLONG)installed + 11644473600LL) * 10000000LL;
        FILETIME ft = {(DWORD)t, (DWORD)(t >> 32)};
        put_datetime(o, L"InstallDate", &ft);
    }
    WCHAR *serial = registry_text(HKEY_LOCAL_MACHINE, NT_VERSION_KEY, L"ProductId");
    put_str(o, L"SerialNumber", serial);
    wb_free(serial);
    WCHAR *owner = registry_text(HKEY_LOCAL_MACHINE, NT_VERSION_KEY, L"RegisteredOwner");
    WCHAR *org = registry_text(HKEY_LOCAL_MACHINE, NT_VERSION_KEY, L"RegisteredOrganization");
    put_str(o, L"RegisteredUser", owner);
    put_str(o, L"Organization", org);
    wb_free(owner);
    wb_free(org);
    ULONG needed = 0, proc_count = 0;
    NtQuerySystemInformation(SystemProcessInformation, nullptr, 0, &needed);
    if (needed) {
        ULONG cap = needed + 4096;
        BYTE *buf = wb_alloc(cap);
        if (buf) {
            if (NtQuerySystemInformation(SystemProcessInformation, buf, cap, &needed) == 0) {
                ULONG off = 0;
                for (;;) {
                    proc_count++;
                    ULONG next = *(ULONG *)(buf + off);
                    if (!next || off + next >= cap)
                        break;
                    off += next;
                }
            }
            wb_free(buf);
        }
    }
    put_uint(o, L"NumberOfProcesses", proc_count);
    BOOL more = emit(context, o);
    wo_free(o);
    wb_free(name);
    wb_free(product);
    return more;
}

/* ------------------------------------------------------------------ SMBIOS RSMB helper */

typedef struct SMB_RAW {
  BYTE *Buf;
  ULONG Len;
  BYTE Used20;
  BYTE Major;
  BYTE Minor;
  BYTE DmiRev;
} SMB_RAW;

static BOOL rsmb_load(SMB_RAW *out)
{
  memset(out, 0, sizeof(*out));
  struct {
    ULONG Provider;
    ULONG Action;
    ULONG TableId;
    ULONG BufferLength;
  } req = {0x52534D42u, 1, 0, 0};
  ULONG need = 0;
  NtQuerySystemInformation(
    SystemFirmwareTableInformation, &req, sizeof(req), &need);
  if (need > sizeof(req) + 8) {
    BYTE *raw = wb_alloc(need);
    if (raw) {
      memcpy(raw, &req, sizeof(req));
      *(ULONG *)(raw + 12) = need - (ULONG)sizeof(req);
      if (NtQuerySystemInformation(
            SystemFirmwareTableInformation, raw, need, &need) == 0 &&
          need > sizeof(req) + 8) {
        const BYTE *hdr = raw + sizeof(req);
        ULONG dmi_len = *(const ULONG *)(hdr + 4);
        if (sizeof(req) + 8 + dmi_len > need) {
          dmi_len = need - (ULONG)sizeof(req) - 8;
        }
        BYTE *copy = wb_alloc(dmi_len ? dmi_len : 1);
        if (copy) {
          memcpy(copy, hdr + 8, dmi_len);
          out->Buf = copy;
          out->Len = dmi_len;
          out->Used20 = hdr[0];
          out->Major = hdr[1];
          out->Minor = hdr[2];
          out->DmiRev = hdr[3];
          wb_free(raw);
          return TRUE;
        }
      }
      wb_free(raw);
    }
  }

  HKEY key;
  if (RegOpenKeyExW(
        HKEY_LOCAL_MACHINE,
        L"SYSTEM\\CurrentControlSet\\Services\\mssmbios\\Data", 0,
        KEY_QUERY_VALUE, &key)) {
    return FALSE;
  }
  DWORD size = 0;
  DWORD type = 0;
  if (RegQueryValueExW(
        key, L"SMBiosData", nullptr, &type, nullptr, &size) ||
      type != REG_BINARY || size <= 8) {
    RegCloseKey(key);
    return FALSE;
  }
  BYTE *raw = wb_alloc(size);
  if (!raw) {
    RegCloseKey(key);
    return FALSE;
  }
  LONG err = RegQueryValueExW(key, L"SMBiosData", nullptr, &type, raw, &size);
  RegCloseKey(key);
  if (err || size <= 8) {
    wb_free(raw);
    return FALSE;
  }
  ULONG dmi_len = *(const ULONG *)(raw + 4);
  if (8 + dmi_len > size) {
    dmi_len = size - 8;
  }
  BYTE *copy = wb_alloc(dmi_len ? dmi_len : 1);
  if (!copy) {
    wb_free(raw);
    return FALSE;
  }
  memcpy(copy, raw + 8, dmi_len);
  out->Buf = copy;
  out->Len = dmi_len;
  out->Used20 = raw[0];
  out->Major = raw[1];
  out->Minor = raw[2];
  out->DmiRev = raw[3];
  wb_free(raw);
  return TRUE;
}

static void rsmb_free(SMB_RAW *raw)
{
    wb_free(raw->Buf);
    memset(raw, 0, sizeof(*raw));
}

static const char *rsmb_str(const BYTE *strings, const BYTE *end, BYTE idx)
{
    if (!idx)
        return nullptr;
    const BYTE *p = strings;
    for (BYTE cur = 1; p < end && *p; cur++) {
        const BYTE *s = p;
        while (p < end && *p)
            p++;
        if (p >= end)
            return nullptr;
        if (cur == idx)
            return (const char *)s;
        p++;
    }
    return nullptr;
}

static void rsmb_wstr(const BYTE *strings, const BYTE *end, BYTE idx, WCHAR *out, ULONG cap)
{
    out[0] = 0;
    const char *s = rsmb_str(strings, end, idx);
    if (!s)
        return;
    while (*s == ' ')
        s++;
    ULONG n = 0;
    for (; s[n] && n + 1 < cap; n++)
        out[n] = (UCHAR)s[n];
    while (n && out[n - 1] == L' ')
        n--;
    out[n] = 0;
}

static const BYTE *rsmb_next(const BYTE *p, const BYTE *end, const BYTE **strings_out, const BYTE **str_end_out)
{
    if (p + 4 > end)
        return nullptr;
    BYTE len = p[1];
    if (len < 4 || p + len > end)
        return nullptr;
    const BYTE *strings = p + len;
    const BYTE *q = strings;
    while (q + 1 < end && (q[0] != 0 || q[1] != 0))
        q++;
    const BYTE *str_end = q + 1 < end ? q + 2 : end;
    if (strings_out)
        *strings_out = strings;
    if (str_end_out)
        *str_end_out = str_end;
    return str_end;
}

/* ------------------------------------------------------------------ Win32_ComputerSystem */

static BOOL computer_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
    WObj *o = wo_spawn(c);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    MEMORYSTATUSEX memory;
    memory.dwLength = sizeof(memory);
    GlobalMemoryStatusEx(&memory);
    WCHAR user[256], name[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size = RTL_NUMBER_OF(user) - 1;
    if (!GetUserNameW(user, &size))
        wcscpy(user, L"user");
    const WCHAR *machine = computer_name();
    wcscpy(name, machine);
    WCHAR *full = wb_format(L"%s\\%s", machine, user);
    WCHAR *vendor = registry_text(
      HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS",
      L"SystemManufacturer");
    WCHAR *model = registry_text(
      HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS",
      L"SystemProductName");
    WCHAR *family = registry_text(
      HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS",
      L"SystemFamily");
    WCHAR *sku = registry_text(
      HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS",
      L"SystemSKU");
    if (!family || !sku) {
      SMB_RAW smb;
      if (rsmb_load(&smb)) {
        const BYTE *p = smb.Buf;
        const BYTE *end = smb.Buf + smb.Len;
        const BYTE *strings, *str_end;
        while (p < end) {
          const BYTE *next = rsmb_next(p, end, &strings, &str_end);
          if (!next) {
            break;
          }
          if (p[0] == 1 && p[1] >= 27) {
            WCHAR tmp[64] = {};
            if (!sku) {
              rsmb_wstr(strings, str_end, p[25], tmp, RTL_NUMBER_OF(tmp));
              if (tmp[0]) {
                sku = wb_wcsdup(tmp);
              }
            }
            if (!family) {
              rsmb_wstr(strings, str_end, p[26], tmp, RTL_NUMBER_OF(tmp));
              if (tmp[0]) {
                family = wb_wcsdup(tmp);
              }
            }
            break;
          }
          if (p[0] == 127) {
            break;
          }
          p = next;
        }
        rsmb_free(&smb);
      }
    }
    DWORD enclosure = 0;
    registry_dword(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"EnclosureType", &enclosure);
    ULONG pc_type = (enclosure == 8 || enclosure == 9 || enclosure == 10 || enclosure == 11 || enclosure == 14 ||
                     enclosure == 30 || enclosure == 31 || enclosure == 32)
                        ? 2
                        : 1;
    TIME_ZONE_INFORMATION tzi = {};
    DWORD tz_state = GetTimeZoneInformation(&tzi);
    put_str(o, L"Name", name);
    put_str(o, L"Caption", name);
    put_str(o, L"Description", L"AT/AT COMPATIBLE");
    put_str(o, L"CreationClassName", L"Win32_ComputerSystem");
    put_str(o, L"DNSHostName", name);
    put_str(o, L"Domain", L"WORKGROUP");
    put_str(o, L"Workgroup", L"WORKGROUP");
    put_bool(o, L"PartOfDomain", FALSE);
    put_uint(o, L"DomainRole", 0);
    put_str(o, L"Manufacturer", vendor ? vendor : L"");
    put_str(o, L"Model", model ? model : L"");
    if (family) {
      put_str(o, L"SystemFamily", family);
    }
    if (sku) {
      put_str(o, L"SystemSKUNumber", sku);
    }
    put_str(o, L"UserName", full);
    put_str(o, L"SystemType", si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? L"x64-based PC" : L"X86-based PC");
    put_str(o, L"Status", L"OK");
    put_str(o, L"BootupState", L"Normal boot");
    put_str(o, L"NameFormat", L"Win32");
    put_uint(o, L"NumberOfProcessors", 1);
    put_uint(o, L"NumberOfLogicalProcessors", si.dwNumberOfProcessors);
    put_uint(o, L"TotalPhysicalMemory", memory.ullTotalPhys);
#if defined(__x86_64__) || defined(__i386__)
    unsigned int leaf1[4];
    __asm__ volatile("cpuid" : "=a"(leaf1[0]), "=b"(leaf1[1]), "=c"(leaf1[2]), "=d"(leaf1[3]) : "a"(1), "c"(0));
    put_bool(o, L"HypervisorPresent", (leaf1[2] >> 31) != 0);
#else
    put_bool(o, L"HypervisorPresent", TRUE);
#endif
    put_uint(o, L"PCSystemType", pc_type);
    put_uint(o, L"AdminPasswordStatus", 3);
    put_uint(o, L"KeyboardPasswordStatus", 3);
    put_uint(o, L"PowerOnPasswordStatus", 3);
    put_uint(o, L"FrontPanelResetStatus", 3);
    put_uint(o, L"ChassisBootupState", 3);
    put_uint(o, L"ThermalState", 3);
    put_uint(o, L"PowerState", 0);
    put_bool(o, L"AutomaticManagedPagefile", TRUE);
    put_bool(o, L"AutomaticResetBootOption", TRUE);
    put_bool(o, L"NetworkServerModeEnabled", TRUE);
    put_bool(o, L"InfraredSupported", FALSE);
    put_bool(o, L"DaylightInEffect", tz_state == TIME_ZONE_ID_DAYLIGHT);
    put_bool(o, L"EnableDaylightSavingsTime", TRUE);
    put_int(o, L"CurrentTimeZone", time_bias());
    BOOL more = emit(context, o);
    wo_free(o);
    wb_free(full);
    wb_free(vendor);
    wb_free(model);
    wb_free(family);
    wb_free(sku);
    return more;
}

/* ------------------------------------------------------------------ Win32_Processor */

static BOOL processor_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
    WObj *o = wo_spawn(c);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const WCHAR *key = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
    WCHAR *name = registry_text(HKEY_LOCAL_MACHINE, key, L"ProcessorNameString");
    WCHAR *vendor = registry_text(HKEY_LOCAL_MACHINE, key, L"VendorIdentifier");
    WCHAR *identifier = registry_text(HKEY_LOCAL_MACHINE, key, L"Identifier");
    DWORD mhz = 0;
    registry_dword(HKEY_LOCAL_MACHINE, key, L"~MHz", &mhz);
    ULONG cores = 0, l2_kb = 0, l3_kb = 0;
    DWORD topo_len = 0;
    GetLogicalProcessorInformationEx(RelationAll, nullptr, &topo_len);
    if (topo_len) {
        BYTE *topo = wb_alloc(topo_len);
        if (topo && GetLogicalProcessorInformationEx(RelationAll, (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)topo, &topo_len)) {
            for (DWORD off = 0; off + 8 <= topo_len;) {
                SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *e = (SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *)(topo + off);
                if (!e->Size)
                    break;
                if (e->Relationship == RelationProcessorCore)
                    cores++;
                else if (e->Relationship == RelationCache) {
                    if (e->Cache.Level == 2)
                        l2_kb += e->Cache.CacheSize / 1024;
                    else if (e->Cache.Level == 3)
                        l3_kb += e->Cache.CacheSize / 1024;
                }
                off += e->Size;
            }
        }
        wb_free(topo);
    }
    if (!cores)
        cores = si.dwNumberOfProcessors;
    WCHAR socket[64] = L"CPU 0", proc_id[24] = {};
    ULONG smbios_family = 2;
    SMB_RAW smb;
    if (rsmb_load(&smb)) {
        const BYTE *p = smb.Buf, *end = smb.Buf + smb.Len, *strings, *str_end;
        while (p < end) {
            const BYTE *next = rsmb_next(p, end, &strings, &str_end);
            if (!next)
                break;
            if (p[0] == 4 && p[1] >= 26) {
                rsmb_wstr(strings, str_end, p[4], socket, RTL_NUMBER_OF(socket));
                if (p[6] == 0xFE && p[1] >= 42)
                    smbios_family = *(const USHORT *)(p + 40);
                else if (p[6])
                    smbios_family = p[6];
                break;
            }
            if (p[0] == 127)
                break;
            p = next;
        }
        rsmb_free(&smb);
    }
    BOOL vm_ext = IsProcessorFeaturePresent(21);
#if defined(__x86_64__) || defined(__i386__)
    unsigned int l1[4] = {};
    unsigned int ext0[4] = {};
    unsigned int ext1[4] = {};
    __asm__ volatile("cpuid"
                     : "=a"(l1[0]), "=b"(l1[1]), "=c"(l1[2]), "=d"(l1[3])
                     : "a"(1), "c"(0));
    _snwprintf(proc_id, RTL_NUMBER_OF(proc_id) - 1, L"%08X%08X", l1[3], l1[0]);
    vm_ext = ((l1[2] >> 5) & 1u) != 0;
    __asm__ volatile("cpuid"
                     : "=a"(ext0[0]), "=b"(ext0[1]), "=c"(ext0[2]),
                       "=d"(ext0[3])
                     : "a"(0x80000000u), "c"(0));
    if (ext0[0] >= 0x80000001u) {
      __asm__ volatile("cpuid"
                       : "=a"(ext1[0]), "=b"(ext1[1]), "=c"(ext1[2]),
                         "=d"(ext1[3])
                       : "a"(0x80000001u), "c"(0));
      if ((ext1[2] >> 2) & 1u) {
        vm_ext = TRUE;
      }
    }
#endif
    put_str(o, L"DeviceID", L"CPU0");
    put_str(o, L"Name", name ? name : L"");
    put_str(o, L"Caption", identifier ? identifier : L"");
    put_str(o, L"Description", identifier ? identifier : L"");
    put_str(o, L"Manufacturer", vendor ? vendor : L"");
    put_str(o, L"SocketDesignation", socket[0] ? socket : L"CPU 0");
    if (proc_id[0])
        put_str(o, L"ProcessorId", proc_id);
    put_str(o, L"Status", L"OK");
    put_str(o, L"SystemName", computer_name());
    put_str(o, L"SystemCreationClassName", L"Win32_ComputerSystem");
    put_str(o, L"CreationClassName", L"Win32_Processor");
    put_uint(o, L"MaxClockSpeed", mhz);
    put_uint(o, L"CurrentClockSpeed", mhz);
    put_uint(o, L"NumberOfCores", cores);
    put_uint(o, L"NumberOfEnabledCore", cores);
    put_uint(o, L"NumberOfLogicalProcessors", si.dwNumberOfProcessors);
    put_uint(o, L"ThreadCount", si.dwNumberOfProcessors);
    put_uint(o, L"L2CacheSize", l2_kb);
    put_uint(o, L"L3CacheSize", l3_kb);
    put_uint(o, L"AddressWidth", 64);
    put_uint(o, L"DataWidth", 64);
    put_uint(o, L"Architecture", si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? 9 : 0);
    put_uint(o, L"Family", smbios_family);
    put_uint(o, L"Level", si.wProcessorLevel);
    put_uint(o, L"Revision", si.wProcessorRevision);
    put_uint(o, L"ProcessorType", 3);
    put_uint(o, L"CpuStatus", 1);
    put_uint(o, L"Availability", 3);
    put_uint(o, L"LoadPercentage", 0);
    put_bool(o, L"VirtualizationFirmwareEnabled", IsProcessorFeaturePresent(21));
    put_bool(
      o, L"SecondLevelAddressTranslationExtensions",
      IsProcessorFeaturePresent(20));
    put_bool(o, L"VMMonitorModeExtensions", vm_ext);
    BOOL more = emit(context, o);
    wo_free(o);
    wb_free(name);
    wb_free(vendor);
    wb_free(identifier);
    return more;
}

/* ------------------------------------------------------------------ Win32_PhysicalMemory */

static BOOL memory_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
    ULONG emitted = 0;
    SMB_RAW smb;
    if (rsmb_load(&smb)) {
        const BYTE *p = smb.Buf, *end = smb.Buf + smb.Len, *strings, *str_end;
        while (p < end) {
            const BYTE *next = rsmb_next(p, end, &strings, &str_end);
            if (!next)
                break;
            if (p[0] == 17 && p[1] >= 21) {
                USHORT raw_sz = *(const USHORT *)(p + 12);
                ULONGLONG cap = 0;
                if (raw_sz == 0x7FFF && p[1] >= 32)
                    cap = (ULONGLONG)(*(const ULONG *)(p + 28) & 0x7FFFFFFFu) * 1024ull * 1024ull;
                else if (raw_sz && raw_sz != 0xFFFF)
                    cap = (raw_sz & 0x8000u) ? (ULONGLONG)(raw_sz & 0x7FFFu) * 1024ull
                                             : (ULONGLONG)raw_sz * 1024ull * 1024ull;
                if (cap) {
                    WObj *o = wo_spawn(c);
                    WCHAR tag[32], devloc[64] = {}, bank[64] = {}, mfr[64] = {}, ser[64] = {}, part[64] = {};
                    _snwprintf(tag, RTL_NUMBER_OF(tag) - 1, L"Physical Memory %lu", (unsigned long)emitted);
                    rsmb_wstr(strings, str_end, p[16], devloc, RTL_NUMBER_OF(devloc));
                    rsmb_wstr(strings, str_end, p[17], bank, RTL_NUMBER_OF(bank));
                    if (p[1] >= 27) {
                        rsmb_wstr(strings, str_end, p[23], mfr, RTL_NUMBER_OF(mfr));
                        rsmb_wstr(strings, str_end, p[24], ser, RTL_NUMBER_OF(ser));
                        rsmb_wstr(strings, str_end, p[26], part, RTL_NUMBER_OF(part));
                    }
                    ULONG speed = p[1] >= 23 ? *(const USHORT *)(p + 21) : 0;
                    ULONG cfg_speed = p[1] >= 34 ? *(const USHORT *)(p + 32) : speed;
                    put_str(o, L"Tag", tag);
                    put_str(o, L"Name", L"Physical Memory");
                    put_str(o, L"Caption", L"Physical Memory");
                    put_str(o, L"Description", L"Physical Memory");
                    put_str(o, L"BankLabel", bank[0] ? bank : nullptr);
                    put_str(o, L"DeviceLocator", devloc[0] ? devloc : nullptr);
                    put_str(o, L"Manufacturer", mfr[0] ? mfr : nullptr);
                    put_str(o, L"SerialNumber", ser[0] ? ser : nullptr);
                    put_str(o, L"PartNumber", part[0] ? part : nullptr);
                    put_str(o, L"CreationClassName", L"Win32_PhysicalMemory");
                    put_uint(o, L"Capacity", cap);
                    put_uint(o, L"FormFactor", p[14]);
                    put_uint(o, L"MemoryType", p[18]);
                    put_uint(o, L"SMBIOSMemoryType", p[18]);
                    put_uint(o, L"TypeDetail", *(const USHORT *)(p + 19));
                    put_uint(o, L"TotalWidth", *(const USHORT *)(p + 8));
                    put_uint(o, L"DataWidth", *(const USHORT *)(p + 10));
                    put_uint(o, L"Speed", speed);
                    put_uint(o, L"ConfiguredClockSpeed", cfg_speed ? cfg_speed : speed);
                    BOOL more = emit(context, o);
                    wo_free(o);
                    emitted++;
                    if (!more) {
                        rsmb_free(&smb);
                        return FALSE;
                    }
                }
            }
            if (p[0] == 127)
                break;
            p = next;
        }
        rsmb_free(&smb);
    }
  if (emitted) {
    return TRUE;
  }
  WObj *o = wo_spawn(c);
  MEMORYSTATUSEX memory;
  memory.dwLength = sizeof(memory);
  GlobalMemoryStatusEx(&memory);
  ULONGLONG capacity = (memory.ullTotalPhys + 0xFFFFF) & ~0xFFFFFULL;
  put_str(o, L"Tag", L"Physical Memory 0");
  put_str(o, L"Name", L"Physical Memory");
  put_str(o, L"Caption", L"Physical Memory");
  put_str(o, L"Description", L"Physical Memory");
  put_str(o, L"CreationClassName", L"Win32_PhysicalMemory");
  put_uint(o, L"Capacity", capacity);
  put_uint(o, L"FormFactor", 0);
  put_uint(o, L"MemoryType", 0);
  put_uint(o, L"TypeDetail", 0);
  BOOL more = emit(context, o);
  wo_free(o);
  return more;
}

/* ------------------------------------------------------------------ Win32_Battery */

static BOOL battery_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
    struct {
        BOOLEAN AcOnLine;
        BOOLEAN BatteryPresent;
        BOOLEAN Charging;
        BOOLEAN Discharging;
        BOOLEAN Spare1[3];
        UCHAR Tag;
        ULONG MaxCapacity;
        ULONG RemainingCapacity;
        ULONG Rate;
        ULONG EstimatedTime;
        ULONG DefaultAlert1;
        ULONG DefaultAlert2;
    } bs = {};
    typedef NTSTATUS (NTAPI *PFN_NT_POWER_INFO)(ULONG, PVOID, ULONG, PVOID, ULONG);
    PFN_NT_POWER_INFO power_info = (PFN_NT_POWER_INFO)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                                                             "NtPowerInformation");
    if (power_info) {
        if (power_info(5 /* SystemBatteryState */, nullptr, 0, &bs, sizeof(bs)) != 0 || !bs.BatteryPresent)
            return TRUE;
    } else {
        SYSTEM_POWER_STATUS sps = {};
        if (!GetSystemPowerStatus(&sps) || (sps.BatteryFlag & 128))
            return TRUE;
        bs.AcOnLine = sps.ACLineStatus == 1;
        bs.BatteryPresent = TRUE;
        bs.Charging = (sps.BatteryFlag & 8) != 0;
        bs.MaxCapacity = 100;
        bs.RemainingCapacity = sps.BatteryLifePercent <= 100 ? sps.BatteryLifePercent : 100;
    }
    ULONG pct = bs.MaxCapacity ? (ULONG)((ULONGLONG)bs.RemainingCapacity * 100ull / bs.MaxCapacity) : 100;
    if (pct > 100)
        pct = 100;
    WObj *o = wo_spawn(c);
    put_str(o, L"DeviceID", L"Battery 0");
    put_str(o, L"Name", L"Battery 0");
    put_str(o, L"Caption", L"Internal Battery");
    put_str(o, L"Description", L"Internal Battery");
    put_str(o, L"Status", L"OK");
    put_str(o, L"SystemName", computer_name());
    put_str(o, L"CreationClassName", L"Win32_Battery");
    put_str(o, L"SystemCreationClassName", L"Win32_ComputerSystem");
    put_uint(o, L"BatteryStatus", bs.Charging ? 6 : bs.AcOnLine ? 2 : 1);
    put_uint(o, L"Chemistry", 6);
    put_uint(o, L"DesignCapacity", bs.MaxCapacity);
    put_uint(o, L"EstimatedChargeRemaining", pct);
    put_uint(o, L"EstimatedRunTime", bs.EstimatedTime == 0xFFFFFFFFu ? 71582788u : bs.EstimatedTime / 60u);
    put_bool(o, L"PowerOnline", bs.AcOnLine != 0);
    put_uint(o, L"TimeOnBattery", 0);
    put_uint(o, L"TimeToFullCharge", 0);
    BOOL more = emit(context, o);
    wo_free(o);
    return more;
}

/* ------------------------------------------------------------------ Win32_LogicalDisk */

static BOOL disk_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
    DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        if (!(drives & (1u << i)))
            continue;
        WCHAR id[3] = {(WCHAR)('A' + i), ':', 0};
        WCHAR root[4] = {(WCHAR)('A' + i), ':', '\\', 0};
        UINT type = GetDriveTypeW(root);
        WObj *o = wo_spawn(c);
        static const WCHAR *const KINDS[] = {L"Unknown",       L"No Root Directory", L"Removable Disk", L"Local Disk",
                                             L"Network Connection", L"CD-ROM Disk",    L"RAM Disk"};
        put_str(o, L"DeviceID", id);
        put_str(o, L"Name", id);
        put_str(o, L"Caption", id);
        put_str(o, L"Description", KINDS[type < RTL_NUMBER_OF(KINDS) ? type : 0]);
        put_str(o, L"SystemName", computer_name());
        put_str(o, L"CreationClassName", L"Win32_LogicalDisk");
        put_str(o, L"SystemCreationClassName", L"Win32_ComputerSystem");
        put_uint(o, L"DriveType", type);
        put_uint(o, L"MediaType", type == DRIVE_FIXED ? 12 : type == DRIVE_REMOVABLE ? 11 : 0);
        WCHAR label[MAX_PATH + 1] = L"", fs[MAX_PATH + 1] = L"";
        DWORD serial = 0, maxlen = 0, flags = 0;
        if (GetVolumeInformationW(root, label, RTL_NUMBER_OF(label), &serial, &maxlen, &flags, fs, RTL_NUMBER_OF(fs))) {
            put_str(o, L"VolumeName", label);
            put_str(o, L"FileSystem", fs);
            WCHAR text[16];
            _snwprintf(text, RTL_NUMBER_OF(text), L"%08X", serial);
            put_str(o, L"VolumeSerialNumber", text);
            put_uint(o, L"MaximumComponentLength", maxlen);
            put_bool(o, L"Compressed", FALSE);
            put_bool(o, L"SupportsFileBasedCompression", (flags & FILE_FILE_COMPRESSION) != 0);
            put_bool(o, L"SupportsDiskQuotas", (flags & 0x20) != 0);
            put_bool(o, L"QuotasDisabled", TRUE);
            put_uint(o, L"Access", 0);
            ULARGE_INTEGER free_bytes, total, total_free;
            if (GetDiskFreeSpaceExW(root, &free_bytes, &total, &total_free)) {
                put_uint(o, L"Size", total.QuadPart);
                put_uint(o, L"FreeSpace", total_free.QuadPart);
            }
        }
        BOOL more = emit(context, o);
        wo_free(o);
        if (!more)
            return FALSE;
    }
    return TRUE;
}

/* ------------------------------------------------------------------ Win32_VideoController */

#define DISPLAY_CLASS_BASE \
  L"SYSTEM\\CurrentControlSet\\Control\\Class\\" \
  L"{4d36e968-e325-11ce-bfc1-08002be10318}"

static WCHAR *driver_date(const WCHAR *text)
{
  int part[3] = {};
  if (!text) {
    return nullptr;
  }
  for (int i = 0; i < 3; i++) {
    if (*text < '0' || *text > '9') {
      return nullptr;
    }
    while (*text >= '0' && *text <= '9') {
      part[i] = part[i] * 10 + (*text++ - '0');
    }
    if (i < 2 && *text++ != '-') {
      return nullptr;
    }
  }
  return wb_format(L"%04d%02d%02d000000.000000+000", part[2], part[0], part[1]);
}

static WCHAR *display_instance_for(const WCHAR *subkey)
{
  HKEY pci;
  if (RegOpenKeyExW(
        HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Enum\\PCI", 0,
        KEY_READ, &pci)) {
    return nullptr;
  }
  WCHAR want[128];
  _snwprintf(
    want, RTL_NUMBER_OF(want) - 1,
    L"{4d36e968-e325-11ce-bfc1-08002be10318}\\%ls", subkey);
  want[RTL_NUMBER_OF(want) - 1] = 0;

  WCHAR *found = nullptr;
  WCHAR hardware[200], instance[200], driver[128];
  for (DWORD i = 0; !found; i++) {
    DWORD length = RTL_NUMBER_OF(hardware);
    if (RegEnumKeyExW(
          pci, i, hardware, &length, nullptr, nullptr, nullptr, nullptr)) {
      break;
    }
    HKEY device;
    if (RegOpenKeyExW(pci, hardware, 0, KEY_READ, &device)) {
      continue;
    }
    for (DWORD j = 0; !found; j++) {
      length = RTL_NUMBER_OF(instance);
      if (RegEnumKeyExW(
            device, j, instance, &length, nullptr, nullptr, nullptr, nullptr)) {
        break;
      }
      DWORD size = sizeof(driver);
      if (!RegGetValueW(
            device, instance, L"Driver", RRF_RT_REG_SZ, nullptr, driver,
            &size) && !_wcsicmp(driver, want)) {
        found = wb_format(L"PCI\\%s\\%s", hardware, instance);
      }
    }
    RegCloseKey(device);
  }
  RegCloseKey(pci);
  return found;
}

static BOOL is_numeric_subkey(const WCHAR *s)
{
  if (!s || !*s) {
    return FALSE;
  }
  for (; *s; s++) {
    if (*s < L'0' || *s > L'9') {
      return FALSE;
    }
  }
  return TRUE;
}

static BOOL video_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  HKEY cls;
  if (RegOpenKeyExW(
        HKEY_LOCAL_MACHINE, DISPLAY_CLASS_BASE, 0, KEY_READ, &cls)) {
    return TRUE;
  }
  BOOL more = TRUE;
  ULONG vc_idx = 0;
  for (DWORD i = 0; more; i++) {
    WCHAR sub[32] = {};
    DWORD sub_len = RTL_NUMBER_OF(sub);
    if (RegEnumKeyExW(
          cls, i, sub, &sub_len, nullptr, nullptr, nullptr, nullptr)) {
      break;
    }
    if (!is_numeric_subkey(sub)) {
      continue;
    }
    WCHAR key_path[256];
    _snwprintf(
      key_path, RTL_NUMBER_OF(key_path) - 1, L"%ls\\%ls",
      DISPLAY_CLASS_BASE, sub);
    key_path[RTL_NUMBER_OF(key_path) - 1] = 0;

    WCHAR *name = registry_text(HKEY_LOCAL_MACHINE, key_path, L"DriverDesc");
    if (!name) {
      continue;
    }
    vc_idx++;
    WCHAR *vendor = registry_text(
      HKEY_LOCAL_MACHINE, key_path, L"ProviderName");
    WCHAR *version = registry_text(
      HKEY_LOCAL_MACHINE, key_path, L"DriverVersion");
    WCHAR *date_text = registry_text(
      HKEY_LOCAL_MACHINE, key_path, L"DriverDate");
    WCHAR *date = driver_date(date_text);
    WCHAR *inf = registry_text(HKEY_LOCAL_MACHINE, key_path, L"InfPath");
    WCHAR *section = registry_text(HKEY_LOCAL_MACHINE, key_path, L"InfSection");
    WCHAR *pnp = display_instance_for(sub);
    WCHAR *dac = registry_bin_wstr(
      HKEY_LOCAL_MACHINE, key_path, L"HardwareInformation.DacType");
    WCHAR *drivers = registry_multi_join(
      HKEY_LOCAL_MACHINE, key_path, L"InstalledDisplayDrivers", L',');
    if (!drivers) {
      drivers = registry_multi_join(
        HKEY_LOCAL_MACHINE, key_path, L"UserModeDriverName", L',');
    }
    ULONGLONG vram = 0;
    BOOL has_vram = registry_qword(
      HKEY_LOCAL_MACHINE, key_path, L"HardwareInformation.qwMemorySize", &vram);
    if (!has_vram || !vram) {
      has_vram = registry_qword(
        HKEY_LOCAL_MACHINE, key_path, L"HardwareInformation.MemorySize", &vram);
    }
    WCHAR *description = nullptr;
    WCHAR dev_id[32];
    _snwprintf(
      dev_id, RTL_NUMBER_OF(dev_id) - 1, L"VideoController%lu",
      (unsigned long)vc_idx);
    dev_id[RTL_NUMBER_OF(dev_id) - 1] = 0;

    WObj *o = wo_spawn(c);
    put_str(o, L"DeviceID", dev_id);
    put_str(o, L"Name", name);
    put_str(o, L"Caption", name);
    put_str(o, L"Description", name);
    put_str(o, L"AdapterCompatibility", vendor);
    put_str(o, L"VideoProcessor", name);
    put_str(o, L"DriverVersion", version);
    put_str(o, L"DriverDate", date);
    put_str(o, L"InfFilename", inf);
    put_str(o, L"InfSection", section);
    put_str(o, L"PNPDeviceID", pnp);
    if (drivers && drivers[0]) {
      put_str(o, L"InstalledDisplayDrivers", drivers);
    }
    if (has_vram && vram) {
      ULONG ram32 = vram > 0xFFF00000ULL ? 0xFFF00000u : (ULONG)vram;
      put_uint(o, L"AdapterRAM", ram32);
    }
    put_str(o, L"SystemName", computer_name());
    put_str(o, L"CreationClassName", L"Win32_VideoController");
    put_str(o, L"SystemCreationClassName", L"Win32_ComputerSystem");
    put_str(o, L"Status", L"OK");
    put_str(o, L"AdapterDACType", (dac && dac[0]) ? dac : L"Internal");
    put_uint(o, L"Availability", 3);
    put_uint(o, L"ConfigManagerErrorCode", 0);
    put_bool(o, L"ConfigManagerUserConfig", FALSE);
    put_uint(o, L"VideoArchitecture", 5);
    put_uint(o, L"VideoMemoryType", 2);
    put_bool(o, L"Monochrome", FALSE);
    put_uint(o, L"CurrentScanMode", 2);

    if (vc_idx == 1) {
      typedef BOOL (WINAPI *EnumSettings)(LPCWSTR, DWORD, DEVMODEW *);
      HMODULE user32 = GetModuleHandleW(L"user32.dll");
      EnumSettings settings = user32
        ? (EnumSettings)(void *)GetProcAddress(user32, "EnumDisplaySettingsW")
        : nullptr;
      DEVMODEW mode = {};
      mode.dmSize = sizeof(mode);
      if (settings && settings(nullptr, (DWORD)-1, &mode)) {
        ULONGLONG colors =
          mode.dmBitsPerPel >= 32 ? 4294967296ull : 1ull << mode.dmBitsPerPel;
        description = wb_format(
          L"%u x %u x %I64u colors", mode.dmPelsWidth, mode.dmPelsHeight,
          colors);
        put_uint(o, L"CurrentHorizontalResolution", mode.dmPelsWidth);
        put_uint(o, L"CurrentVerticalResolution", mode.dmPelsHeight);
        put_uint(o, L"CurrentBitsPerPixel", mode.dmBitsPerPel);
        put_uint(o, L"CurrentRefreshRate", mode.dmDisplayFrequency);
        put_uint(o, L"MaxRefreshRate", mode.dmDisplayFrequency);
        put_uint(o, L"MinRefreshRate", mode.dmDisplayFrequency);
        put_uint(o, L"CurrentNumberOfColors", colors);
        put_str(o, L"VideoModeDescription", description);
      }
    }
    more = emit(context, o);
    wo_free(o);
    wb_free(name);
    wb_free(vendor);
    wb_free(version);
    wb_free(date_text);
    wb_free(date);
    wb_free(inf);
    wb_free(section);
    wb_free(pnp);
    wb_free(dac);
    wb_free(drivers);
    wb_free(description);
  }
  RegCloseKey(cls);
  return more;
}

/* ------------------------------------------------------------------ Win32_Service */

static const WCHAR *state_name(DWORD state)
{
    switch (state) {
    case SERVICE_STOPPED:
        return L"Stopped";
    case SERVICE_START_PENDING:
        return L"Start Pending";
    case SERVICE_STOP_PENDING:
        return L"Stop Pending";
    case SERVICE_RUNNING:
        return L"Running";
    case SERVICE_CONTINUE_PENDING:
        return L"Continue Pending";
    case SERVICE_PAUSE_PENDING:
        return L"Pause Pending";
    case SERVICE_PAUSED:
        return L"Paused";
    }
    return L"Unknown";
}

static void fill_service(WObj *o, SC_HANDLE service, const WCHAR *name, const WCHAR *display, const SERVICE_STATUS_PROCESS *status)
{
    put_str(o, L"Name", name);
    put_str(o, L"DisplayName", display);
    put_str(o, L"Caption", display);
    put_str(o, L"SystemName", computer_name());
    put_str(o, L"CreationClassName", L"Win32_Service");
    put_str(o, L"SystemCreationClassName", L"Win32_ComputerSystem");
    put_str(o, L"Status", L"OK");
    put_str(o, L"State", state_name(status->dwCurrentState));
    put_bool(o, L"Started", status->dwCurrentState == SERVICE_RUNNING);
    put_uint(o, L"ProcessId", status->dwProcessId);
    put_uint(o, L"ExitCode", status->dwWin32ExitCode);
    put_uint(o, L"ServiceSpecificExitCode", status->dwServiceSpecificExitCode);
    put_uint(o, L"CheckPoint", status->dwCheckPoint);
    put_uint(o, L"WaitHint", status->dwWaitHint);
    put_bool(o, L"AcceptStop", (status->dwControlsAccepted & SERVICE_ACCEPT_STOP) != 0);
    put_bool(o, L"AcceptPause", (status->dwControlsAccepted & SERVICE_ACCEPT_PAUSE_CONTINUE) != 0);
    put_bool(o, L"DesktopInteract", (status->dwServiceType & SERVICE_INTERACTIVE_PROCESS) != 0);
    DWORD need = 0;
    QueryServiceConfigW(service, nullptr, 0, &need);
    if (need) {
        QUERY_SERVICE_CONFIGW *config = wb_alloc(need);
        if (QueryServiceConfigW(service, config, need, &need)) {
            static const WCHAR *const START[] = {L"Boot", L"System", L"Auto", L"Manual", L"Disabled"};
            static const WCHAR *const ERRORS[] = {L"Ignore", L"Normal", L"Severe", L"Critical"};
            put_str(o, L"PathName", config->lpBinaryPathName);
            put_str(o, L"StartName", config->lpServiceStartName);
            put_str(o, L"StartMode", config->dwStartType < 5 ? START[config->dwStartType] : L"Unknown");
            put_str(o, L"ErrorControl", config->dwErrorControl < 4 ? ERRORS[config->dwErrorControl] : L"Unknown");
            put_uint(o, L"TagId", config->dwTagId);
            const WCHAR *kind = L"Unknown";
            DWORD t = config->dwServiceType & ~SERVICE_INTERACTIVE_PROCESS;
            if (t == SERVICE_WIN32_OWN_PROCESS)
                kind = L"Own Process";
            else if (t == SERVICE_WIN32_SHARE_PROCESS)
                kind = L"Share Process";
            else if (t == SERVICE_KERNEL_DRIVER)
                kind = L"Kernel Driver";
            else if (t == SERVICE_FILE_SYSTEM_DRIVER)
                kind = L"File System Driver";
            put_str(o, L"ServiceType", kind);
        }
        wb_free(config);
    }
    need = 0;
    QueryServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, nullptr, 0, &need);
    if (need) {
        BYTE *buffer = wb_alloc(need);
        if (QueryServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, buffer, need, &need))
            put_str(o, L"Description", ((SERVICE_DESCRIPTIONW *)buffer)->lpDescription);
        wb_free(buffer);
    }
    SERVICE_DELAYED_AUTO_START_INFO delayed;
    need = sizeof(delayed);
    if (QueryServiceConfig2W(service, SERVICE_CONFIG_DELAYED_AUTO_START_INFO, (BYTE *)&delayed, need, &need))
        put_bool(o, L"DelayedAutoStart", delayed.fDelayedAutostart);
}

static BOOL service_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE | SC_MANAGER_CONNECT);
    if (!manager)
        return TRUE;
    DWORD need = 0, count = 0, resume = 0;
    EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, nullptr, 0, &need, &count, &resume,
                          nullptr);
    BYTE *buffer = wb_alloc(need + 4096);
    BOOL more = TRUE;
    resume = 0;
    if (EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, buffer, need + 4096, &need, &count,
                              &resume, nullptr) || GetLastError() == ERROR_MORE_DATA) {
        ENUM_SERVICE_STATUS_PROCESSW *list = (ENUM_SERVICE_STATUS_PROCESSW *)buffer;
        for (DWORD i = 0; i < count && more; i++) {
            SC_HANDLE service = OpenServiceW(manager, list[i].lpServiceName, SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS);
            if (!service)
                continue;
            WObj *o = wo_spawn(c);
            fill_service(o, service, list[i].lpServiceName, list[i].lpDisplayName, &list[i].ServiceStatusProcess);
            CloseServiceHandle(service);
            more = emit(context, o);
            wo_free(o);
        }
    }
    wb_free(buffer);
    CloseServiceHandle(manager);
    return more;
}

static DWORD service_result(DWORD error)
{
    switch (error) {
    case ERROR_SUCCESS:
        return 0;
    case ERROR_ACCESS_DENIED:
        return 2;
    case ERROR_DEPENDENT_SERVICES_RUNNING:
        return 3;
    case ERROR_INVALID_SERVICE_CONTROL:
        return 4;
    case ERROR_SERVICE_CANNOT_ACCEPT_CTRL:
        return 5;
    case ERROR_SERVICE_NOT_ACTIVE:
        return 6;
    case ERROR_SERVICE_REQUEST_TIMEOUT:
        return 7;
    case ERROR_SERVICE_ALREADY_RUNNING:
        return 10;
    case ERROR_SERVICE_DATABASE_LOCKED:
        return 11;
    case ERROR_SERVICE_DEPENDENCY_DELETED:
        return 12;
    case ERROR_SERVICE_DEPENDENCY_FAIL:
        return 13;
    case ERROR_SERVICE_DISABLED:
        return 14;
    case ERROR_SERVICE_LOGON_FAILED:
        return 15;
    case ERROR_SERVICE_MARKED_FOR_DELETE:
        return 16;
    case ERROR_SERVICE_NO_THREAD:
        return 17;
    case ERROR_CIRCULAR_DEPENDENCY:
        return 18;
    case ERROR_DUPLICATE_SERVICE_NAME:
        return 19;
    case ERROR_INVALID_NAME:
        return 20;
    case ERROR_INVALID_PARAMETER:
        return 21;
    case ERROR_INVALID_SERVICE_ACCOUNT:
        return 22;
    case ERROR_SERVICE_EXISTS:
        return 23;
    case ERROR_PATH_NOT_FOUND:
        return 9;
    default:
        return 8;
    }
}

static HRESULT service_method(WNs *ns, const WCHAR *name, const WCHAR *method, WObj *in, WObj **out)
{
    if (!name)
        return WBEM_E_INVALID_OBJECT_PATH;
    DWORD access = SERVICE_ALL_ACCESS;
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    DWORD result = 8;
    if (!manager) {
        result = service_result(GetLastError());
    } else {
        SC_HANDLE service = OpenServiceW(manager, name, access);
        if (!service) {
            result = GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST ? 8 : service_result(GetLastError());
        } else {
            SERVICE_STATUS status;
            BOOL ok = FALSE;
            if (wb_eq(method, L"StartService"))
                ok = StartServiceW(service, 0, nullptr);
            else if (wb_eq(method, L"StopService"))
                ok = ControlService(service, SERVICE_CONTROL_STOP, &status);
            else if (wb_eq(method, L"PauseService"))
                ok = ControlService(service, SERVICE_CONTROL_PAUSE, &status);
            else if (wb_eq(method, L"ResumeService"))
                ok = ControlService(service, SERVICE_CONTROL_CONTINUE, &status);
            else if (wb_eq(method, L"InterrogateService"))
                ok = ControlService(service, SERVICE_CONTROL_INTERROGATE, &status);
            else if (wb_eq(method, L"Delete"))
                ok = DeleteService(service);
            else if (wb_eq(method, L"ChangeStartMode") && in) {
                WProp *mode = wo_prop(in, L"StartMode");
                DWORD start = SERVICE_NO_CHANGE;
                if (mode && mode->value.vt == VT_BSTR && mode->value.bstrVal) {
                    const WCHAR *m = mode->value.bstrVal;
                    start = wb_eq(m, L"Boot") ? SERVICE_BOOT_START
                            : wb_eq(m, L"System")   ? SERVICE_SYSTEM_START
                            : wb_eq(m, L"Automatic") || wb_eq(m, L"Auto") ? SERVICE_AUTO_START
                            : wb_eq(m, L"Manual") ? SERVICE_DEMAND_START
                            : wb_eq(m, L"Disabled") ? SERVICE_DISABLED
                                                    : SERVICE_NO_CHANGE;
                }
                ok = start != SERVICE_NO_CHANGE &&
                     ChangeServiceConfigW(service, SERVICE_NO_CHANGE, start, SERVICE_NO_CHANGE, nullptr, nullptr, nullptr,
                                          nullptr, nullptr, nullptr, nullptr);
                if (start == SERVICE_NO_CHANGE)
                    SetLastError(ERROR_INVALID_PARAMETER);
            } else {
                CloseServiceHandle(service);
                CloseServiceHandle(manager);
                return WBEM_E_INVALID_METHOD;
            }
            result = ok ? 0 : service_result(GetLastError());
            CloseServiceHandle(service);
        }
        CloseServiceHandle(manager);
    }
    WObj *class_object = wr_find_class(ns, L"Win32_Service");
    WMeth *m = class_object ? wo_meth(class_object, method) : nullptr;
    WObj *result_object = m && m->out ? wo_spawn(m->out) : wo_new(FALSE, L"__PARAMETERS", nullptr);
    put_uint(result_object, L"ReturnValue", result);
    *out = result_object;
    return S_OK;
}

/* ------------------------------------------------------------------ the disk */

/* the sector the data partition starts at, from the sector table of mimefs: recovery, efi system and msr come before. */
static ULONGLONG disk_bytes(void)
{
    ULONGLONG total = 0, free_bytes = 0, total_free = 0;
    WCHAR windows[MAX_PATH];
    if (!GetWindowsDirectoryW(windows, MAX_PATH))
        return 0;
    WCHAR root[4] = {windows[0], ':', '\\', 0};
    if (!GetDiskFreeSpaceExW(root, (PULARGE_INTEGER)&free_bytes, (PULARGE_INTEGER)&total, (PULARGE_INTEGER)&total_free))
        return 0;
    return total;
}

static void widen_trim(WCHAR *dst, ULONG cap, const char *src)
{
    if (!src) {
        dst[0] = 0;
        return;
    }
    while (*src == ' ')
        src++;
    ULONG n = 0;
    for (; src[n] && n + 1 < cap; n++)
        dst[n] = (UCHAR)src[n];
    while (n && dst[n - 1] == L' ')
        n--;
    dst[n] = 0;
}

static void find_disk_pnp_id(WCHAR *out, ULONG cap, const WCHAR *model)
{
    out[0] = 0;
    HKEY scsi = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Enum\\SCSI", 0, KEY_READ, &scsi) != 0)
        return;
    for (DWORD di = 0;; di++) {
        WCHAR dev[128] = {};
        DWORD dev_len = RTL_NUMBER_OF(dev);
        if (RegEnumKeyExW(scsi, di, dev, &dev_len, nullptr, nullptr, nullptr, nullptr) != 0)
            break;
        HKEY sub = nullptr;
        if (RegOpenKeyExW(scsi, dev, 0, KEY_READ, &sub) != 0)
            continue;
        WCHAR inst[128] = {};
        DWORD inst_len = RTL_NUMBER_OF(inst);
        if (RegEnumKeyExW(sub, 0, inst, &inst_len, nullptr, nullptr, nullptr, nullptr) == 0) {
            WCHAR full[256] = {};
            _snwprintf(full, RTL_NUMBER_OF(full) - 1, L"SCSI\\%ls\\%ls", dev, inst);
            if (!out[0])
                _snwprintf(out, cap - 1, L"%ls", full);
            if (model && model[0]) {
                HKEY ik = nullptr;
                if (RegOpenKeyExW(sub, inst, 0, KEY_READ, &ik) == 0) {
                    WCHAR fn[128] = {};
                    DWORD fn_sz = sizeof(fn);
                    if (RegQueryValueExW(ik, L"FriendlyName", nullptr, nullptr, (BYTE *)fn, &fn_sz) == 0 &&
                        !_wcsicmp(fn, model)) {
                        _snwprintf(out, cap - 1, L"%ls", full);
                        RegCloseKey(ik);
                        RegCloseKey(sub);
                        break;
                    }
                    RegCloseKey(ik);
                }
            }
        }
        RegCloseKey(sub);
    }
    RegCloseKey(scsi);
}

static BOOL diskdrive_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  BOOL more = TRUE;
  for (ULONG drive_idx = 0; drive_idx < 16 && more; drive_idx++) {
    WCHAR dev_path[32];
    _snwprintf(
      dev_path, RTL_NUMBER_OF(dev_path) - 1, L"\\\\.\\PHYSICALDRIVE%lu",
      (unsigned long)drive_idx);
    dev_path[RTL_NUMBER_OF(dev_path) - 1] = 0;

    HANDLE h = CreateFileW(
      dev_path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
      0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
      if (drive_idx == 0) {
        break;
      }
      continue;
    }

    ULONGLONG bytes = drive_idx == 0 ? disk_bytes() : 0;
    WCHAR model[64] = {};
    WCHAR serial[64] = {};
    WCHAR fw[32] = {};
    WCHAR pnp[256] = {};
    ULONG bps = 512, spt = 63, tpc = 255;
    ULONG partitions = 0;
    ULONG signature = 0;
    ULONG scsi_port = 0, scsi_bus = 0, scsi_target = drive_idx, scsi_lun = 0;

    ULONG q[3] = {0, 0, 0};
    UCHAR desc[512] = {};
    DWORD got = 0;
    if (DeviceIoControl(
          h, 0x002D1400, q, sizeof(q), desc, sizeof(desc) - 1, &got,
          nullptr) && got >= 36) {
      ULONG prod_off = *(ULONG *)(desc + 16);
      ULONG rev_off = *(ULONG *)(desc + 20);
      ULONG ser_off = *(ULONG *)(desc + 24);
      if (prod_off && prod_off < got) {
        widen_trim(
          model, RTL_NUMBER_OF(model), (const char *)(desc + prod_off));
      }
      if (rev_off && rev_off < got) {
        widen_trim(fw, RTL_NUMBER_OF(fw), (const char *)(desc + rev_off));
      }
      if (ser_off && ser_off < got) {
        widen_trim(
          serial, RTL_NUMBER_OF(serial), (const char *)(desc + ser_off));
      }
    }

    struct {
      LONGLONG Cylinders;
      ULONG MediaType;
      ULONG TracksPerCylinder;
      ULONG SectorsPerTrack;
      ULONG BytesPerSector;
      LONGLONG DiskSize;
    } geom = {};
    if (DeviceIoControl(
          h, 0x000700A0, nullptr, 0, &geom, sizeof(geom), &got, nullptr) &&
        got >= sizeof(geom)) {
      if (geom.BytesPerSector) {
        bps = geom.BytesPerSector;
      }
      if (geom.SectorsPerTrack) {
        spt = geom.SectorsPerTrack;
      }
      if (geom.TracksPerCylinder) {
        tpc = geom.TracksPerCylinder;
      }
      if (geom.DiskSize > 0) {
        bytes = (ULONGLONG)geom.DiskSize;
      }
    }

    BYTE layout_buf[48 + 32 * 144];
    memset(layout_buf, 0, sizeof(layout_buf));
    if (DeviceIoControl(
          h, 0x00070050, nullptr, 0, layout_buf, sizeof(layout_buf), &got,
          nullptr) && got >= 48) {
      ULONG style = *(ULONG *)(layout_buf + 0);
      ULONG count = *(ULONG *)(layout_buf + 4);
      if (style == 0) {
        signature = *(ULONG *)(layout_buf + 8);
      }
      if (count > 32) {
        count = 32;
      }
      for (ULONG pi = 0; pi < count && 48 + (pi + 1) * 144 <= got; pi++) {
        const BYTE *pe = layout_buf + 48 + pi * 144;
        LONGLONG plen = 0;
        ULONG pnum = 0;
        memcpy(&plen, pe + 16, sizeof(plen));
        memcpy(&pnum, pe + 24, sizeof(pnum));
        if (plen > 0 && pnum > 0) {
          partitions++;
        }
      }
    }

    struct {
      ULONG Length;
      UCHAR PortNumber;
      UCHAR PathId;
      UCHAR TargetId;
      UCHAR Lun;
    } scsi = {};
    if (DeviceIoControl(
          h, 0x00041018, nullptr, 0, &scsi, sizeof(scsi), &got, nullptr) &&
        got >= sizeof(scsi)) {
      scsi_port = scsi.PortNumber;
      scsi_bus = scsi.PathId;
      scsi_target = scsi.TargetId;
      scsi_lun = scsi.Lun;
    }
    CloseHandle(h);

    find_disk_pnp_id(pnp, RTL_NUMBER_OF(pnp), model);
    WObj *o = wo_spawn(c);
    put_str(o, L"DeviceID", dev_path);
    put_str(o, L"Name", dev_path);
    put_str(o, L"Caption", model);
    put_str(o, L"Description", L"Disk drive");
    put_str(o, L"Model", model);
    put_str(o, L"Manufacturer", L"(Standard disk drives)");
    put_str(o, L"InterfaceType", L"SCSI");
    put_str(o, L"MediaType", L"Fixed hard disk media");
    put_str(o, L"PNPDeviceID", pnp);
    put_str(o, L"SerialNumber", serial);
    put_str(o, L"FirmwareRevision", fw);
    put_uint(o, L"Signature", signature);
    put_str(o, L"Status", L"OK");
    put_str(o, L"CreationClassName", L"Win32_DiskDrive");
    put_str(o, L"SystemName", computer_name());
    put_str(o, L"SystemCreationClassName", L"Win32_ComputerSystem");
    put_uint(o, L"Index", drive_idx);
    put_uint(o, L"Partitions", partitions);
    put_uint(o, L"SCSIPort", scsi_port);
    put_uint(o, L"SCSIBus", scsi_bus);
    put_uint(o, L"SCSITargetId", scsi_target);
    put_uint(o, L"SCSILogicalUnit", scsi_lun);
    put_uint(o, L"BytesPerSector", bps);
    put_uint(o, L"SectorsPerTrack", spt);
    put_uint(o, L"TracksPerCylinder", tpc);
    put_uint(o, L"TotalSectors", bytes / bps);
    put_uint(o, L"TotalCylinders", bytes / bps / ((ULONGLONG)spt * tpc));
    put_uint(o, L"TotalHeads", tpc);
    put_uint(o, L"TotalTracks", bytes / bps / spt);
    put_uint(o, L"Size", bytes);
    put_uint(o, L"ConfigManagerErrorCode", 0);
    put_bool(o, L"ConfigManagerUserConfig", FALSE);
    more = emit(context, o);
    wo_free(o);
  }
  return more;
}

static BOOL physmedia_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  BOOL more = TRUE;
  for (ULONG drive_idx = 0; drive_idx < 16 && more; drive_idx++) {
    WCHAR dev_path[32];
    _snwprintf(
      dev_path, RTL_NUMBER_OF(dev_path) - 1, L"\\\\.\\PHYSICALDRIVE%lu",
      (unsigned long)drive_idx);
    dev_path[RTL_NUMBER_OF(dev_path) - 1] = 0;

    HANDLE h = CreateFileW(
      dev_path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
      0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
      if (drive_idx == 0) {
        break;
      }
      continue;
    }

    WCHAR vendor[64] = {};
    WCHAR model[64] = {};
    WCHAR serial[64] = {};
    BOOL removable = FALSE;
    ULONG q[3] = {0, 0, 0};
    UCHAR desc[512] = {};
    DWORD got = 0;
    if (DeviceIoControl(
          h, 0x002D1400, q, sizeof(q), desc, sizeof(desc) - 1, &got,
          nullptr) && got >= 36) {
      removable = desc[10] != 0;
      ULONG ven_off = *(ULONG *)(desc + 12);
      ULONG prod_off = *(ULONG *)(desc + 16);
      ULONG ser_off = *(ULONG *)(desc + 24);
      if (ven_off && ven_off < got) {
        widen_trim(
          vendor, RTL_NUMBER_OF(vendor), (const char *)(desc + ven_off));
      }
      if (prod_off && prod_off < got) {
        widen_trim(
          model, RTL_NUMBER_OF(model), (const char *)(desc + prod_off));
      }
      if (ser_off && ser_off < got) {
        widen_trim(
          serial, RTL_NUMBER_OF(serial), (const char *)(desc + ser_off));
      }
    }
    CloseHandle(h);

    WObj *o = wo_spawn(c);
    put_str(o, L"Tag", dev_path);
    put_str(o, L"CreationClassName", L"Win32_PhysicalMedia");
    put_str(o, L"SerialNumber", serial);
    if (model[0]) {
      put_str(o, L"Model", model);
    }
    if (vendor[0]) {
      put_str(o, L"Manufacturer", vendor);
    }
    put_bool(o, L"Removable", removable);
    put_bool(o, L"Replaceable", TRUE);
    put_bool(o, L"HotSwappable", FALSE);
    more = emit(context, o);
    wo_free(o);
  }
  return more;
}

static const WCHAR *gpt_partition_type(
  const BYTE *guid, BOOL *bootable, BOOL *primary)
{
  static const BYTE GPT_SYSTEM[16] = {
    0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
    0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B};
  static const BYTE GPT_RESERVED[16] = {
    0x16, 0xE3, 0xC9, 0xE3, 0x5C, 0x0B, 0xB8, 0x4D,
    0x81, 0x7D, 0xF9, 0x2D, 0xF0, 0x02, 0x15, 0xAE};
  static const BYTE GPT_BASIC[16] = {
    0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44,
    0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7};
  static const BYTE GPT_LDM_META[16] = {
    0xAA, 0xC8, 0x08, 0x58, 0x8F, 0x7E, 0xE0, 0x42,
    0x85, 0xD2, 0xE1, 0xE9, 0x04, 0x34, 0xCF, 0xB3};
  static const BYTE GPT_LDM_DATA[16] = {
    0xA0, 0x60, 0x9B, 0xAF, 0x31, 0x14, 0x62, 0x4F,
    0xBC, 0x68, 0x33, 0x11, 0x71, 0x4A, 0x69, 0xAD};

  if (!memcmp(guid, GPT_SYSTEM, 16)) {
    *bootable = TRUE;
    *primary = TRUE;
    return L"GPT: System";
  }
  if (!memcmp(guid, GPT_RESERVED, 16)) {
    *bootable = FALSE;
    *primary = FALSE;
    return L"GPT: Reserved";
  }
  if (!memcmp(guid, GPT_BASIC, 16)) {
    *bootable = FALSE;
    *primary = TRUE;
    return L"GPT: Basic Data";
  }
  if (!memcmp(guid, GPT_LDM_META, 16)) {
    *bootable = FALSE;
    *primary = FALSE;
    return L"GPT: Logical Disk Manager Metadata";
  }
  if (!memcmp(guid, GPT_LDM_DATA, 16)) {
    *bootable = FALSE;
    *primary = FALSE;
    return L"GPT: Logical Disk Manager";
  }
  *bootable = FALSE;
  *primary = FALSE;
  return L"GPT: Unknown";
}

static const WCHAR *mbr_partition_type(
  BYTE type, BOOL boot_ind, BOOL *bootable, BOOL *primary)
{
  *bootable = boot_ind != 0;
  *primary = type != 0x05 && type != 0x0F;
  switch (type) {
    case 0x07:
      return L"Installable File System";
    case 0x0B:
    case 0x0C:
      return L"FAT32";
    case 0x05:
    case 0x0F:
      return L"Extended";
    case 0x01:
      return L"12-bit FAT";
    case 0x04:
    case 0x06:
    case 0x0E:
      return L"16-bit FAT";
    default:
      return L"Unknown";
  }
}

static void put_partition(
  WObj *o, ULONG disk_idx, ULONG index, const WCHAR *type, ULONGLONG offset,
  ULONGLONG size, ULONG bps, BOOL bootable, BOOL primary)
{
  WCHAR id[48];
  _snwprintf(
    id, RTL_NUMBER_OF(id) - 1, L"Disk #%lu, Partition #%lu",
    (unsigned long)disk_idx, (unsigned long)index);
  id[RTL_NUMBER_OF(id) - 1] = 0;
  put_str(o, L"DeviceID", id);
  put_str(o, L"Name", id);
  put_str(o, L"Caption", id);
  put_str(o, L"Description", type);
  put_str(o, L"Type", type);
  put_str(o, L"Status", L"OK");
  put_str(o, L"CreationClassName", L"Win32_DiskPartition");
  put_str(o, L"SystemName", computer_name());
  put_str(o, L"SystemCreationClassName", L"Win32_ComputerSystem");
  put_uint(o, L"DiskIndex", disk_idx);
  put_uint(o, L"Index", index);
  put_uint(o, L"NumberOfBlocks", bps ? size / bps : 0);
  put_uint(o, L"StartingOffset", offset);
  put_uint(o, L"Size", size);
  put_bool(o, L"Bootable", bootable);
  put_bool(o, L"BootPartition", bootable);
  put_bool(o, L"PrimaryPartition", primary);
}

static BOOL partition_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  BOOL more = TRUE;
  for (ULONG drive_idx = 0; drive_idx < 16 && more; drive_idx++) {
    WCHAR dev_path[32];
    _snwprintf(
      dev_path, RTL_NUMBER_OF(dev_path) - 1, L"\\\\.\\PHYSICALDRIVE%lu",
      (unsigned long)drive_idx);
    dev_path[RTL_NUMBER_OF(dev_path) - 1] = 0;

    HANDLE h = CreateFileW(
      dev_path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
      0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
      if (drive_idx == 0) {
        break;
      }
      continue;
    }

    ULONG bps = 512;
    struct {
      LONGLONG Cylinders;
      ULONG MediaType;
      ULONG TracksPerCylinder;
      ULONG SectorsPerTrack;
      ULONG BytesPerSector;
      LONGLONG DiskSize;
    } geom = {};
    DWORD got = 0;
    if (DeviceIoControl(
          h, 0x000700A0, nullptr, 0, &geom, sizeof(geom), &got, nullptr) &&
        got >= sizeof(geom) && geom.BytesPerSector) {
      bps = geom.BytesPerSector;
    }

    DWORD cap = 48 + 32 * 144;
    BYTE *layout = wb_alloc(cap);
    BOOL ok = FALSE;
    for (int attempt = 0; layout && attempt < 3; attempt++) {
      got = 0;
      if (DeviceIoControl(
            h, 0x00070050, nullptr, 0, layout, cap, &got, nullptr)) {
        ok = TRUE;
        break;
      }
      DWORD err = GetLastError();
      if (err != ERROR_INSUFFICIENT_BUFFER && err != ERROR_MORE_DATA) {
        break;
      }
      wb_free(layout);
      cap *= 2;
      layout = wb_alloc(cap);
    }
    CloseHandle(h);

    if (ok && layout && got >= 48) {
      ULONG count = 0;
      memcpy(&count, layout + 4, sizeof(count));
      ULONG part_idx = 0;
      for (ULONG pi = 0; pi < count && 48 + (pi + 1) * 144 <= got && more;
           pi++) {
        const BYTE *pe = layout + 48 + pi * 144;
        ULONG pstyle = 0;
        LONGLONG start_off = 0;
        LONGLONG plen = 0;
        ULONG pnum = 0;
        memcpy(&pstyle, pe + 0, sizeof(pstyle));
        memcpy(&start_off, pe + 8, sizeof(start_off));
        memcpy(&plen, pe + 16, sizeof(plen));
        memcpy(&pnum, pe + 24, sizeof(pnum));
        if (plen <= 0 || pnum == 0 || start_off < 0) {
          continue;
        }
        BOOL bootable = FALSE;
        BOOL primary = FALSE;
        const WCHAR *type = L"Unknown";
        if (pstyle == 1) {
          type = gpt_partition_type(pe + 32, &bootable, &primary);
        }
        else if (pstyle == 0) {
          type = mbr_partition_type(pe[32], pe[33] != 0, &bootable, &primary);
        }
        WObj *o = wo_spawn(c);
        put_partition(
          o, drive_idx, part_idx++, type, (ULONGLONG)start_off,
          (ULONGLONG)plen, bps, bootable, primary);
        more = emit(context, o);
        wo_free(o);
      }
    }
    wb_free(layout);
  }
  return more;
}

/* ------------------------------------------------------------------ Win32_BaseBoard / BIOS / CSP / Enclosure / NIC */

static BOOL baseboard_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
    WCHAR mfr[64] = {}, prod[64] = {}, ver[64] = {}, ser[64] = {};
    SMB_RAW smb;
    if (rsmb_load(&smb)) {
        const BYTE *p = smb.Buf, *end = smb.Buf + smb.Len, *strings, *str_end;
        while (p < end) {
            const BYTE *next = rsmb_next(p, end, &strings, &str_end);
            if (!next)
                break;
            if (p[0] == 2 && p[1] >= 8) {
                rsmb_wstr(strings, str_end, p[4], mfr, RTL_NUMBER_OF(mfr));
                rsmb_wstr(strings, str_end, p[5], prod, RTL_NUMBER_OF(prod));
                rsmb_wstr(strings, str_end, p[6], ver, RTL_NUMBER_OF(ver));
                rsmb_wstr(strings, str_end, p[7], ser, RTL_NUMBER_OF(ser));
                break;
            }
            if (p[0] == 127)
                break;
            p = next;
        }
        rsmb_free(&smb);
    }
    WObj *o = wo_spawn(c);
    put_str(o, L"Tag", L"Base Board");
    put_str(o, L"Name", L"Base Board");
    put_str(o, L"Caption", L"Base Board");
    put_str(o, L"Description", L"Base Board");
    put_str(o, L"CreationClassName", L"Win32_BaseBoard");
    put_str(o, L"Manufacturer", mfr);
    put_str(o, L"Product", prod);
    put_str(o, L"Version", ver);
    put_str(o, L"SerialNumber", ser);
    put_str(o, L"Status", L"OK");
    put_bool(o, L"HostingBoard", TRUE);
    put_bool(o, L"PoweredOn", TRUE);
    put_bool(o, L"Removable", FALSE);
    put_bool(o, L"Replaceable", TRUE);
    put_bool(o, L"RequiresDaughterBoard", FALSE);
    BOOL more = emit(context, o);
    wo_free(o);
    return more;
}

static WCHAR *smbios_date_to_cim(const WCHAR *text)
{
  if (!text || !*text) {
    return nullptr;
  }
  int part[3] = {};
  const WCHAR *p = text;
  for (int i = 0; i < 3; i++) {
    if (*p < L'0' || *p > L'9') {
      return nullptr;
    }
    while (*p >= L'0' && *p <= L'9') {
      part[i] = part[i] * 10 + (*p++ - L'0');
    }
    if (i < 2 && *p++ != L'/') {
      return nullptr;
    }
  }
  int month = part[0];
  int day = part[1];
  int year = part[2];
  if (year < 100) {
    year += (year >= 80) ? 1900 : 2000;
  }
  if (month < 1 || month > 12 || day < 1 || day > 31) {
    return nullptr;
  }
  return wb_format(L"%04d%02d%02d000000.000000+000", year, month, day);
}

static BOOL bios_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  WCHAR mfr[64] = {}, ver[64] = {}, date[32] = {}, ser[64] = {};
  ULONG maj = 0, min = 0;
  SMB_RAW smb;
  if (rsmb_load(&smb)) {
    maj = smb.Major;
    min = smb.Minor;
    const BYTE *p = smb.Buf;
    const BYTE *end = smb.Buf + smb.Len;
    const BYTE *strings, *str_end;
    while (p < end) {
      const BYTE *next = rsmb_next(p, end, &strings, &str_end);
      if (!next) {
        break;
      }
      if (p[0] == 0 && p[1] >= 9) {
        rsmb_wstr(strings, str_end, p[4], mfr, RTL_NUMBER_OF(mfr));
        rsmb_wstr(strings, str_end, p[5], ver, RTL_NUMBER_OF(ver));
        rsmb_wstr(strings, str_end, p[8], date, RTL_NUMBER_OF(date));
      }
      else if (p[0] == 1 && p[1] >= 8) {
        rsmb_wstr(strings, str_end, p[7], ser, RTL_NUMBER_OF(ser));
      }
      else if (p[0] == 127) {
        break;
      }
      p = next;
    }
    rsmb_free(&smb);
  }

  WCHAR *cim_date = smbios_date_to_cim(date);
  const WCHAR *bios_vers[16] = {};
  UINT bios_ver_count = 0;
  WCHAR *reg_multi = nullptr;
  HKEY sys_key;
  if (!RegOpenKeyExW(
        HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System", 0,
        KEY_QUERY_VALUE, &sys_key)) {
    DWORD size = 0;
    DWORD type = 0;
    if (!RegQueryValueExW(
          sys_key, L"SystemBiosVersion", nullptr, &type, nullptr, &size) &&
        size && (type == REG_MULTI_SZ || type == REG_SZ)) {
      reg_multi = wb_alloc(size + sizeof(WCHAR) * 2);
      if (reg_multi && !RegQueryValueExW(
            sys_key, L"SystemBiosVersion", nullptr, &type, (BYTE *)reg_multi,
            &size)) {
        const WCHAR *end = reg_multi + size / sizeof(WCHAR);
        if (type == REG_MULTI_SZ) {
          for (const WCHAR *q = reg_multi; q < end && *q &&
               bios_ver_count < RTL_NUMBER_OF(bios_vers);) {
            bios_vers[bios_ver_count++] = q;
            q += wcslen(q) + 1;
          }
        }
        else if (reg_multi[0]) {
          bios_vers[bios_ver_count++] = reg_multi;
        }
      }
    }
    RegCloseKey(sys_key);
  }

  WCHAR *fallback_ver = nullptr;
  if (!bios_ver_count) {
    if (mfr[0] && ver[0]) {
      fallback_ver = wb_format(L"%s - %s", mfr, ver);
      bios_vers[bios_ver_count++] = fallback_ver;
    }
    if (ver[0]) {
      bios_vers[bios_ver_count++] = ver;
    }
  }

  const WCHAR *oem_ver = bios_ver_count ? bios_vers[0] : ver;
  WObj *o = wo_spawn(c);
  put_str(o, L"Name", ver[0] ? ver : L"BIOS");
  put_str(o, L"Caption", ver[0] ? ver : L"BIOS");
  put_str(o, L"Description", ver[0] ? ver : L"BIOS");
  put_str(o, L"Manufacturer", mfr);
  put_str(o, L"SMBIOSBIOSVersion", ver);
  put_str(o, L"Version", oem_ver);
  if (bios_ver_count) {
    put_strings(o, L"BIOSVersion", bios_vers, bios_ver_count);
  }
  put_str(o, L"SerialNumber", ser);
  if (cim_date) {
    put_str(o, L"ReleaseDate", cim_date);
  }
  put_str(o, L"SoftwareElementID", ver[0] ? ver : L"BIOS");
  put_uint(o, L"SoftwareElementState", 3);
  put_uint(o, L"TargetOperatingSystem", 0);
  put_uint(o, L"SMBIOSMajorVersion", maj);
  put_uint(o, L"SMBIOSMinorVersion", min);
  put_bool(o, L"SMBIOSPresent", maj != 0);
  put_bool(o, L"PrimaryBIOS", TRUE);
  put_str(o, L"Status", L"OK");
  BOOL more = emit(context, o);
  wo_free(o);
  wb_free(cim_date);
  wb_free(reg_multi);
  wb_free(fallback_ver);
  return more;
}

static BOOL csproduct_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
    WCHAR vendor[64] = {}, name[64] = {}, ver[64] = {}, ser[64] = {}, sku[64] = {}, uuid[40] = {};
    SMB_RAW smb;
    if (rsmb_load(&smb)) {
        const BYTE *p = smb.Buf, *end = smb.Buf + smb.Len, *strings, *str_end;
        while (p < end) {
            const BYTE *next = rsmb_next(p, end, &strings, &str_end);
            if (!next)
                break;
            if (p[0] == 1 && p[1] >= 24) {
                rsmb_wstr(strings, str_end, p[4], vendor, RTL_NUMBER_OF(vendor));
                rsmb_wstr(strings, str_end, p[5], name, RTL_NUMBER_OF(name));
                rsmb_wstr(strings, str_end, p[6], ver, RTL_NUMBER_OF(ver));
                rsmb_wstr(strings, str_end, p[7], ser, RTL_NUMBER_OF(ser));
                if (p[1] >= 27)
                    rsmb_wstr(strings, str_end, p[25], sku, RTL_NUMBER_OF(sku));
                const BYTE *u = p + 8;
                _snwprintf(uuid, RTL_NUMBER_OF(uuid) - 1,
                           L"%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", u[3], u[2], u[1],
                           u[0], u[5], u[4], u[7], u[6], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
                break;
            }
            if (p[0] == 127)
                break;
            p = next;
        }
        rsmb_free(&smb);
    }
    WObj *o = wo_spawn(c);
    put_str(o, L"Caption", L"Computer System Product");
    put_str(o, L"Description", L"Computer System Product");
    put_str(o, L"Vendor", vendor);
    put_str(o, L"Name", name);
    put_str(o, L"Version", ver);
    put_str(o, L"IdentifyingNumber", ser);
    put_str(o, L"SKUNumber", sku);
    put_str(o, L"UUID", uuid);
    BOOL more = emit(context, o);
    wo_free(o);
    return more;
}

static BOOL enclosure_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
    WCHAR mfr[64] = {}, ver[64] = {}, ser[64] = {}, asset[64] = {};
    ULONG chassis = 2;
    SMB_RAW smb;
    if (rsmb_load(&smb)) {
        const BYTE *p = smb.Buf, *end = smb.Buf + smb.Len, *strings, *str_end;
        while (p < end) {
            const BYTE *next = rsmb_next(p, end, &strings, &str_end);
            if (!next)
                break;
            if (p[0] == 3 && p[1] >= 9) {
                rsmb_wstr(strings, str_end, p[4], mfr, RTL_NUMBER_OF(mfr));
                chassis = p[5] & 0x7Fu;
                rsmb_wstr(strings, str_end, p[6], ver, RTL_NUMBER_OF(ver));
                rsmb_wstr(strings, str_end, p[7], ser, RTL_NUMBER_OF(ser));
                rsmb_wstr(strings, str_end, p[8], asset, RTL_NUMBER_OF(asset));
                break;
            }
            if (p[0] == 127)
                break;
            p = next;
        }
        rsmb_free(&smb);
    }
    WObj *o = wo_spawn(c);
    put_str(o, L"Tag", L"System Enclosure 0");
    put_str(o, L"Name", L"System Enclosure");
    put_str(o, L"Caption", L"System Enclosure");
    put_str(o, L"Description", L"System Enclosure");
    put_str(o, L"CreationClassName", L"Win32_SystemEnclosure");
    put_str(o, L"Manufacturer", mfr);
    put_str(o, L"Version", ver);
    put_str(o, L"SerialNumber", ser);
    put_str(o, L"SMBIOSAssetTag", asset);
    put_str(o, L"Status", L"OK");
    SAFEARRAYBOUND bound = {1, 0};
    SAFEARRAY *arr = SafeArrayCreate(VT_I4, 1, &bound);
    if (arr) {
        LONG idx = 0, val = (LONG)chassis;
        SafeArrayPutElement(arr, &idx, &val);
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_ARRAY | VT_I4;
        v.parray = arr;
        put_raw(o, L"ChassisTypes", &v);
        VariantClear(&v);
    }
    BOOL more = emit(context, o);
    wo_free(o);
    return more;
}

#define NET_CLASS_BASE \
  L"SYSTEM\\CurrentControlSet\\Control\\Class\\" \
  L"{4d36e972-e325-11ce-bfc1-08002be10318}"

static void find_net_pnp_instance(
  const WCHAR *driver_val, WCHAR *out, ULONG cap)
{
  out[0] = 0;
  static const WCHAR *const BUSES[] = {L"PCI", L"ROOT", L"USB"};
  for (UINT b = 0; b < RTL_NUMBER_OF(BUSES) && !out[0]; b++) {
    WCHAR bus_path[96];
    _snwprintf(
      bus_path, RTL_NUMBER_OF(bus_path) - 1,
      L"SYSTEM\\CurrentControlSet\\Enum\\%ls", BUSES[b]);
    bus_path[RTL_NUMBER_OF(bus_path) - 1] = 0;
    HKEY bus;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, bus_path, 0, KEY_READ, &bus)) {
      continue;
    }
    WCHAR dev[160], inst[160], drv[128];
    for (DWORD i = 0; !out[0]; i++) {
      DWORD len = RTL_NUMBER_OF(dev);
      if (RegEnumKeyExW(
            bus, i, dev, &len, nullptr, nullptr, nullptr, nullptr)) {
        break;
      }
      HKEY dk;
      if (RegOpenKeyExW(bus, dev, 0, KEY_READ, &dk)) {
        continue;
      }
      for (DWORD j = 0; !out[0]; j++) {
        len = RTL_NUMBER_OF(inst);
        if (RegEnumKeyExW(
              dk, j, inst, &len, nullptr, nullptr, nullptr, nullptr)) {
          break;
        }
        DWORD sz = sizeof(drv);
        if (!RegGetValueW(
              dk, inst, L"Driver", RRF_RT_REG_SZ, nullptr, drv, &sz) &&
            !_wcsicmp(drv, driver_val)) {
          _snwprintf(out, cap - 1, L"%ls\\%ls\\%ls", BUSES[b], dev, inst);
          out[cap - 1] = 0;
        }
      }
      RegCloseKey(dk);
    }
    RegCloseKey(bus);
  }
}

static void net_class_info(
  const WCHAR *guid, WCHAR *pnp, ULONG pnp_cap, WCHAR *mfr, ULONG mfr_cap,
  WCHAR *svc, ULONG svc_cap)
{
  pnp[0] = 0;
  mfr[0] = 0;
  svc[0] = 0;
  if (!guid || !*guid) {
    return;
  }
  HKEY cls;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, NET_CLASS_BASE, 0, KEY_READ, &cls)) {
    return;
  }
  for (DWORD i = 0;; i++) {
    WCHAR sub[32] = {};
    DWORD sub_len = RTL_NUMBER_OF(sub);
    if (RegEnumKeyExW(
          cls, i, sub, &sub_len, nullptr, nullptr, nullptr, nullptr)) {
      break;
    }
    if (!is_numeric_subkey(sub)) {
      continue;
    }
    WCHAR key_path[256];
    _snwprintf(
      key_path, RTL_NUMBER_OF(key_path) - 1, L"%ls\\%ls", NET_CLASS_BASE, sub);
    key_path[RTL_NUMBER_OF(key_path) - 1] = 0;
    WCHAR *cfg_id = registry_text(
      HKEY_LOCAL_MACHINE, key_path, L"NetCfgInstanceId");
    BOOL match = cfg_id && !_wcsicmp(cfg_id, guid);
    wb_free(cfg_id);
    if (!match) {
      continue;
    }
    WCHAR *prov = registry_text(HKEY_LOCAL_MACHINE, key_path, L"ProviderName");
    if (prov) {
      _snwprintf(mfr, mfr_cap - 1, L"%ls", prov);
      mfr[mfr_cap - 1] = 0;
      wb_free(prov);
    }
    WCHAR ndi_path[280];
    _snwprintf(ndi_path, RTL_NUMBER_OF(ndi_path) - 1, L"%ls\\Ndi", key_path);
    ndi_path[RTL_NUMBER_OF(ndi_path) - 1] = 0;
    WCHAR *s = registry_text(HKEY_LOCAL_MACHINE, ndi_path, L"Service");
    if (s) {
      _snwprintf(svc, svc_cap - 1, L"%ls", s);
      svc[svc_cap - 1] = 0;
      wb_free(s);
    }
    WCHAR driver_val[128];
    _snwprintf(
      driver_val, RTL_NUMBER_OF(driver_val) - 1,
      L"{4d36e972-e325-11ce-bfc1-08002be10318}\\%ls", sub);
    driver_val[RTL_NUMBER_OF(driver_val) - 1] = 0;
    find_net_pnp_instance(driver_val, pnp, pnp_cap);
    if (!pnp[0]) {
      WCHAR *cid = registry_text(
        HKEY_LOCAL_MACHINE, key_path, L"MatchingDeviceId");
      if (!cid) {
        cid = registry_text(HKEY_LOCAL_MACHINE, key_path, L"ComponentId");
      }
      if (cid) {
        _snwprintf(pnp, pnp_cap - 1, L"%ls", cid);
        pnp[pnp_cap - 1] = 0;
        wb_free(cid);
      }
    }
    break;
  }
  RegCloseKey(cls);
}

static BYTE *load_adapters_addresses(ULONG flags, HMODULE *iph_out)
{
  typedef ULONG (WINAPI *GET_AA_FN)(ULONG, ULONG, PVOID, PVOID, PULONG);
  HMODULE iph = LoadLibraryW(L"iphlpapi.dll");
  if (!iph) {
    return nullptr;
  }
  GET_AA_FN get_aa =
    (GET_AA_FN)(void *)GetProcAddress(iph, "GetAdaptersAddresses");
  if (!get_aa) {
    FreeLibrary(iph);
    return nullptr;
  }
  ULONG size = 16384;
  BYTE *buf = wb_alloc(size);
  if (!buf) {
    FreeLibrary(iph);
    return nullptr;
  }
  ULONG err = get_aa(0, flags, nullptr, buf, &size);
  if (err == 111) {
    wb_free(buf);
    buf = wb_alloc(size);
    if (buf) {
      err = get_aa(0, flags, nullptr, buf, &size);
    }
  }
  if (!buf || err != 0) {
    wb_free(buf);
    FreeLibrary(iph);
    return nullptr;
  }
  *iph_out = iph;
  return buf;
}

static BOOL format_sockaddr_ip(const SOCKET_ADDRESS *sa, WCHAR *out, ULONG cap)
{
  if (!sa || !sa->lpSockaddr || sa->iSockaddrLength < 2) {
    return FALSE;
  }
  USHORT fam = sa->lpSockaddr->sa_family;
  if (fam == 2 && sa->iSockaddrLength >= 8) {
    const BYTE *b = (const BYTE *)sa->lpSockaddr + 4;
    _snwprintf(out, cap - 1, L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    out[cap - 1] = 0;
    return TRUE;
  }
  if (fam == 23 && sa->iSockaddrLength >= 24) {
    const BYTE *b = (const BYTE *)sa->lpSockaddr + 8;
    USHORT w[8];
    for (int i = 0; i < 8; i++) {
      w[i] = (USHORT)((b[i * 2] << 8) | b[i * 2 + 1]);
    }
    int best_at = -1, best_len = 0, cur_at = -1, cur_len = 0;
    for (int i = 0; i < 8; i++) {
      if (w[i] == 0) {
        if (cur_at < 0) {
          cur_at = i;
        }
        cur_len++;
        if (cur_len > best_len) {
          best_at = cur_at;
          best_len = cur_len;
        }
      }
      else {
        cur_at = -1;
        cur_len = 0;
      }
    }
    if (best_len < 2) {
      best_at = -1;
    }
    WCHAR *p = out;
    WCHAR *end = out + cap - 1;
    for (int i = 0; i < 8 && p < end;) {
      if (i == best_at) {
        if (p + 2 <= end) {
          *p++ = L':';
          *p++ = L':';
        }
        i += best_len;
        continue;
      }
      if (i > 0 && !(best_at >= 0 && i == best_at + best_len)) {
        if (p + 1 <= end) {
          *p++ = L':';
        }
      }
      int n = _snwprintf(p, (SIZE_T)(end - p), L"%x", w[i]);
      if (n > 0) {
        p += n;
      }
      i++;
    }
    *p = 0;
    return TRUE;
  }
  return FALSE;
}

static void format_ipv4_mask(UINT8 prefix, WCHAR *out, ULONG cap)
{
  ULONG mask = prefix == 0 ? 0u : (prefix >= 32 ? 0xFFFFFFFFu :
    ~((1u << (32 - prefix)) - 1u));
  _snwprintf(
    out, cap - 1, L"%u.%u.%u.%u", (mask >> 24) & 0xFFu, (mask >> 16) & 0xFFu,
    (mask >> 8) & 0xFFu, mask & 0xFFu);
  out[cap - 1] = 0;
}

static BOOL netadapter_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  HMODULE iph = nullptr;
  BYTE *buf = load_adapters_addresses(GAA_FLAG_INCLUDE_PREFIX, &iph);
  if (!buf) {
    return TRUE;
  }
  typedef DWORD (NETIOAPI_API_ *GET_IF_ENTRY2_FN)(PMIB_IF_ROW2);
  GET_IF_ENTRY2_FN get_if2 =
    (GET_IF_ENTRY2_FN)GetProcAddress(iph, "GetIfEntry2");
  BOOL more = TRUE;
  ULONG idx = 0;
  for (const IP_ADAPTER_ADDRESSES_LH *a =
         (const IP_ADAPTER_ADDRESSES_LH *)buf;
       a && more; a = a->Next, idx++) {
    WObj *o = wo_spawn(c);
    WCHAR devid[16], guid[64] = {}, mac[32] = {};
    WCHAR pnp[256] = {}, mfr[128] = {}, svc[64] = {};
    _snwprintf(devid, RTL_NUMBER_OF(devid) - 1, L"%lu", (unsigned long)idx);
    devid[RTL_NUMBER_OF(devid) - 1] = 0;
    widen_trim(guid, RTL_NUMBER_OF(guid), a->AdapterName);
    if (a->PhysicalAddressLength == 6) {
      _snwprintf(
        mac, RTL_NUMBER_OF(mac) - 1, L"%02X:%02X:%02X:%02X:%02X:%02X",
        a->PhysicalAddress[0], a->PhysicalAddress[1], a->PhysicalAddress[2],
        a->PhysicalAddress[3], a->PhysicalAddress[4], a->PhysicalAddress[5]);
      mac[RTL_NUMBER_OF(mac) - 1] = 0;
    }
    net_class_info(
      guid, pnp, RTL_NUMBER_OF(pnp), mfr, RTL_NUMBER_OF(mfr), svc,
      RTL_NUMBER_OF(svc));
    if (a->IfType == 24) {
      if (!mfr[0]) {
        wcscpy(mfr, L"Microsoft");
      }
      if (!svc[0]) {
        wcscpy(svc, L"Tcpip");
      }
    }

    put_str(o, L"DeviceID", devid);
    put_uint(o, L"Index", idx);
    put_uint(o, L"InterfaceIndex", a->IfIndex);
    put_str(o, L"Name", a->Description ? a->Description : L"");
    put_str(o, L"ProductName", a->Description ? a->Description : L"");
    put_str(o, L"Caption", a->Description ? a->Description : L"");
    put_str(o, L"Description", a->Description ? a->Description : L"");
    put_str(o, L"GUID", guid);
    put_str(o, L"NetConnectionID", a->FriendlyName ? a->FriendlyName : L"");
    if (mac[0]) {
      put_str(o, L"MACAddress", mac);
    }
    if (pnp[0]) {
      put_str(o, L"PNPDeviceID", pnp);
    }
    if (mfr[0]) {
      put_str(o, L"Manufacturer", mfr);
    }
    if (svc[0]) {
      put_str(o, L"ServiceName", svc);
    }
    if (a->IfType == 71) {
      put_str(o, L"AdapterType", L"Wireless");
      put_uint(o, L"AdapterTypeID", 9);
    }
    else if (a->IfType == 6) {
      put_str(o, L"AdapterType", L"Ethernet 802.3");
      put_uint(o, L"AdapterTypeID", 0);
    }
    else if (a->IfType == 131 || a->IfType == 53) {
      put_str(o, L"AdapterType", L"Tunnel");
      put_uint(o, L"AdapterTypeID", 15);
    }
    BOOL physical = a->PhysicalAddressLength == 6 && a->IfType != 24;
    if (get_if2) {
      MIB_IF_ROW2 row;
      memset(&row, 0, sizeof(row));
      row.InterfaceLuid = a->Luid;
      row.InterfaceIndex = a->IfIndex;
      if (get_if2(&row) == NO_ERROR) {
        physical = row.InterfaceAndOperStatusFlags.HardwareInterface != 0;
      }
    }
    put_bool(o, L"PhysicalAdapter", physical);
    put_bool(o, L"NetEnabled", a->OperStatus == IfOperStatusUp);
    put_uint(
      o, L"NetConnectionStatus", a->OperStatus == IfOperStatusUp ? 2 : 7);
    put_uint(o, L"Speed", a->TransmitLinkSpeed);
    put_str(o, L"Status", L"OK");
    put_str(o, L"SystemName", computer_name());
    put_str(o, L"CreationClassName", L"Win32_NetworkAdapter");
    put_str(o, L"SystemCreationClassName", L"Win32_ComputerSystem");
    more = emit(context, o);
    wo_free(o);
  }
  wb_free(buf);
  FreeLibrary(iph);
  return more;
}

static BOOL netconfig_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  HMODULE iph = nullptr;
  BYTE *buf = load_adapters_addresses(
    GAA_FLAG_INCLUDE_PREFIX | GAA_FLAG_INCLUDE_GATEWAYS, &iph);
  if (!buf) {
    return TRUE;
  }
  BOOL more = TRUE;
  ULONG idx = 0;
  for (const IP_ADAPTER_ADDRESSES_LH *a =
         (const IP_ADAPTER_ADDRESSES_LH *)buf;
       a && more; a = a->Next, idx++) {
    WObj *o = wo_spawn(c);
    WCHAR guid[64] = {}, mac[32] = {};
    WCHAR pnp[256] = {}, mfr[128] = {}, svc[64] = {};
    widen_trim(guid, RTL_NUMBER_OF(guid), a->AdapterName);
    if (a->PhysicalAddressLength == 6) {
      _snwprintf(
        mac, RTL_NUMBER_OF(mac) - 1, L"%02X:%02X:%02X:%02X:%02X:%02X",
        a->PhysicalAddress[0], a->PhysicalAddress[1], a->PhysicalAddress[2],
        a->PhysicalAddress[3], a->PhysicalAddress[4], a->PhysicalAddress[5]);
      mac[RTL_NUMBER_OF(mac) - 1] = 0;
    }
    net_class_info(
      guid, pnp, RTL_NUMBER_OF(pnp), mfr, RTL_NUMBER_OF(mfr), svc,
      RTL_NUMBER_OF(svc));

    WCHAR ips[16][64], masks[16][64], gws[8][64], dnss[8][64];
    const WCHAR *ip_ptrs[16], *mask_ptrs[16], *gw_ptrs[8], *dns_ptrs[8];
    UINT ip_cnt = 0, gw_cnt = 0, dns_cnt = 0;

    for (const IP_ADAPTER_UNICAST_ADDRESS_LH *u = a->FirstUnicastAddress;
         u && ip_cnt < RTL_NUMBER_OF(ips); u = u->Next) {
      if (!format_sockaddr_ip(
            &u->Address, ips[ip_cnt], RTL_NUMBER_OF(ips[0]))) {
        continue;
      }
      if (u->Address.lpSockaddr->sa_family == 2) {
        format_ipv4_mask(
          u->OnLinkPrefixLength, masks[ip_cnt], RTL_NUMBER_OF(masks[0]));
      }
      else {
        _snwprintf(
          masks[ip_cnt], RTL_NUMBER_OF(masks[0]) - 1, L"%u",
          (unsigned)u->OnLinkPrefixLength);
        masks[ip_cnt][RTL_NUMBER_OF(masks[0]) - 1] = 0;
      }
      ip_ptrs[ip_cnt] = ips[ip_cnt];
      mask_ptrs[ip_cnt] = masks[ip_cnt];
      ip_cnt++;
    }

    if (a->Length >= offsetof(IP_ADAPTER_ADDRESSES_LH, FirstGatewayAddress) +
                       sizeof(a->FirstGatewayAddress)) {
      for (const IP_ADAPTER_GATEWAY_ADDRESS_LH *g = a->FirstGatewayAddress;
           g && gw_cnt < RTL_NUMBER_OF(gws); g = g->Next) {
        if (format_sockaddr_ip(
              &g->Address, gws[gw_cnt], RTL_NUMBER_OF(gws[0]))) {
          gw_ptrs[gw_cnt] = gws[gw_cnt];
          gw_cnt++;
        }
      }
    }

    for (const IP_ADAPTER_DNS_SERVER_ADDRESS_XP *d = a->FirstDnsServerAddress;
         d && dns_cnt < RTL_NUMBER_OF(dnss); d = d->Next) {
      if (format_sockaddr_ip(
            &d->Address, dnss[dns_cnt], RTL_NUMBER_OF(dnss[0]))) {
        dns_ptrs[dns_cnt] = dnss[dns_cnt];
        dns_cnt++;
      }
    }

    BOOL ip_enabled = a->OperStatus == IfOperStatusUp && ip_cnt > 0;
    WCHAR *caption = wb_format(
      L"[%08lu] %s", (unsigned long)idx, a->Description ? a->Description : L"");
    put_str(o, L"Caption", caption);
    put_str(o, L"Description", a->Description ? a->Description : L"");
    put_str(o, L"SettingID", guid);
    put_uint(o, L"Index", idx);
    put_uint(o, L"InterfaceIndex", a->IfIndex);
    if (mac[0]) {
      put_str(o, L"MACAddress", mac);
    }
    put_bool(o, L"IPEnabled", ip_enabled);
    put_bool(o, L"DHCPEnabled", (a->Flags & IP_ADAPTER_DHCP_ENABLED) != 0);
    if (ip_cnt) {
      put_strings(o, L"IPAddress", ip_ptrs, ip_cnt);
      put_strings(o, L"IPSubnet", mask_ptrs, ip_cnt);
    }
    if (gw_cnt) {
      put_strings(o, L"DefaultIPGateway", gw_ptrs, gw_cnt);
    }
    if (dns_cnt) {
      put_strings(o, L"DNSServerSearchOrder", dns_ptrs, dns_cnt);
    }
    if (a->DnsSuffix && a->DnsSuffix[0]) {
      put_str(o, L"DNSDomain", a->DnsSuffix);
    }
    if (ip_enabled) {
      put_str(o, L"DNSHostName", computer_name());
      put_str(o, L"DatabasePath", L"%SystemRoot%\\System32\\drivers\\etc");
      put_uint(o, L"MTU", a->Mtu);
      if (a->Length >= offsetof(IP_ADAPTER_ADDRESSES_LH, Ipv4Metric) +
                         sizeof(a->Ipv4Metric)) {
        put_uint(o, L"IPConnectionMetric", a->Ipv4Metric);
      }
    }
    if (svc[0]) {
      put_str(o, L"ServiceName", svc);
    }
    wb_free(caption);
    more = emit(context, o);
    wo_free(o);
  }
  wb_free(buf);
  FreeLibrary(iph);
  return more;
}

/* --- ROOT\WMI MSSmBios_RawSMBiosTables --- */

static BOOL rawsmbios_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  SMB_RAW smb;
  if (!rsmb_load(&smb)) {
    return TRUE;
  }
  WObj *o = wo_spawn(c);
  put_str(o, L"InstanceName", L"SMBiosData");
  put_bool(o, L"Active", TRUE);
  put_bool(o, L"Used20CallingMethod", smb.Used20 != 0);
  put_uint(o, L"SmbiosMajorVersion", smb.Major);
  put_uint(o, L"SmbiosMinorVersion", smb.Minor);
  put_uint(o, L"DmiRevision", smb.DmiRev);
  put_uint(o, L"Size", smb.Len);
  put_bytes(o, L"SMBiosData", smb.Buf, smb.Len);
  rsmb_free(&smb);
  BOOL more = emit(context, o);
  wo_free(o);
  return more;
}

/* --- Win32_Tpm --- */

#define IOCTL_TPM_SUBMIT_RAW 0x0022C0C0u
#define IOCTL_TPM_GET_DEVICEINFO 0x0022C01Cu

typedef struct TPM_PROPS {
  BOOL present;
  BOOL enabled;
  ULONG version;
  ULONG family;
  ULONG level;
  ULONG revision;
  ULONG manufacturer_id;
  ULONG fw1;
  ULONG fw2;
  ULONG vendor_str[4];
} TPM_PROPS;

static ULONG be32(const BYTE *p)
{
  return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) |
    ((ULONG)p[2] << 8) | p[3];
}

static BOOL tpm_query_props(TPM_PROPS *out)
{
  memset(out, 0, sizeof(*out));
  HANDLE h = CreateFileW(
    L"\\\\.\\TPM", GENERIC_READ | GENERIC_WRITE,
    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    return FALSE;
  }

  struct {
    ULONG structVersion;
    ULONG tpmVersion;
    ULONG tpmInterfaceType;
    ULONG tpmImpRevision;
  } dev_info = {};
  DWORD got = 0;
  if (!DeviceIoControl(
        h, IOCTL_TPM_GET_DEVICEINFO, nullptr, 0, &dev_info, sizeof(dev_info),
        &got, nullptr) || got < sizeof(dev_info) || !dev_info.tpmVersion) {
    CloseHandle(h);
    return FALSE;
  }
  out->present = TRUE;
  out->version = dev_info.tpmVersion;

  /* TPM2_GetCapability(TPM_CAP_TPM_PROPERTIES, TPM_PT_FAMILY_INDICATOR, 32). */
  BYTE cmd[22] = {
    0x80, 0x01, 0x00, 0x00, 0x00, 0x16, 0x00, 0x00, 0x01, 0x7A,
    0x00, 0x00, 0x00, 0x06, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x20,
  };
  BYTE rsp[512] = {};
  if (DeviceIoControl(
        h, IOCTL_TPM_SUBMIT_RAW, cmd, sizeof(cmd), rsp, sizeof(rsp), &got,
        nullptr) && got >= 19 && be32(rsp + 6) == 0) {
    ULONG count = be32(rsp + 15);
    ULONG pos = 19;
    for (ULONG i = 0; i < count && pos + 8 <= got; i++, pos += 8) {
      ULONG prop = be32(rsp + pos);
      ULONG val = be32(rsp + pos + 4);
      switch (prop) {
        case 0x100:
          out->family = val;
          break;
        case 0x101:
          out->level = val;
          break;
        case 0x102:
          out->revision = val;
          break;
        case 0x105:
          out->manufacturer_id = val;
          break;
        case 0x106:
        case 0x107:
        case 0x108:
        case 0x109:
          out->vendor_str[prop - 0x106] = val;
          break;
        case 0x10B:
          out->fw1 = val;
          break;
        case 0x10C:
          out->fw2 = val;
          break;
        default:
          break;
      }
    }
  }
  CloseHandle(h);

  DWORD enabled_state = 1;
  registry_dword(
    HKEY_LOCAL_MACHINE,
    L"SYSTEM\\CurrentControlSet\\Services\\TPM\\WMI\\AdminTpmActions",
    L"TpmEnabledState", &enabled_state);
  out->enabled = enabled_state != 0;
  return TRUE;
}

static void be32_to_ascii(ULONG v, WCHAR *dst, ULONG *pos, ULONG cap)
{
  for (int shift = 24; shift >= 0; shift -= 8) {
    BYTE ch = (BYTE)((v >> shift) & 0xFFu);
    if (ch >= 0x20 && ch < 0x7F && *pos + 1 < cap) {
      dst[(*pos)++] = ch;
    }
  }
}

static BOOL tpm_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  TPM_PROPS tp;
  if (!tpm_query_props(&tp)) {
    return TRUE;
  }

  WCHAR fam_txt[8] = L"2.0";
  if (tp.family) {
    ULONG p = 0;
    be32_to_ascii(tp.family, fam_txt, &p, RTL_NUMBER_OF(fam_txt));
    fam_txt[p] = 0;
    if (!fam_txt[0]) {
      wcscpy(fam_txt, L"2.0");
    }
  }
  ULONG rev = tp.revision ? tp.revision : 138;
  WCHAR spec[64];
  _snwprintf(
    spec, RTL_NUMBER_OF(spec) - 1, L"%ls, %lu, %lu.%02lu", fam_txt,
    (unsigned long)tp.level, (unsigned long)(rev / 100),
    (unsigned long)(rev % 100));
  spec[RTL_NUMBER_OF(spec) - 1] = 0;

  WCHAR mfr_txt[8] = {};
  if (tp.manufacturer_id) {
    ULONG p = 0;
    be32_to_ascii(tp.manufacturer_id, mfr_txt, &p, RTL_NUMBER_OF(mfr_txt));
    while (p && mfr_txt[p - 1] == L' ') {
      p--;
    }
    mfr_txt[p] = 0;
  }

  WCHAR vinfo[24] = {};
  ULONG vp = 0;
  for (int i = 0; i < 4; i++) {
    if (tp.vendor_str[i]) {
      be32_to_ascii(tp.vendor_str[i], vinfo, &vp, RTL_NUMBER_OF(vinfo));
    }
  }
  while (vp && vinfo[vp - 1] == L' ') {
    vp--;
  }
  vinfo[vp] = 0;

  ULONG fw1_hi = tp.fw1 >> 16;
  ULONG fw1_lo = tp.fw1 & 0xFFFFu;
  ULONG fw2_hi = tp.fw2 >> 16;
  ULONG fw2_lo = tp.fw2 & 0xFFFFu;
  WCHAR mver[32], mver_full[64];
  _snwprintf(
    mver, RTL_NUMBER_OF(mver) - 1, L"%lu.%lu", (unsigned long)fw1_hi,
    (unsigned long)fw1_lo);
  mver[RTL_NUMBER_OF(mver) - 1] = 0;
  _snwprintf(
    mver_full, RTL_NUMBER_OF(mver_full) - 1, L"%lu.%lu.%lu.%lu",
    (unsigned long)fw1_hi, (unsigned long)fw1_lo, (unsigned long)fw2_hi,
    (unsigned long)fw2_lo);
  mver_full[RTL_NUMBER_OF(mver_full) - 1] = 0;

  WObj *o = wo_spawn(c);
  put_bool(o, L"IsActivated_InitialValue", tp.enabled);
  put_bool(o, L"IsEnabled_InitialValue", tp.enabled);
  put_bool(o, L"IsOwned_InitialValue", tp.enabled);
  put_str(o, L"SpecVersion", spec);
  put_uint(o, L"ManufacturerId", tp.manufacturer_id);
  put_str(o, L"ManufacturerIdTxt", mfr_txt);
  put_str(o, L"ManufacturerVersion", mver);
  put_str(o, L"ManufacturerVersionFull20", mver_full);
  put_str(o, L"ManufacturerVersionInfo", vinfo);
  put_str(o, L"PhysicalPresenceVersionInfo", L"1.3");
  BOOL more = emit(context, o);
  wo_free(o);
  return more;
}

static HRESULT tpm_method(
  WNs *ns, const WCHAR *key, const WCHAR *method, WObj *in, WObj **out)
{
  (void)key;
  (void)in;
  TPM_PROPS tp;
  if (!tpm_query_props(&tp)) {
    return WBEM_E_NOT_FOUND;
  }
  WObj *cls = wr_find_class(ns, L"Win32_Tpm");
  WMeth *m = cls ? wo_meth(cls, method) : nullptr;
  if (!m) {
    return WBEM_E_INVALID_METHOD;
  }
  WObj *res = m->out
    ? wo_spawn(m->out)
    : wo_new(FALSE, L"__PARAMETERS", nullptr);
  put_uint(res, L"ReturnValue", 0);
  if (wb_eq(method, L"IsActivated")) {
    put_bool(res, L"IsActivated", tp.enabled);
  }
  else if (wb_eq(method, L"IsEnabled")) {
    put_bool(res, L"IsEnabled", tp.enabled);
  }
  else if (wb_eq(method, L"IsOwned")) {
    put_bool(res, L"IsOwned", tp.enabled);
  }
  else if (wb_eq(method, L"IsReady")) {
    put_bool(res, L"IsReady", tp.enabled);
  }
  else if (wb_eq(method, L"IsReadyInformation")) {
    put_bool(res, L"IsReady", tp.enabled);
    put_uint(res, L"Information", 0);
  }
  else if (wb_eq(method, L"GetPhysicalPresenceVersionInfo")) {
    put_str(res, L"PhysicalPresenceVersionInfo", L"1.3");
  }
  else if (wb_eq(method, L"GetTpmTestResult")) {
    put_uint(res, L"TestResult", 0);
  }
  else if (wb_eq(method, L"IsEndorsementKeyPairPresent")) {
    put_bool(res, L"IsEndorsementKeyPairPresent", tp.enabled);
  }
  else if (wb_eq(method, L"IsSrkAuthCompatible")) {
    put_bool(res, L"IsSrkAuthCompatible", TRUE);
  }
  else {
    wo_free(res);
    return WBEM_E_INVALID_METHOD;
  }
  *out = res;
  return S_OK;
}

static BOOL deviceguard_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  (void)ns;
  struct {
    GUID BootIdentifier;
    ULONG FirmwareType;
    ULONG Reserved;
    ULONGLONG BootFlags;
  } boot_env = {};
  ULONG ret = 0;
  NtQuerySystemInformation(
    (SYSTEM_INFORMATION_CLASS)90, &boot_env, sizeof(boot_env), &ret);

  struct {
    UCHAR HypervisorConnected;
    UCHAR HypervisorDebugEnabled;
    UCHAR HypervisorPresent;
    UCHAR SchedulerType;
    ULONG Reserved;
    ULONGLONG Enlightenments;
  } hv_info = {};
  NtQuerySystemInformation(
    (SYSTEM_INFORMATION_CLASS)91, &hv_info, sizeof(hv_info), &ret);

  struct {
    ULONG Length;
    ULONG CodeIntegrityOptions;
  } ci_info = {8u, 0u};
  NtQuerySystemInformation(
    (SYSTEM_INFORMATION_CLASS)103, &ci_info, sizeof(ci_info), &ret);

  struct {
    UCHAR SecureBootEnabled;
    UCHAR SecureBootCapable;
  } sb_info = {};
  if (NtQuerySystemInformation(
        (SYSTEM_INFORMATION_CLASS)145, &sb_info, sizeof(sb_info), &ret) != 0) {
    DWORD sb_reg = 0;
    if (registry_dword(
          HKEY_LOCAL_MACHINE,
          L"SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State",
          L"UEFISecureBootEnabled", &sb_reg) && sb_reg) {
      sb_info.SecureBootEnabled = 1;
      sb_info.SecureBootCapable = 1;
    }
  }

  struct {
    ULONG Options;
    ULONG HVCIOptions;
    ULONGLONG Version;
    GUID PolicyGuid;
  } ci_pol = {};
  NtQuerySystemInformation(
    (SYSTEM_INFORMATION_CLASS)164, &ci_pol, sizeof(ci_pol), &ret);

  struct {
    UCHAR Flags0;
    UCHAR Flags1;
    UCHAR Flags2;
    UCHAR Reserved0[5];
    ULONGLONG SpareFlags2;
  } ium = {};
  NtQuerySystemInformation(
    (SYSTEM_INFORMATION_CLASS)165, &ium, sizeof(ium), &ret);

  BOOL cg_running = FALSE;
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (ntdll) {
    typedef NTSTATUS(NTAPI *NT_QSI_EX)(
      SYSTEM_INFORMATION_CLASS, PVOID, ULONG, PVOID, ULONG, PULONG);
    NT_QSI_EX qsi_ex = (NT_QSI_EX)(void *)GetProcAddress(
      ntdll, "NtQuerySystemInformationEx");
    if (qsi_ex) {
      ULONGLONG cg_id = 1;
      UCHAR ium_cg[16] = {};
      if (qsi_ex((SYSTEM_INFORMATION_CLASS)165, &cg_id, sizeof(cg_id),
                 ium_cg, sizeof(ium_cg), &ret) == 0) {
        cg_running = (ium_cg[1] & 0x01u) != 0;
      }
    }
  }

  struct {
    UCHAR DmaProtectionsAvailable;
    UCHAR DmaProtectionsInUse;
    UCHAR HardwareMbecAvailable;
    UCHAR ApicVirtualizationAvailable;
  } vsm_prot = {};
  NtQuerySystemInformation(
    (SYSTEM_INFORMATION_CLASS)169, &vsm_prot, sizeof(vsm_prot), &ret);

  BOOL access_vsm = FALSE;
  BOOL base_virt_hw = FALSE;
  BOOL vm_iso_bit = FALSE;
  ULONG vm_iso_type = 0;
#if defined(__x86_64__) || defined(__i386__)
  unsigned int leaf1[4] = {};
  __asm__ volatile(
    "cpuid"
    : "=a"(leaf1[0]), "=b"(leaf1[1]), "=c"(leaf1[2]), "=d"(leaf1[3])
    : "a"(1), "c"(0));
  if ((leaf1[2] >> 31) != 0) {
    unsigned int hv0[4] = {};
    __asm__ volatile(
      "cpuid"
      : "=a"(hv0[0]), "=b"(hv0[1]), "=c"(hv0[2]), "=d"(hv0[3])
      : "a"(0x40000000u), "c"(0));
    if (hv0[0] >= 0x40000003u) {
      unsigned int hv3[4] = {};
      __asm__ volatile(
        "cpuid"
        : "=a"(hv3[0]), "=b"(hv3[1]), "=c"(hv3[2]), "=d"(hv3[3])
        : "a"(0x40000003u), "c"(0));
      access_vsm = (hv3[1] & (1u << 16)) != 0;
      vm_iso_bit = (hv3[1] & (1u << 22)) != 0;
      if (vm_iso_bit && hv0[0] >= 0x4000000Cu) {
        unsigned int hvc[4] = {};
        __asm__ volatile(
          "cpuid"
          : "=a"(hvc[0]), "=b"(hvc[1]), "=c"(hvc[2]), "=d"(hvc[3])
          : "a"(0x4000000Cu), "c"(0));
        vm_iso_type = hvc[1] & 0xFu;
      }
    }
  }
  else {
    if (leaf1[2] & (1u << 5)) {
      base_virt_hw = TRUE;
    }
    unsigned int ext0[4] = {};
    __asm__ volatile(
      "cpuid"
      : "=a"(ext0[0]), "=b"(ext0[1]), "=c"(ext0[2]), "=d"(ext0[3])
      : "a"(0x80000000u), "c"(0));
    if (ext0[0] >= 0x80000001u) {
      unsigned int ext1[4] = {};
      __asm__ volatile(
        "cpuid"
        : "=a"(ext1[0]), "=b"(ext1[1]), "=c"(ext1[2]), "=d"(ext1[3])
        : "a"(0x80000001u), "c"(0));
      if (ext1[2] & (1u << 2)) {
        base_virt_hw = TRUE;
      }
    }
  }
#endif

  BOOL has_mor = FALSE;
  {
    static const WCHAR mor_str[] = L"MemoryOverwriteRequestControlLock";
    UNICODE_STRING mor_name = {
      sizeof(mor_str) - sizeof(WCHAR),
      sizeof(mor_str),
      (PWSTR)mor_str,
    };
    GUID mor_guid = {
      0xBB983CCFu, 0x151Du, 0x40E1u,
      {0xA0u, 0x7Bu, 0x4Au, 0x17u, 0xBEu, 0x16u, 0x82u, 0x92u},
    };
    typedef NTSTATUS(NTAPI *RTL_ADJ_PRIV)(ULONG, BOOLEAN, BOOLEAN, PBOOLEAN);
    RTL_ADJ_PRIV adj_priv = ntdll
      ? (RTL_ADJ_PRIV)(void *)GetProcAddress(ntdll, "RtlAdjustPrivilege")
      : nullptr;
    BOOLEAN had_priv = FALSE;
    BOOL toggled_priv = FALSE;
    if (adj_priv && adj_priv(22u, TRUE, FALSE, &had_priv) == 0 && !had_priv) {
      toggled_priv = TRUE;
    }
    UCHAR mor_val = 0;
    ULONG mor_len = sizeof(mor_val);
    ULONG mor_attr = 0;
    NTSTATUS mor_st = NtQuerySystemEnvironmentValueEx(
      &mor_name, &mor_guid, &mor_val, &mor_len, &mor_attr);
    if ((mor_st == 0 && mor_len > 0) || mor_st == (NTSTATUS)0xC0000023L) {
      has_mor = TRUE;
    }
    if (toggled_priv) {
      adj_priv(22u, FALSE, FALSE, &had_priv);
    }
  }

  struct {
    ULONG Provider;
    ULONG Action;
    ULONG TableId;
    ULONG BufferLength;
    BYTE Data[64];
  } wsmt_req = {0x41435049u, 1u, 0x544D5357u, sizeof(wsmt_req.Data), {}};
  BOOL has_wsmt = FALSE;
  if (NtQuerySystemInformation(
        SystemFirmwareTableInformation, &wsmt_req, sizeof(wsmt_req),
        &ret) == 0 && wsmt_req.BufferLength >= 40) {
    ULONG wsmt_flags = 0;
    memcpy(&wsmt_flags, wsmt_req.Data + 36, sizeof(wsmt_flags));
    if ((wsmt_flags & 0x7u) == 0x7u) {
      has_wsmt = TRUE;
    }
  }

  static const WCHAR dg_key[] =
    L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard";
  static const WCHAR dg_pol[] =
    L"SOFTWARE\\Policies\\Microsoft\\Windows\\DeviceGuard";
  static const WCHAR dg_hvci[] =
    L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios"
    L"\\HypervisorEnforcedCodeIntegrity";
  static const WCHAR dg_sg[] =
    L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios"
    L"\\SystemGuard";
  static const WCHAR dg_kss[] =
    L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios"
    L"\\KernelShadowStacks";

  DWORD dg_vbs = 0, pol_vbs = 0, dg_req = 0, pol_req = 0;
  DWORD sc_hvci = 0, pol_hvci = 0, sc_sg = 0, sc_kss = 0, sc_kss_aud = 0;
  DWORD lsa_cg = 0, pol_cg = 0;
  registry_dword(
    HKEY_LOCAL_MACHINE, dg_key, L"EnableVirtualizationBasedSecurity", &dg_vbs);
  registry_dword(
    HKEY_LOCAL_MACHINE, dg_pol, L"EnableVirtualizationBasedSecurity",
    &pol_vbs);
  registry_dword(
    HKEY_LOCAL_MACHINE, dg_key, L"RequirePlatformSecurityFeatures", &dg_req);
  registry_dword(
    HKEY_LOCAL_MACHINE, dg_pol, L"RequirePlatformSecurityFeatures", &pol_req);
  registry_dword(HKEY_LOCAL_MACHINE, dg_hvci, L"Enabled", &sc_hvci);
  registry_dword(
    HKEY_LOCAL_MACHINE, dg_pol, L"HypervisorEnforcedCodeIntegrity", &pol_hvci);
  registry_dword(HKEY_LOCAL_MACHINE, dg_sg, L"Enabled", &sc_sg);
  registry_dword(HKEY_LOCAL_MACHINE, dg_kss, L"Enabled", &sc_kss);
  registry_dword(HKEY_LOCAL_MACHINE, dg_kss, L"AuditModeEnabled", &sc_kss_aud);
  registry_dword(
    HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Lsa",
    L"LsaCfgFlags", &lsa_cg);
  registry_dword(HKEY_LOCAL_MACHINE, dg_pol, L"LsaCfgFlags", &pol_cg);

  BOOL sk_running = (ium.Flags0 & 0x01u) != 0;
  BOOL hvci_running = (ium.Flags0 & 0x02u) != 0 ||
                      (ci_info.CodeIntegrityOptions & 0x0400u) != 0;
  BOOL fw_page_prot = (ium.Flags0 & 0x10u) != 0;
  BOOL kss_running = (ium.Flags1 & 0x04u) != 0;
  BOOL kss_audit = (ium.Flags1 & 0x10u) != 0;
  BOOL hvpt_running = (ium.Flags1 & 0x20u) != 0;
  BOOL vbs_cfg = dg_vbs != 0 || pol_vbs != 0;
  DWORD req_flags = dg_req | pol_req;
  BOOL hvci_cfg = sc_hvci != 0 || pol_hvci != 0;
  BOOL cg_cfg = lsa_cg != 0 || pol_cg != 0;

  ULONG req[8];
  UINT req_cnt = 0;
  if (vbs_cfg || sk_running) {
    req[req_cnt++] = 1u;
    if (req_flags & 1u) {
      req[req_cnt++] = 2u;
    }
    if (req_flags & 2u) {
      req[req_cnt++] = 3u;
    }
  }

  ULONG avail[8];
  UINT avail_cnt = 0;
  if (access_vsm || hv_info.HypervisorConnected || base_virt_hw) {
    avail[avail_cnt++] = 1u;
  }
  if (sb_info.SecureBootEnabled) {
    avail[avail_cnt++] = 2u;
  }
  if (vsm_prot.DmaProtectionsAvailable || vsm_prot.DmaProtectionsInUse) {
    avail[avail_cnt++] = 3u;
  }
  if (has_mor) {
    avail[avail_cnt++] = 4u;
  }
  if (fw_page_prot) {
    avail[avail_cnt++] = 5u;
  }
  if (has_wsmt) {
    avail[avail_cnt++] = 6u;
  }
  if (vsm_prot.HardwareMbecAvailable) {
    avail[avail_cnt++] = 7u;
  }
  if (vsm_prot.ApicVirtualizationAvailable) {
    avail[avail_cnt++] = 8u;
  }

  ULONG cfg[8];
  UINT cfg_cnt = 0;
  if (cg_cfg) {
    cfg[cfg_cnt++] = 1u;
  }
  if (hvci_cfg) {
    cfg[cfg_cnt++] = 2u;
  }
  if (sc_sg) {
    cfg[cfg_cnt++] = 3u;
  }
  if (sc_kss) {
    cfg[cfg_cnt++] = sc_kss_aud ? 6u : 5u;
  }

  ULONG run[8];
  UINT run_cnt = 0;
  if (cg_running) {
    run[run_cnt++] = 1u;
  }
  if (hvci_running) {
    run[run_cnt++] = 2u;
  }
  if (boot_env.BootFlags & 0x08ull) {
    run[run_cnt++] = 3u;
  }
  if (boot_env.BootFlags & 0x40ull) {
    run[run_cnt++] = 4u;
  }
  if (kss_running) {
    run[run_cnt++] = kss_audit ? 6u : 5u;
  }
  if (hvpt_running) {
    run[run_cnt++] = 7u;
  }

  ULONG ci_status = 0u;
  if ((ci_pol.Options & 0x01u) && !(ci_pol.Options & 0x02u)) {
    ci_status = 2u;
  }
  else if (ci_pol.Options & 0x02u) {
    ci_status = 1u;
  }

  ULONG umci_status = 0u;
  if ((ci_pol.Options & 0x10u) && !(ci_pol.Options & 0x402u)) {
    umci_status = 2u;
  }
  else if (ci_pol.Options & 0x10u) {
    umci_status = 1u;
  }

  BOOL vm_iso = vm_iso_bit && vm_iso_type != 0;
  ULONG vm_iso_props[2];
  UINT vm_iso_cnt = 0;
  if (vm_iso) {
    if (vm_iso_type == 1u) {
      vm_iso_props[vm_iso_cnt++] = 2u;
    }
    else if (vm_iso_type == 2u) {
      vm_iso_props[vm_iso_cnt++] = 1u;
    }
    else if (vm_iso_type == 3u) {
      vm_iso_props[vm_iso_cnt++] = 3u;
    }
  }

  ULONG sec_feat[2];
  UINT sec_feat_cnt = 0;
  ULONG feat236 = 0;
  if (NtQuerySystemInformation(
        (SYSTEM_INFORMATION_CLASS)236, &feat236, sizeof(feat236),
        &ret) == 0 && (feat236 & (1u << 24))) {
    sec_feat[sec_feat_cnt++] = 1u;
  }

  WObj *o = wo_spawn(c);
  WCHAR dg_id[40] = {};
  {
    WCHAR *mg = registry_text(
      HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography",
      L"MachineGuid");
    ULONG64 h0 = 0xCBF29CE484222325ull;
    ULONG64 h1 = 0x84222325CBF29CE4ull;
    const WCHAR *seed = mg && mg[0] ? mg : L"DeviceGuardDefault";
    for (const WCHAR *p = L"Win32_DeviceGuard:"; *p; p++) {
      h0 = (h0 ^ (ULONG64)*p) * 0x100000001B3ull;
      h1 = (h1 ^ ((ULONG64)*p + 0x5Au)) * 0x100000001B3ull;
    }
    for (const WCHAR *p = seed; *p; p++) {
      h0 = (h0 ^ (ULONG64)*p) * 0x100000001B3ull;
      h1 = (h1 ^ ((ULONG64)*p * 3u)) * 0x100000001B3ull;
    }
    wb_free(mg);
    h0 ^= h0 >> 33;
    h0 *= 0xFF51AFD7ED558CCDull;
    h0 ^= h0 >> 33;
    h1 ^= h1 >> 33;
    h1 *= 0xC4CEB9FE1A85EC53ull;
    h1 ^= h1 >> 33;
    UCHAR g[16];
    memcpy(g, &h0, 8);
    memcpy(g + 8, &h1, 8);
    g[6] = (UCHAR)((g[6] & 0x0Fu) | 0x40u);
    g[8] = (UCHAR)((g[8] & 0x3Fu) | 0x80u);
    _snwprintf(
      dg_id, RTL_NUMBER_OF(dg_id) - 1,
      L"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
      g[0], g[1], g[2], g[3], g[4], g[5], g[6], g[7], g[8], g[9], g[10], g[11],
      g[12], g[13], g[14], g[15]);
  }
  put_str(o, L"InstanceIdentifier", dg_id);
  put_str(o, L"Version", L"1.0");
  put_u32_array(o, L"RequiredSecurityProperties", req, req_cnt);
  put_u32_array(o, L"AvailableSecurityProperties", avail, avail_cnt);
  put_uint(o, L"SmmIsolationLevel", (boot_env.BootFlags >> 7) & 0x7Fu);
  put_uint(
    o, L"VirtualizationBasedSecurityStatus",
    sk_running ? 2u : (vbs_cfg ? 1u : 0u));
  put_u32_array(o, L"SecurityServicesConfigured", cfg, cfg_cnt);
  put_u32_array(o, L"SecurityServicesRunning", run, run_cnt);
  put_uint(o, L"CodeIntegrityPolicyEnforcementStatus", ci_status);
  put_uint(o, L"UsermodeCodeIntegrityPolicyEnforcementStatus", umci_status);
  put_bool(o, L"VirtualMachineIsolation", vm_iso);
  put_u32_array(
    o, L"VirtualMachineIsolationProperties", vm_iso_props, vm_iso_cnt);
  put_u32_array(o, L"SecurityFeaturesEnabled", sec_feat, sec_feat_cnt);
  BOOL more = emit(context, o);
  wo_free(o);
  return more;
}

/* ------------------------------------------------------------------ the table */

typedef struct Native {
  const WCHAR *class_name;
  BOOL (*enumerate)(WNs *ns, WObj *class_object, WEmit emit, void *context);
  HRESULT (*method)(WNs *ns, const WCHAR *key, const WCHAR *method, WObj *in,
                    WObj **out);
} Native;

static BOOL sl_service_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  (void)ns;
  WObj *o = wo_spawn(c);
  if (!o) {
    return TRUE;
  }

  static const WCHAR sls_key[] =
    L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\"
    L"SoftwareLicensingService";
  static const WCHAR spp_key[] =
    L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\"
    L"SoftwareProtectionPlatform";
  static const WCHAR crypto_key[] = L"SOFTWARE\\Microsoft\\Cryptography";

  WCHAR *ver = registry_text(HKEY_LOCAL_MACHINE, sls_key, L"Version");
  WCHAR *cmid = registry_text(HKEY_LOCAL_MACHINE, crypto_key, L"MachineGuid");
  WCHAR *oa3 = registry_text(
    HKEY_LOCAL_MACHINE, sls_key, L"OA3xOriginalProductKeyDescription"
  );
  DWORD rearm = 1001u, act_iv = 120u, ren_iv = 10080u;
  registry_dword(
    HKEY_LOCAL_MACHINE, sls_key, L"RemainingWindowsReArmCount", &rearm
  );
  registry_dword(HKEY_LOCAL_MACHINE, spp_key, L"VLActivationInterval", &act_iv);
  registry_dword(HKEY_LOCAL_MACHINE, spp_key, L"VLRenewalInterval", &ren_iv);

  if (!ver) {
    DWORD revision = 0;
    registry_dword(HKEY_LOCAL_MACHINE, NT_VERSION_KEY, L"UBR", &revision);
    ver = wb_format(L"%u.%u.%u.%lu", MIME_NT_MAJOR_VERSION,
                    MIME_NT_MINOR_VERSION, MIME_NT_BUILD_NUMBER, revision);
  }
  put_str(o, L"Version", ver ? ver : L"");
  put_str(o, L"ClientMachineID", cmid ? cmid : L"");
  put_uint(o, L"RemainingWindowsReArmCount", rearm);
  put_uint(o, L"VLActivationInterval", act_iv);
  put_uint(o, L"VLRenewalInterval", ren_iv);
  put_str(o, L"OA3xOriginalProductKeyDescription", oa3 ? oa3 : L"");

  wb_free(ver);
  wb_free(cmid);
  wb_free(oa3);

  BOOL more = emit(context, o);
  wo_free(o);
  return more;
}

static BOOL sl_product_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  (void)ns;
  WObj *o = wo_spawn(c);
  if (!o) {
    return TRUE;
  }

  static const WCHAR slp_key[] =
    L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\"
    L"SoftwareLicensingProduct";

  WCHAR *id = registry_text(HKEY_LOCAL_MACHINE, slp_key, L"ID");
  WCHAR *app = registry_text(HKEY_LOCAL_MACHINE, slp_key, L"ApplicationID");
  WCHAR *name = registry_text(HKEY_LOCAL_MACHINE, slp_key, L"Name");
  WCHAR *desc = registry_text(HKEY_LOCAL_MACHINE, slp_key, L"Description");
  WCHAR *fam = registry_text(HKEY_LOCAL_MACHINE, slp_key, L"LicenseFamily");
  WCHAR *ppk = registry_text(HKEY_LOCAL_MACHINE, slp_key, L"PartialProductKey");
  WCHAR *ch = registry_text(HKEY_LOCAL_MACHINE, slp_key, L"ProductKeyChannel");
  WCHAR *pkid = registry_text(HKEY_LOCAL_MACHINE, slp_key, L"ProductKeyID");
  if (!pkid) {
    pkid = registry_text(HKEY_LOCAL_MACHINE, NT_VERSION_KEY, L"ProductId");
  }
  DWORD status = 1u, reason = 0u, genuine = 0u, grace = 0u;
  registry_dword(HKEY_LOCAL_MACHINE, slp_key, L"LicenseStatus", &status);
  registry_dword(HKEY_LOCAL_MACHINE, slp_key, L"LicenseStatusReason", &reason);
  registry_dword(HKEY_LOCAL_MACHINE, slp_key, L"GenuineStatus", &genuine);
  registry_dword(HKEY_LOCAL_MACHINE, slp_key, L"GracePeriodRemaining", &grace);

  put_str(o, L"ID", id ? id : L"4de7cb65-cdf1-4de9-8ae8-e3cce27b9f2c");
  put_str(
    o, L"ApplicationID",
    app ? app : L"55c92734-d682-4d71-983e-d6ec3f16059f"
  );
  put_str(o, L"Name", name ? name : L"Windows(R), Professional edition");
  put_str(
    o, L"Description",
    desc ? desc : L"Windows(R) Operating System, RETAIL channel"
  );
  put_str(o, L"LicenseFamily", fam ? fam : L"Professional");
  put_uint(o, L"LicenseStatus", status);
  put_uint(o, L"LicenseStatusReason", reason);
  put_uint(o, L"GenuineStatus", genuine);
  put_uint(o, L"GracePeriodRemaining", grace);
  put_str(o, L"PartialProductKey", ppk ? ppk : L"3V66T");
  put_str(o, L"ProductKeyChannel", ch ? ch : L"Retail");
  put_str(o, L"ProductKeyID", pkid ? pkid : L"");
  put_bool(o, L"LicenseIsAddon", FALSE);

  wb_free(id);
  wb_free(app);
  wb_free(name);
  wb_free(desc);
  wb_free(fam);
  wb_free(ppk);
  wb_free(ch);
  wb_free(pkid);

  BOOL more = emit(context, o);
  wo_free(o);
  return more;
}

static void sc2_timestamp(WCHAR out[48])
{
  static const WCHAR *const days[] = {
    L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat",
  };
  static const WCHAR *const mons[] = {
    L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
    L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec",
  };
  SYSTEMTIME st = {};
  GetSystemTime(&st);
  const WCHAR *day = st.wDayOfWeek < 7 ? days[st.wDayOfWeek] : days[0];
  const WCHAR *mon =
    (st.wMonth >= 1 && st.wMonth <= 12) ? mons[st.wMonth - 1] : mons[0];
  _snwprintf(
    out, 47, L"%ls, %02u %ls %04u %02u:%02u:%02u GMT", day, st.wDay, mon,
    st.wYear, st.wHour, st.wMinute, st.wSecond);
  out[47] = 0;
}

static BOOL sc2_defender_enum(WNs *ns, WObj *c, WEmit emit, void *context)
{
  if (!ns || !ns->path || _wcsicmp(ns->path, L"root\\SecurityCenter2") != 0) {
    return TRUE;
  }
  WObj *o = wo_spawn(c);
  if (!o) {
    return TRUE;
  }
  WCHAR ts[48] = {};
  sc2_timestamp(ts);
  put_str(o, L"instanceGuid", L"{D68DDC3A-831F-4fae-9E44-DA132C1ACF46}");
  put_str(o, L"displayName", L"Windows Defender");
  put_str(o, L"pathToSignedProductExe", L"windowsdefender://");
  put_str(
    o, L"pathToSignedReportingExe",
    L"%ProgramFiles%\\Windows Defender\\MsMpeng.exe");
  put_uint(o, L"productState", 0x061000u);
  put_str(o, L"timestamp", ts);
  BOOL more = emit(context, o);
  wo_free(o);
  return more;
}

static const Native NATIVES[] = {
  {L"Win32_OperatingSystem", os_enum, nullptr},
  {L"Win32_ComputerSystem", computer_enum, nullptr},
  {L"Win32_Processor", processor_enum, nullptr},
  {L"Win32_PhysicalMemory", memory_enum, nullptr},
  {L"Win32_LogicalDisk", disk_enum, nullptr},
  {L"Win32_VideoController", video_enum, nullptr},
  {L"Win32_Battery", battery_enum, nullptr},
  {L"Win32_DiskDrive", diskdrive_enum, nullptr},
  {L"Win32_DiskPartition", partition_enum, nullptr},
  {L"Win32_PhysicalMedia", physmedia_enum, nullptr},
  {L"Win32_BaseBoard", baseboard_enum, nullptr},
  {L"Win32_BIOS", bios_enum, nullptr},
  {L"Win32_ComputerSystemProduct", csproduct_enum, nullptr},
  {L"Win32_SystemEnclosure", enclosure_enum, nullptr},
  {L"Win32_NetworkAdapter", netadapter_enum, nullptr},
  {L"Win32_NetworkAdapterConfiguration", netconfig_enum, nullptr},
  {L"Win32_Service", service_enum, service_method},
  {L"MSSmBios_RawSMBiosTables", rawsmbios_enum, nullptr},
  {L"Win32_Tpm", tpm_enum, tpm_method},
  {L"Win32_DeviceGuard", deviceguard_enum, nullptr},
  {L"SoftwareLicensingService", sl_service_enum, nullptr},
  {L"SoftwareLicensingProduct", sl_product_enum, nullptr},
  {L"AntiVirusProduct", sc2_defender_enum, nullptr},
  {L"AntiSpywareProduct", sc2_defender_enum, nullptr},
};

static const Native *find_native(const WCHAR *name)
{
    for (UINT i = 0; i < RTL_NUMBER_OF(NATIVES); i++)
        if (wb_eq(NATIVES[i].class_name, name))
            return &NATIVES[i];
    return nullptr;
}

/* ------------------------------------------------------------------ the entry points */

HRESULT wprov_enum(WNs *ns, const WCHAR *class_name, BOOL deep, WEmit emit, void *context)
{
    WObj *base = wr_find_class(ns, class_name);
    if (!base)
        return WBEM_E_INVALID_CLASS;
    WObj **subs = nullptr;
    UINT sub_count = deep ? wr_subclasses(ns, class_name, TRUE, &subs) : 0;
    HRESULT hr = S_OK;
    for (UINT i = 0; i <= sub_count && SUCCEEDED(hr); i++) {
        WObj *c = i ? subs[i - 1] : base;
        if (wq_true(&c->quals, L"abstract"))
            continue;
        const Native *native = find_native(c->name);
        if (native && !native->enumerate(ns, c, emit, context))
            break;
        BOOL stop = FALSE;
        for (UINT k = 0; k < ns->instance_count && !stop; k++) {
            if (!wb_eq(ns->instances[k]->name, c->name))
                continue;
            WObj *copy = wo_clone(ns->instances[k]);
            copy->builtin = FALSE;
            stop = !emit(context, copy);
            wo_free(copy);
        }
        if (stop)
            break;
    }
    wb_free(subs);
    return hr;
}

typedef struct FindState {
    const WPath *path;
    WObj *found;
} FindState;

static BOOL key_matches(const WObj *o, const WPath *path)
{
    for (UINT i = 0; i < path->key_count; i++) {
        const WKey *k = &path->keys[i];
        const WProp *p = nullptr;
        if (k->name) {
            p = wo_prop(o, k->name);
        } else {
            for (UINT j = 0; j < o->prop_count; j++)
                if (wq_true(&o->props[j].quals, L"key")) {
                    p = &o->props[j];
                    break;
                }
        }
        if (!p || !wq_true(&p->quals, L"key"))
            return FALSE;
        VARIANT want;
        wv_init(&want);
        if (FAILED(wv_coerce(&want, &k->value, p->type)))
            return FALSE;
        int order;
        BOOL same = wv_compare(&p->value, &want, p->type, &order) && order == 0;
        VariantClear(&want);
        if (!same)
            return FALSE;
    }
    return path->key_count > 0 || path->singleton;
}

static BOOL find_emit(void *context, WObj *object)
{
    FindState *s = context;
    if (!key_matches(object, s->path))
        return TRUE;
    s->found = wo_clone(object);
    return FALSE;
}

HRESULT wprov_get(WNs *ns, const WCHAR *relpath, WObj **object)
{
    WPath path;
    wp_init(&path);
    HRESULT hr = wp_parse(&path, relpath, WBEMPATH_CREATE_ACCEPT_ALL);
    if (FAILED(hr) || !path.has_class || !path.class_name) {
        wp_free(&path);
        return FAILED(hr) ? hr : WBEM_E_INVALID_OBJECT_PATH;
    }
    WObj *c = wr_find_class(ns, path.class_name);
    if (!c) {
        wp_free(&path);
        return WBEM_E_NOT_FOUND;
    }
    if (!path.key_count && !path.singleton) {
        *object = wo_clone(c);
        wp_free(&path);
        return S_OK;
    }
    FindState state = {&path, nullptr};
    wprov_enum(ns, c->name, FALSE, find_emit, &state);
    wp_free(&path);
    if (!state.found)
        return WBEM_E_NOT_FOUND;
    *object = state.found;
    return S_OK;
}

HRESULT wprov_put(WNs *ns, WObj *instance, LONG flags)
{
    if (find_native(instance->name))
        return WBEM_E_PROVIDER_NOT_CAPABLE;
    return wr_put_instance(ns, instance, flags);
}

HRESULT wprov_delete(WNs *ns, const WCHAR *relpath)
{
    WPath path;
    wp_init(&path);
    HRESULT hr = wp_parse(&path, relpath, WBEMPATH_CREATE_ACCEPT_ALL);
    if (SUCCEEDED(hr) && path.class_name && find_native(path.class_name))
        hr = WBEM_E_PROVIDER_NOT_CAPABLE;
    else if (SUCCEEDED(hr))
        hr = wr_delete_instance(ns, relpath);
    wp_free(&path);
    return hr;
}

HRESULT wprov_exec(WNs *ns, const WCHAR *object, const WCHAR *method, WObj *in, WObj **out)
{
    WPath path;
    wp_init(&path);
    HRESULT hr = wp_parse(&path, object, WBEMPATH_CREATE_ACCEPT_ALL);
    if (FAILED(hr) || !path.class_name) {
        wp_free(&path);
        return FAILED(hr) ? hr : WBEM_E_INVALID_OBJECT_PATH;
    }
    WObj *c = wr_find_class(ns, path.class_name);
    if (!c) {
        wp_free(&path);
        return WBEM_E_NOT_FOUND;
    }
    WMeth *m = wo_meth(c, method);
    if (!m) {
        wp_free(&path);
        return WBEM_E_METHOD_NOT_IMPLEMENTED;
    }
    const Native *native = nullptr;
    for (UINT i = 0; i < c->derivation_count + 1 && !native; i++)
        native = find_native(i ? c->derivation[i - 1] : c->name);
    if (native && native->method) {
      WCHAR *key = nullptr;
      if (path.key_count && path.keys[0].value.vt == VT_BSTR) {
        key = wb_wcsdup(path.keys[0].value.bstrVal);
      }
      if (key || path.singleton || !path.key_count) {
        hr = native->method(ns, key, method, in, out);
      }
      else {
        hr = WBEM_E_INVALID_OBJECT_PATH;
      }
      wb_free(key);
    }
    else {
      hr = WBEM_E_METHOD_NOT_IMPLEMENTED;
    }
    wp_free(&path);
    return hr;
}
