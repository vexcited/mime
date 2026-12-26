/*
 * specializes the template hives for this installation, as windows setup
 * does once and the kernel and session manager redo at each boot: version data,
 * machine and user identity, hardware description, processor variables.
 */
#include "cm.h"
#define MIME_KERNEL_PNP
#include <crypto/crypto.h>
#include <mime/afd.h>
#include <mime/netguid.h>
#include <mime/pnp.h>
#include <mime/gpu_identity.h>
#include "../ex/firmware.h"
#include "../processor.h"

#define NT_CURRENT_VERSION L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"
#define NT_CURRENT_VERSION_32 L"\\REGISTRY\\MACHINE\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows NT\\CurrentVersion"
#define CONTROL L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control"
#define ENVIRONMENT CONTROL L"\\Session Manager\\Environment"

static CM_NODE *open_key(PCWSTR path)
{
    return CmpOpenPath(path, TRUE);
}

static void set(PCWSTR path, PCWSTR name, ULONG type, const void *data, ULONG length)
{
    CM_NODE *node = open_key(path);
    if (node)
        CmpSetValue(node, name, (ULONG)wcslen(name), type, data, length);
}

static void set_sz(PCWSTR path, PCWSTR name, ULONG type, PCWSTR text)
{
    set(path, name, type, text, (ULONG)(wcslen(text) + 1) * sizeof(WCHAR));
}

static void set_dword(PCWSTR path, PCWSTR name, ULONG value)
{
    set(path, name, REG_DWORD, &value, sizeof(value));
}

static void default_dword(PCWSTR path, PCWSTR name, ULONG value)
{
  CM_NODE *node = open_key(path);
  if (node && NT_SUCCESS(CmpLoadValues(node)) &&
      !CmpFindValue(node, name, (ULONG)wcslen(name)))
    set_dword(path, name, value);
}

static void set_qword(PCWSTR path, PCWSTR name, ULONG64 value)
{
    set(path, name, REG_QWORD, &value, sizeof(value));
}

static void widen(PWCHAR out, ULONG count, PCSTR text)
{
    ULONG i = 0;
    for (; text[i] && i + 1 < count; i++)
        out[i] = (UCHAR)text[i];
    out[i] = 0;
}

#ifdef __aarch64__
static void native_names(void)
{
  WCHAR build_lab_ex[80] = {};
  _snwprintf(
    build_lab_ex, RTL_NUMBER_OF(build_lab_ex) - 1,
    L"%u.1.arm64fre.ge_release.240331-1435", MIME_NT_BUILD_NUMBER);
  set_sz(NT_CURRENT_VERSION, L"BuildLabEx", REG_SZ, build_lab_ex);
    PCWSTR root = L"C:\\Windows\\Microsoft.NET\\FrameworkArm64\\";
    PCWSTR path = L"C:\\Windows\\Microsoft.NET\\FrameworkArm64\\v4.0.30319\\";
    static const PCWSTR ndp = L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\NET Framework Setup\\NDP\\";
    WCHAR key[160];
    set_sz(L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\.NETFramework", L"InstallRoot", REG_SZ, root);
    static const PCWSTR editions[] = {L"v4\\Client", L"v4\\Full"};
    for (ULONG i = 0; i < RTL_NUMBER_OF(editions); i++) {
        _snwprintf(key, RTL_NUMBER_OF(key) - 1, L"%ls%ls", ndp, editions[i]);
        set_sz(key, L"InstallPath", REG_SZ, path);
    }
    _snwprintf(key, RTL_NUMBER_OF(key) - 1, L"%lsCDF\\v4.0", ndp);
    set_sz(key, L"SMSvcHostPath", REG_SZ, path);
  static const PCWSTR current =
    L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion";
  set_sz(current, L"ProgramFilesDir (Arm)", REG_SZ,
         L"C:\\Program Files (Arm)");
  set_sz(current, L"CommonFilesDir (Arm)", REG_SZ,
         L"C:\\Program Files (Arm)\\Common Files");
  static const PCWSTR kd = CONTROL L"\\Session Manager\\KnownDLLs";
  set_sz(kd, L"_wowarmhw", REG_SZ, L"wowarmhw.dll");
  set_sz(kd, L"_xtajit", REG_SZ, L"xtajit.dll");
  set_sz(kd, L"_xtajitf", REG_SZ, L"xtajitf.dll");
  set_sz(kd, L"_xtajitse", REG_SZ, L"xtajitse.dll");
  set_sz(kd, L"xtajit64", REG_SZ, L"xtajit64.dll");
  set_sz(kd, L"xtajit64se", REG_SZ, L"xtajit64se.dll");
}
#else
static void clean_x64_known_dlls(void)
{
  static const PCWSTR kd = CONTROL L"\\Session Manager\\KnownDLLs";
  static const PCWSTR arm_only[] = {
    L"_wowarmhw", L"_xtajit", L"_xtajitf", L"_xtajitse", L"xtajit64",
    L"xtajit64se",
  };
  CM_NODE *node = CmpOpenPath(kd, FALSE);
  if (!node || !NT_SUCCESS(CmpLoadValues(node))) {
    return;
  }
  for (ULONG i = 0; i < RTL_NUMBER_OF(arm_only); i++) {
    CmpDeleteValue(node, arm_only[i], (ULONG)wcslen(arm_only[i]));
  }
}
#endif

static ULONG crc32_ieee(const UCHAR *data, ULONG len)
{
  ULONG crc = 0xFFFFFFFFu;
  for (ULONG i = 0; i < len; i++) {
    crc ^= data[i];
    for (ULONG b = 0; b < 8; b++) {
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
  }
  return ~crc;
}

static void version_data(PCWSTR user)
{
  static const PCWSTR keys[] = {NT_CURRENT_VERSION, NT_CURRENT_VERSION_32};
  WCHAR build[16] = {};
  WCHAR build_lab[64] = {};
  WCHAR build_lab_ex[80] = {};
  _snwprintf(build, RTL_NUMBER_OF(build) - 1, L"%u", MIME_NT_BUILD_NUMBER);
  _snwprintf(
    build_lab, RTL_NUMBER_OF(build_lab) - 1,
    L"%u.ge_release.240331-1435", MIME_NT_BUILD_NUMBER);
#ifdef __aarch64__
  _snwprintf(
    build_lab_ex, RTL_NUMBER_OF(build_lab_ex) - 1,
    L"%u.1.arm64fre.ge_release.240331-1435", MIME_NT_BUILD_NUMBER);
#else
  _snwprintf(
    build_lab_ex, RTL_NUMBER_OF(build_lab_ex) - 1,
    L"%u.1.amd64fre.ge_release.240331-1435", MIME_NT_BUILD_NUMBER);
#endif
  ULONG64 installed = HalBootInfo->install_filetime;
  ULONG install_unix = (ULONG)(installed / 10000000ull - 11644473600ull);

  WCHAR product_id[32] = {};
  UCHAR dpid[164] = {};
  BOOLEAN have_pid = FALSE;
  BOOLEAN have_dpid = FALSE;
  CM_NODE *cv = CmpOpenPath(NT_CURRENT_VERSION, FALSE);
  if (cv && NT_SUCCESS(CmpLoadValues(cv))) {
    CM_VALUE *pv = CmpFindValue(cv, L"ProductId", 9);
    if (pv && pv->Type == REG_SZ && pv->DataLength >= 23 * sizeof(WCHAR) &&
        pv->DataLength <= sizeof(product_id)) {
      memcpy(product_id, pv->Data, pv->DataLength);
      product_id[RTL_NUMBER_OF(product_id) - 1] = 0;
      if (wcslen(product_id) == 23 &&
          wcsncmp(product_id, L"00330-80000-00000-AA", 20) != 0) {
        have_pid = TRUE;
      }
    }
    CM_VALUE *dv = CmpFindValue(cv, L"DigitalProductId", 16);
    if (have_pid && dv && dv->Type == REG_BINARY &&
        dv->DataLength == sizeof(dpid)) {
      memcpy(dpid, dv->Data, sizeof(dpid));
      ULONG sz = 0;
      memcpy(&sz, dpid, sizeof(sz));
      if (sz == sizeof(dpid)) {
        have_dpid = TRUE;
      }
    }
  }
  if (!have_pid || !have_dpid) {
    MimeHashCtx ctx;
    UCHAR digest[32];
    mime_sha256.init(&ctx);
    mime_sha256.update(&ctx, "WinProductId", 12);
    mime_sha256.update(&ctx, HalBootInfo->system_uuid, 16);
    mime_sha256.update(&ctx, &installed, sizeof(installed));
    mime_sha256.update(&ctx, &HalBootInfo->volume_serial,
                       sizeof(HalBootInfo->volume_serial));
    mime_sha256.update(&ctx, HalBootInfo->user_sid,
                       sizeof(HalBootInfo->user_sid));
    mime_sha256.final(&ctx, digest);
    if (!have_pid) {
      ULONG seg2 = 50000u + (((ULONG)digest[0] << 16 |
                              (ULONG)digest[1] << 8 | digest[2]) % 30000u);
      ULONG seg3 = 10000u + (((ULONG)digest[3] << 16 |
                              (ULONG)digest[4] << 8 | digest[5]) % 90000u);
      ULONG seg4 = (((ULONG)digest[6] << 8 | digest[7]) % 1000u);
      _snwprintf(
        product_id, RTL_NUMBER_OF(product_id) - 1,
        L"00330-%05u-%05u-AA%03u", seg2, seg3, seg4);
    }
    memset(dpid, 0, sizeof(dpid));
    ULONG dpid_sz = sizeof(dpid);
    USHORT major_v = 3u;
    USHORT minor_v = 0u;
    ULONG key_idx = 0x100u + (digest[8] & 0xFFu);
    ULONG rnd = 0;
    memcpy(&rnd, digest + 24, sizeof(rnd));
    ULONG64 phys_ram = HalBootInfo->phys_ram_size
      ? HalBootInfo->phys_ram_size
      : HalBootInfo->ram_size;
    ULONG ram_mb = (ULONG)(phys_ram >> 20);
    memcpy(dpid + 0, &dpid_sz, 4);
    memcpy(dpid + 4, &major_v, 2);
    memcpy(dpid + 6, &minor_v, 2);
    for (ULONG j = 0; j < 23 && product_id[j]; j++) {
      dpid[8 + j] = (UCHAR)product_id[j];
    }
    memcpy(dpid + 32, &key_idx, 4);
    memcpy(dpid + 36, "Professional", 12);
    memcpy(dpid + 52, digest + 9, 15);
    dpid[66] = (UCHAR)((dpid[66] & 0xF7u) | 0x08u);
    memcpy(dpid + 72, &install_unix, 4);
    memcpy(dpid + 76, &rnd, 4);
    memcpy(dpid + 112, &HalBootInfo->volume_serial, 4);
    memcpy(dpid + 116, &ram_mb, 4);
    memcpy(dpid + 148, &HalBootInfo->volume_serial, 4);
    memcpy(dpid + 152, &ram_mb, 4);
    ULONG crc = crc32_ieee(dpid, 160);
    memcpy(dpid + 160, &crc, 4);
  }

  UCHAR dpid4[1272] = {};
  {
    ULONG sz4 = sizeof(dpid4);
    USHORT maj4 = 4u;
    USHORT min4 = 0u;
    memcpy(dpid4 + 0, &sz4, 4);
    memcpy(dpid4 + 4, &maj4, 2);
    memcpy(dpid4 + 6, &min4, 2);
    SIZE_T pid_len = wcslen(product_id);
    if (pid_len > 63) {
      pid_len = 63;
    }
    memcpy(dpid4 + 8, product_id, pid_len * sizeof(WCHAR));
    static const WCHAR ed_type[] = L"Professional";
    static const WCHAR ch_type[] = L"Retail";
    memcpy(dpid4 + 280, ed_type, sizeof(ed_type));
    memcpy(dpid4 + 1016, ch_type, sizeof(ch_type));
  }

  for (ULONG i = 0; i < RTL_NUMBER_OF(keys); i++) {
    PCWSTR key = keys[i];
    set_sz(key, L"SystemRoot", REG_SZ, L"C:\\Windows");
    set_sz(key, L"PathName", REG_SZ, L"C:\\Windows");
    set_sz(key, L"CurrentType", REG_SZ, L"Multiprocessor Free");
    set_sz(key, L"CurrentBuild", REG_SZ, build);
    set_sz(key, L"CurrentBuildNumber", REG_SZ, build);
    set_sz(key, L"BuildLab", REG_SZ, build_lab);
    set_sz(key, L"BuildLabEx", REG_SZ, build_lab_ex);
    set_dword(key, L"CurrentMajorVersionNumber", MIME_NT_MAJOR_VERSION);
    set_dword(key, L"CurrentMinorVersionNumber", MIME_NT_MINOR_VERSION);
    set_dword(key, L"InstallDate", install_unix);
    set_qword(key, L"InstallTime", installed);
    set_sz(key, L"RegisteredOwner", REG_SZ, user);
    set_sz(key, L"RegisteredOrganization", REG_SZ, L"");
    set_sz(key, L"ProductId", REG_SZ, product_id);
    set(key, L"DigitalProductId", REG_BINARY, dpid, sizeof(dpid));
    set(key, L"DigitalProductId4", REG_BINARY, dpid4, sizeof(dpid4));
  }
  set_sz(
    NT_CURRENT_VERSION L"\\SoftwareLicensingProduct",
    L"ProductKeyID", REG_SZ, product_id
  );
  set_sz(
    NT_CURRENT_VERSION
      L"\\SoftwareLicensingProduct\\4de7cb65-cdf1-4de9-8ae8-e3cce27b9f2c",
    L"ProductKeyID", REG_SZ, product_id
  );
#ifdef __aarch64__
  native_names();
#else
  clean_x64_known_dlls();
#endif
}

static void feature_cache(void)
{
  static const PCWSTR key =
    L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion"
    L"\\WindowsFeatures";
  CM_NODE *node = CmpOpenPath(key, FALSE);
  if (node && NT_SUCCESS(CmpLoadValues(node))) {
    CmpDeleteValue(node, L"Cache", 5);
  }
}

/* the local security policy values a fresh windows keeps in control\lsa. */
static void security_policy(void)
{
    static const PCWSTR lsa = L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Lsa";
    set_dword(lsa, L"LimitBlankPasswordUse", 1);
    set_dword(lsa, L"RestrictAnonymous", 0);
    set_dword(lsa, L"RestrictAnonymousSAM", 1);
    set_dword(lsa, L"EveryoneIncludesAnonymous", 0);
    set_dword(lsa, L"ForceGuest", 0);
    set_dword(lsa, L"NoLmHash", 1);
    set_dword(lsa, L"LmCompatibilityLevel", 5);
    set_dword(lsa, L"DisableDomainCreds", 0);
    set_dword(lsa, L"FullPrivilegeAuditing", 0);
    set_sz(lsa, L"RestrictRemoteSAM", REG_SZ, L"O:BAG:BAD:(A;;RC;;;BA)");
}

static void identity(PCWSTR computer, PCWSTR user, PCWSTR sid)
{
    set_sz(CONTROL L"\\ComputerName\\ComputerName", L"ComputerName", REG_SZ, computer);
    CM_NODE *active = CmpOpenPath(CONTROL L"\\ComputerName", FALSE);
    if (active && !CmpFindChild(active, L"ActiveComputerName", 18))
        CmpCreateChild(active, L"ActiveComputerName", 18, CM_NODE_VOLATILE);
    set_sz(CONTROL L"\\ComputerName\\ActiveComputerName", L"ComputerName", REG_SZ, computer);
    PCWSTR tcpip = L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters";
    set_sz(tcpip, L"Hostname", REG_SZ, computer);
    set_sz(tcpip, L"NV Hostname", REG_SZ, computer);

    WCHAR key[160] = {}, profile[96] = {};
    _snwprintf(key, RTL_NUMBER_OF(key) - 1, NT_CURRENT_VERSION L"\\ProfileList\\%ls", sid);
    _snwprintf(profile, RTL_NUMBER_OF(profile) - 1, L"C:\\Users\\%ls", user);
    set_sz(key, L"ProfileImagePath", REG_EXPAND_SZ, profile);
    set_dword(key, L"Flags", 0);
    set_dword(key, L"State", 0);
    set_dword(key, L"FullProfile", 1);
    UCHAR binary[28] = {1, 5, 0, 0, 0, 0, 0, 5};
    ULONG sub[5] = {21, HalBootInfo->user_sid[0], HalBootInfo->user_sid[1], HalBootInfo->user_sid[2], 1001};
    memcpy(binary + 8, sub, sizeof(sub));
    set(key, L"Sid", REG_BINARY, binary, sizeof(binary));
}

/*
 * the profiles of the accounts services run in, which windows setup writes: the folder of each and, for the two service
 * accounts, the hive the profile service loads at start with the place of their temporary files.
 */
static void service_profiles(void)
{
    static const struct {
        PCWSTR Sid;
        UCHAR Id;
        PCWSTR Folder;
        BOOLEAN Hive;
    } accounts[] = {{L"S-1-5-18", 18, L"%systemroot%\\system32\\config\\systemprofile", FALSE},
                    {L"S-1-5-19", 19, L"%systemroot%\\ServiceProfiles\\LocalService", TRUE},
                    {L"S-1-5-20", 20, L"%systemroot%\\ServiceProfiles\\NetworkService", TRUE}};
    for (ULONG i = 0; i < RTL_NUMBER_OF(accounts); i++) {
        WCHAR key[160] = {};
        _snwprintf(key, RTL_NUMBER_OF(key) - 1, NT_CURRENT_VERSION L"\\ProfileList\\%ls", accounts[i].Sid);
        set_sz(key, L"ProfileImagePath", REG_EXPAND_SZ, accounts[i].Folder);
        set_dword(key, L"Flags", 12);
        set_dword(key, L"State", 0);
        UCHAR binary[12] = {1, 1, 0, 0, 0, 0, 0, 5, accounts[i].Id, 0, 0, 0};
        set(key, L"Sid", REG_BINARY, binary, sizeof(binary));
        if (!accounts[i].Hive)
            continue;
        _snwprintf(key, RTL_NUMBER_OF(key) - 1, L"\\REGISTRY\\USER\\%ls\\Environment", accounts[i].Sid);
        set_sz(key, L"TEMP", REG_EXPAND_SZ, L"%USERPROFILE%\\AppData\\Local\\Temp");
        set_sz(key, L"TMP", REG_EXPAND_SZ, L"%USERPROFILE%\\AppData\\Local\\Temp");
    }
}

/*
 * what the State Repository service adds to its cache when the user signs in: a row for the account. the launcher
 * looks the caller up there, and falls back on the DefaultAccount, whose sid it asks the lsa for. the tables are in
 * data/registry/staterepository.reg, rows 1 and 2 there.
 */
static void state_repository_user(PCWSTR sid)
{
    WCHAR key[200] = {}, index[64] = {};
    PCWSTR cache = L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModel\\StateRepository\\Cache";
    _snwprintf(key, RTL_NUMBER_OF(key) - 1, L"%ls\\User\\Data\\3", cache);
    set_sz(key, L"UserSid", REG_SZ, sid);
    ULONG chars = (ULONG)_snwprintf(index, RTL_NUMBER_OF(index) - 2, L"UserSid\\%ls", sid);
    set(key, L"_IndexKeys", REG_MULTI_SZ, index, (chars + 2) * sizeof(WCHAR));
    _snwprintf(key, RTL_NUMBER_OF(key) - 1, L"%ls\\User\\Index\\UserSid\\%ls\\3", cache, sid);
    open_key(key);
}

/* what winlogon writes at logon: the volatile part of the environment. */
static void volatile_environment(PCWSTR computer, PCWSTR user, PCWSTR sid)
{
    WCHAR path[160] = {}, sub[160] = {}, text[160];
    _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"\\REGISTRY\\USER\\%ls", sid);
    CM_NODE *hive = CmpOpenPath(path, FALSE);
    if (!hive)
        return;
    CM_NODE *ve = CmpFindChild(hive, L"Volatile Environment", 20);
    if (!ve)
        ve = CmpCreateChild(hive, L"Volatile Environment", 20, CM_NODE_VOLATILE);
    if (!ve)
        return;
    _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"\\REGISTRY\\USER\\%ls\\Volatile Environment", sid);
    memset(text, 0, sizeof(text));
    _snwprintf(text, RTL_NUMBER_OF(text) - 1, L"\\\\%ls", computer);
    set_sz(path, L"LOGONSERVER", REG_SZ, text);
    set_sz(path, L"USERDOMAIN", REG_SZ, computer);
    set_sz(path, L"USERNAME", REG_SZ, user);
    memset(text, 0, sizeof(text));
    _snwprintf(text, RTL_NUMBER_OF(text) - 1, L"C:\\Users\\%ls", user);
    set_sz(path, L"USERPROFILE", REG_SZ, text);
    set_sz(path, L"HOMEDRIVE", REG_SZ, L"C:");
    set_sz(path, L"HOMEPATH", REG_SZ, text + 2);
    memset(text, 0, sizeof(text));
    _snwprintf(text, RTL_NUMBER_OF(text) - 1, L"C:\\Users\\%ls\\AppData\\Roaming", user);
    set_sz(path, L"APPDATA", REG_SZ, text);
    memset(text, 0, sizeof(text));
    _snwprintf(text, RTL_NUMBER_OF(text) - 1, L"C:\\Users\\%ls\\AppData\\Local", user);
    set_sz(path, L"LOCALAPPDATA", REG_SZ, text);
    set_sz(path, L"USERDOMAIN_ROAMINGPROFILE", REG_SZ, computer);
    if (!CmpFindChild(ve, L"1", 1))
        CmpCreateChild(ve, L"1", 1, CM_NODE_VOLATILE);
    _snwprintf(sub, RTL_NUMBER_OF(sub) - 1, L"%ls\\1", path);
    set_sz(sub, L"SESSIONNAME", REG_SZ, L"Console");
}

/* the notification area has a per-user settings key even before it has saved any icons. */
static void shell_state(PCWSTR sid)
{
    WCHAR path[256];
    _snwprintf(path, RTL_NUMBER_OF(path),
               L"\\REGISTRY\\USER\\%ls\\Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows"
               L"\\CurrentVersion\\TrayNotify", sid);
    open_key(path);
}

static void hardware(void)
{
  WCHAR identifier[96] = {}, vendor[48], name[64];
  PCSTR brand = KiProcessorBrand();
  while (*brand == ' ')
    brand++;
  widen(vendor, RTL_NUMBER_OF(vendor), KiProcessorVendor());
  widen(name, RTL_NUMBER_OF(name), brand);
  KiFormatProcessorIdentifier(identifier, RTL_NUMBER_OF(identifier) - 1);
  struct {
    ULONG InterfaceType;
    ULONG BusNumber;
    USHORT Version;
    USHORT Revision;
    ULONG Count;
  } __attribute__((packed)) empty_cfg = {0, 0, 1, 1, 0};
  for (ULONG cpu = 0; cpu < HalBootInfo->cpu_count; cpu++) {
    WCHAR path[128] = {};
    ULONG comp[4] = {0, 0, cpu, 1u << (cpu & 31)};
    _snwprintf(path, RTL_NUMBER_OF(path) - 1,
               L"\\REGISTRY\\MACHINE\\HARDWARE\\DESCRIPTION\\System"
               L"\\CentralProcessor\\%u",
               cpu);
    if (!CmpOpenPath(path, TRUE))
      return;
    set_sz(path, L"Identifier", REG_SZ, identifier);
    set_sz(path, L"VendorIdentifier", REG_SZ, vendor);
    set_sz(path, L"ProcessorNameString", REG_SZ, name);
    set(path, L"Component Information", REG_BINARY, comp, sizeof(comp));
    set(path, L"Configuration Data", 9, &empty_cfg, sizeof(empty_cfg));
    ULONG mhz = KiProcessorMhz();
    if (!mhz && HalBootInfo->timer_frequency >= 500000000ull &&
        HalBootInfo->timer_frequency <= 8000000000ull) {
      mhz = (ULONG)(HalBootInfo->timer_frequency / 1000000ull);
    }
    if (!mhz) {
      mhz = 3000u;
    }
    set_dword(path, L"~MHz", mhz);
    KiSetProcessorRegistryValues(path, set);

    _snwprintf(path, RTL_NUMBER_OF(path) - 1,
               L"\\REGISTRY\\MACHINE\\HARDWARE\\DESCRIPTION\\System"
               L"\\FloatingPointProcessor\\%u",
               cpu);
    if (CmpOpenPath(path, TRUE)) {
      set_sz(path, L"Identifier", REG_SZ, identifier);
      set(path, L"Component Information", REG_BINARY, comp, sizeof(comp));
      set(path, L"Configuration Data", 9, &empty_cfg, sizeof(empty_cfg));
    }
  }
  {
    static const PCWSTR mfa =
        L"\\REGISTRY\\MACHINE\\HARDWARE\\DESCRIPTION\\System"
        L"\\MultifunctionAdapter\\0";
    ULONG comp[4] = {0, 0, 0, 0xFFFFFFFFu};
    set_sz(mfa, L"Identifier", REG_SZ, L"ACPI BIOS");
    set(mfa, L"Component Information", REG_BINARY, comp, sizeof(comp));
    set(mfa, L"Configuration Data", 9, &empty_cfg, sizeof(empty_cfg));
  }
  set_dword(CONTROL L"\\Session Manager\\Memory Management",
            L"PhysicalAddressExtension", 1);
  default_dword(CONTROL L"\\Session Manager\\Power", L"HiberbootEnabled", 0);
  {
    extern NTSTATUS NTAPI RtlCmEncodeMemIoResource(
      PCM_PARTIAL_RESOURCE_DESCRIPTOR descriptor, UCHAR type,
      ULONGLONG length, ULONGLONG start);
    typedef struct {
      LARGE_INTEGER BaseAddress;
      LARGE_INTEGER NumberOfBytes;
    } PHYS_MEM_RANGE;
    extern PHYS_MEM_RANGE *NTAPI MmGetPhysicalMemoryRanges(void);
    struct {
      ULONG Count;
      ULONG InterfaceType;
      ULONG BusNumber;
      USHORT Version;
      USHORT Revision;
      ULONG PartialCount;
      CM_PARTIAL_RESOURCE_DESCRIPTOR Desc[16];
    } list = {
      .Count = 1,
      .InterfaceType = 0,
      .BusNumber = 0,
      .Version = 1,
      .Revision = 1,
      .PartialCount = 0,
    };
    static_assert(offsetof(typeof(list), Desc) == 20);
    static_assert(sizeof(list.Desc[0]) == 20);
    PHYS_MEM_RANGE *ranges = MmGetPhysicalMemoryRanges();
    ULONG desc_count = 0;
    if (ranges) {
      for (ULONG i = 0; ranges[i].NumberOfBytes.QuadPart > 0 &&
                        desc_count < RTL_NUMBER_OF(list.Desc);
           i++) {
        list.Desc[desc_count].ShareDisposition = 1;
        list.Desc[desc_count].Flags = 0;
        if (NT_SUCCESS(RtlCmEncodeMemIoResource(
              &list.Desc[desc_count], CmResourceTypeMemory,
              (ULONGLONG)ranges[i].NumberOfBytes.QuadPart,
              (ULONGLONG)ranges[i].BaseAddress.QuadPart))) {
          desc_count++;
        }
      }
      ExFreePool(ranges);
    }
    if (!desc_count) {
      ULONG64 phys_ram = (HalBootInfo->phys_ram_size &&
                          HalBootInfo->phys_ram_size <= HalBootInfo->ram_size)
        ? HalBootInfo->phys_ram_size
        : HalBootInfo->ram_size;
      list.Desc[0].ShareDisposition = 1;
      list.Desc[0].Flags = 0;
      if (NT_SUCCESS(RtlCmEncodeMemIoResource(
            &list.Desc[0], CmResourceTypeMemory, phys_ram,
            HalBootInfo->ram_base))) {
        desc_count = 1;
      }
    }
    if (desc_count) {
      list.PartialCount = desc_count;
      ULONG list_sz = (ULONG)(offsetof(typeof(list), Desc) +
                              desc_count * sizeof(list.Desc[0]));
      set(
        L"\\REGISTRY\\MACHINE\\HARDWARE\\RESOURCEMAP\\System Resources"
        L"\\Physical Memory", L".Translated", 8, &list, list_sz);
    }
    ULONG one_sz =
      (ULONG)(offsetof(typeof(list), Desc) + sizeof(list.Desc[0]));
    list.PartialCount = 1;
    list.Desc[0].ShareDisposition = 1;
    list.Desc[0].Flags = 0;
    if (NT_SUCCESS(RtlCmEncodeMemIoResource(
          &list.Desc[0], CmResourceTypeMemory, PAGE_SIZE, 0))) {
      set(
        L"\\REGISTRY\\MACHINE\\HARDWARE\\RESOURCEMAP\\System Resources"
        L"\\Loader Reserved", L".Raw", 8, &list, one_sz);
      set(
        L"\\REGISTRY\\MACHINE\\HARDWARE\\RESOURCEMAP\\System Resources"
        L"\\Loader Reserved", L".Translated", 8, &list, one_sz);
    }
  }
  {
    static const PCWSTR scsi_port =
      L"\\REGISTRY\\MACHINE\\HARDWARE\\DEVICEMAP\\Scsi\\Scsi Port 0";
    static const PCWSTR scsi_init =
      L"\\REGISTRY\\MACHINE\\HARDWARE\\DEVICEMAP\\Scsi\\Scsi Port 0\\"
      L"Scsi Bus 0\\Initiator Id 255";
    static const PCWSTR scsi_lun =
      L"\\REGISTRY\\MACHINE\\HARDWARE\\DEVICEMAP\\Scsi\\Scsi Port 0\\"
      L"Scsi Bus 0\\Target Id 0\\Logical Unit Id 0";
    set_sz(
      scsi_port, L"Driver", REG_SZ,
      HalBootInfo->drive.is_nvme ? L"stornvme" : L"storahci");
    ULONG scan_ms = 14u + ((UCHAR)HalBootInfo->drive.serial[0] & 0x1Fu);
    set_dword(scsi_port, L"FirstBusTimeScanInMs", scan_ms);
    set_dword(scsi_port, L"DMAEnabled", 1);
    open_key(scsi_init);
    WCHAR ident[48] = {};
    WCHAR serial[32] = {};
    for (ULONG i = 0; i < 47 && HalBootInfo->drive.model[i]; i++) {
      ident[i] = (WCHAR)(UCHAR)HalBootInfo->drive.model[i];
    }
    for (ULONG i = 0; i < 31 && HalBootInfo->drive.serial[i]; i++) {
      serial[i] = (WCHAR)(UCHAR)HalBootInfo->drive.serial[i];
    }
    set_sz(
      scsi_lun, L"Identifier", REG_SZ,
      ident[0] ? ident
               : (HalBootInfo->drive.is_nvme ? L"NVMe    SSD"
                                             : L"ATA     SSD"));
    if (serial[0]) {
      set_sz(scsi_lun, L"SerialNumber", REG_SZ, serial);
    }
    set_sz(scsi_lun, L"Type", REG_SZ, L"DiskPeripheral");
    set_sz(scsi_lun, L"DeviceName", REG_SZ, L"PhysicalDrive0");

    MimeFsDrive *extra = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, MIME_FS_MAX_DRIVES * sizeof(MimeFsDrive),
      KI_TAG('S', 'c', 's', 'i'));
    if (extra) {
      ULONG64 extra_cnt = 0;
      if (HalHypercall(
            MIME_HC_FS_DRIVES, HalPhysicalOf(extra), MIME_FS_MAX_DRIVES,
            0, 0, 0, 0, &extra_cnt) == MIME_HC_STATUS_OK) {
        if (extra_cnt > MIME_FS_MAX_DRIVES) {
          extra_cnt = MIME_FS_MAX_DRIVES;
        }
        ULONG port = 1;
        for (ULONG d = 0; d < (ULONG)extra_cnt; d++) {
          if (extra[d].volume < MIME_FS_VOLUME_DRIVE ||
              (extra[d].flags & MIME_FS_DRIVE_CDROM)) {
            continue;
          }
          ULONG disk_num = extra[d].volume - MIME_FS_VOLUME_DRIVE;
          WCHAR pkey[140] = {};
          WCHAR ikey[180] = {};
          WCHAR lkey[180] = {};
          WCHAR dname[32] = {};
          _snwprintf(
            pkey, RTL_NUMBER_OF(pkey) - 1,
            L"\\REGISTRY\\MACHINE\\HARDWARE\\DEVICEMAP\\Scsi\\Scsi Port %u",
            port);
          _snwprintf(
            ikey, RTL_NUMBER_OF(ikey) - 1,
            L"%ls\\Scsi Bus 0\\Initiator Id 255", pkey);
          _snwprintf(
            lkey, RTL_NUMBER_OF(lkey) - 1,
            L"%ls\\Scsi Bus 0\\Target Id 0\\Logical Unit Id 0", pkey);
          _snwprintf(
            dname, RTL_NUMBER_OF(dname) - 1, L"PhysicalDrive%u", disk_num);
          BOOLEAN is_nvme =
            extra[d].has_drive && extra[d].drive.is_nvme != 0;
          set_sz(
            pkey, L"Driver", REG_SZ, is_nvme ? L"stornvme" : L"storahci");
          set_dword(pkey, L"FirstBusTimeScanInMs", scan_ms + port * 3u);
          set_dword(pkey, L"DMAEnabled", 1);
          open_key(ikey);
          WCHAR eident[48] = {};
          WCHAR eserial[32] = {};
          if (extra[d].has_drive) {
            for (ULONG i = 0; i < 47 && extra[d].drive.model[i]; i++) {
              eident[i] = (WCHAR)(UCHAR)extra[d].drive.model[i];
            }
            for (ULONG i = 0; i < 31 && extra[d].drive.serial[i]; i++) {
              eserial[i] = (WCHAR)(UCHAR)extra[d].drive.serial[i];
            }
          }
          set_sz(
            lkey, L"Identifier", REG_SZ,
            eident[0] ? eident
                      : (is_nvme ? L"NVMe    SSD" : L"ATA     Disk Drive"));
          if (eserial[0]) {
            set_sz(lkey, L"SerialNumber", REG_SZ, eserial);
          }
          set_sz(lkey, L"Type", REG_SZ, L"DiskPeripheral");
          set_sz(lkey, L"DeviceName", REG_SZ, dname);
          port++;
        }
      }
      ExFreePool(extra);
    }
  }
}

static const char *smbios_string(const UCHAR *strings, const UCHAR *end, UCHAR index)
{
    if (!index)
        return nullptr;
    const UCHAR *p = strings;
    for (UCHAR current = 1; p < end && *p; current++) {
        const char *start = (const char *)p;
        while (p < end && *p)
            p++;
        if (current == index)
            return start;
        if (p < end)
            p++;
    }
    return nullptr;
}

static void smbios_copy_w(PWCHAR out, ULONG count, const char *src)
{
    if (src && src[0])
        widen(out, count, src);
}

static void format_guid_hex(
  const UCHAR g[16], BOOLEAN braced, BOOLEAN upper, WCHAR out[44])
{
  const WCHAR *hex = upper ? L"0123456789ABCDEF" : L"0123456789abcdef";
  ULONG pos = 0;
  if (braced) {
    out[pos++] = L'{';
  }
  for (ULONG i = 0; i < 16 && pos + 3 < 44; i++) {
    if (i == 4 || i == 6 || i == 8 || i == 10) {
      out[pos++] = L'-';
    }
    out[pos++] = hex[g[i] >> 4];
    out[pos++] = hex[g[i] & 0xFu];
  }
  if (braced) {
    out[pos++] = L'}';
  }
  out[pos] = 0;
}

static void persist_unique_braced_guid(
  PCWSTR key_path, PCWSTR val_name, const char *tag, BOOLEAN upper,
  PCWSTR avoid1, PCWSTR avoid2, PCWSTR avoid3, WCHAR out[44])
{
  WCHAR smbios_braced[44] = {};
  format_guid_hex(HalBootInfo->system_uuid, TRUE, upper, smbios_braced);
  memset(out, 0, 44 * sizeof(WCHAR));
  BOOLEAN keep = FALSE;
  CM_NODE *node = CmpOpenPath(key_path, FALSE);
  if (node && NT_SUCCESS(CmpLoadValues(node))) {
    CM_VALUE *v = CmpFindValue(node, val_name, (ULONG)wcslen(val_name));
    if (v && v->Type == REG_SZ && v->DataLength >= 38 * sizeof(WCHAR) &&
        v->DataLength <= 44 * sizeof(WCHAR)) {
      memcpy(out, v->Data, v->DataLength);
      out[43] = 0;
      if (wcslen(out) == 38 && out[0] == L'{' && out[37] == L'}' &&
          _wcsicmp(out, smbios_braced) != 0 &&
          (!avoid1 || !avoid1[0] || _wcsicmp(out, avoid1) != 0) &&
          (!avoid2 || !avoid2[0] || _wcsicmp(out, avoid2) != 0) &&
          (!avoid3 || !avoid3[0] || _wcsicmp(out, avoid3) != 0)) {
        keep = TRUE;
      }
    }
  }
  if (!keep) {
    UCHAR g[16];
    MimeHashCtx ctx;
    UCHAR digest[32];
    mime_sha256.init(&ctx);
    mime_sha256.update(&ctx, tag, strlen(tag));
    mime_sha256.update(&ctx, HalBootInfo->system_uuid, 16);
    mime_sha256.update(&ctx, &HalBootInfo->install_filetime,
                       sizeof(HalBootInfo->install_filetime));
    mime_sha256.update(&ctx, &HalBootInfo->volume_serial,
                       sizeof(HalBootInfo->volume_serial));
    mime_sha256.update(&ctx, HalBootInfo->user_sid,
                       sizeof(HalBootInfo->user_sid));
    mime_sha256.final(&ctx, digest);
    memcpy(g, digest, 16);
    g[6] = (UCHAR)((g[6] & 0x0Fu) | 0x40u);
    g[8] = (UCHAR)((g[8] & 0x3Fu) | 0x80u);
    if (!memcmp(g, HalBootInfo->system_uuid, 16)) {
      g[0] ^= 0x5Au;
    }
    format_guid_hex(g, TRUE, upper, out);
  }
  set_sz(key_path, val_name, REG_SZ, out);
}

static void trim_wstr(PCWSTR src, WCHAR *out, ULONG cap)
{
  if (!src || !cap) {
    return;
  }
  while (*src == L' ' || *src == L'\t') {
    src++;
  }
  ULONG len = (ULONG)wcslen(src);
  while (len && (src[len - 1] == L' ' || src[len - 1] == L'\t')) {
    len--;
  }
  if (len >= cap) {
    len = cap - 1;
  }
  memcpy(out, src, len * sizeof(WCHAR));
  out[len] = 0;
}

static void chid_uuidv5(PCWSTR joined, WCHAR out[44])
{
  static const UCHAR NS[16] = {
    0x70, 0xFF, 0xD8, 0x12, 0x4C, 0x7F, 0x4C, 0x7D,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  MimeHashCtx ctx;
  UCHAR digest[20];
  mime_sha1.init(&ctx);
  mime_sha1.update(&ctx, NS, sizeof(NS));
  mime_sha1.update(&ctx, joined, wcslen(joined) * sizeof(WCHAR));
  mime_sha1.final(&ctx, digest);
  digest[6] = (UCHAR)((digest[6] & 0x0Fu) | 0x50u);
  digest[8] = (UCHAR)((digest[8] & 0x3Fu) | 0x80u);
  format_guid_hex(digest, TRUE, FALSE, out);
}

static void emit_chids(
  PCWSTR sysinfo, PCWSTR mfg_in, PCWSTR fam_in, PCWSTR prod_in, PCWSTR sku_in,
  PCWSTR bvend_in, PCWSTR bver_in, ULONG bmaj, ULONG bmin, PCWSTR bbmfg_in,
  PCWSTR bbprod_in, ULONG encl)
{
  WCHAR mfg[64] = {}, fam[64] = {}, prod[64] = {}, sku[48] = {};
  WCHAR bvend[64] = {}, bver[64] = {}, bbmfg[64] = {}, bbprod[64] = {};
  WCHAR smaj[8] = {}, smin[8] = {}, sencl[8] = {};
  trim_wstr(mfg_in, mfg, RTL_NUMBER_OF(mfg));
  trim_wstr(fam_in, fam, RTL_NUMBER_OF(fam));
  trim_wstr(prod_in, prod, RTL_NUMBER_OF(prod));
  trim_wstr(sku_in, sku, RTL_NUMBER_OF(sku));
  trim_wstr(bvend_in, bvend, RTL_NUMBER_OF(bvend));
  trim_wstr(bver_in, bver, RTL_NUMBER_OF(bver));
  trim_wstr(bbmfg_in, bbmfg, RTL_NUMBER_OF(bbmfg));
  trim_wstr(bbprod_in, bbprod, RTL_NUMBER_OF(bbprod));
  if (bmaj != 0xFFu) {
    _snwprintf(smaj, RTL_NUMBER_OF(smaj) - 1, L"%02x", bmaj & 0xFFu);
  }
  if (bmin != 0xFFu) {
    _snwprintf(smin, RTL_NUMBER_OF(smin) - 1, L"%02x", bmin & 0xFFu);
  }
  if (encl) {
    _snwprintf(sencl, RTL_NUMBER_OF(sencl) - 1, L"%x", encl);
  }

  PCWSTR fields[11] = {
    mfg, fam, prod, sku, bvend, bver, smaj, smin, bbmfg, bbprod, sencl};
  static const UCHAR combos[15][8] = {
    {1, 2, 3, 4, 5, 6, 7, 8},
    {1, 2, 3, 5, 6, 7, 8, 0},
    {1, 3, 5, 6, 7, 8, 0, 0},
    {1, 2, 3, 4, 9, 10, 0, 0},
    {1, 2, 3, 4, 0, 0, 0, 0},
    {1, 2, 3, 0, 0, 0, 0, 0},
    {1, 4, 9, 10, 0, 0, 0, 0},
    {1, 4, 0, 0, 0, 0, 0, 0},
    {1, 3, 9, 10, 0, 0, 0, 0},
    {1, 3, 0, 0, 0, 0, 0, 0},
    {1, 2, 9, 10, 0, 0, 0, 0},
    {1, 2, 0, 0, 0, 0, 0, 0},
    {1, 11, 0, 0, 0, 0, 0, 0},
    {1, 9, 10, 0, 0, 0, 0, 0},
    {1, 0, 0, 0, 0, 0, 0, 0},
  };

  WCHAR chids[15][44];
  ULONG count = 0;
  for (ULONG c = 0; c < RTL_NUMBER_OF(combos); c++) {
    WCHAR joined[384] = {};
    ULONG pos = 0;
    BOOLEAN ok = TRUE;
    for (ULONG k = 0; k < 8 && combos[c][k]; k++) {
      PCWSTR f = fields[combos[c][k] - 1];
      if (!f[0]) {
        ok = FALSE;
        break;
      }
      ULONG flen = (ULONG)wcslen(f);
      if (pos + flen + 2 >= RTL_NUMBER_OF(joined)) {
        ok = FALSE;
        break;
      }
      if (pos) {
        joined[pos++] = L'&';
      }
      memcpy(joined + pos, f, flen * sizeof(WCHAR));
      pos += flen;
    }
    if (!ok || !pos) {
      continue;
    }
    joined[pos] = 0;
    WCHAR id[44] = {};
    chid_uuidv5(joined, id);
    BOOLEAN dup = FALSE;
    for (ULONG j = 0; j < count; j++) {
      if (!_wcsicmp(chids[j], id)) {
        dup = TRUE;
        break;
      }
    }
    if (!dup) {
      wcscpy(chids[count++], id);
    }
  }
  if (!count) {
    return;
  }
  set_sz(sysinfo, L"ComputerHardwareId", REG_SZ, chids[0]);
  WCHAR multi[15 * 40 + 2] = {};
  ULONG mp = 0;
  for (ULONG i = 0; i < count; i++) {
    ULONG len = (ULONG)wcslen(chids[i]);
    if (mp + len + 2 >= RTL_NUMBER_OF(multi)) {
      break;
    }
    memcpy(multi + mp, chids[i], (len + 1) * sizeof(WCHAR));
    mp += len + 1;
  }
  multi[mp++] = 0;
  set(sysinfo, L"ComputerHardwareIds", REG_MULTI_SZ, multi, mp * sizeof(WCHAR));
}

static void hardware_identities(
  PCWSTR manufacturer, PCWSTR product, PCWSTR family, PCWSTR sku,
  PCWSTR sys_version, PCWSTR vendor, PCWSTR version, PCWSTR date,
  ULONG bios_major, ULONG bios_minor, ULONG ec_major, ULONG ec_minor,
  PCWSTR board_vendor, PCWSTR board_product, PCWSTR board_version,
  ULONG enclosure, const WCHAR *bios_multi, ULONG bios_multi_chars)
{
  WCHAR mg_braced[44] = {};
  CM_NODE *cn = CmpOpenPath(
    L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Cryptography", FALSE);
  if (cn && NT_SUCCESS(CmpLoadValues(cn))) {
    CM_VALUE *v = CmpFindValue(cn, L"MachineGuid", 11);
    if (v && v->Type == REG_SZ && v->DataLength >= 36 * sizeof(WCHAR)) {
      WCHAR mg[40] = {};
      ULONG n = v->DataLength / sizeof(WCHAR);
      if (n > 36) {
        n = 36;
      }
      memcpy(mg, v->Data, n * sizeof(WCHAR));
      mg[n] = 0;
      _snwprintf(mg_braced, RTL_NUMBER_OF(mg_braced) - 1, L"{%ls}", mg);
    }
  }

  static const WCHAR idcfg[] = CONTROL L"\\IDConfigDB";
  static const WCHAR dock_key[] = CONTROL L"\\IDConfigDB\\CurrentDockInfo";
  static const WCHAR prof_key[] =
    CONTROL L"\\IDConfigDB\\Hardware Profiles\\0001";
  WCHAR hw_prof[44] = {};
  set_dword(idcfg, L"CurrentConfig", 1u);
  set_dword(dock_key, L"DockingState", 1u);
  set_dword(prof_key, L"DockState", 1u);
  set_sz(prof_key, L"FriendlyName", REG_SZ, L"Undocked Profile");
  persist_unique_braced_guid(
    prof_key, L"HwProfileGuid", "WinHwProfileGuid", FALSE, mg_braced,
    nullptr, nullptr, hw_prof);

  static const WCHAR sqm_key[] =
    L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\SQMClient";
  WCHAR sqm_id[44] = {};
  persist_unique_braced_guid(
    sqm_key, L"MachineId", "WinSqmMachineId", TRUE, mg_braced, hw_prof,
    nullptr, sqm_id);

  static const WCHAR hwcfg_root[] =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\HardwareConfig";
  WCHAR hwcfg_guid[44] = {};
  persist_unique_braced_guid(
    hwcfg_root, L"LastConfig", "WinHardwareConfigGuid", FALSE, mg_braced,
    hw_prof, sqm_id, hwcfg_guid);

  WCHAR hwcfg_sub[160] = {};
  _snwprintf(
    hwcfg_sub, RTL_NUMBER_OF(hwcfg_sub) - 1, L"%ls\\%ls", hwcfg_root,
    hwcfg_guid);
  set_sz(hwcfg_sub, L"BIOSReleaseDate", REG_SZ, date);
  set_sz(hwcfg_sub, L"BIOSVendor", REG_SZ, vendor);
  set_sz(hwcfg_sub, L"BIOSVersion", REG_SZ, version);
  set_sz(hwcfg_sub, L"BaseBoardManufacturer", REG_SZ, board_vendor);
  set_sz(hwcfg_sub, L"BaseBoardProduct", REG_SZ, board_product);
  set_sz(hwcfg_sub, L"BaseBoardVersion", REG_SZ, board_version);
  set_dword(hwcfg_sub, L"BiosMajorRelease", bios_major);
  set_dword(hwcfg_sub, L"BiosMinorRelease", bios_minor);
  set_dword(hwcfg_sub, L"ECFirmwareMajorRelease", ec_major);
  set_dword(hwcfg_sub, L"ECFirmwareMinorRelease", ec_minor);
  if (enclosure) {
    set_dword(hwcfg_sub, L"EnclosureType", enclosure);
  }
  if (bios_multi && bios_multi_chars > 1) {
    set(hwcfg_sub, L"SystemBiosVersion", REG_MULTI_SZ, bios_multi,
        bios_multi_chars * sizeof(WCHAR));
  }
  set_sz(hwcfg_sub, L"SystemFamily", REG_SZ, family);
  set_sz(hwcfg_sub, L"SystemManufacturer", REG_SZ, manufacturer);
  set_sz(hwcfg_sub, L"SystemProductName", REG_SZ, product);
  set_sz(hwcfg_sub, L"SystemSKU", REG_SZ, sku);
  set_sz(hwcfg_sub, L"SystemVersion", REG_SZ, sys_version);
}

/* the smbios data, as the kernel fills the volatile hardware key from the firmware tables at boot. */
static void firmware(void)
{
    static const PCWSTR bios = L"\\REGISTRY\\MACHINE\\HARDWARE\\DESCRIPTION\\System\\BIOS";
    WCHAR manufacturer[64], product[64], family[64], sku[48], vendor[64], version[64], date[16], serial[64];
    WCHAR sys_version[64] = L"", board_vendor[64] = L"",
          board_product[64] = L"", board_version[64] = L"",
          board_serial[64] = L"";
    ULONG bios_major = 0xFF, bios_minor = 0xFF, ec_major = 0xFF, ec_minor = 0xFF, enclosure = 0;

    widen(manufacturer, RTL_NUMBER_OF(manufacturer), HalBootInfo->system_manufacturer);
    widen(product, RTL_NUMBER_OF(product), HalBootInfo->system_product);
    widen(family, RTL_NUMBER_OF(family), HalBootInfo->system_family);
    widen(sku, RTL_NUMBER_OF(sku), HalBootInfo->system_sku);
    widen(vendor, RTL_NUMBER_OF(vendor), HalBootInfo->bios_vendor);
    widen(version, RTL_NUMBER_OF(version), HalBootInfo->bios_version);
    widen(date, RTL_NUMBER_OF(date), HalBootInfo->bios_date);
    widen(serial, RTL_NUMBER_OF(serial), HalBootInfo->system_serial);
    wcscpy(board_vendor, manufacturer);
    wcscpy(board_product, product);

    if (HalBootInfo->firmware_phys && HalBootInfo->firmware_size >= sizeof(MimeFirmware)) {
        const MimeFirmware *fw = (const MimeFirmware *)HalPhysmap(HalBootInfo->firmware_phys);
        if (fw->magic == MIME_FIRMWARE_MAGIC && fw->smbios_length > sizeof(MimeFirmwareSmbios) &&
            (ULONG64)fw->smbios_offset + fw->smbios_length <= HalBootInfo->firmware_size) {
            static const PCWSTR mssmbios =
                L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Services"
                L"\\mssmbios\\Data";
            open_key(mssmbios);
            set(mssmbios, L"SMBiosData", REG_BINARY,
                (const UCHAR *)fw + fw->smbios_offset, fw->smbios_length);
            const UCHAR *base = (const UCHAR *)fw + fw->smbios_offset + sizeof(MimeFirmwareSmbios);
            ULONG dmi_len = fw->smbios_length - sizeof(MimeFirmwareSmbios);
            const UCHAR *p = base;
            const UCHAR *end = base + dmi_len;
            while (p + 4 <= end) {
                UCHAR type = p[0];
                UCHAR len = p[1];
                if (len < 4 || p + len > end)
                    break;
                const UCHAR *strings = p + len;
                const UCHAR *next = strings;
                while (next + 1 < end && (next[0] || next[1]))
                    next++;
                if (next + 2 <= end)
                    next += 2;
                else
                    next = end;
                if (type == 0) {
                    if (len > 4)
                        smbios_copy_w(vendor, RTL_NUMBER_OF(vendor), smbios_string(strings, next, p[4]));
                    if (len > 5)
                        smbios_copy_w(version, RTL_NUMBER_OF(version), smbios_string(strings, next, p[5]));
                    if (len > 8)
                        smbios_copy_w(date, RTL_NUMBER_OF(date), smbios_string(strings, next, p[8]));
                    if (len >= 0x16) {
                        bios_major = p[0x14];
                        bios_minor = p[0x15];
                    }
                    if (len >= 0x18) {
                        ec_major = p[0x16];
                        ec_minor = p[0x17];
                    }
                } else if (type == 1) {
                    if (len > 4)
                        smbios_copy_w(manufacturer, RTL_NUMBER_OF(manufacturer), smbios_string(strings, next, p[4]));
                    if (len > 5)
                        smbios_copy_w(product, RTL_NUMBER_OF(product), smbios_string(strings, next, p[5]));
                    if (len > 6)
                        smbios_copy_w(sys_version, RTL_NUMBER_OF(sys_version), smbios_string(strings, next, p[6]));
                    if (len > 7)
                        smbios_copy_w(serial, RTL_NUMBER_OF(serial), smbios_string(strings, next, p[7]));
                    if (len > 0x19)
                        smbios_copy_w(sku, RTL_NUMBER_OF(sku), smbios_string(strings, next, p[0x19]));
                    if (len > 0x1A)
                        smbios_copy_w(family, RTL_NUMBER_OF(family), smbios_string(strings, next, p[0x1A]));
                } else if (type == 2) {
                    if (len > 4)
                        smbios_copy_w(board_vendor, RTL_NUMBER_OF(board_vendor), smbios_string(strings, next, p[4]));
                    if (len > 5)
                        smbios_copy_w(board_product, RTL_NUMBER_OF(board_product), smbios_string(strings, next, p[5]));
                    if (len > 6)
                        smbios_copy_w(board_version, RTL_NUMBER_OF(board_version), smbios_string(strings, next, p[6]));
                    if (len > 7) {
                      smbios_copy_w(board_serial, RTL_NUMBER_OF(board_serial),
                                    smbios_string(strings, next, p[7]));
                    }
                } else if (type == 3 && len > 5) {
                    enclosure = p[5] & 0x7Fu;
                } else if (type == 127) {
                    break;
                }
                p = next;
            }
        }
    }

    set_sz(bios, L"SystemManufacturer", REG_SZ, manufacturer);
    set_sz(bios, L"SystemProductName", REG_SZ, product);
    set_sz(bios, L"SystemFamily", REG_SZ, family);
    set_sz(bios, L"SystemSKU", REG_SZ, sku);
    set_sz(bios, L"SystemVersion", REG_SZ, sys_version);
    set_sz(bios, L"BIOSVendor", REG_SZ, vendor);
    set_sz(bios, L"BIOSVersion", REG_SZ, version);
    set_sz(bios, L"BIOSReleaseDate", REG_SZ, date);
    set_dword(bios, L"BiosMajorRelease", bios_major);
    set_dword(bios, L"BiosMinorRelease", bios_minor);
    set_dword(bios, L"ECFirmwareMajorRelease", ec_major);
    set_dword(bios, L"ECFirmwareMinorRelease", ec_minor);
    set_sz(bios, L"BaseBoardManufacturer", REG_SZ, board_vendor);
    set_sz(bios, L"BaseBoardProduct", REG_SZ, board_product);
    set_sz(bios, L"BaseBoardVersion", REG_SZ, board_version);
    if (board_serial[0])
        set_sz(bios, L"BaseBoardSerialNumber", REG_SZ, board_serial);
    set_sz(bios, L"SystemSerialNumber", REG_SZ, serial);
    if (enclosure)
        set_dword(bios, L"EnclosureType", enclosure);

    static const PCWSTR hw_sys =
        L"\\REGISTRY\\MACHINE\\HARDWARE\\DESCRIPTION\\System";
    set_sz(hw_sys, L"Identifier", REG_SZ, L"AT/AT COMPATIBLE");
    {
      const UCHAR *acpi_ver_tbl = nullptr;
      ULONG acpi_ver_rank = 99;
      for (ULONG i = 0; i < KiFirmwareAcpiCount(); i++) {
        ULONG sig = 0, sz = 0;
        const UCHAR *tbl = KiFirmwareAcpi(i, &sig, &sz);
        if (!tbl || sz < 36)
          continue;
        if (sig == 0x50434146u && sz >= 116 && tbl[8] > 1) {
          USHORT boot_arch = 0;
          ULONG caps = 0;
          memcpy(&boot_arch, tbl + 109, sizeof(boot_arch));
          memcpy(&caps, tbl + 112, sizeof(caps));
          set_dword(hw_sys, L"BootArchitecture", boot_arch);
          set_dword(hw_sys, L"PreferredProfile", tbl[45]);
          set_dword(hw_sys, L"Capabilities", caps);
        }
        ULONG rank = sig == 0x54445352u   ? 0
                     : sig == 0x54445358u ? 1
                     : sig == 0x50434146u ? 2
                     : sig == 0x54445344u ? 3
                                          : 99;
        if (rank < acpi_ver_rank) {
          acpi_ver_rank = rank;
          acpi_ver_tbl = tbl;
        }
      }
      WCHAR short_date[16];
      if (wcslen(date) == 10 && date[2] == L'/' && date[5] == L'/') {
        short_date[0] = date[0];
        short_date[1] = date[1];
        short_date[2] = L'/';
        short_date[3] = date[3];
        short_date[4] = date[4];
        short_date[5] = L'/';
        short_date[6] = date[8];
        short_date[7] = date[9];
        short_date[8] = 0;
      }
      else {
        wcscpy(short_date, date);
      }
      set_sz(hw_sys, L"SystemBiosDate", REG_SZ, short_date);
      WCHAR bios_multi[200];
      ULONG bm = 0;
      if (acpi_ver_tbl) {
        WCHAR acpi_str[32] = {};
        char oem6[7] = {};
        for (ULONG k = 0; k < 6 && acpi_ver_tbl[10 + k]; k++)
          oem6[k] = (char)acpi_ver_tbl[10 + k];
        ULONG oem_rev = 0;
        memcpy(&oem_rev, acpi_ver_tbl + 24, sizeof(oem_rev));
        WCHAR woem[8] = {};
        widen(woem, RTL_NUMBER_OF(woem), oem6);
        int an = _snwprintf(acpi_str, RTL_NUMBER_OF(acpi_str) - 1,
                            L"%ls - %x", woem, oem_rev);
        if (an > 0 && bm + (ULONG)an + 2 < RTL_NUMBER_OF(bios_multi)) {
          memcpy(bios_multi + bm, acpi_str, ((ULONG)an + 1) * sizeof(WCHAR));
          bm += (ULONG)an + 1;
        }
      }
      ULONG vlen = (ULONG)wcslen(version);
      if (vlen && bm + vlen + 2 < RTL_NUMBER_OF(bios_multi)) {
        memcpy(bios_multi + bm, version, (vlen + 1) * sizeof(WCHAR));
        bm += vlen + 1;
      }
      ULONG mlen = (ULONG)wcslen(vendor);
      if (mlen && bm + mlen + 2 < RTL_NUMBER_OF(bios_multi)) {
        memcpy(bios_multi + bm, vendor, (mlen + 1) * sizeof(WCHAR));
        bm += mlen + 1;
      }
      bios_multi[bm++] = 0;
      set(hw_sys, L"SystemBiosVersion", REG_MULTI_SZ, bios_multi,
          bm * sizeof(WCHAR));

      static const PCWSTR sysinfo =
          L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control"
          L"\\SystemInformation";
      set_sz(sysinfo, L"SystemManufacturer", REG_SZ, manufacturer);
      set_sz(sysinfo, L"SystemProductName", REG_SZ, product);
      set_sz(sysinfo, L"SystemFamily", REG_SZ, family);
      set_sz(sysinfo, L"SystemSKU", REG_SZ, sku);
      set_sz(sysinfo, L"SystemVersion", REG_SZ, sys_version);
      set_sz(sysinfo, L"BIOSVersion", REG_SZ, version);
      set_sz(sysinfo, L"BIOSReleaseDate", REG_SZ, date);
      set_sz(sysinfo, L"BaseBoardManufacturer", REG_SZ, board_vendor);
      set_sz(sysinfo, L"BaseBoardProduct", REG_SZ, board_product);
      emit_chids(
        sysinfo, manufacturer, family, product, sku, vendor, version,
        bios_major, bios_minor, board_vendor, board_product, enclosure);
      hardware_identities(
        manufacturer, product, family, sku, sys_version, vendor, version,
        date, bios_major, bios_minor, ec_major, ec_minor, board_vendor,
        board_product, board_version, enclosure, bios_multi, bm);
    }

  PCWSTR sb_root =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\SecureBoot";
  set_dword(sb_root, L"AvailableUpdates", HalBootInfo->sb_enabled ? 0x40u : 0u);
  PCWSTR sb_state =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control"
    L"\\SecureBoot\\State";
  open_key(sb_state);
  set_dword(
    sb_state, L"UEFISecureBootEnabled", HalBootInfo->sb_enabled ? 1u : 0u);
  PCWSTR sb_serv =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control"
    L"\\SecureBoot\\Servicing";
  open_key(sb_serv);
  set_sz(
    sb_serv, L"UEFICA2023Status", REG_SZ,
    HalBootInfo->sb_enabled ? L"Updated" : L"NotStarted");
  set_dword(
    sb_serv, L"WindowsUEFICA2023Capable", HalBootInfo->sb_enabled ? 1u : 0u);
  set_dword(sb_serv, L"HighConfidenceOptOut", 0u);
    PCWSTR dg_root =
      L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control"
      L"\\DeviceGuard";
    BOOLEAN vbs_on = HalBootInfo->vbs_enabled != 0;
    BOOLEAN hvci_on = HalBootInfo->hvci_enabled != 0;
    BOOLEAN has_iommu = FALSE;
    for (ULONG i = 0; i < KiFirmwareAcpiCount(); i++) {
      ULONG sig = 0, sz = 0;
      if (KiFirmwareAcpi(i, &sig, &sz) &&
          (sig == 0x52414D44u || sig == 0x53525649u)) {
        has_iommu = TRUE;
        break;
      }
    }
    ULONG req_sec = 0u;
    if (vbs_on && HalBootInfo->sb_enabled) {
      req_sec = has_iommu ? 3u : 1u;
    }
    set_dword(dg_root, L"EnableVirtualizationBasedSecurity",
              vbs_on ? 1u : 0u);
    set_dword(dg_root, L"RequirePlatformSecurityFeatures", req_sec);
    set_dword(dg_root, L"RequireMicrosoftSignedBootChain", 1u);
    set_dword(dg_root, L"CachedDrtmAuthIndex", 0u);
    set_dword(dg_root, L"Locked", 0u);

    PCWSTR dg_hvci =
      L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control"
      L"\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity";
    set_dword(dg_hvci, L"Enabled", hvci_on ? 1u : 0u);
    set_dword(dg_hvci, L"WasEnabledBy", hvci_on ? 2u : 0u);
    set_dword(dg_hvci, L"Locked", 0u);

    PCWSTR dg_sg =
      L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control"
      L"\\DeviceGuard\\Scenarios\\SystemGuard";
    set_dword(dg_sg, L"Enabled", 0u);

    PCWSTR dg_kss =
      L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control"
      L"\\DeviceGuard\\Scenarios\\KernelShadowStacks";
    set_dword(dg_kss, L"Enabled", 0u);
    set_dword(dg_kss, L"AuditModeEnabled", 0u);

    if (hvci_on) {
      PCWSTR ci_root =
        L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\CI";
      CM_NODE *ci = CmpOpenPath(ci_root, TRUE);
      if (ci) {
        CM_NODE *state = CmpFindChild(ci, L"State", 5);
        if (!state) {
          state = CmpCreateChild(ci, L"State", 5, CM_NODE_VOLATILE);
        }
        if (state) {
          PCWSTR ci_state =
            L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control"
            L"\\CI\\State";
          set_dword(ci_state, L"HVCIEnabled", 1u);
        }
      }
    }
}

/*
 * boot configuration: windows stores boolean BCD elements (format 6) as a 1-byte REG_BINARY (0 or 1), integer
 * elements (format 5) as an 8-byte little-endian REG_BINARY, and string elements (format 2) as REG_SZ.
 */
#define BCD L"\\REGISTRY\\MACHINE\\BCD00000000"
#define BCD_FWBOOTMGR BCD L"\\Objects\\{a5a30fa2-3d06-4e9f-b5f4-a01df9d1fcba}"
#define BCD_BOOTMGR BCD L"\\Objects\\{9dea862c-5cdd-4e70-acc1-f32b344d4795}"
#define BCD_GLOBAL BCD L"\\Objects\\{7ea2e1ac-2e61-4728-aaa3-896d9d0a9f0e}"
#define BCD_LOADER_SETTINGS BCD L"\\Objects\\{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}"
#define BCD_RESUME_SETTINGS BCD L"\\Objects\\{1afa9c49-16ab-4a5c-901b-212802da9460}"
#define BCD_DBG_SETTINGS BCD L"\\Objects\\{4636856e-540f-4170-a130-a84776f4c654}"
#define BCD_EMS_SETTINGS BCD L"\\Objects\\{0ce4991b-e6b3-4b16-b23c-5e0d9250e5d9}"
#define BCD_BADMEMORY BCD L"\\Objects\\{5189b25c-5558-4bf2-bca4-289b11bd29e2}"
#define BCD_HV_SETTINGS BCD L"\\Objects\\{7ff607e0-4395-11db-b0de-0800200c9a66}"
#define BCD_MEMDIAG BCD L"\\Objects\\{b2721d73-1db4-4c62-bf78-c548a880142d}"

static void bcd_element(PCWSTR obj, ULONG id, ULONGLONG value)
{
  WCHAR path[180];
  _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"%ls\\Elements\\%08x", obj, id);
  open_key(path);
  ULONG format = (id >> 24) & 0xFu;
  if (format == 6) {
    UCHAR flag = value ? 1 : 0;
    set(path, L"Element", REG_BINARY, &flag, sizeof(flag));
  }
  else {
    set(path, L"Element", REG_BINARY, &value, sizeof(value));
  }
}

static void bcd_element_sz(PCWSTR obj, ULONG id, PCWSTR text)
{
  WCHAR path[180];
  _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"%ls\\Elements\\%08x", obj, id);
  open_key(path);
  set_sz(path, L"Element", REG_SZ, text);
}

static void bcd_element_multi_list(PCWSTR obj, ULONG id, const PCWSTR *items,
                                   ULONG count)
{
  WCHAR path[180];
  _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"%ls\\Elements\\%08x", obj, id);
  open_key(path);
  WCHAR multi[256] = {};
  ULONG at = 0;
  for (ULONG i = 0; i < count; i++) {
    ULONG chars = (ULONG)wcslen(items[i]);
    if (at + chars + 2 > RTL_NUMBER_OF(multi))
      return;
    memcpy(multi + at, items[i], chars * sizeof(WCHAR));
    at += chars + 1;
  }
  multi[at++] = 0;
  set(path, L"Element", REG_MULTI_SZ, multi, at * sizeof(WCHAR));
}

static void bcd_element_multi(PCWSTR obj, ULONG id, PCWSTR text)
{
  bcd_element_multi_list(obj, id, &text, 1);
}

static void bcd_object(PCWSTR obj, ULONG type)
{
  WCHAR desc[180], elems[180];
  open_key(obj);
  _snwprintf(desc, RTL_NUMBER_OF(desc) - 1, L"%ls\\Description", obj);
  set_dword(desc, L"Type", type);
  _snwprintf(elems, RTL_NUMBER_OF(elems) - 1, L"%ls\\Elements", obj);
  open_key(elems);
}

static void bcd_derive_guid(UCHAR out[16], const char *tag, UCHAR index)
{
  MimeHashCtx ctx;
  UCHAR digest[32];
  mime_sha256.init(&ctx);
  mime_sha256.update(&ctx, tag, strlen(tag));
  mime_sha256.update(&ctx, &HalBootInfo->install_filetime,
                     sizeof(HalBootInfo->install_filetime));
  mime_sha256.update(&ctx, &HalBootInfo->volume_serial,
                     sizeof(HalBootInfo->volume_serial));
  mime_sha256.update(&ctx, HalBootInfo->user_sid,
                     sizeof(HalBootInfo->user_sid));
  mime_sha256.update(&ctx, &index, sizeof(index));
  mime_sha256.final(&ctx, digest);
  memcpy(out, digest, 16);
  out[6] = (UCHAR)((out[6] & 0x0Fu) | 0x40u);
  out[8] = (UCHAR)((out[8] & 0x3Fu) | 0x80u);
}

static void bcd_element_device(PCWSTR obj, ULONG id, const UCHAR disk_guid[16],
                               const UCHAR part_guid[16])
{
  WCHAR path[180];
  _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"%ls\\Elements\\%08x", obj, id);
  open_key(path);
  UCHAR dev[88] = {};
  ULONG dev_type = 6u;
  ULONG dev_size = 72u;
  memcpy(dev + 16, &dev_type, sizeof(dev_type));
  memcpy(dev + 24, &dev_size, sizeof(dev_size));
  memcpy(dev + 32, part_guid, 16);
  memcpy(dev + 56, disk_guid, 16);
  set(path, L"Element", REG_BINARY, dev, sizeof(dev));
}

static void boot_configuration(void)
{
  set_sz(CONTROL, L"SystemBootDevice", REG_SZ,
         L"multi(0)disk(0)rdisk(0)partition(4)");
  set_sz(CONTROL, L"FirmwareBootDevice", REG_SZ,
         L"multi(0)disk(0)rdisk(0)partition(2)");
  set_sz(CONTROL, L"OsBootstatPath", REG_SZ,
         L"\\Device\\HarddiskVolume2\\EFI\\Microsoft\\Boot\\BOOTSTAT.DAT");

  open_key(BCD);
  set_sz(BCD L"\\Description", L"KeyName", REG_SZ, L"BCD00000000");
  set_dword(BCD L"\\Description", L"System", 1);
  set_dword(BCD L"\\Description", L"TreatAsSystem", 1);
  open_key(BCD L"\\Objects");

  GUID boot_id;
  KiBootIdentifier(&boot_id);
  WCHAR current_guid[48], current_obj[160];
  _snwprintf(current_guid, RTL_NUMBER_OF(current_guid) - 1,
             L"{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
             boot_id.Data1, boot_id.Data2, boot_id.Data3, boot_id.Data4[0],
             boot_id.Data4[1], boot_id.Data4[2], boot_id.Data4[3],
             boot_id.Data4[4], boot_id.Data4[5], boot_id.Data4[6],
             boot_id.Data4[7]);
  current_guid[RTL_NUMBER_OF(current_guid) - 1] = 0;
  _snwprintf(current_obj, RTL_NUMBER_OF(current_obj) - 1, BCD L"\\Objects\\%ls",
             current_guid);
  current_obj[RTL_NUMBER_OF(current_obj) - 1] = 0;

  UCHAR resume_raw[16];
  GUID resume_id;
  bcd_derive_guid(resume_raw, "WinBcdResume", 1);
  memcpy(&resume_id, resume_raw, sizeof(resume_id));
  WCHAR resume_guid[48], resume_obj[160];
  _snwprintf(resume_guid, RTL_NUMBER_OF(resume_guid) - 1,
             L"{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
             resume_id.Data1, resume_id.Data2, resume_id.Data3,
             resume_id.Data4[0], resume_id.Data4[1], resume_id.Data4[2],
             resume_id.Data4[3], resume_id.Data4[4], resume_id.Data4[5],
             resume_id.Data4[6], resume_id.Data4[7]);
  resume_guid[RTL_NUMBER_OF(resume_guid) - 1] = 0;
  _snwprintf(resume_obj, RTL_NUMBER_OF(resume_obj) - 1, BCD L"\\Objects\\%ls",
             resume_guid);
  resume_obj[RTL_NUMBER_OF(resume_obj) - 1] = 0;

  bcd_object(BCD_FWBOOTMGR, 0x10100001u);
  bcd_object(BCD_BOOTMGR, 0x10100002u);
  bcd_object(BCD_GLOBAL, 0x20100000u);
  bcd_object(BCD_LOADER_SETTINGS, 0x20200003u);
  bcd_object(BCD_RESUME_SETTINGS, 0x20200004u);
  bcd_object(BCD_DBG_SETTINGS, 0x20100000u);
  bcd_object(BCD_EMS_SETTINGS, 0x20100000u);
  bcd_object(BCD_BADMEMORY, 0x20100000u);
  bcd_object(BCD_HV_SETTINGS, 0x20200003u);
  bcd_object(BCD_MEMDIAG, 0x10200005u);
  bcd_object(resume_obj, 0x10200004u);
  bcd_object(current_obj, 0x10200003u);

  static const struct {
    ULONG Id;
    ULONGLONG Value;
  } library_flags[] = {
    {0x1600000B, 0},
    {0x16000010, 0},
    {0x16000020, 0},
    {0x16000048, 0},
    {0x16000049, 0},
    {0x1600007E, 0},
  };
  PCWSTR lib_targets[3] = {BCD_BOOTMGR, BCD_GLOBAL, current_obj};
  for (ULONG t = 0; t < RTL_NUMBER_OF(lib_targets); t++) {
    for (ULONG i = 0; i < RTL_NUMBER_OF(library_flags); i++) {
      bcd_element(lib_targets[t], library_flags[i].Id, library_flags[i].Value);
    }
  }
  bcd_element(BCD_EMS_SETTINGS, 0x16000022u, 0);

  ULONG hv_launch = HalBootInfo->vbs_enabled ? 1u : 0u;
  struct {
    ULONG Id;
    ULONGLONG Value;
  } loader_flags[] = {
    {0x25000020, 0},
    {0x250000C2, 1},
    {0x250000E0, 0},
    {0x250000F0, hv_launch},
    {0x25000142, hv_launch},
    {0x26000090, 0},
    {0x260000A0, 0},
    {0x260000B0, 0},
    {0x260000F2, 0},
  };
  PCWSTR loader_targets[2] = {BCD_LOADER_SETTINGS, current_obj};
  for (ULONG t = 0; t < RTL_NUMBER_OF(loader_targets); t++) {
    for (ULONG i = 0; i < RTL_NUMBER_OF(loader_flags); i++) {
      bcd_element(loader_targets[t], loader_flags[i].Id,
                  loader_flags[i].Value);
    }
  }

  UCHAR disk_guid[16], esp_guid[16], os_guid[16];
  MimeGptDiskGuid(&HalBootInfo->drive, disk_guid);
  MimeGptPartGuid(&HalBootInfo->drive, 2, esp_guid);
  MimeGptPartGuid(&HalBootInfo->drive, 4, os_guid);

  bcd_element_multi(BCD_FWBOOTMGR, 0x24000001u,
                    L"{9dea862c-5cdd-4e70-acc1-f32b344d4795}");
  bcd_element(BCD_FWBOOTMGR, 0x25000004u, 0);

  bcd_element_device(BCD_BOOTMGR, 0x11000001u, disk_guid, esp_guid);
  bcd_element_sz(BCD_BOOTMGR, 0x12000004u, L"Windows Boot Manager");
  bcd_element_sz(BCD_BOOTMGR, 0x12000002u,
                 L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
  bcd_element_sz(BCD_BOOTMGR, 0x12000005u, L"en-US");
  bcd_element(BCD_BOOTMGR, 0x25000004u, 30);
  bcd_element_sz(BCD_BOOTMGR, 0x23000003u, current_guid);
  bcd_element_sz(BCD_BOOTMGR, 0x23000006u, resume_guid);
  bcd_element_multi(BCD_BOOTMGR, 0x24000001u, current_guid);
  bcd_element_multi(BCD_BOOTMGR, 0x24000010u,
                    L"{b2721d73-1db4-4c62-bf78-c548a880142d}");
  bcd_element_multi(BCD_BOOTMGR, 0x14000006u,
                    L"{7ea2e1ac-2e61-4728-aaa3-896d9d0a9f0e}");

  static const PCWSTR global_inherit[] = {
    L"{4636856e-540f-4170-a130-a84776f4c654}",
    L"{0ce4991b-e6b3-4b16-b23c-5e0d9250e5d9}",
    L"{5189b25c-5558-4bf2-bca4-289b11bd29e2}",
  };
  bcd_element_multi_list(BCD_GLOBAL, 0x14000006u, global_inherit,
                         RTL_NUMBER_OF(global_inherit));

  static const PCWSTR loader_inherit[] = {
    L"{7ea2e1ac-2e61-4728-aaa3-896d9d0a9f0e}",
    L"{7ff607e0-4395-11db-b0de-0800200c9a66}",
  };
  bcd_element_multi_list(BCD_LOADER_SETTINGS, 0x14000006u, loader_inherit,
                         RTL_NUMBER_OF(loader_inherit));
  bcd_element_multi(BCD_RESUME_SETTINGS, 0x14000006u,
                    L"{7ea2e1ac-2e61-4728-aaa3-896d9d0a9f0e}");

  bcd_element_device(BCD_MEMDIAG, 0x11000001u, disk_guid, esp_guid);
  bcd_element_sz(BCD_MEMDIAG, 0x12000002u,
                 L"\\EFI\\Microsoft\\Boot\\memtest.efi");
  bcd_element_sz(BCD_MEMDIAG, 0x12000004u, L"Windows Memory Diagnostic");
  bcd_element_sz(BCD_MEMDIAG, 0x12000005u, L"en-US");
  bcd_element_multi(BCD_MEMDIAG, 0x14000006u,
                    L"{7ea2e1ac-2e61-4728-aaa3-896d9d0a9f0e}");
  bcd_element(BCD_MEMDIAG, 0x1600000Bu, 1);

  bcd_element_device(resume_obj, 0x11000001u, disk_guid, os_guid);
  bcd_element_sz(resume_obj, 0x12000002u, L"\\Windows\\system32\\winresume.efi");
  bcd_element_sz(resume_obj, 0x12000004u, L"Windows Resume Application");
  bcd_element_sz(resume_obj, 0x12000005u, L"en-US");
  bcd_element_multi(resume_obj, 0x14000006u,
                    L"{1afa9c49-16ab-4a5c-901b-212802da9460}");
  bcd_element_device(resume_obj, 0x21000001u, disk_guid, os_guid);
  bcd_element_sz(resume_obj, 0x22000002u, L"\\hiberfil.sys");
  bcd_element(resume_obj, 0x25000008u, 1);

  bcd_element_device(current_obj, 0x11000001u, disk_guid, os_guid);
  bcd_element_device(current_obj, 0x21000001u, disk_guid, os_guid);
  bcd_element_multi(current_obj, 0x14000006u,
                    L"{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}");
  bcd_element_sz(current_obj, 0x12000004u, L"Windows 11");
  bcd_element_sz(current_obj, 0x12000005u, L"en-US");
  bcd_element_sz(current_obj, 0x12000002u, L"\\Windows\\system32\\winload.efi");
  bcd_element_sz(current_obj, 0x22000002u, L"\\Windows");
  bcd_element_sz(current_obj, 0x23000003u, resume_guid);
}

#define DISPLAY_DRIVER L"{4d36e968-e325-11ce-bfc1-08002be10318}\\0000"

#if !defined(__aarch64__)

static void gpu_hardware_id(const MimeBootGpu *gpu, PWCHAR out, ULONG count)
{
    memset(out, 0, count * sizeof(WCHAR));
    _snwprintf(out, count - 1, L"PCI\\VEN_%04X&DEV_%04X&SUBSYS_%08X&REV_%02X", gpu->vendor, gpu->device,
               gpu->subsystem, gpu->revision & 0xFF);
}

static void gpu_instance(const MimeBootGpu *gpu, PWCHAR out, ULONG count)
{
  WCHAR hardware[96], prefix[32] = {};
  gpu_hardware_id(gpu, hardware, RTL_NUMBER_OF(hardware));
  IopParentIdPrefix(L"ACPI\\PNP0A08\\0", 3, prefix, RTL_NUMBER_OF(prefix));
  memset(out, 0, count * sizeof(WCHAR));
  _snwprintf(
    out, count - 1, L"%ls\\%ls&%02X", hardware, prefix, gpu->slot & 0xFF);
}

typedef struct {
  PCWSTR service;
  PCWSTR section;
  PCWSTR icd;
  PCWSTR inf;
  PCWSTR image; /* the driver's file where its service has another name. */
} GPU_DRIVER;

static BOOLEAN intel_is_gen12_plus(const MimeBootGpu *gpu)
{
  ULONG hi = (gpu->device >> 8) & 0xFFu;
  switch (hi) {
  case 0x46:
  case 0x49:
  case 0x4C:
  case 0x4E:
  case 0x56:
  case 0x64:
  case 0x7D:
  case 0x9A:
  case 0xA7:
  case 0xB0:
  case 0xE2:
    return TRUE;
  default:
    break;
  }
  const char *s = gpu->name;
  for (ULONG i = 0; s[i]; i++) {
    if ((s[i] == 'X' || s[i] == 'x') && (s[i + 1] == 'e' || s[i + 1] == 'E')) {
      return TRUE;
    }
    if ((s[i] == 'A' || s[i] == 'a') && (s[i + 1] == 'r' || s[i + 1] == 'R') &&
        (s[i + 2] == 'c' || s[i + 2] == 'C')) {
      return TRUE;
    }
  }
  return FALSE;
}

static BOOLEAN gpu_is_bmc_vendor(ULONG vendor)
{
  return vendor == 0x1A03u || vendor == 0x102Bu || vendor == 0x1050u ||
         vendor == 0x126Fu || vendor == 0x19A2u;
}

static BOOLEAN gpu_is_virtual_vendor(ULONG vendor)
{
  return vendor == 0x1AF4u || vendor == 0x1B36u || vendor == 0x1234u ||
         vendor == 0x15ADu || vendor == 0x80EEu;
}

static BOOLEAN gpu_is_valid_wddm(const MimeBootGpu *gpu)
{
  if (!gpu || !gpu->vendor) {
    return FALSE;
  }
  if (gpu_is_bmc_vendor(gpu->vendor) || gpu_is_virtual_vendor(gpu->vendor)) {
    return FALSE;
  }
  if (!gpu->name[0] && !gpu->memory) {
    return FALSE;
  }
  return TRUE;
}

static ULONG canonical_gpu_order(ULONG order[MIME_BOOT_GPUS])
{
  ULONG n = HalBootInfo->gpu_count < MIME_BOOT_GPUS
    ? HalBootInfo->gpu_count
    : MIME_BOOT_GPUS;
  ULONG out = 0;
  for (ULONG i = 0; i < n; i++) {
    if (gpu_is_valid_wddm(&HalBootInfo->gpus[i]) &&
        !HalBootInfo->gpus[i].integrated) {
      order[out++] = i;
    }
  }
  for (ULONG i = 0; i < n; i++) {
    if (gpu_is_valid_wddm(&HalBootInfo->gpus[i]) &&
        HalBootInfo->gpus[i].integrated) {
      order[out++] = i;
    }
  }
  return out;
}

static ULONG canonical_gpu_index(const MimeBootGpu *gpu)
{
  ULONG order[MIME_BOOT_GPUS];
  ULONG n = canonical_gpu_order(order);
  ULONG raw = (ULONG)(gpu - HalBootInfo->gpus);
  for (ULONG c = 0; c < n; c++) {
    if (order[c] == raw)
      return c;
  }
  return raw;
}

static ULONG64 gpu_dedicated_memory(const MimeBootGpu *gpu)
{
  if (gpu->integrated) {
    return gpu->memory && gpu->memory <= (512ull << 20) ? gpu->memory
                                                        : (128ull << 20);
  }
  return gpu->memory;
}

static BOOLEAN amd_is_rdna3_plus(const MimeBootGpu *gpu)
{
  ULONG dev = gpu->device;
  if (dev >= 0x7440u && dev <= 0x75FFu) {
    return TRUE;
  }
  return dev == 0x15BFu || dev == 0x150Eu || dev == 0x1586u ||
         dev == 0x1900u || dev == 0x15C8u || dev == 0x1114u;
}

static BOOLEAN amd_is_rdna2(const MimeBootGpu *gpu)
{
  ULONG dev = gpu->device;
  if (dev >= 0x73A0u && dev <= 0x743Fu) {
    return TRUE;
  }
  return dev == 0x1681u || dev == 0x164Eu || dev == 0x164Du ||
         dev == 0x13C0u || dev == 0x163Fu || dev == 0x1435u ||
         dev == 0x1506u;
}

static BOOLEAN amd_is_rdna1(const MimeBootGpu *gpu)
{
  return gpu->device >= 0x7310u && gpu->device <= 0x736Fu;
}

static PCWSTR gpu_bios_string(const MimeBootGpu *gpu)
{
  ULONG dev = gpu->device;
  switch (gpu->vendor) {
  case 0x10DE:
    if (dev >= 0x2B00u) {
      return L"Version 98.02.2e.00.01";
    }
    if (dev >= 0x2600u) {
      return L"Version 95.02.3c.00.01";
    }
    if (dev >= 0x2200u) {
      return L"Version 94.02.42.00.01";
    }
    if (dev >= 0x1E00u) {
      return L"Version 90.04.23.00.01";
    }
    if (dev >= 0x1B00u) {
      return L"Version 86.04.50.00.01";
    }
    return L"Version 84.04.36.00.01";
  case 0x1002:
    if (dev >= 0x7500u && dev <= 0x75FFu) {
      return L"113-D8020100-100";
    }
    if (amd_is_rdna3_plus(gpu)) {
      return gpu->integrated ? L"113-PHXGENERIC-001" : L"113-D7020100-102";
    }
    if (amd_is_rdna2(gpu)) {
      return gpu->integrated ? L"113-REMBRANDT-001" : L"113-D4120100-100";
    }
    if (amd_is_rdna1(gpu)) {
      return L"113-D1820501-101";
    }
    return gpu->integrated ? L"113-RAVEN-114" : L"113-D0003400-100";
  case 0x8086: {
    ULONG hi = (dev >> 8) & 0xFFu;
    if (hi == 0x56u || hi == 0xE2u || hi == 0x64u || hi == 0x7Du ||
        hi == 0xB0u) {
      return L"Intel(R) Arc Video BIOS";
    }
    return L"Intel Video BIOS";
  }
  default:
    return L"Version 1.0";
  }
}

static PCWSTR gpu_dac_type(ULONG vendor)
{
  switch (vendor) {
  case 0x10DE:
    return L"Integrated RAMDAC";
  case 0x1002:
    return L"Internal DAC(400MHz)";
  case 0x8086:
    return L"Internal";
  default:
    return L"Internal";
  }
}

static PCWSTR gpu_chip_type(const MimeBootGpu *gpu, PCWSTR name)
{
  switch (gpu->vendor) {
  case 0x10DE:
    return name;
  case 0x1002:
    return L"AMD Radeon Graphics Processor";
  case 0x8086: {
    ULONG hi = (gpu->device >> 8) & 0xFFu;
    if (hi == 0x56u || hi == 0xE2u || hi == 0x64u || hi == 0x7Du ||
        hi == 0xB0u) {
      return L"Intel(R) Arc Graphics Family";
    }
    return intel_is_gen12_plus(gpu) ? L"Intel(R) Iris(R) Xe Graphics Family"
                                    : L"Intel(R) UHD Graphics Family";
  }
  default:
    return name;
  }
}

static ULONG gpu_umd_list(const MimeBootGpu *gpu, BOOLEAN wow64, WCHAR out[256])
{
  static const WCHAR nv64[] =
    L"nvldumdx.dll\0nvldumdx.dll\0nvldumdx.dll\0nvldumdx.dll\0";
  static const WCHAR nv32[] =
    L"nvldumd.dll\0nvldumd.dll\0nvldumd.dll\0nvldumd.dll\0";
  static const WCHAR amd_rdna3_64[] =
    L"amdxx64.dll\0amdxx64.dll\0amdxx64.dll\0amdxc64.dll\0";
  static const WCHAR amd_rdna3_32[] =
    L"amdxx32.dll\0amdxx32.dll\0amdxx32.dll\0amdxc32.dll\0";
  static const WCHAR amd64[] =
    L"aticfx64.dll\0aticfx64.dll\0aticfx64.dll\0amdxc64.dll\0";
  static const WCHAR amd32[] =
    L"aticfx32.dll\0aticfx32.dll\0aticfx32.dll\0amdxc32.dll\0";
  static const WCHAR int_xe64[] =
    L"igd10um64xe.DLL\0igd10um64xe.DLL\0igd12umd64.dll\0igd12umd64.dll\0";
  static const WCHAR int_xe32[] =
    L"igd10um32xe.DLL\0igd10um32xe.DLL\0igd12umd32.dll\0igd12umd32.dll\0";
  static const WCHAR int64[] =
    L"igdumdim64.dll\0igd10iumd64.dll\0igd10iumd64.dll\0igd12umd64.dll\0";
  static const WCHAR int32[] =
    L"igdumdim32.dll\0igd10iumd32.dll\0igd10iumd32.dll\0igd12umd32.dll\0";
  static const WCHAR qc64[] =
    L"<>\0qcdx11arm64xum.dll\0qcdx11arm64xum.dll\0qcdx12arm64xum.dll\0";
  static const WCHAR qc32[] =
    L"<>\0qcdx11x86um.dll\0qcdx11x86um.dll\0qcdx12x86um.dll\0";
  static const WCHAR warp[] =
    L"d3d10warp.dll\0d3d10warp.dll\0d3d10warp.dll\0d3d10warp.dll\0";
  const WCHAR *src = warp;
  ULONG bytes = sizeof(warp);
  if (gpu->vendor == 0x10DE) {
    src = wow64 ? nv32 : nv64;
    bytes = wow64 ? sizeof(nv32) : sizeof(nv64);
  }
  else if (gpu->vendor == 0x1002) {
    if (amd_is_rdna3_plus(gpu)) {
      src = wow64 ? amd_rdna3_32 : amd_rdna3_64;
      bytes = wow64 ? sizeof(amd_rdna3_32) : sizeof(amd_rdna3_64);
    }
    else {
      src = wow64 ? amd32 : amd64;
      bytes = wow64 ? sizeof(amd32) : sizeof(amd64);
    }
  }
  else if (gpu->vendor == 0x8086) {
    if (intel_is_gen12_plus(gpu)) {
      src = wow64 ? int_xe32 : int_xe64;
      bytes = wow64 ? sizeof(int_xe32) : sizeof(int_xe64);
    }
    else {
      src = wow64 ? int32 : int64;
      bytes = wow64 ? sizeof(int32) : sizeof(int64);
    }
  }
  else if (gpu->vendor == 0x5143) {
    src = wow64 ? qc32 : qc64;
    bytes = wow64 ? sizeof(qc32) : sizeof(qc64);
  }
  memcpy(out, src, bytes);
  return bytes;
}

static GPU_DRIVER gpu_driver(const MimeBootGpu *gpu)
{
  ULONG dev = gpu->device;
  switch (gpu->vendor) {
  case 0x10DE: {
    PCWSTR sec = L"Section016";
    if (dev >= 0x2B00u) {
      sec = L"Section098";
    }
    else if (dev >= 0x2600u) {
      sec = L"Section076";
    }
    else if (dev >= 0x2200u) {
      sec = L"Section048";
    }
    else if (dev >= 0x1E00u) {
      sec = L"Section032";
    }
    return (GPU_DRIVER){L"nvlddmkm", sec, L"nv-vk", nullptr};
  }
  case 0x1002: {
    PCWSTR sec = L"ati2mtag_Polaris10";
    if (dev >= 0x7500u && dev <= 0x75FFu) {
      sec = L"ati2mtag_Navi48";
    }
    else if (amd_is_rdna3_plus(gpu)) {
      sec = L"ati2mtag_R7000";
    }
    else if (amd_is_rdna2(gpu)) {
      sec = L"ati2mtag_R6000";
    }
    else if (amd_is_rdna1(gpu)) {
      sec = L"ati2mtag_R5000";
    }
    else if (gpu->integrated) {
      sec = L"ati2mtag_Vega10";
    }
    return (GPU_DRIVER){L"amdkmdag", sec, L"amd-vulkan", nullptr};
  }
  case 0x8086: {
    ULONG hi = (dev >> 8) & 0xFFu;
    PCWSTR sec = L"iCFL_w10_DS";
    if (hi == 0x56u) {
      sec = L"iDG2_w10_DS";
    }
    else if (hi == 0xE2u) {
      sec = L"iBMG_w10_DS";
    }
    else if (hi == 0xB0u) {
      sec = L"iPTL_w10_DS";
    }
    else if (hi == 0x64u) {
      sec = L"iLNL_w10_DS";
    }
    else if (hi == 0x7Du) {
      sec = L"iMTL_w10_DS";
    }
    else if (intel_is_gen12_plus(gpu)) {
      sec = L"iADLP_w10_DS";
    }
    return (GPU_DRIVER){
      intel_is_gen12_plus(gpu) ? L"igdkmdn64" : L"igdkmd64",
      sec, L"igvk", nullptr,
    };
  }
  case 0x5143:
    return (GPU_DRIVER){
      L"QCDX", L"QCDX_Inst", nullptr, nullptr, L"qcdxkm8380",
    };
  default:
    return (GPU_DRIVER){L"BasicDisplay", L"MSBDA", nullptr, L"display.inf"};
  }
}
#endif

#define SERVICES L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Services\\"
#define ENUM L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\"
#define DISPLAY_CLASS_KEY CONTROL L"\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}"
#define MONITOR_CLASS_KEY CONTROL L"\\Class\\{4d36e96e-e325-11ce-bfc1-08002be10318}"
#define BASIC_DISPLAY_INSTANCE L"ROOT\\BasicDisplay\\0000"
#define set_multi(path, name, text) set(path, name, REG_MULTI_SZ, text, sizeof(text))
#define WARP_DRIVER_VERSION (MimeDefaultWarpVersion())

static void derive_braced_guid(const char *tag, UCHAR index, WCHAR out[40])
{
  static const WCHAR hex[] = L"0123456789abcdef";
  UCHAR g[16];
  bcd_derive_guid(g, tag, index);
  ULONG pos = 0;
  out[pos++] = L'{';
  for (ULONG i = 0; i < 16 && pos + 2 < 39; i++) {
    if (i == 4 || i == 6 || i == 8 || i == 10) {
      out[pos++] = L'-';
    }
    out[pos++] = hex[g[i] >> 4];
    out[pos++] = hex[g[i] & 0xFu];
  }
  out[pos++] = L'}';
  out[pos] = 0;
}

static PCWSTR video_id_str(ULONG slot)
{
  static WCHAR ids[MIME_BOOT_GPUS + 2][40];
  if (slot >= RTL_NUMBER_OF(ids)) {
    slot = 0;
  }
  if (!ids[slot][0]) {
    derive_braced_guid("WinVideoId", (UCHAR)slot, ids[slot]);
  }
  return ids[slot];
}

static ULONG boot_luid_base(void)
{
  ULONG64 mix = 0xCBF29CE484222325ull;
  if (HalBootInfo) {
    mix ^= HalBootInfo->boot_counter ^ HalBootInfo->boot_filetime ^
      HalBootInfo->install_filetime;
    for (ULONG i = 0; i < HalBootInfo->gpu_count && i < MIME_BOOT_GPUS; i++) {
      mix ^= ((ULONG64)HalBootInfo->gpus[i].vendor << 32) |
        HalBootInfo->gpus[i].device;
      mix = (mix * 0x9E3779B97F4A7C15ull) ^ HalBootInfo->gpus[i].slot;
    }
  }
  mix ^= mix >> 33;
  mix *= 0xFF51AFD7ED558CCDull;
  mix ^= mix >> 33;
  return (((ULONG)mix & 0x000EFF00u) + 0x00010000u) |
    ((ULONG)(mix >> 16) & 0xF0u);
}

static BOOLEAN display_basic(void)
{
#if defined(__aarch64__)
  return TRUE;
#else
  ULONG order[MIME_BOOT_GPUS];
  return canonical_gpu_order(order) == 0;
#endif
}

/*
 * a monitor that tells nothing of itself, as the one of the reference machine's vga device: windows names it
 * Default_Monitor and it has no edid. the basic display has that one.
 */
static BOOLEAN display_plain_monitor(void)
{
    return display_basic();
}

#if !defined(__aarch64__)
/* the host gpu a function of the bus is, nullptr for any other function and behind the basic display adapter. */
static const MimeBootGpu *pci_gpu(const IOP_PCI_DEVICE *d)
{
  for (ULONG i = 0; !display_basic() && i < HalBootInfo->gpu_count &&
       i < MIME_BOOT_GPUS; i++) {
    const MimeBootGpu *gpu = &HalBootInfo->gpus[i];
    if (!gpu_is_valid_wddm(gpu)) {
      continue;
    }
    if (gpu->bus == d->Bus && (gpu->slot & 0xFF) == d->Devfn &&
        gpu->vendor == d->Vendor && gpu->device == d->Device) {
      return gpu;
    }
  }
  return nullptr;
}

static const IOP_PCI_DEVICE *pci_basic_display(void)
{
  const IOP_PCI_DEVICE *list;
  ULONG count = IopPciDevices(&list);
  const IOP_PCI_DEVICE *fallback = nullptr;
  for (ULONG i = 0; display_basic() && i < count; i++) {
    if (list[i].Class == 0x03 && list[i].Subclass <= 0x01) {
      if (!gpu_is_bmc_vendor(list[i].Vendor)) {
        return &list[i];
      }
      if (!fallback) {
        fallback = &list[i];
      }
    }
  }
  return fallback;
}

#endif

/* a host whose pci has no vga controller keeps the vga device of the reference machine. */
static PCWSTR basic_display_instance(void)
{
#if !defined(__aarch64__)
    const IOP_PCI_DEVICE *d = pci_basic_display();
    if (d)
        return d->Instance;
#endif
    return BASIC_DISPLAY_INSTANCE;
}

/* the driver key of a device, in its class key and in its video key: what its inf left there. */
static void driver_key(PCWSTR key, PCWSTR desc, PCWSTR provider, PCWSTR date, ULONG64 date_data, PCWSTR version,
                       PCWSTR inf, PCWSTR section, PCWSTR matching, ULONG score)
{
    set_sz(key, L"DriverDesc", REG_SZ, desc);
    set_sz(key, L"ProviderName", REG_SZ, provider);
    set(key, L"DriverDateData", REG_BINARY, &date_data, sizeof(date_data));
    set_sz(key, L"DriverDate", REG_SZ, date);
    set_sz(key, L"DriverVersion", REG_SZ, version);
    set_sz(key, L"InfPath", REG_SZ, inf);
    set_sz(key, L"InfSection", REG_SZ, section);
    set_sz(key, L"MatchingDeviceId", REG_SZ, matching);
    if (score)
        set_dword(key, L"FeatureScore", score);
}

/* the Video key of a video id, which names the service and the driver key of the adapter. */
static void video_key(PCWSTR id, PCWSTR service, PCWSTR desc, ULONG score, PCWSTR driver)
{
    WCHAR path[200] = CONTROL L"\\Video\\";
    wcscat(path, id);
    wcscat(path, L"\\Video");
    set_sz(path, L"Service", REG_SZ, service);
    set_sz(path, L"DeviceDesc", REG_SZ, desc);
    if (score)
        set_dword(path, L"FeatureScore", score);
    set_sz(path, L"Driver", REG_SZ, driver);
}

/*
 * the map of the video devices, in the order the reference machine holds it: the adapter of the display, the root
 * fallback driver, the remote desktop display, and an indirect display after them.
 */
static void video_device_map(ULONG gpu_count)
{
  static const PCWSTR map = L"\\REGISTRY\\MACHINE\\HARDWARE\\DEVICEMAP\\VIDEO";
  if (!gpu_count) {
    gpu_count = 1;
  }
  if (gpu_count > MIME_BOOT_GPUS) {
    gpu_count = MIME_BOOT_GPUS;
  }
  ULONG numbers[MIME_BOOT_GPUS + 1];
  for (ULONG g = 0; g < gpu_count; g++) {
    WCHAR dev[32] = {};
    WCHAR target[180] = {};
    _snwprintf(dev, RTL_NUMBER_OF(dev) - 1, L"\\Device\\Video%u", g);
    _snwprintf(
      target, RTL_NUMBER_OF(target) - 1,
      L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\"
      L"Video\\%ls\\0000",
      video_id_str(g));
    set_sz(map, dev, REG_SZ, target);
    numbers[g] = g;
  }
  numbers[gpu_count] = gpu_count;
  WCHAR basic_dev[32] = {};
  _snwprintf(
    basic_dev, RTL_NUMBER_OF(basic_dev) - 1, L"\\Device\\Video%u", gpu_count);
  set_sz(
    map, basic_dev, REG_SZ,
    L"\\REGISTRY\\MACHINE\\SYSTEM\\ControlSet001\\Services\\BasicDisplay"
    L"\\Device0");
  set_dword(map, L"MaxObjectNumber", gpu_count);
  set(
    map, L"ObjectNumberList", REG_BINARY, numbers,
    (gpu_count + 1) * sizeof(ULONG));
  set_sz(
    map, L"\\Device\\Disc", REG_SZ,
    L"\\REGISTRY\\Machine\\System\\CurrentControlSet\\"
    L"Services\\TSDDD\\Device0");
}

/* a kernel driver's service key, with the devices it runs. */
static void driver_service(PCWSTR name, PCWSTR image, ULONG start, PCWSTR group, ULONG tag, PCWSTR first, PCWSTR second)
{
    WCHAR path[160] = SERVICES, sub[176];
    wcscat(path, name);
    set_sz(path, L"ImagePath", REG_EXPAND_SZ, image);
    set_dword(path, L"Type", 1);
    set_dword(path, L"Start", start);
    set_dword(path, L"ErrorControl", 0);
    if (group) {
        set_sz(path, L"Group", REG_SZ, group);
        set_dword(path, L"Tag", tag);
    }
    wcscpy(sub, path);
    wcscat(sub, L"\\Enum");
    ULONG count = (first ? 1 : 0) + (second ? 1 : 0);
    if (first)
        set_sz(sub, L"0", REG_SZ, first);
    if (second)
        set_sz(sub, L"1", REG_SZ, second);
    set_dword(sub, L"Count", count);
    set_dword(sub, L"NextInstance", count);
}

static void directx_adapter(
  PCWSTR id, PCWSTR desc, ULONG vendor, ULONG device, ULONG64 drv_ver,
  ULONG type, ULONG luid, ULONG64 dedicated_vram)
{
  WCHAR path[160] = L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\DirectX\\";
  wcscat(path, id);
  set_qword(path, L"DriverVersion", drv_ver);
  set_qword(path, L"UMDVersion", drv_ver);
  set_dword(path, L"AdapterType", type);
  set_dword(path, L"SchemaVersion", 2);
  set_sz(path, L"Description", REG_SZ, desc);
  set_qword(path, L"AdapterLuid", luid);
  set_dword(path, L"VendorId", vendor);
  set_dword(path, L"DeviceId", device);
  set_qword(path, L"DedicatedVideoMemory", dedicated_vram);
  set_qword(path, L"DedicatedSystemMemory", 0);
  ULONG64 phys_ram = HalBootInfo->phys_ram_size
    ? HalBootInfo->phys_ram_size
    : HalBootInfo->ram_size;
  set_qword(path, L"SharedSystemMemory", phys_ram / 2);
  set_dword(path, L"MaxD3D11FeatureLevel", 0xC100);
  set_dword(path, L"MaxD3D12FeatureLevel", 0xC100);
}

static void monitor_max_res(const UCHAR *edid, ULONG edid_size, ULONG width,
                            ULONG height, WCHAR out[24])
{
  if (edid && edid_size >= 128 && (edid[54] || edid[55])) {
    ULONG ew = (ULONG)edid[56] | (((ULONG)edid[58] & 0xF0u) << 4);
    ULONG eh = (ULONG)edid[59] | (((ULONG)edid[61] & 0xF0u) << 4);
    if (ew >= 640 && eh >= 480) {
      width = ew;
      height = eh;
    }
  }
  if (!width || !height) {
    width = HalBootInfo->display.width ? HalBootInfo->display.width : 1920;
    height = HalBootInfo->display.height ? HalBootInfo->display.height : 1080;
  }
  _snwprintf(out, 23, L"%u,%u", width, height);
  out[23] = 0;
}

static void monitor(PCWSTR number, PCWSTR instance, PCWSTR desc, PCWSTR section,
                    PCWSTR matching, PCWSTR hardware, ULONG hardware_size,
                    PCWSTR friendly, ULONG address, PCWSTR container,
                    PCWSTR parent, const UCHAR *edid, ULONG edid_size,
                    ULONG width, ULONG height)
{
    WCHAR key[200] = MONITOR_CLASS_KEY L"\\", driver[64] = L"{4d36e96e-e325-11ce-bfc1-08002be10318}\\", path[220] = ENUM;
    wcscat(key, number);
    wcscat(driver, number);
    WCHAR os_drv_ver[32] = {};
    _snwprintf(
      os_drv_ver, RTL_NUMBER_OF(os_drv_ver) - 1, L"%u.%u.%u.1",
      MIME_NT_MAJOR_VERSION, MIME_NT_MINOR_VERSION, MIME_NT_BUILD_NUMBER);
    driver_key(key, desc, L"Microsoft", L"6-21-2006", 0x01C694C5A38C8000,
               os_drv_ver, L"monitor.inf", section, matching, 0);
    WCHAR max_res[24] = {};
    monitor_max_res(edid, edid_size, width, height, max_res);
    set_sz(key, L"MaxResolution", REG_SZ, max_res);
    /* monitor.inf writes it as text for a plug and play monitor, and as a number for one that is not. */
    if (!wcscmp(section, L"PnPMonitor.Install"))
        set_sz(key, L"DPMS", REG_SZ, L"1");
    else
        set_dword(key, L"DPMS", 1);
    wcscat(key, L"\\MODES");
    open_key(key);
    MIME_DEVICE_PROPERTIES p = {desc, hardware, L"*PNP09FF\0", L"Monitor", L"{4d36e96e-e325-11ce-bfc1-08002be10318}",
                                L"(Standard monitor types)", L"monitor", nullptr, container, friendly};
    MimePnpAddDevice(instance, parent, &p);
    wcscat(path, instance);
    set(path, L"HardwareID", REG_MULTI_SZ, hardware, hardware_size);
    set_dword(path, L"Capabilities", 0xE4);
    set_dword(path, L"Address", address);
    set_dword(path, L"ConfigFlags", 0);
    set_sz(path, L"Driver", REG_SZ, driver);
    /* the monitor driver's list of its devices, in the order they came, which user32 names the monitors of a display by. */
    static ULONG monitors;
    WCHAR order[8] = {};
    _snwprintf(order, RTL_NUMBER_OF(order) - 1, L"%u", monitors++);
    set_sz(SERVICES L"monitor\\Enum", order, REG_SZ, instance);
    set_dword(SERVICES L"monitor\\Enum", L"Count", monitors);
    set_dword(SERVICES L"monitor\\Enum", L"NextInstance", monitors);
    /* where the monitor driver keeps what the monitor told of itself, which programs read to know the screen. */
    wcscat(path, L"\\Device Parameters");
    if (edid)
        set(path, L"EDID", REG_BINARY, edid, edid_size);
    else
        open_key(path);
    /* the framework's key of the monitor driver, empty on the reference machine. */
    wcscat(path, L"\\WDF");
    open_key(path);
}

static ULONG fnv1a_lower_n(const char *s, ULONG len)
{
  ULONG h = 0x811C9DC5u;
  for (ULONG i = 0; i < len; i++) {
    char c = s[i];
    if (c >= 'A' && c <= 'Z') {
      c = (char)(c - 'A' + 'a');
    }
    h ^= (UCHAR)c;
    h *= 0x01000193u;
  }
  return h;
}

static BOOLEAN is_connector_name(const USHORT *name)
{
  if (!name || !name[0]) {
    return TRUE;
  }
  char ascii[32] = {};
  ULONG n = 0;
  for (; n + 1 < sizeof(ascii) && name[n]; n++) {
    ascii[n] = (name[n] >= 0x20u && name[n] < 0x7Fu) ? (char)name[n] : ' ';
  }
  ascii[n] = 0;
  static const struct {
    UCHAR Len;
    UCHAR NeedDigit;
    ULONG Hash;
  } prefixes[] = {
    {3, 0, 0xAC29F8FCu}, {4, 0, 0x9F20979Bu}, {5, 0, 0xDE0F5FB6u},
    {4, 0, 0x14D6B87Du}, {4, 0, 0x163973B4u}, {5, 0, 0x4ED0B209u},
    {4, 0, 0x75BEEB92u}, {3, 0, 0xCCEA9C39u}, {7, 0, 0x2CD42DF1u},
    {8, 0, 0x7C35988Fu}, {7, 0, 0x5D967EBCu}, {9, 0, 0x4323FFF7u},
    {11, 0, 0xD76BA256u}, {9, 0, 0x2FF38FB4u}, {6, 0, 0xF77F5D89u},
    {3, 0, 0xE026FC46u}, {4, 0, 0xFF186F57u}, {7, 0, 0x9B759FB9u},
    {4, 0, 0xADA7AFDBu}, {4, 0, 0xD7A78767u}, {3, 0, 0xF025E6DAu},
    {3, 0, 0x62023742u}, {4, 0, 0x8827595Fu},
    {2, 1, 0x491CB0B9u}, {3, 1, 0x7A74F6F4u}, {4, 1, 0x89A34B1Fu},
    {2, 1, 0x6347BAAEu},
  };
  for (ULONG i = 0; i < RTL_NUMBER_OF(prefixes); i++) {
    ULONG len = prefixes[i].Len;
    if (n < len) {
      continue;
    }
    if (prefixes[i].NeedDigit &&
        (n <= len || ascii[len] < '0' || ascii[len] > '9')) {
      continue;
    }
    if (fnv1a_lower_n(ascii, len) == prefixes[i].Hash) {
      return TRUE;
    }
  }
  return FALSE;
}

typedef struct MonitorBlanking {
  ULONG hblank, hfront, hsync;
  ULONG vblank, vfront, vsync;
  UCHAR sync;
} MonitorBlanking;

static MonitorBlanking monitor_blanking(ULONG width, ULONG height, ULONG hz,
                                        BOOLEAN alternate)
{
  /* televisions and most displays announce the cta-861 timings at 60 Hz. */
  if (hz == 60 && width == 1920 && height == 1080) {
    return (MonitorBlanking){280, 88, 44, 45, 4, 5, 0x1E};
  }
  if (hz == 60 && width == 3840 && height == 2160 && alternate) {
    return (MonitorBlanking){560, 176, 88, 90, 8, 10, 0x1E};
  }
  ULONG line_ns = (1000000000 / hz - 460000) / height;
  ULONG vblank = 460000 / line_ns + 1;
  /* reduced blanking v2 grows the front porch, which has 6 bits here. */
  if (alternate && vblank <= 14 + 63) {
    if (vblank < 15) {
      vblank = 15;
    }
    return (MonitorBlanking){80, 8, 32, vblank, vblank - 14, 8, 0x1A};
  }
  ULONG vsync = width * 3 == height * 4 ? 4
              : width * 10 == height * 16 ? 6
              : 5;
  if (vblank < 3 + vsync + 6) {
    vblank = 3 + vsync + 6;
  }
  return (MonitorBlanking){160, 48, 32, vblank, 3, vsync, 0x1A};
}

static void monitor_edid(ULONG index, ULONG width, ULONG height, ULONG hz,
                         ULONG width_mm, ULONG height_mm, const USHORT *name,
                         UCHAR edid[128])
{
  static const UCHAR head[] = {
    0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00,
    0x00, 0x00,
    0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0x01, 0x22,
    0x01, 0x04,
    0xA5,
    0x00, 0x00,
    0x78,
    0x06,
    0xEE, 0x91, 0xA3, 0x54, 0x4C, 0x99, 0x26, 0x0F, 0x50, 0x54,
    0x00, 0x00, 0x00,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
  };
  /* a model of each maker with 1080, 1440 and 2160 lines. */
  static const struct {
    char id[4];
    char models[3][14];
  } vendors[] = {
    {"DEL", {"DELL P2419H", "DELL S2721DGF", "DELL U2720Q"}},
    {"SAM", {"S24F350", "LC27G5xT", "U28E590"}},
    {"GSM", {"LG FULL HD", "LG ULTRAGEAR", "LG HDR 4K"}},
    {"ACR", {"KG241Q", "XB271HU", "XB273K"}},
    {"AUS", {"ASUS VG249", "ASUS VG27A", "ASUS PA279"}},
    {"LEN", {"LEN T24i-10", "LEN P27h-20", "LEN P27u-10"}},
    {"BOE", {"NV156FHM-N61", "NE156QHM-NY1", "NE156QUM-N66"}},
    {"AUO", {"B156HAN08.0", "B156QAN02.0", "B156ZAN03.2"}},
    {"HPN", {"HP E243", "HP E27q G4", "HP Z27"}},
    {"BNQ", {"BenQ GL2480", "BenQ EX2780Q", "BenQ EL2870U"}},
    {"MSI", {"MSI G241", "MSI G273Q", "MSI MAG281URF"}},
    {"AOC", {"24G2W1G4", "Q27G2G4", "U2790B"}},
    {"PHL", {"PHL 243V7", "PHL 275E1", "PHL 276E8V"}},
    {"VSC", {"VG2455 SERIES", "VX2758 SERIES", "VP2768-4K"}},
  };
  memset(edid, 0, 128);
  memcpy(edid, head, sizeof(head));
  MimeHashCtx hctx;
  UCHAR digest[32] = {};
  mime_sha256.init(&hctx);
  mime_sha256.update(&hctx, "WinMonitorEdid", 14);
  mime_sha256.update(&hctx, HalBootInfo->system_uuid, 16);
  mime_sha256.update(&hctx, &index, sizeof(index));
  mime_sha256.final(&hctx, digest);
  ULONG vendor = digest[0] % RTL_NUMBER_OF(vendors);
  const char *ven = vendors[vendor].id;
  USHORT mfg = (USHORT)((((ULONG)(ven[0] - 'A' + 1) & 0x1Fu) << 10) |
                        (((ULONG)(ven[1] - 'A' + 1) & 0x1Fu) << 5) |
                        ((ULONG)(ven[2] - 'A' + 1) & 0x1Fu));
  edid[8] = (UCHAR)(mfg >> 8);
  edid[9] = (UCHAR)(mfg & 0xFFu);
  USHORT prod = (USHORT)((ULONG)digest[1] | ((ULONG)digest[2] << 8));
  if (!prod || prod == 0x09FFu) {
    prod = (USHORT)(0x4100u + (index & 0xFFu));
  }
  edid[10] = (UCHAR)(prod & 0xFFu);
  edid[11] = (UCHAR)(prod >> 8);
  ULONG serial = (ULONG)digest[4] | ((ULONG)digest[5] << 8) |
                 ((ULONG)digest[6] << 16) | ((ULONG)digest[7] << 24);
  if (!serial) {
    serial = 0x10000001u + index;
  }
  memcpy(edid + 12, &serial, sizeof(serial));
  edid[16] = (UCHAR)(1u + (digest[8] % 52u));
  edid[17] = (UCHAR)(30u + (digest[9] % 6u));
  edid[21] = (UCHAR)(width_mm / 10);
  edid[22] = (UCHAR)(height_mm / 10);
  if (!edid[21]) {
    edid[21] = 34;
  }
  if (!edid[22]) {
    edid[22] = 19;
  }
  if (!width || !height || width > 4095 || height > 4095) {
    width = 1920;
    height = 1080;
  }
  if (hz < 24 || hz > 500) {
    hz = 60;
  }
  MonitorBlanking b;
  ULONG clock;
  for (;;) {
    b = monitor_blanking(width, height, hz, digest[10] & 1);
    clock = (ULONG)((ULONG64)(width + b.hblank) * (height + b.vblank) * hz /
                    10000);
    if (clock <= 0xFFFF || hz == 60) {
      break;
    }
    hz = 60;
  }
  if (clock > 0xFFFF) {
    clock = 0xFFFF;
  }
  UCHAR *t = edid + 54;
  t[0] = (UCHAR)clock;
  t[1] = (UCHAR)(clock >> 8);
  t[2] = (UCHAR)width;
  t[3] = (UCHAR)b.hblank;
  t[4] = (UCHAR)((width >> 8) << 4 | b.hblank >> 8);
  t[5] = (UCHAR)height;
  t[6] = (UCHAR)b.vblank;
  t[7] = (UCHAR)((height >> 8) << 4 | b.vblank >> 8);
  t[8] = (UCHAR)b.hfront;
  t[9] = (UCHAR)b.hsync;
  t[10] = (UCHAR)((b.vfront & 15) << 4 | (b.vsync & 15));
  t[11] = (UCHAR)((b.hfront >> 8) << 6 | (b.hsync >> 8) << 4 |
                  (b.vfront >> 4) << 2 | b.vsync >> 4);
  t[12] = (UCHAR)width_mm;
  t[13] = (UCHAR)height_mm;
  t[14] = (UCHAR)((width_mm >> 8 & 15) << 4 | (height_mm >> 8 & 15));
  t[17] = b.sync;
  UCHAR *range = edid + 72;
  ULONG line_khz = clock * 10 / (width + b.hblank);
  range[3] = 0xFD;
  range[5] = 48;
  range[6] = (UCHAR)(hz > 255 ? 255 : hz);
  range[7] = 30;
  range[8] = (UCHAR)(line_khz + 1 > 255 ? 255 : line_khz + 1);
  range[9] = (UCHAR)(clock / 1000 + 1 > 255 ? 255 : clock / 1000 + 1);
  range[10] = 0x01;
  range[11] = 0x0A;
  memset(range + 12, 0x20, 6);
  UCHAR *label = edid + 90;
  label[3] = 0xFC;
  ULONG chars = 0;
  if (!is_connector_name(name)) {
    for (; chars < 13 && name && name[chars] >= 0x20 && name[chars] < 0x7F;
         chars++) {
      label[5 + chars] = (UCHAR)name[chars];
    }
  }
  if (!chars) {
    ULONG lines = width < height ? width : height;
    const char *model =
      vendors[vendor].models[lines <= 1200 ? 0 : lines <= 1600 ? 1 : 2];
    chars = (ULONG)strlen(model);
    memcpy(label + 5, model, chars);
  }
  if (chars < 13) {
    label[5 + chars] = 0x0A;
    memset(label + 6 + chars, 0x20, 12 - chars);
  }
  edid[108 + 3] = 0x10;
  UCHAR sum = 0;
  for (ULONG i = 0; i < 127; i++) {
    sum += edid[i];
  }
  edid[127] = (UCHAR)(0 - sum);
}

/*
 * the monitors of the host under the adapter that drives them, each with the instance user32 names it by and the
 * edid a real one leaves in its device key. returns how many there are.
 */
static void monitor_friendly(const UCHAR *edid, WCHAR out[32]);
static void monitor_name(const UCHAR *edid, WCHAR name[16]);

static void norm_connector_a(const char *in, char out[32])
{
  ULONG n = 0;
  for (ULONG i = 0; in[i] && n + 1 < 32; i++) {
    char c = in[i];
    if (c >= 'A' && c <= 'Z') {
      c = (char)(c - 'A' + 'a');
    }
    if (c == '-' || c == '_') {
      continue;
    }
    out[n++] = c;
  }
  out[n] = 0;
  if (!strncmp(out, "hdmia", 5)) {
    memmove(out + 4, out + 5, strlen(out + 5) + 1);
  }
  else if (!strncmp(out, "displayport", 11)) {
    out[0] = 'd';
    out[1] = 'p';
    memmove(out + 2, out + 11, strlen(out + 11) + 1);
  }
}

static const MimeBootEdid *find_monitor_edid(const MimeMonitor *m, ULONG index)
{
  ULONG count = HalBootInfo->monitor_edid_count;
  if (count > MIME_BOOT_EDIDS) {
    count = MIME_BOOT_EDIDS;
  }
  if (m && m->name[0]) {
    char mn[32] = {};
    for (ULONG i = 0; i < 31 && m->name[i]; i++) {
      mn[i] = (char)(m->name[i] & 0x7Fu);
    }
    char norm_m[32] = {};
    norm_connector_a(mn, norm_m);
    for (ULONG j = 0; j < count; j++) {
      const MimeBootEdid *e = &HalBootInfo->monitor_edids[j];
      if (!e->connector[0] || e->size < 128 || e->size > sizeof(e->data)) {
        continue;
      }
      char norm_e[32] = {};
      norm_connector_a(e->connector, norm_e);
      if (norm_m[0] && !strcmp(norm_m, norm_e)) {
        return e;
      }
    }
  }
  if (index < count && HalBootInfo->monitor_edids[index].size >= 128 &&
      HalBootInfo->monitor_edids[index].size <= MIME_EDID_MAX) {
    return &HalBootInfo->monitor_edids[index];
  }
  return nullptr;
}

static ULONG g_monitor_slot;

static ULONG host_monitors(PCWSTR parent, ULONG level, LONG target_raw_gpu,
                           BOOLEAN is_primary_gpu)
{
  WCHAR prefix[32];
  IopParentIdPrefix(parent, level, prefix, RTL_NUMBER_OF(prefix));
  ULONG count = 0;
  MimeMonitor *list = MmAllocateContiguousPages(4096);
  if (list) {
    ULONG64 value = 0;
    memset(list, 0, MIME_MAX_MONITORS * sizeof(MimeMonitor));
    if (HalMimeHypercall(
          MIME_HC_MONITORS, (ULONG64)MmGetPhysicalAddress(list).QuadPart,
          MIME_MAX_MONITORS, 0, 0, 0, 0, &value) == MIME_HC_STATUS_OK &&
        value <= MIME_MAX_MONITORS) {
      count = (ULONG)value;
    }
  }
  MimeMonitor only = {};
  if (!count) {
    only.rect.right = (int32_t)HalBootInfo->display.width;
    only.rect.bottom = (int32_t)HalBootInfo->display.height;
    only.refresh_hz = HalBootInfo->display.refresh_hz;
    count = 1;
  }
  ULONG attached = 0;
  for (ULONG i = 0; i < count; i++) {
    const MimeMonitor *m = list && !only.rect.right ? &list[i] : &only;
    if (target_raw_gpu >= 0) {
      if ((m->flags & MIME_MONITOR_HAS_GPU) &&
          m->gpu_index < HalBootInfo->gpu_count) {
        if ((LONG)m->gpu_index != target_raw_gpu) {
          continue;
        }
      }
      else if (!is_primary_gpu) {
        continue;
      }
    }
    ULONG slot = g_monitor_slot++;
    UCHAR edid[MIME_EDID_MAX] = {};
    ULONG edid_len = 128;
    WCHAR number[8] = {}, instance[64] = {};
    ULONG mw = (ULONG)(m->rect.right - m->rect.left);
    ULONG mh = (ULONG)(m->rect.bottom - m->rect.top);
    WCHAR container[40] = {};
    derive_braced_guid("WinMonitorContainer", (UCHAR)slot, container);
    _snwprintf(number, RTL_NUMBER_OF(number) - 1, L"%04u", slot);
    if (display_plain_monitor()) {
      _snwprintf(instance, RTL_NUMBER_OF(instance) - 1,
                 L"DISPLAY\\Default_Monitor\\%ls&UID%u", prefix, attached);
      monitor(number, instance, L"Generic Non-PnP Monitor",
              L"NonPnPMonitor.Install", L"MONITOR\\Default_Monitor",
              L"MONITOR\\Default_Monitor\0",
              sizeof(L"MONITOR\\Default_Monitor\0"), L"Generic Monitor",
              attached, container, parent, nullptr, 0, mw, mh);
      attached++;
      continue;
    }
    WCHAR name[16] = L"PNP09FF";
    WCHAR cls[26] = L"MONITOR\\PNP09FF";
    WCHAR friendly[32] = L"Generic PnP Monitor";
    const MimeBootEdid *host_edid = find_monitor_edid(m, i);
    if (host_edid) {
      edid_len = host_edid->size;
      memcpy(edid, host_edid->data, edid_len);
      monitor_name(edid, name);
      _snwprintf(cls, RTL_NUMBER_OF(cls) - 2, L"MONITOR\\%ls", name);
      monitor_friendly(edid, friendly);
      if (!friendly[0]) {
        memcpy(friendly, L"Generic PnP Monitor",
               sizeof(L"Generic PnP Monitor"));
      }
    }
    else if (HalBootInfo->monitor_edid_size >= 128 &&
             HalBootInfo->monitor_edid_size <= sizeof(edid) && i == 0) {
      edid_len = HalBootInfo->monitor_edid_size;
      memcpy(edid, HalBootInfo->monitor_edid, edid_len);
      monitor_name(edid, name);
      _snwprintf(cls, RTL_NUMBER_OF(cls) - 2, L"MONITOR\\%ls", name);
      monitor_friendly(edid, friendly);
      if (!friendly[0]) {
        memcpy(friendly, L"Generic PnP Monitor",
               sizeof(L"Generic PnP Monitor"));
      }
    }
    else {
      monitor_edid(slot, mw, mh, m->refresh_hz, m->width_mm, m->height_mm,
                   m->name, edid);
      monitor_name(edid, name);
      _snwprintf(cls, RTL_NUMBER_OF(cls) - 2, L"MONITOR\\%ls", name);
      monitor_friendly(edid, friendly);
      if (!friendly[0]) {
        memcpy(friendly, L"Generic PnP Monitor",
               sizeof(L"Generic PnP Monitor"));
      }
    }
    ULONG cls_len = (ULONG)wcslen(cls);
    cls[cls_len] = 0;
    cls[cls_len + 1] = 0;
    _snwprintf(instance, RTL_NUMBER_OF(instance) - 1,
               L"DISPLAY\\%ls\\%ls&UID%u", name, prefix, attached);
    monitor(number, instance, friendly, L"PnPMonitor.Install", L"*PNP09FF",
            cls, (cls_len + 2) * sizeof(WCHAR), friendly, attached, container,
            parent, edid, edid_len, mw, mh);
    attached++;
  }
  if (list) {
    MmFreeContiguousPages(list, 4096);
  }
  return attached;
}

/* the plug and play name of a monitor is its maker, three letters, then the product, as its edid spells them. */
static void monitor_name(const UCHAR *edid, WCHAR name[16])
{
    ULONG maker = (ULONG)edid[8] << 8 | edid[9];
    name[0] = (WCHAR)('A' + ((maker >> 10) & 0x1F) - 1);
    name[1] = (WCHAR)('A' + ((maker >> 5) & 0x1F) - 1);
    name[2] = (WCHAR)('A' + (maker & 0x1F) - 1);
    _snwprintf(name + 3, 12, L"%04X", (ULONG)(edid[10] | edid[11] << 8));
}

/* the description the panel wrote in its edid, the monitor's name in the device manager. */
static void monitor_friendly(const UCHAR *edid, WCHAR out[32])
{
  out[0] = 0;
  for (ULONG at = 0x36; at + 18 <= 0x7E; at += 18) {
    if (edid[at] || edid[at + 1] || edid[at + 2] || edid[at + 3] != 0xFC ||
        edid[at + 4]) {
      continue;
    }
    ULONG n = 0;
    for (; n < 13; n++) {
      UCHAR ch = edid[at + 5 + n];
      if (!ch || ch == 0x0A || ch == 0x0D) {
        break;
      }
      out[n] = ch;
    }
    while (n && (out[n - 1] == L' ' || out[n - 1] == L'\t')) {
      n--;
    }
    out[n] = 0;
    return;
  }
}

/* the two drivers windows always runs on the root bus, whatever drives the display: its fallback and warp's kernel half. */
static void root_display_drivers(void)
{
  PCWSTR root_vids[2] = {
    video_id_str(MIME_BOOT_GPUS),
    video_id_str(MIME_BOOT_GPUS + 1),
  };
    static const struct {
        PCWSTR instance, hardware, service, desc, mfg, driver;
        ULONG hardware_size;
    } roots[] = {
        {L"ROOT\\BasicDisplay\\0000", L"ROOT\\BasicDisplay\0", L"BasicDisplay",
         L"@basicdisplay.inf,%msbddfallbackname%;Microsoft Basic Display Driver",
         L"@basicdisplay.inf,%std%;(Standard display types)", L"{4d36e97d-e325-11ce-bfc1-08002be10318}\\0021",
         sizeof(L"ROOT\\BasicDisplay\0")},
        {L"ROOT\\BasicRender\\0000", L"ROOT\\BasicRender\0", L"BasicRender",
         L"@basicrender.inf,%basicrender%;Microsoft Basic Render Driver", L"@basicrender.inf,%ms%;Microsoft",
         L"{4d36e97d-e325-11ce-bfc1-08002be10318}\\0022",
         sizeof(L"ROOT\\BasicRender\0")},
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(roots); i++) {
        MIME_DEVICE_PROPERTIES p = {roots[i].desc, roots[i].hardware, nullptr, L"System",
                                    L"{4d36e97d-e325-11ce-bfc1-08002be10318}", roots[i].mfg, roots[i].service, nullptr,
                                    L"{00000000-0000-0000-FFFF-FFFFFFFFFFFF}", nullptr};
        MimePnpAddDevice(roots[i].instance, nullptr, &p);
        WCHAR path[200] = ENUM;
        wcscat(path, roots[i].instance);
        set(path, L"HardwareID", REG_MULTI_SZ, roots[i].hardware, roots[i].hardware_size);
        set_dword(path, L"ConfigFlags", 0);
        set_dword(path, L"DeviceReported", 1);
        set_dword(path, L"Capabilities", 0);
        set_sz(path, L"Driver", REG_SZ, roots[i].driver);
        wcscat(path, L"\\Device Parameters");
        set_sz(path, L"VideoID", REG_SZ, root_vids[i]);
    }
  driver_service(
    L"BasicDisplay", L"\\SystemRoot\\System32\\drivers\\BasicDisplay.sys",
    1, L"Video", 1, L"ROOT\\BasicDisplay\\0000",
    display_basic() ? basic_display_instance() : nullptr);
  set_multi(SERVICES L"BasicDisplay", L"Owners",
            L"display.inf\0basicdisplay.inf\0");
  set_dword(SERVICES L"BasicDisplay\\Parameters", L"SingleDeviceInstall", 1);
  driver_service(
    L"BasicRender", L"\\SystemRoot\\System32\\drivers\\BasicRender.sys",
    1, L"Video", 2, L"ROOT\\BasicRender\\0000", nullptr);
    set_multi(SERVICES L"BasicRender", L"Owners", L"basicrender.inf\0");
    set_dword(SERVICES L"BasicRender\\Parameters", L"SingleDeviceInstall", 1);
    driver_service(L"DXGKrnl", L"System32\\drivers\\dxgkrnl.sys", 0, L"Video Init", 1, nullptr, nullptr);
    set_sz(SERVICES L"DXGKrnl", L"DisplayName", REG_SZ, L"LDDM Graphics Subsystem");
    set_sz(SERVICES L"DXGKrnl", L"Description", REG_SZ,
           L"Controls the underlying video driver stacks to provide fully-featured display capabilities.");
    /* its devices are listed as the monitors come, see monitor(). */
    driver_service(L"monitor", L"\\SystemRoot\\System32\\drivers\\monitor.sys", 3, nullptr, 0, nullptr, nullptr);
    set_dword(SERVICES L"monitor", L"ErrorControl", 1);
    set_sz(SERVICES L"monitor", L"DisplayName", REG_SZ,
           L"@monitor.inf,%Monitor.SVCDESC%;Microsoft Monitor Class Function Driver Service");
    set_multi(SERVICES L"monitor", L"Owners", L"monitor.inf\0");
    /* the video key of the remote desktop display, the same id on every windows. */
    set_dword(CONTROL L"\\Video\\{DEB039CC-B704-4F53-B43E-9DD4432FA2E9}\\0000", L"TSCompatible", 1);
    static const PCWSTR graphics = CONTROL L"\\GraphicsDrivers";
    set_dword(graphics, L"PlatformSupportMiracast", 1);
    set_dword(graphics, L"DxgKrnlVersion", 0x11007);
    set_dword(graphics, L"MinDxgKrnlVersion", 0x5013);
    set_dword(CONTROL L"\\GraphicsDrivers\\DCI", L"Timeout", 7);
    static const PCWSTR display = DISPLAY_CLASS_KEY, monitors = MONITOR_CLASS_KEY;
    set_sz(display, L"Class", REG_SZ, L"Display");
    set_sz(display, L"ClassDesc", REG_SZ, L"@c_display.inf,%ClassDesc%;Display adapters");
    set_multi(display, L"IconPath", L"%SystemRoot%\\system32\\setupapi.dll,-1\0");
    set_sz(display, L"LowerLogoVersion", REG_SZ, L"6.0");
    set_sz(monitors, L"Class", REG_SZ, L"Monitor");
    set_sz(monitors, L"ClassDesc", REG_SZ, L"@c_monitor.inf,%ClassDesc%;Monitors");
    set_multi(monitors, L"IconPath", L"%SystemRoot%\\system32\\setupapi.dll,-35\0");
    set_sz(monitors, L"NoInstallClass", REG_SZ, L"1");
    set_sz(monitors, L"SilentInstall", REG_SZ, L"1");
    set_sz(monitors, L"Default Service", REG_SZ, L"monitor");
}

static void basic_display(void)
{
  PCWSTR vid = video_id_str(0);
  PCWSTR render_vid = video_id_str(MIME_BOOT_GPUS + 1);
  WCHAR video_sub[180] = {};
  _snwprintf(
    video_sub, RTL_NUMBER_OF(video_sub) - 1, CONTROL L"\\Video\\%ls\\0000",
    vid);
  PCWSTR keys[] = {DISPLAY_CLASS_KEY L"\\0000", video_sub};
  WCHAR os_drv_ver[32] = {};
  _snwprintf(
    os_drv_ver, RTL_NUMBER_OF(os_drv_ver) - 1, L"%u.%u.%u.1",
    MIME_NT_MAJOR_VERSION, MIME_NT_MINOR_VERSION, MIME_NT_BUILD_NUMBER);
  for (ULONG i = 0; i < RTL_NUMBER_OF(keys); i++) {
    driver_key(
      keys[i], L"Microsoft Basic Display Adapter", L"Microsoft", L"6-21-2006",
      0x01C694C5A38C8000, os_drv_ver, L"display.inf", L"MSBDA",
      L"PCI\\CC_0300", 0xFB);
    set_multi(keys[i], L"IncludedInfs", L"basicdisplay.inf\0");
    set_sz(keys[i], L"HardwareInformation.ChipType", REG_SZ, L"");
    set_sz(keys[i], L"HardwareInformation.DacType", REG_SZ, L"");
    set_sz(
      keys[i], L"HardwareInformation.AdapterString", REG_SZ,
      L"Microsoft Basic Display Adapter");
    set_sz(keys[i], L"HardwareInformation.BiosString", REG_SZ, L"");
    set_dword(keys[i], L"HardwareInformation.MemorySize", 0);
  }
  video_key(
    vid, L"BasicDisplay",
    L"@display.inf,%msbdaname%;Microsoft Basic Display Adapter", 0xFB,
    DISPLAY_DRIVER);
  static const PCWSTR service_video = SERVICES L"BasicDisplay\\Video";
  set_sz(service_video, L"Service", REG_SZ, L"BasicDisplay");
  set_sz(
    service_video, L"DeviceDesc", REG_SZ,
    L"@display.inf,%msbdaname%;Microsoft Basic Display Adapter");
  set_dword(service_video, L"FeatureScore", 0xFB);
  set_sz(service_video, L"VideoID", REG_SZ, vid);
  set_dword(
    CONTROL L"\\GraphicsDrivers\\BasicDisplay", L"BasicDisplayUserNotified", 1);
  video_device_map(1);
  ULONG luid_base = boot_luid_base();
  directx_adapter(
    vid, L"Microsoft Basic Display Adapter", 0x1414, 0x8C, WARP_DRIVER_VERSION,
    0x10A, luid_base + MIME_BOOT_GPUS + 1, 0);
  directx_adapter(
    render_vid, L"Microsoft Basic Render Driver", 0x1414, 0x8C,
    WARP_DRIVER_VERSION, 0x105, luid_base + MIME_BOOT_GPUS, 0);
}

/*
 * the display class key and the video key of the adapter, where its device key leads: the driver description and
 * the identifiers a device reader of the class finds. on x64 that is the host gpu dxgi lists first, and windows'
 * basic display adapter on a host without one.
 */
#if !defined(__aarch64__)
static void format_driver_date(ULONG64 filetime, WCHAR out[24],
                               ULONG64 *date_data)
{
  ULONG64 day_num = filetime / 864000000000ull;
  *date_data = day_num * 864000000000ull;
  LONG64 days = (LONG64)day_num - 134774 + 719468;
  LONG64 era = (days >= 0 ? days : days - 146096) / 146097;
  LONG64 doe = days - era * 146097;
  LONG64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  LONG64 y = yoe + era * 400;
  LONG64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  LONG64 mp = (5 * doy + 2) / 153;
  LONG64 d = doy - (153 * mp + 2) / 5 + 1;
  LONG64 m = mp + (mp < 10 ? 3 : -9);
  y += (m <= 2);
  _snwprintf(out, 23, L"%u-%u-%u", (ULONG)m, (ULONG)d, (ULONG)y);
}
#endif

static void display_adapter(void)
{
  root_display_drivers();
  if (display_basic()) {
    basic_display();
    return;
  }
#if !defined(__aarch64__)
  PCWSTR render_vid = video_id_str(MIME_BOOT_GPUS + 1);
  ULONG luid_base = boot_luid_base();
  ULONG64 drv_ft = HalBootInfo->install_filetime
    ? HalBootInfo->install_filetime
    : KeBootFiletime;
  WCHAR drv_date[24] = {};
  ULONG64 drv_date_data = 0;
  format_driver_date(drv_ft, drv_date, &drv_date_data);
  ULONG order[MIME_BOOT_GPUS];
  ULONG gpu_n = canonical_gpu_order(order);
  for (ULONG g = 0; g < gpu_n; g++) {
    const MimeBootGpu *gpu = &HalBootInfo->gpus[order[g]];
    ULONG64 ded_mem = gpu_dedicated_memory(gpu);
    ULONG mem32 = ded_mem >= 0x100000000ull ? 0xFFF00000u : (ULONG)ded_mem;
    PCWSTR vid = video_id_str(g);
    WCHAR video_sub[180] = {};
    _snwprintf(
      video_sub, RTL_NUMBER_OF(video_sub) - 1, CONTROL L"\\Video\\%ls\\0000",
      vid);
    WCHAR drv_ref[64] = {};
    _snwprintf(
      drv_ref, RTL_NUMBER_OF(drv_ref) - 1,
      L"{4d36e968-e325-11ce-bfc1-08002be10318}\\%04u", g);
    WCHAR name[128], version[48] = {}, hardware[96], ckey[180] = {};
    WCHAR inf[24] = {};
    USHORT parts[4];
    MimeGpuName(gpu->name, name, RTL_NUMBER_OF(name));
    if (!name[0]) {
      wcscpy(name, L"Display Adapter");
    }
    MimeGpuDriverVersion(gpu->vendor, gpu->driver_version, parts);
    _snwprintf(
      version, RTL_NUMBER_OF(version) - 1, L"%u.%u.%u.%u", parts[0], parts[1],
      parts[2], parts[3]);
    GPU_DRIVER driver = gpu_driver(gpu);
    if (driver.inf) {
      wcscpy(inf, driver.inf);
    }
    else {
      _snwprintf(inf, RTL_NUMBER_OF(inf) - 1, L"oem%u.inf", 4u + g);
    }
    gpu_hardware_id(gpu, hardware, RTL_NUMBER_OF(hardware));
    _snwprintf(ckey, RTL_NUMBER_OF(ckey) - 1, L"%ls\\%04u",
               DISPLAY_CLASS_KEY, g);
    ULONG64 ver64 = ((ULONG64)parts[0] << 48) | ((ULONG64)parts[1] << 32) |
      ((ULONG64)parts[2] << 16) | (ULONG64)parts[3];
    video_key(vid, driver.service, name, 0, drv_ref);
    directx_adapter(
      vid, name, gpu->vendor, gpu->device, ver64, 0x1, luid_base + g,
      ded_mem);
    if (wcscmp(driver.service, L"BasicDisplay") != 0) {
      WCHAR img[120] = {};
      _snwprintf(
        img, RTL_NUMBER_OF(img) - 1,
        L"\\SystemRoot\\System32\\drivers\\%ls.sys",
        driver.image ? driver.image : driver.service);
      driver_service(driver.service, img, 3, L"Video", 1, nullptr, nullptr);
    }
    WCHAR icd[64] = {}, icd_wow[64] = {};
    if (driver.icd) {
      _snwprintf(icd, RTL_NUMBER_OF(icd) - 2,
                 L"C:\\Windows\\System32\\%ls64.json", driver.icd);
      _snwprintf(icd_wow, RTL_NUMBER_OF(icd_wow) - 2,
                 L"C:\\Windows\\SysWOW64\\%ls32.json", driver.icd);
    }
    else {
      wcscpy(icd, L"C:\\Windows\\System32\\vulkan-icd.json");
      wcscpy(icd_wow, L"C:\\Windows\\SysWOW64\\vulkan-icd.json");
    }
    WCHAR umd64[256] = {}, umd32[256] = {};
    ULONG umd64_bytes = gpu_umd_list(gpu, FALSE, umd64);
    ULONG umd32_bytes = gpu_umd_list(gpu, TRUE, umd32);
    PCWSTR bios = gpu_bios_string(gpu);
    if (g == 0) {
      WCHAR lines[64] = {};
      _snwprintf(lines, RTL_NUMBER_OF(lines) - 2, L"%ls", bios);
      set(L"\\REGISTRY\\MACHINE\\HARDWARE\\DESCRIPTION\\System",
          L"VideoBiosVersion", REG_MULTI_SZ, lines,
          (ULONG)(wcslen(lines) + 2) * sizeof(WCHAR));
    }
    PCWSTR dac = gpu_dac_type(gpu->vendor);
    PCWSTR chip = gpu_chip_type(gpu, name);
    PCWSTR targets[2] = {ckey, video_sub};
    for (ULONG i = 0; i < 2; i++) {
      if (!targets[i] || !CmpOpenPath(targets[i], TRUE)) {
        continue;
      }
      set_sz(targets[i], L"DriverDesc", REG_SZ, name);
      set_sz(targets[i], L"ProviderName", REG_SZ,
             MimeGpuProvider(gpu->vendor));
      set_sz(targets[i], L"DriverVersion", REG_SZ, version);
      set_sz(targets[i], L"DriverDate", REG_SZ, drv_date);
      set(targets[i], L"DriverDateData", REG_BINARY, &drv_date_data,
          sizeof(drv_date_data));
      set_sz(targets[i], L"MatchingDeviceId", REG_SZ, hardware);
      set_sz(targets[i], L"InfPath", REG_SZ, inf);
      set_sz(targets[i], L"InfSection", REG_SZ, driver.section);
      set_qword(targets[i], L"HardwareInformation.qwMemorySize", ded_mem);
      set_dword(targets[i], L"HardwareInformation.MemorySize", mem32);
      set_sz(
        targets[i], L"HardwareInformation.AdapterString", REG_BINARY, name);
      set_sz(targets[i], L"HardwareInformation.BiosString", REG_BINARY, bios);
      set_sz(targets[i], L"HardwareInformation.DacType", REG_BINARY, dac);
      set_sz(targets[i], L"HardwareInformation.ChipType", REG_BINARY, chip);
      set(targets[i], L"UserModeDriverName", REG_MULTI_SZ, umd64, umd64_bytes);
      set(targets[i], L"UserModeDriverNameWow", REG_MULTI_SZ, umd32,
          umd32_bytes);
      set(targets[i], L"VulkanDriverName", REG_MULTI_SZ, icd,
          (ULONG)(wcslen(icd) + 2) * sizeof(WCHAR));
      set(targets[i], L"VulkanDriverNameWoW", REG_MULTI_SZ, icd_wow,
          (ULONG)(wcslen(icd_wow) + 2) * sizeof(WCHAR));
    }
    set_dword(
      L"\\REGISTRY\\MACHINE\\SOFTWARE\\Khronos\\Vulkan\\Drivers", icd, 0);
    set_dword(
      L"\\REGISTRY\\MACHINE\\SOFTWARE\\WOW6432Node\\Khronos\\Vulkan\\Drivers",
      icd_wow, 0);
  }
  video_device_map(gpu_n);
  directx_adapter(
    render_vid, L"Microsoft Basic Render Driver", 0x1414, 0x8C,
    WARP_DRIVER_VERSION, 0x105, luid_base + MIME_BOOT_GPUS, 0);
#endif
}

static void format_guid_lower(const UCHAR g[16], WCHAR out[40])
{
  static const WCHAR hex[] = L"0123456789abcdef";
  ULONG pos = 0;
  for (ULONG i = 0; i < 16 && pos + 2 < 40; i++) {
    if (i == 4 || i == 6 || i == 8 || i == 10)
      out[pos++] = L'-';
    out[pos++] = hex[g[i] >> 4];
    out[pos++] = hex[g[i] & 0xF];
  }
  out[pos] = 0;
}

static void format_guid_braced_upper(const UCHAR g[16], WCHAR out[44])
{
  static const WCHAR hex[] = L"0123456789ABCDEF";
  ULONG pos = 0;
  out[pos++] = L'{';
  for (ULONG i = 0; i < 16 && pos + 3 < 44; i++) {
    if (i == 4 || i == 6 || i == 8 || i == 10)
      out[pos++] = L'-';
    out[pos++] = hex[g[i] >> 4];
    out[pos++] = hex[g[i] & 0xF];
  }
  out[pos++] = L'}';
  out[pos] = 0;
}

static void machine_guid(void)
{
  static const WCHAR crypto_key[] =
      L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Cryptography";
  static const WCHAR wow_key[] =
      L"\\REGISTRY\\MACHINE\\SOFTWARE\\WOW6432Node\\Microsoft\\Cryptography";
  WCHAR smbios_text[40] = {};
  format_guid_lower(HalBootInfo->system_uuid, smbios_text);
  WCHAR text[40] = {};
  BOOLEAN keep = FALSE;
  CM_NODE *node = CmpOpenPath(crypto_key, FALSE);
  if (node && NT_SUCCESS(CmpLoadValues(node))) {
    CM_VALUE *v = CmpFindValue(node, L"MachineGuid", 11);
    if (v && v->Type == REG_SZ && v->DataLength >= 36 * sizeof(WCHAR) &&
        v->DataLength <= sizeof(text)) {
      memcpy(text, v->Data, v->DataLength);
      text[RTL_NUMBER_OF(text) - 1] = 0;
      if (wcslen(text) == 36 && _wcsicmp(text, smbios_text) != 0)
        keep = TRUE;
    }
  }
  if (!keep) {
    UCHAR guid[16];
    MimeHashCtx ctx;
    UCHAR digest[32];
    mime_sha256.init(&ctx);
    mime_sha256.update(&ctx, "WinMachineGuid", 14);
    mime_sha256.update(&ctx, HalBootInfo->system_uuid, 16);
    mime_sha256.update(&ctx, &HalBootInfo->install_filetime,
                       sizeof(HalBootInfo->install_filetime));
    mime_sha256.update(&ctx, &HalBootInfo->volume_serial,
                       sizeof(HalBootInfo->volume_serial));
    mime_sha256.update(&ctx, HalBootInfo->user_sid,
                       sizeof(HalBootInfo->user_sid));
    mime_sha256.final(&ctx, digest);
    memcpy(guid, digest, 16);
    guid[6] = (UCHAR)((guid[6] & 0x0Fu) | 0x40u);
    guid[8] = (UCHAR)((guid[8] & 0x3Fu) | 0x80u);
    if (memcmp(guid, HalBootInfo->system_uuid, 16) == 0)
      guid[0] ^= 0x5Au;
    format_guid_lower(guid, text);
  }
  set_sz(crypto_key, L"MachineGuid", REG_SZ, text);
  set_sz(wow_key, L"MachineGuid", REG_SZ, text);
}

/* in the proleptic Gregorian calendar. */
static ULONG year_of(ULONG64 filetime)
{
    LONG64 days = (LONG64)(filetime / 864000000000ull) - 134774 + 719468; /* days since 0000-03-01 */
    LONG64 era = days / 146097;
    LONG64 day_of_era = days - era * 146097;
    LONG64 year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    LONG64 day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    LONG64 month = (5 * day_of_year + 2) / 153;
    return (ULONG)(year_of_era + era * 400 + (month >= 10 ? 1 : 0));
}

/*
 * the machine's time zone, which setup asks for: the rules of the Windows zone the host is in, copied from the
 * template's zone key into the key the system reads.
 */
static void time_zone_for_year(ULONG year)
{
    if (!HalBootInfo->timezone_key[0])
        return;
    WCHAR key[64], path[220] = {};
    widen(key, RTL_NUMBER_OF(key), HalBootInfo->timezone_key);
    _snwprintf(path, RTL_NUMBER_OF(path) - 1, NT_CURRENT_VERSION L"\\Time Zones\\%ls", key);
    CM_NODE *zone = CmpOpenPath(path, FALSE);
    if (!zone || !NT_SUCCESS(CmpLoadValues(zone)))
        return;
    /*
     * the rules in force this year. for a zone that changed its rules, TZI holds the oldest ones, years with their
     * own rules are values of Dynamic DST, and the last of them applies to every later year.
     */
    CM_VALUE *tzi = CmpFindValue(zone, L"TZI", 3);
    CM_NODE *dynamic = CmpFindChild(zone, L"Dynamic DST", 11);
    if (dynamic && NT_SUCCESS(CmpLoadValues(dynamic))) {
        CM_VALUE *first = CmpFindValue(dynamic, L"FirstEntry", 10), *last = CmpFindValue(dynamic, L"LastEntry", 9);
        if (first && last && first->Type == REG_DWORD && last->Type == REG_DWORD && first->DataLength >= 4 &&
            last->DataLength >= 4) {
            ULONG low = *(ULONG *)first->Data, high = *(ULONG *)last->Data;
            year = year < low ? low : year > high ? high : year;
            WCHAR name[8] = {};
            _snwprintf(name, RTL_NUMBER_OF(name) - 1, L"%u", year);
            CM_VALUE *yearly = CmpFindValue(dynamic, name, (ULONG)wcslen(name));
            if (yearly && yearly->Type == REG_BINARY && yearly->DataLength >= 44)
                tzi = yearly;
        }
    }
    if (!tzi || tzi->DataLength < 44)
        return;
    static const PCWSTR info = L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\TimeZoneInformation";
    const LONG *rules = (const LONG *)tzi->Data;
    CM_VALUE *standard = CmpFindValue(zone, L"Std", 3), *daylight = CmpFindValue(zone, L"Dlt", 3);
    set_dword(info, L"Bias", (ULONG)rules[0]);
    set_dword(info, L"StandardBias", (ULONG)rules[1]);
    set_dword(info, L"DaylightBias", (ULONG)rules[2]);
    set(info, L"StandardStart", REG_BINARY, (const UCHAR *)tzi->Data + 12, 16);
    set(info, L"DaylightStart", REG_BINARY, (const UCHAR *)tzi->Data + 28, 16);
    if (standard && standard->Type == REG_SZ)
        set(info, L"StandardName", REG_SZ, standard->Data, standard->DataLength);
    if (daylight && daylight->Type == REG_SZ)
        set(info, L"DaylightName", REG_SZ, daylight->Data, daylight->DataLength);
    set_sz(info, L"TimeZoneKeyName", REG_SZ, key);
    set_dword(info, L"DynamicDaylightTimeDisabled", 0);
    /* the host's current offset, the zone bias plus its standard or daylight bias. ex/timezone.c keeps it up to date. */
    set_dword(info, L"ActiveTimeBias", (ULONG)HalBootInfo->timezone_bias);
}

static void time_zone(void)
{
    time_zone_for_year(year_of(KeBootFiletime));
}

/* a new year may have different rules: zones that changed theirs keep one set per year. */
void CmRefreshTimeZoneRules(ULONG year)
{
    ExAcquireFastMutex(&CmpLock);
    time_zone_for_year(year);
    ExReleaseFastMutex(&CmpLock);
}

/*
 * the installation language the host chose: system and user locale and their code pages. the language of the
 * installed system itself stays English.
 */
static void locale(PCWSTR sid)
{
    WCHAR text[16], name[40], hex8[16], path[160] = {};
    ULONG lcid = HalBootInfo->locale_lcid ? HalBootInfo->locale_lcid : 0x0409;
    widen(name, RTL_NUMBER_OF(name), HalBootInfo->locale_name[0] ? HalBootInfo->locale_name : "en-US");
    _snwprintf(text, RTL_NUMBER_OF(text) - 1, L"%04x", lcid & 0xFFFF);
    set_sz(CONTROL L"\\Nls\\Language", L"Default", REG_SZ, text);
    _snwprintf(text, RTL_NUMBER_OF(text) - 1, L"%u", HalBootInfo->ansi_code_page ? HalBootInfo->ansi_code_page : 1252);
    set_sz(CONTROL L"\\Nls\\CodePage", L"ACP", REG_SZ, text);
    _snwprintf(text, RTL_NUMBER_OF(text) - 1, L"%u", HalBootInfo->oem_code_page ? HalBootInfo->oem_code_page : 437);
    set_sz(CONTROL L"\\Nls\\CodePage", L"OEMCP", REG_SZ, text);
    _snwprintf(hex8, RTL_NUMBER_OF(hex8) - 1, L"%08x", lcid & 0xFFFF);
    set_sz(L"\\REGISTRY\\USER\\.DEFAULT\\Control Panel\\International", L"LocaleName", REG_SZ, name);
    set_sz(L"\\REGISTRY\\USER\\.DEFAULT\\Control Panel\\International", L"Locale", REG_SZ, hex8);
    _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"\\REGISTRY\\USER\\%ls\\Control Panel\\International", sid);
    set_sz(path, L"LocaleName", REG_SZ, name);
    set_sz(path, L"Locale", REG_SZ, hex8);
}

/* the processor variables the session manager writes at boot. */
static void processor_environment(void)
{
    WCHAR text[160] = {}, identifier[96] = {}, vendor[48];
    widen(vendor, RTL_NUMBER_OF(vendor), KiProcessorVendor());
    set_sz(ENVIRONMENT, L"PROCESSOR_ARCHITECTURE", REG_SZ, MIME_NATIVE_ARCHITECTURE_NAME);
    KiFormatProcessorIdentifier(identifier, RTL_NUMBER_OF(identifier) - 1);
    _snwprintf(text, RTL_NUMBER_OF(text) - 1, L"%ls, %ls", identifier, vendor);
    set_sz(ENVIRONMENT, L"PROCESSOR_IDENTIFIER", REG_SZ, text);
    memset(text, 0, sizeof(text));
    _snwprintf(text, RTL_NUMBER_OF(text) - 1, L"%u", KiProcessorLevel());
    set_sz(ENVIRONMENT, L"PROCESSOR_LEVEL", REG_SZ, text);
    memset(text, 0, sizeof(text));
    _snwprintf(text, RTL_NUMBER_OF(text) - 1, L"%04x", KiProcessorRevision());
    set_sz(ENVIRONMENT, L"PROCESSOR_REVISION", REG_SZ, text);
    memset(text, 0, sizeof(text));
    _snwprintf(text, RTL_NUMBER_OF(text) - 1, L"%u", HalBootInfo->cpu_count);
    set_sz(ENVIRONMENT, L"NUMBER_OF_PROCESSORS", REG_SZ, text);
}

static void trim_spaces(PWSTR s)
{
  SIZE_T n = wcslen(s);
  while (n && s[n - 1] == L' ')
    s[--n] = 0;
}

static void acpi_description(void)
{
  static const WCHAR root[] = L"\\REGISTRY\\MACHINE\\HARDWARE\\ACPI";
  CmpOpenPath(root, TRUE);
  for (ULONG i = 0; i < KiFirmwareAcpiCount(); i++) {
    ULONG signature_word, size;
    const UCHAR *data = KiFirmwareAcpi(i, &signature_word, &size);
    if (!data || size < 36 || signature_word == 0x53434146u)
      continue;
    char signature[5] = {};
    memcpy(signature, &signature_word, 4);
    if (!memcmp(signature, "FACP", 4))
      memcpy(signature, "FADT", 4);
    WCHAR wide_sig[5], oem[7], table_id[9];
    widen(wide_sig, RTL_NUMBER_OF(wide_sig), signature);
    widen(oem, RTL_NUMBER_OF(oem), (const char *)data + 10);
    widen(table_id, RTL_NUMBER_OF(table_id), (const char *)data + 16);
    trim_spaces(oem);
    trim_spaces(table_id);
    if (!oem[0])
      wcscpy(oem, L"OEMID");
    if (!table_id[0])
      wcscpy(table_id, L"TABLEID");
    ULONG oem_rev = 0;
    memcpy(&oem_rev, data + 24, sizeof(oem_rev));
    WCHAR path[200] = {};
    _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"%ls\\%ls\\%ls\\%ls\\%08x",
               root, wide_sig, oem, table_id, oem_rev);
    CM_NODE *node = CmpOpenPath(path, TRUE);
    if (!node)
      continue;
    CmpLoadValues(node);
    WCHAR val_name[12] = L"00000000";
    for (ULONG n = 0; n < 256; n++) {
      _snwprintf(val_name, RTL_NUMBER_OF(val_name) - 1, L"%08x", n);
      if (!CmpFindValue(node, val_name, 8))
        break;
    }
    set(path, val_name, REG_BINARY, data, size);
  }
}

#define SYSTEM_CLASS L"{4d36e97d-e325-11ce-bfc1-08002be10318}"
#define DISPLAY_CLASS L"{4d36e968-e325-11ce-bfc1-08002be10318}"
#define BATTERY_CLASS L"{72631e54-78a4-11d0-bcf7-00aa00b7b32a}"
#define KEYBOARD_CLASS L"{4d36e96b-e325-11ce-bfc1-08002be10318}"
#define MOUSE_CLASS L"{4d36e96f-e325-11ce-bfc1-08002be10318}"
#define USB_CLASS L"{36fc9e60-c465-11cf-8056-444553540000}"

static WCHAR g_hid_kbd_instance[128];
static WCHAR g_hid_mou_instance[128];

static ULONG pnp_uuid_hash(const char *tag, PCWSTR parent)
{
  ULONG64 h = 0xCBF29CE484222325ull;
  if (HalBootInfo) {
    for (ULONG i = 0; i < sizeof(HalBootInfo->system_uuid); i++) {
      h = (h ^ HalBootInfo->system_uuid[i]) * 0x100000001B3ull;
    }
  }
  for (const char *p = tag; p && *p; p++) {
    h = (h ^ (UCHAR)*p) * 0x100000001B3ull;
  }
  if (parent && parent[0]) {
    for (PCWSTR w = parent; *w; w++) {
      WCHAR c = (WCHAR)towupper(*w);
      h = (h ^ (UCHAR)(c & 0xFFu)) * 0x100000001B3ull;
      h = (h ^ (UCHAR)(c >> 8)) * 0x100000001B3ull;
    }
  }
  ULONG id = (ULONG)(h ^ (h >> 32));
  return id ? id : 0x10000001u;
}

static ULONG hid_instance_hash(USHORT vid, USHORT pid, BOOLEAN is_mouse)
{
  ULONG64 h = 0xCBF29CE484222325ull ^ HalBootInfo->install_filetime;
  for (ULONG i = 0; i < 16; i++) {
    h = (h ^ HalBootInfo->system_uuid[i]) * 0x100000001B3ull;
  }
  h = (h ^ vid) * 0x100000001B3ull;
  h = (h ^ pid) * 0x100000001B3ull;
  h = (h ^ (is_mouse ? 1u : 0u)) * 0x100000001B3ull;
  ULONG id = (ULONG)(h ^ (h >> 32));
  return id ? id : 0x10000001u;
}
static const GUID GUID_DEVINTERFACE_KEYBOARD = {0x884b96c3, 0x56ef, 0x11d1, {0xbc, 0x8c, 0x00, 0xa0, 0xc9, 0x14, 0x05, 0xdd}};
static const GUID GUID_DEVINTERFACE_MOUSE = {0x378de44c, 0x56ef, 0x11d1, {0xbc, 0x8c, 0x00, 0xa0, 0xc9, 0x14, 0x05, 0xdd}};
static const GUID GUID_DEVINTERFACE_HID = {0x4d1e55b2, 0xf16f, 0x11cf, {0x88, 0xcb, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};
/* the class a firmware tpm of a modern machine enrolls under, and the interface its driver publishes. */
#define SECURITY_DEVICES_CLASS L"{d94ee5d8-d189-4994-83d2-f68d7d41b0e6}"
static const GUID GUID_DEVINTERFACE_TPM = {0xd45b4e28, 0xb3f5, 0x4a1f, {0x8b, 0xc1, 0xe0, 0xc1, 0x4d, 0xb9, 0xe1, 0x2d}};
static const GUID GUID_BTHPORT_DEVICE_INTERFACE = {
  0x0850302Au, 0xB344u, 0x4FDAu,
  {0x9Bu, 0xE9u, 0x90u, 0x57u, 0x6Bu, 0x8Du, 0x46u, 0xF0u},
};

static void pnp(PCWSTR instance, PCWSTR parent, PCWSTR desc, PCWSTR hardware, PCWSTR klass, PCWSTR guid,
                PCWSTR manufacturer, PCWSTR service, PCWSTR location)
{
    MIME_DEVICE_PROPERTIES p = {desc, hardware, hardware, klass, guid, manufacturer, service, location, L"",
                                desc};
    MimePnpAddDevice(instance, parent, &p);
}

#if !defined(__aarch64__)
static struct {
  WCHAR Guid[48];
  ULONG Next;
} g_class_slots[16];
static ULONG g_class_slot_count;

static void bind_class_driver(PCWSTR enum_path, PCWSTR guid, PCWSTR desc,
                              PCWSTR provider)
{
  if (!guid || !guid[0] || wcslen(guid) >= 48)
    return;
  ULONG idx = 0;
  BOOLEAN found = FALSE;
  for (ULONG i = 0; i < g_class_slot_count; i++) {
    if (!_wcsicmp(g_class_slots[i].Guid, guid)) {
      idx = g_class_slots[i].Next++;
      found = TRUE;
      break;
    }
  }
  if (!found) {
    if (g_class_slot_count >= RTL_NUMBER_OF(g_class_slots))
      return;
    wcscpy(g_class_slots[g_class_slot_count].Guid, guid);
    g_class_slots[g_class_slot_count].Next = 1;
    g_class_slot_count++;
  }
  WCHAR drv[64] = {};
  _snwprintf(drv, RTL_NUMBER_OF(drv) - 1, L"%ls\\%04u", guid, idx);
  set_sz(enum_path, L"Driver", REG_SZ, drv);
  WCHAR cls[160] = {};
  _snwprintf(cls, RTL_NUMBER_OF(cls) - 1, CONTROL L"\\Class\\%ls", drv);
  open_key(cls);
  if (desc && desc[0])
    set_sz(cls, L"DriverDesc", REG_SZ, desc);
  if (provider && provider[0])
    set_sz(cls, L"ProviderName", REG_SZ, provider);
}

static void pci_device(const IOP_PCI_DEVICE *list, const IOP_PCI_DEVICE *d,
                       PCWSTR root)
{
  WCHAR location[64] = {}, name[128];
  _snwprintf(location, RTL_NUMBER_OF(location) - 1,
             L"PCI bus %u, device %u, function %u", d->Bus, d->Devfn >> 3,
             d->Devfn & 7);
  MIME_DEVICE_PROPERTIES p = {
    d->Desc,
    d->HardwareIds,
    d->CompatibleIds,
    d->ClassName,
    d->ClassGuid,
    d->Manufacturer,
    d->Service,
    location,
    L"{00000000-0000-0000-ffff-ffffffffffff}",
    nullptr,
  };
  const MimeBootGpu *gpu = pci_gpu(d);
  BOOLEAN basic = d == pci_basic_display();
  if (gpu) {
    MimeGpuName(gpu->name, name, RTL_NUMBER_OF(name));
    if (!name[0]) {
      wcscpy(name, L"Display Adapter");
    }
    p.DeviceDesc = p.FriendlyName = name;
    p.Manufacturer = MimeGpuProvider(gpu->vendor);
    p.Service = gpu_driver(gpu).service;
  }
  else if (basic) {
    p.DeviceDesc = L"Microsoft Basic Display Adapter";
    p.Manufacturer = L"(Standard display types)";
    p.Service = L"BasicDisplay";
  }
  if (gpu || basic) {
    p.Class = L"Display";
    p.ClassGuid = DISPLAY_CLASS;
  }
  MimePnpAddDevice(d->Instance,
                   d->Parent >= 0 ? list[d->Parent].Instance : root, &p);
  WCHAR path[240] = ENUM;
  wcscat(path, d->Instance);
  set_dword(path, L"Address", (ULONG)(d->Devfn >> 3) << 16 | (d->Devfn & 7));
  set_dword(path, L"Capabilities", 0);
  set_dword(path, L"ConfigFlags", p.ClassGuid ? 0 : 0x40);
  WCHAR intr[280] = {};
  _snwprintf(intr, RTL_NUMBER_OF(intr) - 1,
             L"%ls\\Device Parameters\\Interrupt Management", path);
  open_key(intr);
  if (gpu || basic) {
    ULONG idx = gpu ? canonical_gpu_index(gpu) : 0;
    WCHAR drv[64] = {};
    _snwprintf(drv, RTL_NUMBER_OF(drv) - 1, L"%ls\\%04u", DISPLAY_CLASS, idx);
    set_sz(path, L"Driver", REG_SZ, drv);
    WCHAR params[280] = {};
    _snwprintf(params, RTL_NUMBER_OF(params) - 1, L"%ls\\Device Parameters",
               path);
    set_sz(params, L"VideoID", REG_SZ, video_id_str(idx));
    if (basic) {
      host_monitors(d->Instance, d->Level, -1, TRUE);
    }
    else {
      LONG raw_idx = (LONG)(gpu - HalBootInfo->gpus);
      host_monitors(d->Instance, d->Level, raw_idx, idx == 0);
    }
    return;
  }
  if (p.Service && p.Service[0] && _wcsicmp(p.Service, L"pci") != 0 &&
      _wcsicmp(p.Service, L"BasicDisplay") != 0) {
    WCHAR spath[160] = SERVICES;
    wcscat(spath, p.Service);
    if (!CmpOpenPath(spath, FALSE)) {
      WCHAR img[120] = {};
      _snwprintf(
        img, RTL_NUMBER_OF(img) - 1, L"System32\\drivers\\%ls.sys", p.Service);
      ULONG start = (d->Class == 0x01) ? 0u : 3u;
      PCWSTR grp = (d->Class == 0x01) ? L"SCSI miniport"
        : (d->Class == 0x02) ? L"NDIS"
        : (d->Class == 0x04) ? L"AudioGroup"
                             : nullptr;
      driver_service(p.Service, img, start, grp, 1, nullptr, nullptr);
    }
  }
  if (p.ClassGuid && p.ClassGuid[0]) {
    bind_class_driver(path, p.ClassGuid, p.DeviceDesc, p.Manufacturer);
  }
}

static WCHAR g_usb_root_hub[160];

static void usb_root_hubs(const IOP_PCI_DEVICE *list, ULONG count)
{
  g_usb_root_hub[0] = 0;
  for (ULONG i = 0; i < count; i++) {
    const IOP_PCI_DEVICE *d = &list[i];
    if (d->Class != 0x0C || d->Subclass != 0x03 || d->Interface != 0x30) {
      continue;
    }
    WCHAR prefix[32] = {};
    IopParentIdPrefix(d->Instance, d->Level, prefix, RTL_NUMBER_OF(prefix));
    WCHAR instance[160] = {};
    _snwprintf(instance, RTL_NUMBER_OF(instance) - 1,
               L"USB\\ROOT_HUB30\\%ls&0", prefix);
    if (!g_usb_root_hub[0]) {
      wcscpy(g_usb_root_hub, instance);
    }
    WCHAR hwids[256] = {};
    ULONG at = 0;
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
                            L"USB\\ROOT_HUB30&VID%04X&PID%04X&REV%04X",
                            d->Vendor, d->Device, d->Revision) + 1;
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
                            L"USB\\ROOT_HUB30&VID%04X&PID%04X",
                            d->Vendor, d->Device) + 1;
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
                            L"USB\\ROOT_HUB30") + 1;
    hwids[at] = 0;
    MIME_DEVICE_PROPERTIES p = {
      L"USB Root Hub (USB 3.0)",
      hwids,
      nullptr,
      L"USB",
      USB_CLASS,
      L"(Standard USB HUBs)",
      L"USBHUB3",
      nullptr,
      L"{00000000-0000-0000-ffff-ffffffffffff}",
      nullptr,
    };
    MimePnpAddDevice(instance, d->Instance, &p);
    WCHAR path[240] = ENUM;
    wcscat(path, instance);
    set_dword(path, L"Capabilities", 0x80);
    set_dword(path, L"ConfigFlags", 0);
    bind_class_driver(path, USB_CLASS, p.DeviceDesc, p.Manufacturer);
  }
}

static BOOLEAN gpu_on_bus(const MimeBootGpu *gpu)
{
  const IOP_PCI_DEVICE *list;
  ULONG count = IopPciDevices(&list);
  for (ULONG i = 0; i < count; i++)
    if (pci_gpu(&list[i]) == gpu)
      return TRUE;
  return FALSE;
}
#endif

/* the host's gpus the bus does not have, when the host could not read its pci: under the root, where the host has them. */
static void host_gpus(PCWSTR root)
{
#if !defined(__aarch64__)
  if (display_basic())
    return;
  for (ULONG i = 0; i < HalBootInfo->gpu_count && i < MIME_BOOT_GPUS; i++) {
    const MimeBootGpu *gpu = &HalBootInfo->gpus[i];
    if (!gpu_is_valid_wddm(gpu) || gpu_on_bus(gpu)) {
      continue;
    }
    ULONG idx = canonical_gpu_index(gpu);
    WCHAR instance[160], hardware[100] = {}, name[128], location[64] = {};
    gpu_instance(gpu, instance, RTL_NUMBER_OF(instance));
    gpu_hardware_id(gpu, hardware, RTL_NUMBER_OF(hardware) - 1);
    MimeGpuName(gpu->name, name, RTL_NUMBER_OF(name));
    if (!name[0]) {
      wcscpy(name, L"Display Adapter");
    }
    _snwprintf(location, RTL_NUMBER_OF(location) - 1,
               L"PCI bus %u, device %u, function %u", gpu->bus,
               gpu->slot >> 3, gpu->slot & 7);
    pnp(instance, root, name, hardware, L"Display", DISPLAY_CLASS,
        MimeGpuProvider(gpu->vendor), gpu_driver(gpu).service, location);
    WCHAR path[220] = ENUM;
    wcscat(path, instance);
    WCHAR drv[64] = {};
    _snwprintf(drv, RTL_NUMBER_OF(drv) - 1, L"%ls\\%04u", DISPLAY_CLASS, idx);
    set_sz(path, L"Driver", REG_SZ, drv);
    WCHAR params[260] = {};
    _snwprintf(params, RTL_NUMBER_OF(params) - 1, L"%ls\\Device Parameters",
               path);
    set_sz(params, L"VideoID", REG_SZ, video_id_str(idx));
    host_monitors(instance, 4, (LONG)i, idx == 0);
  }
#endif
}

/*
 * the vga device of the reference machine under windows' basic display adapter, with the monitor it cannot identify,
 * for a host whose pci has no vga controller to drive.
 */
static void basic_display_devices(PCWSTR root)
{
#if !defined(__aarch64__)
    if (!display_basic() || pci_basic_display())
        return;
    static const WCHAR hardware[] = L"ROOT\\BasicDisplay\0";
    static const WCHAR compatible[] = L"ROOT\\BasicDisplay\0";
    MIME_DEVICE_PROPERTIES vga = {L"Microsoft Basic Display Adapter", hardware, compatible, L"Display", DISPLAY_CLASS,
                                  L"(Standard display types)", L"BasicDisplay", nullptr,
                                  L"{00000000-0000-0000-ffff-ffffffffffff}", nullptr};
    MimePnpAddDevice(BASIC_DISPLAY_INSTANCE, root, &vga);
    static const PCWSTR path = ENUM BASIC_DISPLAY_INSTANCE;
    set(path, L"HardwareID", REG_MULTI_SZ, hardware, sizeof(hardware));
    set(path, L"CompatibleIDs", REG_MULTI_SZ, compatible, sizeof(compatible));
    set_dword(path, L"Capabilities", 0);
    set_dword(path, L"ConfigFlags", 0);
    set_sz(path, L"Driver", REG_SZ, DISPLAY_DRIVER);
    set_sz(
      ENUM BASIC_DISPLAY_INSTANCE L"\\Device Parameters", L"VideoID", REG_SZ,
      video_id_str(0));
    host_monitors(BASIC_DISPLAY_INSTANCE, 4, -1, TRUE);
#endif
}

/*
 * the device tree as the firmware presents it: the pci root bridge, the functions of the pci, the battery and thermal
 * zone of a laptop. on x64 the functions are the host's, as the guest reads them from the bus; arm64 keeps those of
 * the reference machine. mime has no acpi or pci driver, so these are the enumeration a program reads; the drivers
 * of the devices themselves are win32k's or the host's own services.
 */
static void delete_key_tree(PCWSTR path)
{
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, path);
    OBJECT_ATTRIBUTES attr = {sizeof(attr), nullptr, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr};
    HANDLE key = nullptr;
    if (!NT_SUCCESS(ZwOpenKey(&key, 0x00020019u | DELETE, &attr)))
        return;
    UCHAR buf[512];
    ULONG result_len = 0;
    while (NT_SUCCESS(ZwEnumerateKey(key, 0, 0, buf, sizeof(buf), &result_len))) {
        ULONG name_len = 0;
        memcpy(&name_len, buf + 12, sizeof(name_len));
        ULONG chars = name_len / sizeof(WCHAR);
        WCHAR child[320];
        SIZE_T plen = wcslen(path);
        if (plen + 1 + chars >= RTL_NUMBER_OF(child))
            break;
        memcpy(child, path, plen * sizeof(WCHAR));
        child[plen] = L'\\';
        memcpy(child + plen + 1, buf + 16, chars * sizeof(WCHAR));
        child[plen + 1 + chars] = 0;
        delete_key_tree(child);
    }
    ZwDeleteKey(key);
    ZwClose(key);
}

static USHORT tpm_be16(const UCHAR *p)
{
  return (USHORT)((ULONG)p[0] << 8 | p[1]);
}

static ULONG tpm_be32(const UCHAR *p)
{
  return (ULONG)p[0] << 24 | (ULONG)p[1] << 16 | (ULONG)p[2] << 8 | p[3];
}

static void tpm_put32(UCHAR *p, ULONG v)
{
  p[0] = (UCHAR)(v >> 24);
  p[1] = (UCHAR)(v >> 16);
  p[2] = (UCHAR)(v >> 8);
  p[3] = (UCHAR)v;
}

static BOOLEAN tpm_submit(ULONG64 in_page, ULONG64 out_page, const UCHAR *cmd,
                          ULONG cmd_len, UCHAR *resp, ULONG resp_cap,
                          ULONG *resp_len)
{
  memcpy(HalPhysmap(in_page), cmd, cmd_len);
  ULONG64 got = 0;
  ULONG64 hc = HalHypercall(MIME_HC_TPM, MIME_TPM_OP_SUBMIT, in_page, cmd_len,
                            out_page, resp_cap, 0, &got);
  if (hc != MIME_HC_STATUS_OK || got < 10 || got > resp_cap)
    return FALSE;
  memcpy(resp, HalPhysmap(out_page), (SIZE_T)got);
  *resp_len = (ULONG)got;
  return tpm_be32(resp + 6) == 0;
}

static BOOLEAN tpm_read_rsa_pub(ULONG64 in_page, ULONG64 out_page,
                                ULONG handle, UCHAR *blob, ULONG blob_cap,
                                ULONG *blob_len, UCHAR hash[32])
{
  UCHAR cmd[14] = {0x80, 0x01, 0, 0, 0, 14, 0, 0, 0x01, 0x73, 0, 0, 0, 0};
  tpm_put32(cmd + 10, handle);
  UCHAR resp[1024];
  ULONG got = 0;
  if (!tpm_submit(in_page, out_page, cmd, sizeof(cmd), resp, sizeof(resp),
                  &got))
    return FALSE;
  if (got < 12)
    return FALSE;
  ULONG pub_size = tpm_be16(resp + 10);
  if (pub_size < 16 || 12 + pub_size > got)
    return FALSE;
  const UCHAR *pub = resp + 12;
  if (tpm_be16(pub) != 0x0001)
    return FALSE;
  ULONG off = 8;
  ULONG policy_len = tpm_be16(pub + off);
  off += 2 + policy_len;
  if (off + 2 > pub_size)
    return FALSE;
  USHORT sym = tpm_be16(pub + off);
  off += (sym == 0x0010) ? 2 : 6;
  if (off + 2 > pub_size)
    return FALSE;
  USHORT scheme = tpm_be16(pub + off);
  off += (scheme == 0x0010 || scheme == 0x0015) ? 2 : 4;
  if (off + 8 > pub_size)
    return FALSE;
  ULONG key_bits = tpm_be16(pub + off);
  ULONG exp = tpm_be32(pub + off + 2);
  off += 6;
  if (!exp)
    exp = 65537;
  ULONG mod_len = tpm_be16(pub + off);
  off += 2;
  if (mod_len < 64 || mod_len > 512 || off + mod_len > pub_size)
    return FALSE;
  const UCHAR *mod = pub + off;
  UCHAR exp_be[4];
  tpm_put32(exp_be, exp);
  ULONG exp_start = 0;
  while (exp_start < 3 && exp_be[exp_start] == 0)
    exp_start++;
  ULONG exp_len = 4 - exp_start;
  ULONG total = 24 + exp_len + mod_len;
  if (total > blob_cap)
    return FALSE;
  ULONG hdr[6] = {
    0x31415352u,
    key_bits ? key_bits : mod_len * 8,
    exp_len,
    mod_len,
    0,
    0,
  };
  memcpy(blob, hdr, sizeof(hdr));
  memcpy(blob + 24, exp_be + exp_start, exp_len);
  memcpy(blob + 24 + exp_len, mod, mod_len);
  *blob_len = total;
  mime_hash(&mime_sha256, blob, total, hash);
  return TRUE;
}

static void tpm_populate_wmi(void)
{
  ULONG64 in_page = MmAllocatePage();
  ULONG64 out_page = MmAllocatePage();
  if (!in_page || !out_page) {
    if (in_page)
      MmFreePage(in_page);
    if (out_page)
      MmFreePage(out_page);
    return;
  }
  UCHAR ek_blob[600], ek_hash[32];
  ULONG ek_len = 0;
  BOOLEAN have_ek = tpm_read_rsa_pub(in_page, out_page, 0x81010001u, ek_blob,
                                     sizeof(ek_blob), &ek_len, ek_hash);
  if (have_ek) {
    set(SERVICES L"TPM\\WMI\\Endorsement", L"EKPub", REG_BINARY, ek_blob,
        ek_len);
    set_dword(SERVICES L"TPM\\WMI", L"TpmBackedDeviceID", 1);
  }
  UCHAR aik_blob[600], aik_hash[32];
  ULONG aik_len = 0;
  BOOLEAN have_aik = tpm_read_rsa_pub(in_page, out_page, 0x81000001u, aik_blob,
                                      sizeof(aik_blob), &aik_len, aik_hash);
  if (!have_aik) {
    have_aik = tpm_read_rsa_pub(in_page, out_page, 0x81000002u, aik_blob,
                                sizeof(aik_blob), &aik_len, aik_hash);
  }
  if (have_aik &&
      (!have_ek || aik_len != ek_len || memcmp(aik_blob, ek_blob, ek_len))) {
    set(SERVICES L"TPM\\WMI", L"WindowsAIKPub", REG_BINARY, aik_blob, aik_len);
    set(SERVICES L"TPM\\WMI", L"WindowsAIKHash", REG_BINARY, aik_hash,
        sizeof(aik_hash));
    set_dword(SERVICES L"TPM\\WMI", L"TpmBackedDeviceID", 1);
  }
  else {
    CM_NODE *wmi = CmpOpenPath(SERVICES L"TPM\\WMI", FALSE);
    if (wmi && NT_SUCCESS(CmpLoadValues(wmi))) {
      CM_VALUE *cur = CmpFindValue(wmi, L"WindowsAIKPub", 13);
      if (cur && have_ek && cur->DataLength == ek_len &&
          memcmp(cur->Data, ek_blob, ek_len) == 0) {
        CmpDeleteValue(wmi, L"WindowsAIKPub", 13);
        CmpDeleteValue(wmi, L"WindowsAIKHash", 14);
      }
    }
    if (!have_ek) {
      UCHAR cmd[22] = {
        0x80, 0x01, 0, 0, 0, 22, 0, 0, 0x01, 0x7A,
        0, 0, 0, 6, 0, 0, 0x01, 0x05, 0, 0, 0, 8,
      };
      UCHAR resp[256];
      ULONG got = 0;
      if (tpm_submit(in_page, out_page, cmd, sizeof(cmd), resp, sizeof(resp),
                     &got) && got >= 19)
        set_dword(SERVICES L"TPM\\WMI", L"TpmBackedDeviceID", 1);
    }
  }
  MmFreePage(in_page);
  MmFreePage(out_page);
}

static BOOLEAN hid_is_virtual_vid(USHORT vid)
{
  return vid == 0x0627u || vid == 0x1AF4u || vid == 0x80EEu ||
         vid == 0x15ADu || vid == 0x0E0Fu;
}

static BOOLEAN g_have_hidbth;
static BOOLEAN g_have_hidi2c;
static BOOLEAN g_have_i8042_kbd;
static BOOLEAN g_have_i8042_mou;
static BOOLEAN g_bth_present;
static MimeBluetoothInfo g_bth_info;
static WCHAR g_bth_radio_inst[128];

static USHORT bth_usb_vid_for_mfr(USHORT mfr)
{
  switch (mfr) {
  case 0x0002u:
    return 0x8087u;
  case 0x005Du:
    return 0x0BDAu;
  case 0x000Fu:
    return 0x0A5Cu;
  case 0x0046u:
    return 0x0E8Du;
  case 0x001Du:
    return 0x0CF3u;
  default:
    return 0x0A12u;
  }
}

static void ensure_bth_enumerator(PCWSTR parent, WCHAR bth_out[96])
{
  static BOOLEAN created;
  static WCHAR bth_inst[96];
  if (!created) {
    created = TRUE;
    PCWSTR bth_parent = g_bth_radio_inst[0] ? g_bth_radio_inst : parent;
    _snwprintf(
      bth_inst, RTL_NUMBER_OF(bth_inst) - 1, L"BTH\\MS_BTHBRB\\6&%08x&0&1",
      pnp_uuid_hash("BTH\\MS_BTHBRB", bth_parent));
    bth_inst[RTL_NUMBER_OF(bth_inst) - 1] = 0;
    static const WCHAR bth_hwids[] = L"BTH\\MS_BTHBRB\0";
    pnp(
      bth_inst, bth_parent, L"Microsoft Bluetooth Enumerator", bth_hwids,
      L"Bluetooth", L"{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}", L"Microsoft",
      L"BthEnum", L"");
    WCHAR bpath[240] = ENUM;
    wcscat(bpath, bth_inst);
    set_dword(bpath, L"Capabilities", 0x80u);
    set_dword(bpath, L"ConfigFlags", 0u);
  }
  wcscpy(bth_out, bth_inst);
}

static void bluetooth_init(PCWSTR usb_hub)
{
  g_bth_present = FALSE;
  g_bth_radio_inst[0] = 0;
  memset(&g_bth_info, 0, sizeof(g_bth_info));

  ULONG64 pa = MmAllocatePage();
  if (!pa) {
    return;
  }
  MimeBluetoothInfo *buf = HalPhysmap(pa);
  memset(buf, 0, sizeof(*buf));
  ULONG64 written = 0;
  ULONG64 rc = HalHypercall(
    MIME_HC_BLUETOOTH, pa, sizeof(*buf), 0, 0, 0, 0, &written);
  if (rc == MIME_HC_STATUS_OK &&
      written >= offsetof(MimeBluetoothInfo, devices) &&
      (buf->flags & MIME_BTH_RADIO_PRESENT)) {
    g_bth_info = *buf;
    g_bth_present = TRUE;
  }
  MmFreePage(pa);

  static const PCWSTR bth_params = SERVICES L"BTHPORT\\Parameters";
  if (!g_bth_present) {
    set_dword(bth_params, L"LocalRadioPresent", 0u);
    return;
  }

  g_have_hidbth = TRUE;
  USHORT rvid = bth_usb_vid_for_mfr(g_bth_info.manufacturer);
  USHORT rpid = g_bth_info.lmp_subversion ? g_bth_info.lmp_subversion : 0x0033u;
  ULONG64 raddr = g_bth_info.address & 0x0000FFFFFFFFFFFFull;
  _snwprintf(
    g_bth_radio_inst, RTL_NUMBER_OF(g_bth_radio_inst) - 1,
    L"USB\\VID_%04X&PID_%04X\\%012llX", rvid, rpid, raddr);
  g_bth_radio_inst[RTL_NUMBER_OF(g_bth_radio_inst) - 1] = 0;

  WCHAR rname[64] = {};
  if (g_bth_info.name[0]) {
    widen(rname, RTL_NUMBER_OF(rname), g_bth_info.name);
  }
  else {
    wcscpy(rname, L"Generic Bluetooth Adapter");
  }
  WCHAR rhwids[160] = {};
  ULONG rat = 0;
  rat += (ULONG)_snwprintf(
    rhwids + rat, RTL_NUMBER_OF(rhwids) - rat - 2,
    L"USB\\VID_%04X&PID_%04X&REV_0001", rvid, rpid) + 1;
  rat += (ULONG)_snwprintf(
    rhwids + rat, RTL_NUMBER_OF(rhwids) - rat - 2,
    L"USB\\VID_%04X&PID_%04X", rvid, rpid) + 1;
  rhwids[rat] = 0;
  pnp(
    g_bth_radio_inst, usb_hub, rname, rhwids, L"Bluetooth",
    L"{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}", L"Microsoft", L"BTHUSB",
    L"Port_#0003.Hub_#0001");
  WCHAR rpath[240] = ENUM;
  wcscat(rpath, g_bth_radio_inst);
  set_dword(rpath, L"Capabilities", 0x84u);
  set_dword(rpath, L"ConfigFlags", 0u);
  MimePnpAddInterface(
    g_bth_radio_inst, &GUID_BTHPORT_DEVICE_INTERFACE, L"\\Device\\BthPort0");

  WCHAR bth_bus[96] = {};
  ensure_bth_enumerator(usb_hub, bth_bus);

  set_dword(bth_params, L"LocalRadioPresent", 1u);
  set_dword(bth_params, L"LocalRadioFlags", g_bth_info.flags);
  set_qword(bth_params, L"LocalRadioAddress", raddr);
  set_dword(bth_params, L"LocalRadioClassOfDevice", g_bth_info.class_of_device);
  set_dword(bth_params, L"LocalRadioManufacturer", g_bth_info.manufacturer);
  set_dword(bth_params, L"LocalRadioLmpVersion", g_bth_info.lmp_version);
  set_dword(bth_params, L"LocalRadioLmpSubversion", g_bth_info.lmp_subversion);
  set_dword(bth_params, L"LocalRadioBtMajor", g_bth_info.bt_major);
  set_dword(bth_params, L"LocalRadioBtMinor", g_bth_info.bt_minor);
  set_sz(bth_params, L"LocalRadioName", REG_SZ, rname);

  ULONG dcnt = g_bth_info.device_count;
  if (dcnt > MIME_BTH_MAX_DEVICES) {
    dcnt = MIME_BTH_MAX_DEVICES;
  }
  for (ULONG i = 0; i < dcnt; i++) {
    const MimeBluetoothDevice *dev = &g_bth_info.devices[i];
    ULONG64 daddr = dev->address & 0x0000FFFFFFFFFFFFull;
    if (!daddr) {
      continue;
    }
    WCHAR dkey[180] = {};
    _snwprintf(
      dkey, RTL_NUMBER_OF(dkey) - 1, L"%ls\\Devices\\%012llX",
      bth_params, daddr);
    dkey[RTL_NUMBER_OF(dkey) - 1] = 0;
    set_qword(dkey, L"Address", daddr);
    set_dword(dkey, L"COD", dev->class_of_device);
    set_dword(dkey, L"Flags", dev->flags);
    set_dword(
      dkey, L"Connected", (dev->flags & MIME_BTH_DEV_CONNECTED) ? 1u : 0u);
    set_dword(
      dkey, L"Remembered", (dev->flags & MIME_BTH_DEV_REMEMBERED) ? 1u : 0u);
    set_dword(
      dkey, L"Authenticated",
      (dev->flags & MIME_BTH_DEV_AUTHENTICATED) ? 1u : 0u);
    set_dword(dkey, L"VID", dev->vendor_id);
    set_dword(dkey, L"PID", dev->product_id);
    WCHAR dname[64] = {};
    if (dev->name[0]) {
      widen(dname, RTL_NUMBER_OF(dname), dev->name);
      set(
        dkey, L"Name", REG_BINARY, dev->name, (ULONG)strlen(dev->name) + 1u);
    }
    else {
      wcscpy(dname, L"Bluetooth Device");
    }
    set_sz(dkey, L"FriendlyName", REG_SZ, dname);

    WCHAR pinst[128] = {};
    _snwprintf(
      pinst, RTL_NUMBER_OF(pinst) - 1,
      L"BTHENUM\\DEV_%012llX\\7&%08x&0&%012llX_C00000000",
      daddr, (ULONG)(raddr ^ daddr), daddr);
    WCHAR phwids[128] = {};
    ULONG pat = (ULONG)_snwprintf(
      phwids, RTL_NUMBER_OF(phwids) - 2, L"BTHENUM\\DEV_%012llX", daddr) + 1;
    phwids[pat] = 0;
    pnp(
      pinst, bth_bus, dname, phwids, L"Bluetooth",
      L"{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}", L"Microsoft", L"", L"");
  }
}

static ULONG64 bth_find_paired_addr(USHORT vid, USHORT pid, const char *serial)
{
  if (serial && serial[0]) {
    ULONG64 parsed = 0;
    ULONG hex_cnt = 0;
    for (ULONG i = 0; serial[i]; i++) {
      char c = serial[i];
      if (c == ':' || c == '-') {
        continue;
      }
      ULONG v = 0;
      if (c >= '0' && c <= '9') {
        v = (ULONG)(c - '0');
      }
      else if (c >= 'a' && c <= 'f') {
        v = (ULONG)(c - 'a' + 10);
      }
      else if (c >= 'A' && c <= 'F') {
        v = (ULONG)(c - 'A' + 10);
      }
      else {
        hex_cnt = 0;
        break;
      }
      parsed = (parsed << 4) | v;
      hex_cnt++;
    }
    if (hex_cnt == 12 && parsed) {
      return parsed & 0x0000FFFFFFFFFFFFull;
    }
  }
  if (g_bth_present && vid && pid) {
    ULONG dcnt = g_bth_info.device_count;
    if (dcnt > MIME_BTH_MAX_DEVICES) {
      dcnt = MIME_BTH_MAX_DEVICES;
    }
    for (ULONG i = 0; i < dcnt; i++) {
      if (g_bth_info.devices[i].vendor_id == vid &&
          g_bth_info.devices[i].product_id == pid &&
          g_bth_info.devices[i].address) {
        return g_bth_info.devices[i].address & 0x0000FFFFFFFFFFFFull;
      }
    }
  }
  return 0;
}

static void hid_sanitize_serial(const char *src, WCHAR out[32])
{
  ULONG n = 0;
  for (ULONG i = 0; src && src[i] && n + 1 < 32; i++) {
    char c = src[i];
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
        (c >= 'a' && c <= 'z') || c == '_' || c == '-') {
      out[n++] = (WCHAR)(UCHAR)c;
    }
  }
  out[n] = 0;
}

static void hid_input_register(
  const MimeBootHid *hid, BOOLEAN is_mouse, ULONG slot_idx,
  PCWSTR acpi_root, PCWSTR usb_hub, BOOLEAN bind_iface, WCHAR inst_out[128])
{
  BOOLEAN virt = hid->bus == 0x06u || hid_is_virtual_vid(hid->vendor_id) ||
                 (bind_iface && hid->bus == MIME_HID_BUS_I8042);
  BOOLEAN is_bth = !virt && hid->bus == MIME_HID_BUS_BLUETOOTH;
  BOOLEAN is_i2c = !virt && hid->bus == MIME_HID_BUS_I2C;
  BOOLEAN is_i8042 = !virt && hid->bus == MIME_HID_BUS_I8042;
  BOOLEAN is_touchpad = !virt && (hid->flags & MIME_HID_FLAG_TOUCHPAD) != 0;
  USHORT vid = (!virt && hid->vendor_id) ? hid->vendor_id : 0x045Eu;
  USHORT pid = (!virt && hid->product_id)
    ? hid->product_id
    : (is_mouse ? 0x00CBu : 0x0750u);
  ULONG id = hid_instance_hash(vid, pid, is_mouse) ^ (slot_idx * 0x9E3779B9u);

  if (is_i8042) {
    if (is_mouse) {
      g_have_i8042_mou = TRUE;
    }
    else {
      g_have_i8042_kbd = TRUE;
    }
    WCHAR desc[64] = {};
    if (hid->name[0]) {
      widen(desc, RTL_NUMBER_OF(desc), hid->name);
    }
    else {
      wcscpy(
        desc,
        is_mouse ? L"PS/2 Compatible Mouse" : L"Standard PS/2 Keyboard");
    }
    PCWSTR inst = is_mouse ? L"ACPI\\PNP0F13\\0" : L"ACPI\\PNP0303\\0";
    PCWSTR hwids = is_mouse ? L"ACPI\\PNP0F13\0*PNP0F13\0"
                            : L"ACPI\\PNP0303\0*PNP0303\0";
    PCWSTR klass = is_mouse ? L"Mouse" : L"Keyboard";
    PCWSTR guid = is_mouse ? MOUSE_CLASS : KEYBOARD_CLASS;
    PCWSTR mfg = is_mouse ? L"(Standard mouse types)" : L"(Standard keyboards)";
    wcscpy(inst_out, inst);
    pnp(inst_out, acpi_root, desc, hwids, klass, guid, mfg, L"i8042prt", L"");
    WCHAR path[280] = ENUM;
    wcscat(path, inst_out);
    set_dword(path, L"Capabilities", 0x20u);
    set_dword(path, L"ConfigFlags", 0u);
#if !defined(__aarch64__)
    bind_class_driver(path, guid, desc, L"Microsoft");
#endif
    if (bind_iface) {
      MimePnpAddInterface(
        inst_out,
        is_mouse ? &GUID_DEVINTERFACE_MOUSE : &GUID_DEVINTERFACE_KEYBOARD,
        is_mouse ? L"\\Device\\PointerClass0" : L"\\Device\\KeyboardClass0");
    }
    return;
  }

  WCHAR parent_inst[128] = {};
  if (is_i2c) {
    g_have_hidi2c = TRUE;
    _snwprintf(
      parent_inst, RTL_NUMBER_OF(parent_inst) - 1,
      L"ACPI\\VEN_%04X&DEV_%04X\\%u&%08x&0",
      vid, pid, 4u + slot_idx, id ^ 0x2468ACE0u);
    WCHAR i2c_hwids[160] = {};
    ULONG iat = 0;
    iat += (ULONG)_snwprintf(
      i2c_hwids + iat, RTL_NUMBER_OF(i2c_hwids) - iat - 2,
      L"ACPI\\VEN_%04X&DEV_%04X", vid, pid) + 1;
    iat += (ULONG)_snwprintf(
      i2c_hwids + iat, RTL_NUMBER_OF(i2c_hwids) - iat - 2,
      L"ACPI\\PNP0C50") + 1;
    iat += (ULONG)_snwprintf(
      i2c_hwids + iat, RTL_NUMBER_OF(i2c_hwids) - iat - 2,
      L"*PNP0C50") + 1;
    i2c_hwids[iat] = 0;
    pnp(
      parent_inst, acpi_root, L"I2C HID Device", i2c_hwids, L"HIDClass",
      L"{745a17a0-74d3-11d0-b6fe-00a0c90f57da}", L"Microsoft", L"hidi2c", L"");
    WCHAR ipath[280] = ENUM;
    wcscat(ipath, parent_inst);
    set_dword(ipath, L"Capabilities", 0x80u);
    set_dword(ipath, L"ConfigFlags", 0u);
    driver_service(
      L"hidi2c", L"System32\\drivers\\hidi2c.sys", 3, L"Extended Base", 1,
      parent_inst, nullptr);

    _snwprintf(
      inst_out, 127, L"HID\\VEN_%04X&DEV_%04X&COL%02u\\5&%08x&0&%04u",
      vid, pid, is_touchpad ? 1u : (is_mouse ? 2u : 1u), id, slot_idx);
    inst_out[127] = 0;
  }
  else if (is_bth) {
    g_have_hidbth = TRUE;
    WCHAR bth_bus[96] = {};
    ensure_bth_enumerator(usb_hub, bth_bus);
    ULONG64 addr = bth_find_paired_addr(vid, pid, hid->serial);
    if (!addr) {
      addr = ((ULONG64)(id ^ 0xA55A1234u) << 16) | ((ULONG64)vid ^ pid);
      addr &= 0x0000FFFFFFFFFFFFull;
      addr |= 0x0000020000000000ull;
    }
    _snwprintf(
      parent_inst, RTL_NUMBER_OF(parent_inst) - 1,
      L"BTHENUM\\{00001124-0000-1000-8000-00805f9b34fb}_VID&0002%04X_PID&%04X"
      L"\\7&%08x&0&%012llX_C00000000",
      vid, pid, id ^ 0x13579BDFu, addr);
    WCHAR bth_hwids[256] = {};
    ULONG bat = 0;
    bat += (ULONG)_snwprintf(
      bth_hwids + bat, RTL_NUMBER_OF(bth_hwids) - bat - 2,
      L"BTHENUM\\{00001124-0000-1000-8000-00805f9b34fb}_VID&0002%04X_PID&%04X",
      vid, pid) + 1;
    bat += (ULONG)_snwprintf(
      bth_hwids + bat, RTL_NUMBER_OF(bth_hwids) - bat - 2,
      L"BTHENUM\\{00001124-0000-1000-8000-00805f9b34fb}") + 1;
    bth_hwids[bat] = 0;
    pnp(
      parent_inst, bth_bus, L"Bluetooth HID Device", bth_hwids, L"HIDClass",
      L"{745a17a0-74d3-11d0-b6fe-00a0c90f57da}", L"Microsoft",
      L"HidBth", L"");
    WCHAR bpath[280] = ENUM;
    wcscat(bpath, parent_inst);
    set_dword(bpath, L"Capabilities", 0x84u);
    set_dword(bpath, L"ConfigFlags", 0u);

    _snwprintf(
      inst_out, 127,
      L"HID\\{00001124-0000-1000-8000-00805f9b34fb}_VID&0002%04X_PID&%04X"
      L"\\8&%08x&0&%04u",
      vid, pid, id, is_mouse ? 1u : 0u);
    inst_out[127] = 0;
  }
  else {
    WCHAR ser[32] = {};
    if (!virt) {
      hid_sanitize_serial(hid->serial, ser);
    }
    if (ser[0]) {
      _snwprintf(
        parent_inst, RTL_NUMBER_OF(parent_inst) - 1,
        L"USB\\VID_%04X&PID_%04X\\%ls", vid, pid, ser);
    }
    else {
      _snwprintf(
        parent_inst, RTL_NUMBER_OF(parent_inst) - 1,
        L"USB\\VID_%04X&PID_%04X\\%08x", vid, pid, id ^ 0x13579BDFu);
    }
    WCHAR usb_hwids[160] = {};
    ULONG uat = 0;
    uat += (ULONG)_snwprintf(
      usb_hwids + uat, RTL_NUMBER_OF(usb_hwids) - uat - 2,
      L"USB\\VID_%04X&PID_%04X&REV_0100", vid, pid) + 1;
    uat += (ULONG)_snwprintf(
      usb_hwids + uat, RTL_NUMBER_OF(usb_hwids) - uat - 2,
      L"USB\\VID_%04X&PID_%04X", vid, pid) + 1;
    usb_hwids[uat] = 0;
    WCHAR usb_loc[32] = {};
    _snwprintf(
      usb_loc, RTL_NUMBER_OF(usb_loc) - 1, L"Port_#%04u.Hub_#0001",
      1u + slot_idx);
    pnp(
      parent_inst, usb_hub, L"USB Input Device", usb_hwids, L"HIDClass",
      L"{745a17a0-74d3-11d0-b6fe-00a0c90f57da}", L"(Standard system devices)",
      L"HidUsb", usb_loc);
    WCHAR upath[240] = ENUM;
    wcscat(upath, parent_inst);
    set_dword(upath, L"Capabilities", 0x84u);
    set_dword(upath, L"ConfigFlags", 0u);

    _snwprintf(
      inst_out, 127, L"HID\\VID_%04X&PID_%04X\\7&%08x&0&%04u",
      vid, pid, id, is_mouse ? 1u : 0u);
    inst_out[127] = 0;
  }

  WCHAR desc[64] = {};
  if (!virt && hid->name[0]) {
    widen(desc, RTL_NUMBER_OF(desc), hid->name);
  }
  else if (is_touchpad) {
    wcscpy(desc, L"HID-compliant touch pad");
  }
  else {
    wcscpy(
      desc, is_mouse ? L"HID-compliant mouse" : L"HID Keyboard Device");
  }

  WCHAR hwids[256] = {};
  ULONG at = 0;
  if (is_bth) {
    at += (ULONG)_snwprintf(
      hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
      L"HID\\{00001124-0000-1000-8000-00805f9b34fb}_VID&0002%04X_PID&%04X",
      vid, pid) + 1;
  }
  else if (is_i2c) {
    at += (ULONG)_snwprintf(
      hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
      L"HID\\VEN_%04X&DEV_%04X", vid, pid) + 1;
    at += (ULONG)_snwprintf(
      hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
      L"HID\\VID_%04X&PID_%04X", vid, pid) + 1;
  }
  else {
    at += (ULONG)_snwprintf(
      hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
      L"HID\\VID_%04X&PID_%04X", vid, pid) + 1;
  }
  if (is_touchpad) {
    at += (ULONG)_snwprintf(
      hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
      L"HID_DEVICE_UP:000D_U:0005") + 1;
  }
  at += (ULONG)_snwprintf(
    hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
    L"%ls", is_mouse ? L"HID_DEVICE_SYSTEM_MOUSE"
                     : L"HID_DEVICE_SYSTEM_KEYBOARD") + 1;
  at += (ULONG)_snwprintf(
    hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
    L"%ls", is_mouse ? L"HID_DEVICE_UP:0001_U:0002"
                     : L"HID_DEVICE_UP:0001_U:0006") + 1;
  at += (ULONG)_snwprintf(
    hwids + at, RTL_NUMBER_OF(hwids) - at - 2, L"HID_DEVICE") + 1;
  hwids[at] = 0;

  PCWSTR klass = is_mouse ? L"Mouse" : L"Keyboard";
  PCWSTR guid = is_mouse ? MOUSE_CLASS : KEYBOARD_CLASS;
  PCWSTR mfg = is_mouse ? L"(Standard mouse types)" : L"(Standard keyboards)";
  PCWSTR svc = is_mouse ? L"mouhid" : L"kbdhid";
  pnp(inst_out, parent_inst, desc, hwids, klass, guid, mfg, svc, L"");

  WCHAR path[280] = ENUM;
  wcscat(path, inst_out);
  set_dword(path, L"Capabilities", 0x80u);
  set_dword(path, L"ConfigFlags", 0u);
#if !defined(__aarch64__)
  bind_class_driver(path, guid, desc, L"Microsoft");
#endif
  if (bind_iface) {
    MimePnpAddInterface(
      inst_out,
      is_mouse ? &GUID_DEVINTERFACE_MOUSE : &GUID_DEVINTERFACE_KEYBOARD,
      is_mouse ? L"\\Device\\PointerClass0" : L"\\Device\\KeyboardClass0");
    MimePnpAddInterface(
      inst_out, &GUID_DEVINTERFACE_HID,
      is_mouse ? L"\\Device\\00000037" : L"\\Device\\00000036");
  }
}

static BOOLEAN hid_same_entry(const MimeBootHid *a, const MimeBootHid *b)
{
  return a->present && b->present && a->bus == b->bus &&
         a->vendor_id == b->vendor_id && a->product_id == b->product_id &&
         !strcmp(a->name, b->name) && !strcmp(a->serial, b->serial);
}

static void devices(void)
{
  static const WCHAR acpi_root[] = L"ACPI_HAL\\PNP0C08\\0";
  static const WCHAR root[] = L"ACPI\\PNP0A08\\0";
  pnp(
    acpi_root, nullptr, L"Microsoft ACPI-Compliant System",
    L"ACPI_HAL\\PNP0C08\0*PNP0C08\0", L"System", SYSTEM_CLASS, L"Microsoft",
    L"ACPI", L"");
  pnp(
    root, acpi_root, L"PCI Express Root Complex",
    L"ACPI\\PNP0A08\0ACPI\\PNP0A03\0", L"System", SYSTEM_CLASS, L"Microsoft",
    L"pci", L"PCI bus 0");
#if !defined(__aarch64__)
  g_class_slot_count = 0;
  const IOP_PCI_DEVICE *list;
  ULONG count = IopPciDevices(&list);
  USHORT seg_roots[32] = {};
  ULONG seg_root_count = 0;
  for (ULONG i = 0; i < count; i++) {
    PCWSTR dev_root = root;
    WCHAR seg_root[32] = {};
    if (list[i].Segment != 0) {
      _snwprintf(seg_root, RTL_NUMBER_OF(seg_root) - 1, L"ACPI\\PNP0A08\\%u",
                 list[i].Segment);
      BOOLEAN seen = FALSE;
      for (ULONG s = 0; s < seg_root_count; s++) {
        if (seg_roots[s] == list[i].Segment) {
          seen = TRUE;
          break;
        }
      }
      if (!seen) {
        if (seg_root_count < RTL_NUMBER_OF(seg_roots)) {
          seg_roots[seg_root_count++] = list[i].Segment;
        }
        WCHAR seg_loc[32] = {};
        _snwprintf(seg_loc, RTL_NUMBER_OF(seg_loc) - 1, L"PCI bus %u",
                   list[i].Bus);
        pnp(
          seg_root, acpi_root, L"PCI Express Root Complex",
          L"ACPI\\PNP0A08\0ACPI\\PNP0A03\0", L"System", SYSTEM_CLASS,
          L"Microsoft", L"pci", seg_loc);
      }
      dev_root = seg_root;
    }
    pci_device(list, &list[i], dev_root);
  }
  usb_root_hubs(list, count);
  basic_display_devices(root);
  host_gpus(root);
  PCWSTR usb_hub = g_usb_root_hub[0] ? g_usb_root_hub : nullptr;
#else
  PCWSTR usb_hub = nullptr;
#endif
  if (!usb_hub) {
    static WCHAR fallback_hub[64];
    _snwprintf(
      fallback_hub, RTL_NUMBER_OF(fallback_hub) - 1,
      L"USB\\ROOT_HUB30\\4&%08x&0&0", pnp_uuid_hash("USB\\ROOT_HUB30", root));
    fallback_hub[RTL_NUMBER_OF(fallback_hub) - 1] = 0;
    pnp(
      fallback_hub, root, L"USB Root Hub (USB 3.0)", L"USB\\ROOT_HUB30\0",
      L"USB", USB_CLASS, L"(Standard USB HUBs)", L"USBHUB3", L"");
    usb_hub = fallback_hub;
  }
  pnp(
    L"ACPI\\PNP0C01\\0", acpi_root, L"System board",
    L"ACPI\\PNP0C01\0*PNP0C01\0", L"System", SYSTEM_CLASS,
    L"(Standard system devices)", L"", L"");
  pnp(
    L"ACPI\\PNP0C02\\0", acpi_root, L"Motherboard resources",
    L"ACPI\\PNP0C02\0*PNP0C02\0", L"System", SYSTEM_CLASS,
    L"(Standard system devices)", L"", L"");
  pnp(
    L"ACPI\\PNP0103\\0", acpi_root, L"High precision event timer",
    L"ACPI\\PNP0103\0*PNP0103\0", L"System", SYSTEM_CLASS,
    L"(Standard system devices)", L"", L"");
  pnp(
    L"ACPI\\PNP0B00\\0", acpi_root, L"System CMOS/real time clock",
    L"ACPI\\PNP0B00\0*PNP0B00\0", L"System", SYSTEM_CLASS,
    L"(Standard system devices)", L"", L"");
  pnp(
    L"ACPI\\PNP0C0C\\2&daba3ff&0", acpi_root, L"ACPI Power Button",
    L"ACPI\\PNP0C0C\0*PNP0C0C\0", L"System", SYSTEM_CLASS,
    L"(Standard system devices)", L"", L"");
  if (HalBootInfo->host_lid_present) {
    pnp(
      L"ACPI\\PNP0C0D\\2&daba3ff&0", acpi_root, L"ACPI Lid",
      L"ACPI\\PNP0C0D\0*PNP0C0D\0", L"System", SYSTEM_CLASS,
      L"(Standard system devices)", L"", L"");
  }
  bluetooth_init(usb_hub);
  hid_input_register(
    &HalBootInfo->hid_kbd, FALSE, 0, acpi_root, usb_hub, TRUE,
    g_hid_kbd_instance);
  hid_input_register(
    &HalBootInfo->hid_mou, TRUE, 1, acpi_root, usb_hub, TRUE,
    g_hid_mou_instance);
  ULONG extra_hids = HalBootInfo->hid_count;
  if (extra_hids > MIME_BOOT_HIDS) {
    extra_hids = MIME_BOOT_HIDS;
  }
  ULONG hid_slot = 2;
  for (ULONG i = 0; i < extra_hids; i++) {
    const MimeBootHid *h = &HalBootInfo->hids[i];
    if (!h->present ||
        hid_same_entry(h, &HalBootInfo->hid_kbd) ||
        hid_same_entry(h, &HalBootInfo->hid_mou)) {
      continue;
    }
    BOOLEAN is_mou =
      (h->flags & (MIME_HID_FLAG_MOUSE | MIME_HID_FLAG_TOUCHPAD)) != 0;
    WCHAR extra_inst[128] = {};
    hid_input_register(
      h, is_mou, hid_slot++, acpi_root, usb_hub, FALSE, extra_inst);
  }
  if (HalBootInfo->host_battery_present) {
    pnp(
      L"ACPI\\PNP0C0A\\1", acpi_root,
      L"Microsoft ACPI-Compliant Control Method Battery", L"ACPI\\PNP0C0A\0",
      L"Battery", BATTERY_CLASS, L"Microsoft", L"CmBatt", L"");
    driver_service(
      L"CmBatt", L"System32\\drivers\\CmBatt.sys", 3, L"Extended Base", 1,
      L"ACPI\\PNP0C0A\\1", nullptr);
  }
  pnp(
    L"ACPI\\ThermalZone\\THRM", acpi_root, L"ACPI Thermal Zone",
    L"ACPI\\ThermalZone\0*ThermalZone\0", L"System", SYSTEM_CLASS,
    L"(Standard system devices)", L"", L"");
    /*
     * the tpm of the machine, as a machine with one presents it: a device of the acpi bus under the security devices
     * class, whose driver \Device\TPM stands behind and whose interface tpm's own programs enumerate.
     */
    ULONG64 tpm_present = 0;
    HalHypercall(MIME_HC_TPM, MIME_TPM_OP_PRESENT, 0, 0, 0, 0, 0, &tpm_present);
    if (tpm_present) {
        WCHAR hid[16] = L"MSFT0101";
        BOOLEAN custom_hid = FALSE;
        if (HalBootInfo->host_tpm_hid[0]) {
            ULONG n = 0;
            while (n < RTL_NUMBER_OF(hid) - 1 && HalBootInfo->host_tpm_hid[n]) {
                CHAR c = HalBootInfo->host_tpm_hid[n];
                hid[n] = (WCHAR)((c >= 'a' && c <= 'z') ? (c - 'a' + 'A') : c);
                n++;
            }
            hid[n] = 0;
            custom_hid = wcscmp(hid, L"MSFT0101") != 0;
        }
        WCHAR instance[48];
        _snwprintf(instance, RTL_NUMBER_OF(instance), L"ACPI\\%ls\\1", hid);
        WCHAR hwids[128] = {};
        PWCHAR p = hwids;
        SIZE_T rem = RTL_NUMBER_OF(hwids) - 1;
        int n = _snwprintf(p, rem, L"ACPI\\%ls", hid);
        if (n > 0 && (SIZE_T)n < rem) {
            p += n + 1;
            rem -= (SIZE_T)n + 1;
        }
        n = _snwprintf(p, rem, L"*%ls", hid);
        if (n > 0 && (SIZE_T)n < rem) {
            p += n + 1;
            rem -= (SIZE_T)n + 1;
        }
        if (custom_hid) {
            n = _snwprintf(p, rem, L"ACPI\\MSFT0101");
            if (n > 0 && (SIZE_T)n < rem) {
                p += n + 1;
                rem -= (SIZE_T)n + 1;
            }
            n = _snwprintf(p, rem, L"*MSFT0101");
            if (n > 0 && (SIZE_T)n < rem) {
                p += n + 1;
                rem -= (SIZE_T)n + 1;
            }
        }
        pnp(instance, acpi_root, L"Trusted Platform Module 2.0", hwids,
            L"SecurityDevices", SECURITY_DEVICES_CLASS, L"(Standard)", L"TPM",
            L"");
        MimePnpAddInterface(instance, &GUID_DEVINTERFACE_TPM, L"\\Device\\TPM");
        driver_service(L"TPM", L"\\SystemRoot\\System32\\drivers\\tpm.sys", 0, L"Boot Bus Extender", 1, instance,
                       nullptr);
        set_sz(SERVICES L"TPM", L"DisplayName", REG_SZ,
               L"@tpm.inf,%TPM.SVCDESC%;Trusted Platform Module 2.0 Services");
        set_sz(SERVICES L"TPM", L"Description", REG_SZ, L"@tpm.inf,%TPM.SVCDESC%;Trusted Platform Module 2.0 Services");
        set_multi(SERVICES L"TPM", L"Owners", L"tpm.inf\0");
        ULONG boot_count = 1;
        CM_NODE *tpm_svc = CmpOpenPath(SERVICES L"TPM", FALSE);
        if (tpm_svc && NT_SUCCESS(CmpLoadValues(tpm_svc))) {
          CM_VALUE *v = CmpFindValue(tpm_svc, L"OsBootCount", 11);
          if (v && v->Type == REG_DWORD && v->DataLength >= 4) {
            ULONG prev = 0;
            memcpy(&prev, v->Data, sizeof(prev));
            boot_count = prev + 1;
          }
        }
        set_dword(SERVICES L"TPM", L"OsBootCount", boot_count);
        set_dword(SERVICES L"TPM", L"BootFlags", 0x20);
        open_key(SERVICES L"TPM\\ProvisionInfo");
        WCHAR ksr_text[44] = {};
        BOOLEAN keep_ksr = FALSE;
        CM_NODE *tpm_params = CmpOpenPath(SERVICES L"TPM\\Parameters", FALSE);
        if (tpm_params && NT_SUCCESS(CmpLoadValues(tpm_params))) {
          CM_VALUE *kv = CmpFindValue(tpm_params, L"KsrGuid", 7);
          if (kv && kv->Type == REG_SZ &&
              kv->DataLength >= 38 * sizeof(WCHAR) &&
              kv->DataLength <= sizeof(ksr_text)) {
            memcpy(ksr_text, kv->Data, kv->DataLength);
            ksr_text[RTL_NUMBER_OF(ksr_text) - 1] = 0;
            if (wcslen(ksr_text) == 38 &&
                _wcsicmp(ksr_text,
                         L"{F141DC89-3D00-450A-B2D2-AD995267F8FC}") != 0)
              keep_ksr = TRUE;
          }
        }
        if (!keep_ksr) {
          UCHAR ksr_bytes[16];
          bcd_derive_guid(ksr_bytes, "WinTpmKsrGuid", 1);
          format_guid_braced_upper(ksr_bytes, ksr_text);
        }
        set_sz(SERVICES L"TPM\\Parameters", L"KsrGuid", REG_SZ, ksr_text);
        set_dword(SERVICES L"TPM\\WMI", L"TaskVersion", 1);
        set_dword(SERVICES L"TPM\\WMI", L"UseNullDerivedOwnerAuth", 1);
        open_key(SERVICES L"TPM\\WMI\\Admin");
        open_key(SERVICES L"TPM\\WMI\\Endorsement");
        open_key(SERVICES L"TPM\\WMI\\HealthCert");
        open_key(SERVICES L"TPM\\WMI\\HealthCert\\Store\\"
                 L"has.spserv.microsoft.com");
        open_key(SERVICES L"TPM\\WMI\\ProvisionInfo");
        open_key(SERVICES L"TPM\\WMI\\User");
        set_dword(SERVICES L"TPM\\WMI\\AdminTpmActions",
                  L"TpmPhysicalPresenceEnabled", 1);
        set_dword(SERVICES L"TPM\\WMI\\AdminTpmActions", L"TpmEnabledState", 1);
        tpm_populate_wmi();
        PCWSTR integrity = CONTROL L"\\IntegrityServices";
        open_key(integrity);
        if (HalBootInfo->tpm_wbcl_phys && HalBootInfo->tpm_wbcl_size) {
          const void *wbcl = HalPhysmap(HalBootInfo->tpm_wbcl_phys);
          set(integrity, L"WBCL", REG_BINARY, wbcl, HalBootInfo->tpm_wbcl_size);
          set(integrity, L"WBCLColdboot", REG_BINARY, wbcl,
              HalBootInfo->tpm_wbcl_size);
        }
    }
}

/* the drivers of the devices, empty but present, so the manager and \Driver show them running as on the reference machine. */
static NTSTATUS NTAPI empty_driver(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    return STATUS_SUCCESS;
}

/*
 * the class drivers of the keyboard and mouse: their devices open, as programs that look a raw input device up by its
 * name do. the keyboard tells its attributes and they take no other request, since the window manager reads the input.
 */
static NTSTATUS NTAPI class_open(PDEVICE_OBJECT device, PIRP irp)
{
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI class_refuse(PDEVICE_OBJECT device, PIRP irp)
{
    irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_INVALID_DEVICE_REQUEST;
}

static PDEVICE_OBJECT input_lower_device(PDEVICE_OBJECT device);

/*
 * the keyboard tells what it is, as the port driver of a PS/2 keyboard does through the class driver: the enhanced
 * keyboard of 101 keys in scan code set 1, with the queue and the typematic limits i8042prt gives by default.
 */
static NTSTATUS NTAPI keyboard_control(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR information = 0;
    if (stack->Parameters.DeviceIoControl.IoControlCode == IOCTL_KEYBOARD_QUERY_ATTRIBUTES) {
        if (stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(KEYBOARD_ATTRIBUTES)) {
            status = STATUS_BUFFER_TOO_SMALL;
        } else {
            *(PKEYBOARD_ATTRIBUTES)irp->AssociatedIrp.SystemBuffer = (KEYBOARD_ATTRIBUTES){
                .KeyboardIdentifier = {81, 0},
                .KeyboardMode = 1,
                .NumberOfFunctionKeys = 12,
                .NumberOfIndicators = 3,
                .NumberOfKeysTotal = 101,
                .InputDataQueueLength = 1200,
                .KeyRepeatMinimum = {0, 2, 250},
                .KeyRepeatMaximum = {0, 30, 1000},
            };
            status = STATUS_SUCCESS;
            information = sizeof(KEYBOARD_ATTRIBUTES);
        }
    } else {
        PDEVICE_OBJECT lower = input_lower_device(device);
        if (lower) {
            IoSkipCurrentIrpStackLocation(irp);
            return IofCallDriver(lower, irp);
        }
    }
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

#define IOCTL_INTERNAL_KEYBOARD_CONNECT    0x000B0203u
#define IOCTL_INTERNAL_KEYBOARD_DISCONNECT 0x000B020Bu
#define IOCTL_INTERNAL_KEYBOARD_INJECT     0x000B02FCu
#define IOCTL_INTERNAL_MOUSE_CONNECT       0x000F0203u
#define IOCTL_INTERNAL_MOUSE_DISCONNECT    0x000F020Bu
#define IOCTL_INTERNAL_MOUSE_INJECT        0x000F02FCu

typedef struct _INPUT_CONNECT_DATA {
  PDEVICE_OBJECT ClassDeviceObject;
  PVOID ClassService;
} INPUT_CONNECT_DATA, *PINPUT_CONNECT_DATA;

typedef struct _INPUT_MOUSE_DATA {
  USHORT UnitId;
  USHORT Flags;
  union {
    ULONG Buttons;
    struct {
      USHORT ButtonFlags;
      USHORT ButtonData;
    };
  };
  ULONG RawButtons;
  LONG LastX;
  LONG LastY;
  ULONG ExtraInformation;
} INPUT_MOUSE_DATA, *PINPUT_MOUSE_DATA;

typedef struct _INPUT_KEYBOARD_DATA {
  USHORT UnitId;
  USHORT MakeCode;
  USHORT Flags;
  USHORT Reserved;
  ULONG ExtraInformation;
} INPUT_KEYBOARD_DATA, *PINPUT_KEYBOARD_DATA;

typedef void(NTAPI *PINPUT_SERVICE_CALLBACK)(
  PDEVICE_OBJECT DeviceObject,
  PVOID InputDataStart,
  PVOID InputDataEnd,
  PULONG InputDataConsumed
);

#define INPUT_RING_CAP 128u

typedef struct _INPUT_PORT_EXT {
  KSPIN_LOCK Lock;
  INPUT_CONNECT_DATA Connect;
  PDEVICE_OBJECT LowerDevice;
  BOOLEAN IsMouse;
} INPUT_PORT_EXT;

typedef struct _INPUT_CLASS_EXT {
  KSPIN_LOCK Lock;
  LIST_ENTRY ReadQueue;
  PDEVICE_OBJECT LowerDevice;
  ULONG Head;
  ULONG Tail;
  ULONG Count;
  BOOLEAN IsMouse;
  union {
    INPUT_MOUSE_DATA Mouse[INPUT_RING_CAP];
    INPUT_KEYBOARD_DATA Keyboard[INPUT_RING_CAP];
  } Ring;
} INPUT_CLASS_EXT;

static PDEVICE_OBJECT g_hid_kbd_pdo;
static PDEVICE_OBJECT g_hid_mou_pdo;
static PDEVICE_OBJECT g_kbdhid_dev;
static PDEVICE_OBJECT g_mouhid_dev;
static PDEVICE_OBJECT g_kbdclass_dev;
static PDEVICE_OBJECT g_mouclass_dev;
static MI_INVOKE_CALLBACK4 g_kbdhid_invoke4;
static MI_INVOKE_CALLBACK4 g_mouhid_invoke4;

static void NTAPI class_cancel_read(PDEVICE_OBJECT device, PIRP irp)
{
  IoReleaseCancelSpinLock(irp->CancelIrql);
  INPUT_CLASS_EXT *ext = device->DeviceExtension;
  KIRQL irql;
  KeAcquireSpinLock(&ext->Lock, &irql);
  BOOLEAN removed = FALSE;
  for (PLIST_ENTRY e = ext->ReadQueue.Flink; e != &ext->ReadQueue;
       e = e->Flink) {
    if (e == &irp->Tail.Overlay.ListEntry) {
      RemoveEntryList(e);
      e->Flink = nullptr;
      e->Blink = nullptr;
      removed = TRUE;
      break;
    }
  }
  KeReleaseSpinLock(&ext->Lock, irql);
  if (removed) {
    irp->IoStatus.Status = STATUS_CANCELLED;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
  }
}

static NTSTATUS NTAPI class_cleanup(PDEVICE_OBJECT device, PIRP irp)
{
  INPUT_CLASS_EXT *ext = device->DeviceExtension;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  PFILE_OBJECT fo = stack->FileObject;
  LIST_ENTRY to_cancel;
  InitializeListHead(&to_cancel);
  KIRQL irql;
  KeAcquireSpinLock(&ext->Lock, &irql);
  PLIST_ENTRY e = ext->ReadQueue.Flink;
  while (e != &ext->ReadQueue) {
    PLIST_ENTRY next = e->Flink;
    PIRP queued = CONTAINING_RECORD(e, IRP, Tail.Overlay.ListEntry);
    PIO_STACK_LOCATION qstack = IoGetCurrentIrpStackLocation(queued);
    if (!fo || qstack->FileObject == fo) {
      PDRIVER_CANCEL prev =
        __atomic_exchange_n(&queued->CancelRoutine, nullptr, __ATOMIC_ACQ_REL);
      if (prev) {
        RemoveEntryList(e);
        InsertTailList(&to_cancel, &queued->Tail.Overlay.ListEntry);
      }
    }
    e = next;
  }
  KeReleaseSpinLock(&ext->Lock, irql);
  while (!IsListEmpty(&to_cancel)) {
    PLIST_ENTRY ce = RemoveHeadList(&to_cancel);
    PIRP queued = CONTAINING_RECORD(ce, IRP, Tail.Overlay.ListEntry);
    queued->IoStatus.Status = STATUS_CANCELLED;
    queued->IoStatus.Information = 0;
    IofCompleteRequest(queued, IO_NO_INCREMENT);
  }
  irp->IoStatus.Status = STATUS_SUCCESS;
  irp->IoStatus.Information = 0;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI class_read(PDEVICE_OBJECT device, PIRP irp)
{
  INPUT_CLASS_EXT *ext = device->DeviceExtension;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  ULONG pkt_size = ext->IsMouse ? sizeof(INPUT_MOUSE_DATA)
                                : sizeof(INPUT_KEYBOARD_DATA);
  ULONG req_len = stack->Parameters.Read.Length;
  if (req_len < pkt_size || !irp->AssociatedIrp.SystemBuffer) {
    irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_BUFFER_TOO_SMALL;
  }
  ULONG max_pkts = req_len / pkt_size;
  KIRQL irql;
  KeAcquireSpinLock(&ext->Lock, &irql);
  if (ext->Count > 0) {
    ULONG n = ext->Count < max_pkts ? ext->Count : max_pkts;
    PUCHAR dst = irp->AssociatedIrp.SystemBuffer;
    for (ULONG i = 0; i < n; i++) {
      if (ext->IsMouse) {
        memcpy(dst + i * pkt_size, &ext->Ring.Mouse[ext->Head], pkt_size);
      }
      else {
        memcpy(dst + i * pkt_size, &ext->Ring.Keyboard[ext->Head], pkt_size);
      }
      ext->Head = (ext->Head + 1u) % INPUT_RING_CAP;
      ext->Count--;
    }
    KeReleaseSpinLock(&ext->Lock, irql);
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = n * pkt_size;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
  }
  if (irp->Cancel) {
    KeReleaseSpinLock(&ext->Lock, irql);
    irp->IoStatus.Status = STATUS_CANCELLED;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_CANCELLED;
  }
  __atomic_store_n(&irp->CancelRoutine, class_cancel_read, __ATOMIC_RELEASE);
  if (irp->Cancel &&
      __atomic_exchange_n(&irp->CancelRoutine, nullptr, __ATOMIC_ACQ_REL)) {
    KeReleaseSpinLock(&ext->Lock, irql);
    irp->IoStatus.Status = STATUS_CANCELLED;
    irp->IoStatus.Information = 0;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return STATUS_CANCELLED;
  }
  IoMarkIrpPending(irp);
  InsertTailList(&ext->ReadQueue, &irp->Tail.Overlay.ListEntry);
  KeReleaseSpinLock(&ext->Lock, irql);
  return STATUS_PENDING;
}

static void input_class_service_common(
  PDEVICE_OBJECT device, PVOID start, PVOID end, PULONG consumed)
{
  if (consumed) {
    *consumed = 0;
  }
  if (!device || !start || !end || end <= start) {
    return;
  }
  INPUT_CLASS_EXT *ext = device->DeviceExtension;
  ULONG pkt_size = ext->IsMouse ? sizeof(INPUT_MOUSE_DATA)
                                : sizeof(INPUT_KEYBOARD_DATA);
  ULONG total = (ULONG)(((const UCHAR *)end - (const UCHAR *)start) / pkt_size);
  if (!total) {
    return;
  }
  const UCHAR *cur = start;
  ULONG done = 0;
  LIST_ENTRY completed;
  InitializeListHead(&completed);
  KIRQL irql;
  KeAcquireSpinLock(&ext->Lock, &irql);
  PLIST_ENTRY e = ext->ReadQueue.Flink;
  while (done < total && e != &ext->ReadQueue) {
    PLIST_ENTRY next = e->Flink;
    PIRP irp = CONTAINING_RECORD(e, IRP, Tail.Overlay.ListEntry);
    PDRIVER_CANCEL prev =
      __atomic_exchange_n(&irp->CancelRoutine, nullptr, __ATOMIC_ACQ_REL);
    if (!prev) {
      e = next;
      continue;
    }
    RemoveEntryList(e);
    if (irp->Cancel) {
      irp->IoStatus.Status = STATUS_CANCELLED;
      irp->IoStatus.Information = 0;
      InsertTailList(&completed, &irp->Tail.Overlay.ListEntry);
      e = next;
      continue;
    }
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    ULONG cap = stack->Parameters.Read.Length / pkt_size;
    ULONG avail = total - done;
    ULONG copy = avail < cap ? avail : cap;
    if (copy && irp->AssociatedIrp.SystemBuffer) {
      memcpy(irp->AssociatedIrp.SystemBuffer, cur + done * pkt_size,
             copy * pkt_size);
    }
    irp->IoStatus.Status = STATUS_SUCCESS;
    irp->IoStatus.Information = copy * pkt_size;
    done += copy;
    InsertTailList(&completed, &irp->Tail.Overlay.ListEntry);
    e = next;
  }
  while (done < total) {
    if (ext->Count == INPUT_RING_CAP) {
      ext->Head = (ext->Head + 1u) % INPUT_RING_CAP;
      ext->Count--;
    }
    if (ext->IsMouse) {
      memcpy(&ext->Ring.Mouse[ext->Tail], cur + done * pkt_size, pkt_size);
    }
    else {
      memcpy(&ext->Ring.Keyboard[ext->Tail], cur + done * pkt_size, pkt_size);
    }
    ext->Tail = (ext->Tail + 1u) % INPUT_RING_CAP;
    ext->Count++;
    done++;
  }
  KeReleaseSpinLock(&ext->Lock, irql);
  if (consumed) {
    *consumed = done;
  }
  while (!IsListEmpty(&completed)) {
    PLIST_ENTRY ce = RemoveHeadList(&completed);
    PIRP irp = CONTAINING_RECORD(ce, IRP, Tail.Overlay.ListEntry);
    IofCompleteRequest(irp, IO_NO_INCREMENT);
  }
}

static __attribute__((noinline)) void NTAPI MouseClassServiceCallback(
  PDEVICE_OBJECT device, PINPUT_MOUSE_DATA start, PINPUT_MOUSE_DATA end,
  PULONG consumed)
{
  input_class_service_common(device, start, end, consumed);
}

static __attribute__((noinline)) void NTAPI KeyboardClassServiceCallback(
  PDEVICE_OBJECT device, PINPUT_KEYBOARD_DATA start, PINPUT_KEYBOARD_DATA end,
  PULONG consumed)
{
  input_class_service_common(device, start, end, consumed);
}

static __attribute__((noinline)) ULONG mouhid_deliver_mouse(
  const INPUT_CONNECT_DATA *cd, PINPUT_MOUSE_DATA start, ULONG count)
{
  ULONG consumed = 0;
  KIRQL old_irql;
  KeRaiseIrql(DISPATCH_LEVEL, &old_irql);
  if (g_mouhid_invoke4) {
    g_mouhid_invoke4(
      cd->ClassDeviceObject, start, start + count, &consumed,
      cd->ClassService);
  }
  else {
    ((PINPUT_SERVICE_CALLBACK)cd->ClassService)(
      cd->ClassDeviceObject, start, start + count, &consumed);
  }
  KeLowerIrql(old_irql);
  return consumed;
}

static __attribute__((noinline)) ULONG kbdhid_deliver_keyboard(
  const INPUT_CONNECT_DATA *cd, PINPUT_KEYBOARD_DATA start, ULONG count)
{
  ULONG consumed = 0;
  KIRQL old_irql;
  KeRaiseIrql(DISPATCH_LEVEL, &old_irql);
  if (g_kbdhid_invoke4) {
    g_kbdhid_invoke4(
      cd->ClassDeviceObject, start, start + count, &consumed,
      cd->ClassService);
  }
  else {
    ((PINPUT_SERVICE_CALLBACK)cd->ClassService)(
      cd->ClassDeviceObject, start, start + count, &consumed);
  }
  KeLowerIrql(old_irql);
  return consumed;
}

static NTSTATUS NTAPI port_internal_control(PDEVICE_OBJECT device, PIRP irp)
{
  INPUT_PORT_EXT *ext = device->DeviceExtension;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
  ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
  PVOID in_buf = stack->Parameters.DeviceIoControl.Type3InputBuffer
                   ? stack->Parameters.DeviceIoControl.Type3InputBuffer
                   : irp->AssociatedIrp.SystemBuffer;
  ULONG connect_code = ext->IsMouse ? IOCTL_INTERNAL_MOUSE_CONNECT
                                    : IOCTL_INTERNAL_KEYBOARD_CONNECT;
  ULONG disconnect_code = ext->IsMouse ? IOCTL_INTERNAL_MOUSE_DISCONNECT
                                       : IOCTL_INTERNAL_KEYBOARD_DISCONNECT;
  ULONG inject_code = ext->IsMouse ? IOCTL_INTERNAL_MOUSE_INJECT
                                   : IOCTL_INTERNAL_KEYBOARD_INJECT;
  NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
  ULONG_PTR info = 0;

  if (code == connect_code) {
    if (!in_buf || in_len < sizeof(INPUT_CONNECT_DATA)) {
      status = STATUS_INVALID_PARAMETER;
    }
    else {
      KIRQL irql;
      KeAcquireSpinLock(&ext->Lock, &irql);
      ext->Connect = *(const INPUT_CONNECT_DATA *)in_buf;
      KeReleaseSpinLock(&ext->Lock, irql);
      status = STATUS_SUCCESS;
    }
  }
  else if (code == disconnect_code) {
    KIRQL irql;
    KeAcquireSpinLock(&ext->Lock, &irql);
    ext->Connect.ClassDeviceObject = nullptr;
    ext->Connect.ClassService = nullptr;
    KeReleaseSpinLock(&ext->Lock, irql);
    status = STATUS_SUCCESS;
  }
  else if (code == inject_code) {
    ULONG pkt_size = ext->IsMouse ? sizeof(INPUT_MOUSE_DATA)
                                  : sizeof(INPUT_KEYBOARD_DATA);
    if (!in_buf || in_len < pkt_size) {
      status = STATUS_INVALID_PARAMETER;
    }
    else {
      INPUT_CONNECT_DATA cd;
      KIRQL irql;
      KeAcquireSpinLock(&ext->Lock, &irql);
      cd = ext->Connect;
      KeReleaseSpinLock(&ext->Lock, irql);
      if (!cd.ClassService || !cd.ClassDeviceObject) {
        status = STATUS_DEVICE_NOT_CONNECTED;
      }
      else {
        ULONG count = in_len / pkt_size;
        if (ext->IsMouse) {
          info = mouhid_deliver_mouse(&cd, (PINPUT_MOUSE_DATA)in_buf, count);
        }
        else {
          info = kbdhid_deliver_keyboard(
            &cd, (PINPUT_KEYBOARD_DATA)in_buf, count);
        }
        status = STATUS_SUCCESS;
      }
    }
  }
  irp->IoStatus.Status = status;
  irp->IoStatus.Information = info;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return status;
}

static NTSTATUS NTAPI class_internal_control(PDEVICE_OBJECT device, PIRP irp)
{
  INPUT_CLASS_EXT *ext = device->DeviceExtension;
  if (ext->LowerDevice) {
    IoSkipCurrentIrpStackLocation(irp);
    return IofCallDriver(ext->LowerDevice, irp);
  }
  return class_refuse(device, irp);
}

static NTSTATUS class_connect_port(
  PDEVICE_OBJECT class_dev, PDEVICE_OBJECT lower, BOOLEAN is_mouse,
  PVOID service_cb)
{
  if (!lower) {
    return STATUS_SUCCESS;
  }
  INPUT_CONNECT_DATA cd = {
    .ClassDeviceObject = class_dev,
    .ClassService = service_cb,
  };
  KEVENT ev;
  KeInitializeEvent(&ev, NotificationEvent, FALSE);
  IO_STATUS_BLOCK iosb = {};
  ULONG code = is_mouse ? IOCTL_INTERNAL_MOUSE_CONNECT
                        : IOCTL_INTERNAL_KEYBOARD_CONNECT;
  PIRP irp = IoBuildDeviceIoControlRequest(
    code, lower, &cd, sizeof(cd), nullptr, 0, TRUE, &ev, &iosb);
  if (!irp) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  NTSTATUS st = IofCallDriver(lower, irp);
  if (st == STATUS_PENDING) {
    KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, nullptr);
    st = iosb.Status;
  }
  return st;
}

static NTSTATUS class_driver(PDRIVER_OBJECT driver, PCWSTR device_name,
                             ULONG ext_size, ULONG type, ULONG flags,
                             PDEVICE_OBJECT lower, PCWSTR pnp_instance,
                             PDEVICE_OBJECT *out, PDEVICE_OBJECT *lower_out)
{
  for (ULONG i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++) {
    driver->MajorFunction[i] = class_refuse;
  }
  driver->MajorFunction[IRP_MJ_CREATE] = class_open;
  driver->MajorFunction[IRP_MJ_CLEANUP] = class_open;
  driver->MajorFunction[IRP_MJ_CLOSE] = class_open;
  UNICODE_STRING name;
  PUNICODE_STRING name_ptr = nullptr;
  if (device_name) {
    RtlInitUnicodeString(&name, device_name);
    name_ptr = &name;
  }
  PDEVICE_OBJECT device = nullptr;
  NTSTATUS status = IoCreateDevice(
    driver, ext_size, name_ptr, type, 0, FALSE, &device);
  if (NT_SUCCESS(status)) {
    PDEVICE_OBJECT attached = nullptr;
    if (lower) {
      attached = IoAttachDeviceToDeviceStack(device, lower);
    }
    if (lower_out) {
      *lower_out = attached;
    }
    if (pnp_instance && pnp_instance[0]) {
      IopPnpBindInstanceToDevice(pnp_instance, device);
    }
    device->Flags |= flags;
    device->Flags &= ~(ULONG)DO_DEVICE_INITIALIZING;
    if (out) {
      *out = device;
    }
  }
  return status;
}

static PDEVICE_OBJECT input_lower_device(PDEVICE_OBJECT device)
{
  if (device == g_kbdclass_dev || device == g_mouclass_dev) {
    return ((INPUT_CLASS_EXT *)device->DeviceExtension)->LowerDevice;
  }
  if (device == g_kbdhid_dev || device == g_mouhid_dev) {
    return ((INPUT_PORT_EXT *)device->DeviceExtension)->LowerDevice;
  }
  return nullptr;
}

static NTSTATUS NTAPI mouse_control(PDEVICE_OBJECT device, PIRP irp)
{
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
  ULONG_PTR information = 0;
  if (stack->Parameters.DeviceIoControl.IoControlCode == 0x000F0000u) {
    struct {
      USHORT MouseIdentifier;
      USHORT NumberOfButtons;
      USHORT SampleRate;
      ULONG InputDataQueueLength;
    } attrs = {0x0180, 5, 0, 100};
    if (stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(attrs)) {
      status = STATUS_BUFFER_TOO_SMALL;
    }
    else {
      memcpy(irp->AssociatedIrp.SystemBuffer, &attrs, sizeof(attrs));
      status = STATUS_SUCCESS;
      information = sizeof(attrs);
    }
  }
  else {
    PDEVICE_OBJECT lower = input_lower_device(device);
    if (lower) {
      IoSkipCurrentIrpStackLocation(irp);
      return IofCallDriver(lower, irp);
    }
  }
  irp->IoStatus.Status = status;
  irp->IoStatus.Information = information;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return status;
}

static const UCHAR g_hid_kbd_descriptor[] = {
  0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7,
  0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02, 0x95, 0x01,
  0x75, 0x08, 0x81, 0x01, 0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01,
  0x29, 0x05, 0x91, 0x02, 0x95, 0x01, 0x75, 0x03, 0x91, 0x01, 0x95, 0x06,
  0x75, 0x08, 0x15, 0x00, 0x25, 0xE7, 0x05, 0x07, 0x19, 0x00, 0x29, 0xE7,
  0x81, 0x00, 0xC0,
};

static const UCHAR g_hid_mou_descriptor[] = {
  0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x09, 0x01, 0xA1, 0x00, 0x05, 0x09,
  0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x95, 0x05, 0x75, 0x01,
  0x81, 0x02, 0x95, 0x01, 0x75, 0x03, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30,
  0x09, 0x31, 0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02,
  0x81, 0x06, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x01,
  0x81, 0x06, 0x05, 0x0C, 0x0A, 0x38, 0x02, 0x15, 0x81, 0x25, 0x7F, 0x75,
  0x08, 0x95, 0x01, 0x81, 0x06, 0xC0, 0xC0,
};

static PUCHAR g_hid_kbd_preparsed;
static ULONG g_hid_kbd_preparsed_len;
static PUCHAR g_hid_mou_preparsed;
static ULONG g_hid_mou_preparsed_len;

static void init_hid_input_preparsed(void)
{
  if (!g_hid_kbd_preparsed) {
    HIDP_PARSE parse;
    if (NT_SUCCESS(HidpParseDescriptor(
          g_hid_kbd_descriptor, sizeof(g_hid_kbd_descriptor), &parse)) &&
        parse.Collections == 1) {
      g_hid_kbd_preparsed = parse.Collection[0].Preparsed;
      g_hid_kbd_preparsed_len = parse.Collection[0].PreparsedLength;
      parse.Collection[0].Preparsed = nullptr;
      HidpFreeParse(&parse);
    }
  }
  if (!g_hid_mou_preparsed) {
    HIDP_PARSE parse;
    if (NT_SUCCESS(HidpParseDescriptor(
          g_hid_mou_descriptor, sizeof(g_hid_mou_descriptor), &parse)) &&
        parse.Collections == 1) {
      g_hid_mou_preparsed = parse.Collection[0].Preparsed;
      g_hid_mou_preparsed_len = parse.Collection[0].PreparsedLength;
      parse.Collection[0].Preparsed = nullptr;
      HidpFreeParse(&parse);
    }
  }
}

static BOOLEAN hid_input_preparsed_blob(BOOLEAN is_mouse,
                                        const UCHAR **data,
                                        ULONG *length)
{
  init_hid_input_preparsed();
  const UCHAR *blob = is_mouse ? g_hid_mou_preparsed : g_hid_kbd_preparsed;
  ULONG len = is_mouse ? g_hid_mou_preparsed_len : g_hid_kbd_preparsed_len;
  if (!blob || !len) {
    return FALSE;
  }
  if (data) {
    *data = blob;
  }
  if (length) {
    *length = len;
  }
  return TRUE;
}

static NTSTATUS hidusb_write_direct(PIRP irp, const void *src, ULONG bytes,
                                    ULONG out_len, ULONG_PTR *info)
{
  if (out_len < 2u) {
    return STATUS_INVALID_USER_BUFFER;
  }
  if (out_len < bytes) {
    return STATUS_BUFFER_TOO_SMALL;
  }
  if (irp->AssociatedIrp.SystemBuffer) {
    memcpy(irp->AssociatedIrp.SystemBuffer, src, bytes);
    *info = bytes;
    return STATUS_SUCCESS;
  }
  if (irp->MdlAddress) {
    PMDL mdl = irp->MdlAddress;
    PVOID dst =
      (mdl->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL))
      ? mdl->MappedSystemVa
      : MmMapLockedPagesSpecifyCache(
          mdl, KernelMode, MmCached, nullptr, FALSE, 16);
    if (!dst) {
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memcpy(dst, src, bytes);
    *info = bytes;
    return STATUS_SUCCESS;
  }
  return STATUS_INVALID_USER_BUFFER;
}

static NTSTATUS NTAPI hidusb_control(PDEVICE_OBJECT device, PIRP irp)
{
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
  ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
  BOOLEAN is_mouse = (device == g_hid_mou_pdo);
  const MimeBootHid *hid = HalBootInfo
    ? (is_mouse ? &HalBootInfo->hid_mou : &HalBootInfo->hid_kbd)
    : nullptr;
  BOOLEAN virt = hid && (hid->bus == 0x06u ||
                         hid->bus == MIME_HID_BUS_I8042 ||
                         hid->vendor_id == 0x0627u ||
                         hid->vendor_id == 0x1AF4u ||
                         hid->vendor_id == 0x80EEu ||
                         hid->vendor_id == 0x15ADu ||
                         hid->vendor_id == 0x0E0Fu);
  USHORT vid = (hid && !virt && hid->vendor_id) ? hid->vendor_id : 0x045Eu;
  USHORT pid = (hid && !virt && hid->product_id)
    ? hid->product_id
    : (is_mouse ? 0x00CBu : 0x0750u);
  const UCHAR *preparsed = nullptr;
  ULONG preparsed_len = 0;
  hid_input_preparsed_blob(is_mouse, &preparsed, &preparsed_len);

  NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
  ULONG_PTR info = 0;

  switch (code) {
    case 0x000B01A8u: {
      struct {
        ULONG DescriptorSize;
        BOOLEAN Polled;
        UCHAR Reserved;
        USHORT VendorID;
        USHORT ProductID;
        USHORT VersionNumber;
      } ci = {preparsed_len, FALSE, 0, vid, pid, 0x0100u};
      if (!irp->AssociatedIrp.SystemBuffer || out_len < sizeof(ci)) {
        status = STATUS_INVALID_BUFFER_SIZE;
        info = sizeof(ci);
      }
      else {
        memcpy(irp->AssociatedIrp.SystemBuffer, &ci, sizeof(ci));
        status = STATUS_SUCCESS;
        info = sizeof(ci);
      }
      break;
    }
    case 0x000B0193u: {
      if (!preparsed || !preparsed_len) {
        status = STATUS_DEVICE_NOT_READY;
      }
      else if (irp->AssociatedIrp.SystemBuffer) {
        ULONG n = out_len < preparsed_len ? out_len : preparsed_len;
        memcpy(irp->AssociatedIrp.SystemBuffer, preparsed, n);
        status = n < preparsed_len ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
        info = n;
      }
      else if (irp->UserBuffer) {
        ULONG n = out_len < preparsed_len ? out_len : preparsed_len;
        status = irp->RequestorMode == UserMode
          ? KiCopyToUser(irp->UserBuffer, preparsed, n)
          : (memcpy(irp->UserBuffer, preparsed, n), STATUS_SUCCESS);
        if (NT_SUCCESS(status) && n < preparsed_len) {
          status = STATUS_INVALID_BUFFER_SIZE;
        }
        info = preparsed_len;
      }
      else {
        status = STATUS_INVALID_BUFFER_SIZE;
      }
      break;
    }
    case 0x000B01BAu: {
      PCWSTR mfg = is_mouse ? L"(Standard mouse types)"
                            : L"(Standard keyboards)";
      ULONG bytes = (ULONG)(wcslen(mfg) + 1u) * sizeof(WCHAR);
      status = hidusb_write_direct(irp, mfg, bytes, out_len, &info);
      break;
    }
    case 0x000B01BEu: {
      WCHAR prod[64] = {};
      if (hid && !virt && hid->name[0]) {
        widen(prod, RTL_NUMBER_OF(prod), hid->name);
      }
      else {
        wcscpy(prod, is_mouse ? L"HID-compliant mouse"
                              : L"HID Keyboard Device");
      }
      ULONG bytes = (ULONG)(wcslen(prod) + 1u) * sizeof(WCHAR);
      status = hidusb_write_direct(irp, prod, bytes, out_len, &info);
      break;
    }
    case 0x000B01C2u: {
      WCHAR ser[32] = {};
      if (hid && !virt && hid->serial[0]) {
        widen(ser, RTL_NUMBER_OF(ser), hid->serial);
        ULONG bytes = (ULONG)(wcslen(ser) + 1u) * sizeof(WCHAR);
        status = hidusb_write_direct(irp, ser, bytes, out_len, &info);
      }
      else {
        status = STATUS_INVALID_PARAMETER;
      }
      break;
    }
    case 0x000B019Eu: {
      WCHAR hwid[48] = {};
      int n = _snwprintf(
        hwid, RTL_NUMBER_OF(hwid) - 2, L"HID\\VID_%04X&PID_%04X", vid, pid);
      ULONG bytes = (ULONG)(n + 2) * sizeof(WCHAR);
      status = hidusb_write_direct(irp, hwid, bytes, out_len, &info);
      break;
    }
    default:
      break;
  }
  irp->IoStatus.Status = status;
  irp->IoStatus.Information = info;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return status;
}

static NTSTATUS NTAPI hidusb_entry(PDRIVER_OBJECT driver,
                                   PUNICODE_STRING registry)
{
  init_hid_input_preparsed();
  NTSTATUS status = class_driver(
    driver, L"\\Device\\00000036", 64, FILE_DEVICE_UNKNOWN,
    DO_BUS_ENUMERATED_DEVICE, nullptr, g_hid_kbd_instance, &g_hid_kbd_pdo,
    nullptr);
  if (!NT_SUCCESS(status)) {
    return status;
  }
  status = class_driver(
    driver, L"\\Device\\00000037", 64, FILE_DEVICE_UNKNOWN,
    DO_BUS_ENUMERATED_DEVICE, nullptr, g_hid_mou_instance, &g_hid_mou_pdo,
    nullptr);
  if (NT_SUCCESS(status)) {
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = hidusb_control;
  }
  return status;
}

static NTSTATUS NTAPI kbdhid_entry(PDRIVER_OBJECT driver,
                                   PUNICODE_STRING registry)
{
  PDEVICE_OBJECT lower = nullptr;
  NTSTATUS status = class_driver(
    driver, nullptr, sizeof(INPUT_PORT_EXT), 0x0b,
    DO_BUFFERED_IO | DO_POWER_PAGABLE, g_hid_kbd_pdo, nullptr, &g_kbdhid_dev,
    &lower);
  if (NT_SUCCESS(status) && g_kbdhid_dev) {
    INPUT_PORT_EXT *ext = g_kbdhid_dev->DeviceExtension;
    KeInitializeSpinLock(&ext->Lock);
    ext->LowerDevice = lower;
    ext->IsMouse = FALSE;
    g_kbdhid_invoke4 = MiAllocateSystemImageInvoke4(L"kbdhid.sys");
  }
  driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = keyboard_control;
  driver->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = port_internal_control;
  return status;
}

static NTSTATUS NTAPI mouhid_entry(PDRIVER_OBJECT driver,
                                   PUNICODE_STRING registry)
{
  PDEVICE_OBJECT lower = nullptr;
  NTSTATUS status = class_driver(
    driver, nullptr, sizeof(INPUT_PORT_EXT), 0x0f,
    DO_BUFFERED_IO | DO_POWER_PAGABLE, g_hid_mou_pdo, nullptr, &g_mouhid_dev,
    &lower);
  if (NT_SUCCESS(status) && g_mouhid_dev) {
    INPUT_PORT_EXT *ext = g_mouhid_dev->DeviceExtension;
    KeInitializeSpinLock(&ext->Lock);
    ext->LowerDevice = lower;
    ext->IsMouse = TRUE;
    g_mouhid_invoke4 = MiAllocateSystemImageInvoke4(L"mouhid.sys");
  }
  driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = mouse_control;
  driver->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = port_internal_control;
  return status;
}

static NTSTATUS NTAPI kbdclass_entry(PDRIVER_OBJECT driver,
                                     PUNICODE_STRING registry)
{
  PDEVICE_OBJECT lower = nullptr;
  NTSTATUS status = class_driver(
    driver, L"\\Device\\KeyboardClass0", sizeof(INPUT_CLASS_EXT), 0x0b,
    DO_BUFFERED_IO | DO_POWER_PAGABLE, g_kbdhid_dev, nullptr, &g_kbdclass_dev,
    &lower);
  driver->MajorFunction[IRP_MJ_READ] = class_read;
  driver->MajorFunction[IRP_MJ_CLEANUP] = class_cleanup;
  driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = keyboard_control;
  driver->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] =
    class_internal_control;
  if (NT_SUCCESS(status) && g_kbdclass_dev) {
    INPUT_CLASS_EXT *ext = g_kbdclass_dev->DeviceExtension;
    KeInitializeSpinLock(&ext->Lock);
    InitializeListHead(&ext->ReadQueue);
    ext->LowerDevice = lower;
    ext->IsMouse = FALSE;
    PVOID cb = MiAllocateSystemImageCallback(
      L"kbdclass.sys", (PVOID)KeyboardClassServiceCallback,
      "KeyboardClassServiceCallback");
    class_connect_port(
      g_kbdclass_dev, lower, FALSE,
      cb ? cb : (PVOID)KeyboardClassServiceCallback);
  }
  return status;
}

static NTSTATUS NTAPI mouclass_entry(PDRIVER_OBJECT driver,
                                     PUNICODE_STRING registry)
{
  PDEVICE_OBJECT lower = nullptr;
  NTSTATUS status = class_driver(
    driver, L"\\Device\\PointerClass0", sizeof(INPUT_CLASS_EXT), 0x0f,
    DO_BUFFERED_IO | DO_POWER_PAGABLE, g_mouhid_dev, nullptr, &g_mouclass_dev,
    &lower);
  driver->MajorFunction[IRP_MJ_READ] = class_read;
  driver->MajorFunction[IRP_MJ_CLEANUP] = class_cleanup;
  driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = mouse_control;
  driver->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] =
    class_internal_control;
  if (NT_SUCCESS(status) && g_mouclass_dev) {
    INPUT_CLASS_EXT *ext = g_mouclass_dev->DeviceExtension;
    KeInitializeSpinLock(&ext->Lock);
    InitializeListHead(&ext->ReadQueue);
    ext->LowerDevice = lower;
    ext->IsMouse = TRUE;
    PVOID cb = MiAllocateSystemImageCallback(
      L"mouclass.sys", (PVOID)MouseClassServiceCallback,
      "MouseClassServiceCallback");
    class_connect_port(
      g_mouclass_dev, lower, TRUE,
      cb ? cb : (PVOID)MouseClassServiceCallback);
  }
  return status;
}

static BOOLEAN g_have_nv;
static BOOLEAN g_have_amd;
static BOOLEAN g_have_intel64;
static BOOLEAN g_have_inteln64;
static BOOLEAN g_have_qc;
static BOOLEAN g_have_nvme;
static BOOLEAN g_have_ahci;
static BOOLEAN g_have_netwtw;
static BOOLEAN g_have_intcaudio;

#define IOCTL_BTH_GET_LOCAL_INFO 0x00410000u
#define IOCTL_BTH_GET_RADIO_INFO 0x00410004u
#define IOCTL_BTH_GET_DEVICE_INFO 0x00410008u
#define IOCTL_BTH_DISCONNECT_DEVICE 0x0041000Cu

typedef struct _BTH_DEVICE_INFO_K {
  ULONG flags;
  ULONG pad;
  ULONG64 address;
  ULONG classOfDevice;
  CHAR name[248];
  ULONG tail_pad;
} BTH_DEVICE_INFO_K;
static_assert(sizeof(BTH_DEVICE_INFO_K) == 0x110u);

#pragma pack(push, 1)
typedef struct _BTH_RADIO_INFO_K {
  ULONG64 lmpSupportedFeatures;
  USHORT mfg;
  USHORT lmpSubversion;
  UCHAR lmpVersion;
} BTH_RADIO_INFO_K;

typedef struct _BTH_LOCAL_RADIO_INFO_K {
  BTH_DEVICE_INFO_K localInfo;
  ULONG flags;
  USHORT hciRevision;
  UCHAR hciVersion;
  BTH_RADIO_INFO_K radioInfo;
} BTH_LOCAL_RADIO_INFO_K;
#pragma pack(pop)
static_assert(sizeof(BTH_RADIO_INFO_K) == 13u);
static_assert(sizeof(BTH_LOCAL_RADIO_INFO_K) == 0x124u);
static_assert(offsetof(BTH_LOCAL_RADIO_INFO_K, flags) == 0x110u);
static_assert(offsetof(BTH_LOCAL_RADIO_INFO_K, radioInfo.mfg) == 0x11Fu);
static_assert(
  offsetof(BTH_LOCAL_RADIO_INFO_K, radioInfo.lmpSubversion) == 0x121u);

static void bth_query_live(MimeBluetoothInfo *out)
{
  *out = g_bth_info;
  ULONG64 pa = MmAllocatePage();
  if (!pa) {
    return;
  }
  MimeBluetoothInfo *buf = HalPhysmap(pa);
  memset(buf, 0, sizeof(*buf));
  ULONG64 written = 0;
  ULONG64 rc = HalHypercall(
    MIME_HC_BLUETOOTH, pa, sizeof(*buf), 0, 0, 0, 0, &written);
  if (rc == MIME_HC_STATUS_OK &&
      written >= offsetof(MimeBluetoothInfo, devices) &&
      (buf->flags & MIME_BTH_RADIO_PRESENT)) {
    *out = *buf;
  }
  MmFreePage(pa);
}

static NTSTATUS NTAPI bthport_control(PDEVICE_OBJECT device, PIRP irp)
{
  (void)device;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
  ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
  PVOID sys_buf = irp->AssociatedIrp.SystemBuffer;
  NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
  ULONG_PTR information = 0;

  if (code == IOCTL_BTH_GET_LOCAL_INFO) {
    if (!sys_buf || out_len < sizeof(BTH_LOCAL_RADIO_INFO_K)) {
      status = STATUS_BUFFER_TOO_SMALL;
    }
    else {
      MimeBluetoothInfo live;
      bth_query_live(&live);
      BTH_LOCAL_RADIO_INFO_K info = {};
      info.localInfo.flags = 0x7u;
      info.localInfo.address = live.address & 0x0000FFFFFFFFFFFFull;
      info.localInfo.classOfDevice = live.class_of_device;
      const char *rname = live.name[0] ? live.name : "Bluetooth Radio";
      ULONG n = 0;
      while (n < 247 && rname[n]) {
        info.localInfo.name[n] = rname[n];
        n++;
      }
      info.localInfo.name[n] = 0;
      ULONG lflags = 0;
      if (live.flags & MIME_BTH_RADIO_DISCOVERABLE) {
        lflags |= 0x1u;
      }
      if (live.flags & (MIME_BTH_RADIO_CONNECTABLE | MIME_BTH_RADIO_POWERED)) {
        lflags |= 0x2u;
      }
      info.flags = lflags;
      info.hciRevision = live.lmp_subversion;
      info.hciVersion = live.lmp_version;
      info.radioInfo.lmpSupportedFeatures = 0xBFFECFFEFBFF87FFull;
      info.radioInfo.mfg = live.manufacturer;
      info.radioInfo.lmpSubversion = live.lmp_subversion;
      info.radioInfo.lmpVersion = live.lmp_version;
      memcpy(sys_buf, &info, sizeof(info));
      information = sizeof(info);
      status = STATUS_SUCCESS;
    }
  }
  else if (code == IOCTL_BTH_GET_RADIO_INFO) {
    if (!sys_buf || out_len < sizeof(BTH_RADIO_INFO_K)) {
      status = STATUS_BUFFER_TOO_SMALL;
    }
    else {
      MimeBluetoothInfo live;
      bth_query_live(&live);
      BTH_RADIO_INFO_K ri = {};
      ri.lmpSupportedFeatures = 0xBFFECFFEFBFF87FFull;
      ri.mfg = live.manufacturer;
      ri.lmpSubversion = live.lmp_subversion;
      ri.lmpVersion = live.lmp_version;
      memcpy(sys_buf, &ri, sizeof(ri));
      information = sizeof(ri);
      status = STATUS_SUCCESS;
    }
  }
  else if (code == IOCTL_BTH_GET_DEVICE_INFO) {
    if (!sys_buf || out_len < sizeof(ULONG)) {
      status = STATUS_BUFFER_TOO_SMALL;
    }
    else {
      MimeBluetoothInfo live;
      bth_query_live(&live);
      ULONG dcnt = live.device_count;
      if (dcnt > MIME_BTH_MAX_DEVICES) {
        dcnt = MIME_BTH_MAX_DEVICES;
      }
      ULONG valid = 0;
      for (ULONG i = 0; i < dcnt; i++) {
        if (live.devices[i].address & 0x0000FFFFFFFFFFFFull) {
          valid++;
        }
      }
      memcpy(sys_buf, &valid, sizeof(valid));
      ULONG fit = (out_len - (ULONG)sizeof(ULONG)) /
                  (ULONG)sizeof(BTH_DEVICE_INFO_K);
      ULONG written = 0;
      PUCHAR dst = (PUCHAR)sys_buf + sizeof(ULONG);
      for (ULONG i = 0; i < dcnt && written < fit; i++) {
        const MimeBluetoothDevice *d = &live.devices[i];
        ULONG64 addr = d->address & 0x0000FFFFFFFFFFFFull;
        if (!addr) {
          continue;
        }
        BTH_DEVICE_INFO_K item = {};
        item.flags = 0x1u | 0x2u;
        item.address = addr;
        item.classOfDevice = d->class_of_device;
        if (d->name[0]) {
          item.flags |= 0x4u;
          ULONG k = 0;
          while (k < 247 && d->name[k]) {
            item.name[k] = d->name[k];
            k++;
          }
          item.name[k] = 0;
        }
        if (d->flags & MIME_BTH_DEV_AUTHENTICATED) {
          item.flags |= 0x8u;
        }
        if (d->flags & MIME_BTH_DEV_REMEMBERED) {
          item.flags |= 0x10u;
        }
        if (d->flags & MIME_BTH_DEV_CONNECTED) {
          item.flags |= 0x20u;
        }
        memcpy(dst + written * sizeof(item), &item, sizeof(item));
        written++;
      }
      information = sizeof(ULONG) + written * sizeof(BTH_DEVICE_INFO_K);
      status = STATUS_SUCCESS;
    }
  }
  else if (code == IOCTL_BTH_DISCONNECT_DEVICE) {
    status = STATUS_SUCCESS;
  }

  irp->IoStatus.Status = status;
  irp->IoStatus.Information = information;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return status;
}

static NTSTATUS NTAPI bthport_entry(PDRIVER_OBJECT driver,
                                    PUNICODE_STRING registry)
{
  (void)registry;
  PDEVICE_OBJECT dev = nullptr;
  NTSTATUS status = class_driver(
    driver, L"\\Device\\BthPort0", 0, 0x00000041u, DO_BUFFERED_IO, nullptr,
    g_bth_radio_inst, &dev, nullptr);
  driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = bthport_control;
  return status;
}

static void drivers(void)
{
  g_have_nv = FALSE;
  g_have_amd = FALSE;
  g_have_intel64 = FALSE;
  g_have_inteln64 = FALSE;
  g_have_qc = FALSE;
  g_have_nvme = HalBootInfo->drive.is_nvme != 0;
  g_have_ahci = HalBootInfo->drive.is_nvme == 0;
  g_have_netwtw = FALSE;
  g_have_intcaudio = FALSE;

  IoCreateDriver(L"\\Driver\\HidUsb", hidusb_entry, nullptr);
  if (g_have_hidbth || g_bth_present) {
    IoCreateDriver(L"\\Driver\\HidBth", empty_driver, nullptr);
    IoCreateDriver(L"\\Driver\\BthEnum", empty_driver, nullptr);
  }
  if (g_bth_present) {
    IoCreateDriver(L"\\Driver\\BTHUSB", empty_driver, nullptr);
    IoCreateDriver(L"\\Driver\\BTHPORT", bthport_entry, nullptr);
  }
  if (g_have_hidi2c) {
    IoCreateDriver(L"\\Driver\\hidi2c", empty_driver, nullptr);
  }
  IoCreateDriver(L"\\Driver\\kbdhid", kbdhid_entry, nullptr);
  IoCreateDriver(L"\\Driver\\mouhid", mouhid_entry, nullptr);
  IoCreateDriver(L"\\Driver\\kbdclass", kbdclass_entry, nullptr);
  IoCreateDriver(L"\\Driver\\mouclass", mouclass_entry, nullptr);
  static const PCWSTR names[] = {
    L"\\Driver\\ACPI", L"\\Driver\\pci", L"\\Driver\\disk",
    L"\\Driver\\partmgr", L"\\Driver\\volmgr", L"\\Driver\\volsnap",
    L"\\Driver\\mountmgr", L"\\FileSystem\\FltMgr",
  };
  for (ULONG i = 0; i < RTL_NUMBER_OF(names); i++) {
    IoCreateDriver(names[i], empty_driver, nullptr);
  }
  if (HalBootInfo->host_battery_present) {
    IoCreateDriver(L"\\Driver\\CmBatt", empty_driver, nullptr);
  }
  if (g_have_i8042_kbd || g_have_i8042_mou ||
      (!g_hid_kbd_pdo && !g_hid_mou_pdo)) {
    IoCreateDriver(L"\\Driver\\i8042prt", empty_driver, nullptr);
  }
#if !defined(__aarch64__)
  WCHAR driver[32];
  _snwprintf(
    driver, RTL_NUMBER_OF(driver), L"\\Driver\\%ls",
    KiProcessorDevice().service);
  IoCreateDriver(driver, empty_driver, nullptr);
  const IOP_PCI_DEVICE *list;
  ULONG count = IopPciDevices(&list);
  BOOLEAN have_xhci = FALSE;
  for (ULONG i = 0; i < count; i++) {
    if (list[i].Class == 0x0C && list[i].Subclass == 0x03 &&
        list[i].Interface == 0x30) {
      have_xhci = TRUE;
    }
    if (list[i].Class == 0x01 && list[i].Subclass == 0x08) {
      g_have_nvme = TRUE;
    }
    if (list[i].Class == 0x01 && list[i].Subclass == 0x06) {
      g_have_ahci = TRUE;
    }
    if (list[i].Service) {
      if (!_wcsicmp(list[i].Service, L"storahci")) {
        g_have_ahci = TRUE;
      }
      if (!_wcsicmp(list[i].Service, L"netwtw")) {
        g_have_netwtw = TRUE;
      }
      if (!_wcsicmp(list[i].Service, L"IntcAudioBus")) {
        g_have_intcaudio = TRUE;
      }
    }
    BOOLEAN made = !list[i].Service || pci_gpu(&list[i]) ||
                   !_wcsicmp(list[i].Service, L"pci") ||
                   !_wcsicmp(list[i].Service, L"stornvme") ||
                   !_wcsicmp(list[i].Service, L"storahci") ||
                   !_wcsicmp(list[i].Service, L"BasicDisplay");
    for (ULONG j = 0; j < i && !made; j++) {
      made = list[j].Service && !_wcsicmp(list[j].Service, list[i].Service);
    }
    if (made) {
      continue;
    }
    WCHAR name[48] = L"\\Driver\\";
    wcscat(name, list[i].Service);
    IoCreateDriver(name, empty_driver, nullptr);
  }
  if (have_xhci) {
    IoCreateDriver(L"\\Driver\\USBHUB3", empty_driver, nullptr);
  }
#endif
  if (g_have_nvme) {
    IoCreateDriver(L"\\Driver\\stornvme", empty_driver, nullptr);
    driver_service(
      L"stornvme", L"System32\\drivers\\stornvme.sys", 0, L"SCSI miniport", 1,
      nullptr, nullptr);
    set_sz(
      SERVICES L"stornvme", L"DisplayName", REG_SZ,
      L"Standard NVM Express Controller");
  }
  if (g_have_ahci) {
    IoCreateDriver(L"\\Driver\\storahci", empty_driver, nullptr);
    driver_service(
      L"storahci", L"System32\\drivers\\storahci.sys", 0, L"SCSI miniport", 1,
      nullptr, nullptr);
    set_sz(
      SERVICES L"storahci", L"DisplayName", REG_SZ,
      L"Standard SATA AHCI Controller");
  }
  IoCreateDriver(L"\\Driver\\BasicDisplay", empty_driver, nullptr);
  IoCreateDriver(L"\\Driver\\BasicRender", empty_driver, nullptr);
  IoCreateDriver(L"\\Driver\\monitor", empty_driver, nullptr);
#if !defined(__aarch64__)
  if (!display_basic()) {
    for (ULONG i = 0; i < HalBootInfo->gpu_count && i < MIME_BOOT_GPUS; i++) {
      const MimeBootGpu *gpu = &HalBootInfo->gpus[i];
      if (!gpu_is_valid_wddm(gpu)) {
        continue;
      }
      if (gpu->vendor == 0x10DE && !g_have_nv) {
        IoCreateDriver(L"\\Driver\\nvlddmkm", empty_driver, nullptr);
        g_have_nv = TRUE;
      }
      else if (gpu->vendor == 0x1002 && !g_have_amd) {
        IoCreateDriver(L"\\Driver\\amdkmdag", empty_driver, nullptr);
        g_have_amd = TRUE;
      }
      else if (gpu->vendor == 0x5143 && !g_have_qc) {
        IoCreateDriver(L"\\Driver\\QCDX", empty_driver, nullptr);
        g_have_qc = TRUE;
      }
      else if (gpu->vendor == 0x8086) {
        if (intel_is_gen12_plus(gpu)) {
          if (!g_have_inteln64) {
            IoCreateDriver(L"\\Driver\\igdkmdn64", empty_driver, nullptr);
            g_have_inteln64 = TRUE;
          }
        }
        else if (!g_have_intel64) {
          IoCreateDriver(L"\\Driver\\igdkmd64", empty_driver, nullptr);
          g_have_intel64 = TRUE;
        }
      }
    }
  }
#endif
}

static void add_mounted_letter(PCWSTR md, WCHAR letter)
{
  UCHAR uid[24];
  ULONG uid_len = MountVolumeUniqueId(letter, uid);
  WCHAR dos[32];
  _snwprintf(dos, RTL_NUMBER_OF(dos) - 1, L"\\DosDevices\\%c:", letter);
  dos[RTL_NUMBER_OF(dos) - 1] = 0;
  set(md, dos, REG_BINARY, uid, uid_len);
  GUID vg;
  MountVolumeGuid(letter, &vg);
  WCHAR vol[64];
  _snwprintf(
    vol, RTL_NUMBER_OF(vol) - 1,
    L"\\??\\Volume{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
    vg.Data1, vg.Data2, vg.Data3, vg.Data4[0], vg.Data4[1], vg.Data4[2],
    vg.Data4[3], vg.Data4[4], vg.Data4[5], vg.Data4[6], vg.Data4[7]);
  vol[RTL_NUMBER_OF(vol) - 1] = 0;
  set(md, vol, REG_BINARY, uid, uid_len);
}

static void mounted_devices(void)
{
  PCWSTR md = L"\\REGISTRY\\MACHINE\\SYSTEM\\MountedDevices";
  CM_NODE *node = open_key(md);
  if (node) {
    CmpLoadValues(node);
    while (node->Values) {
      CmpDeleteValue(node, node->Values->Name, node->Values->NameLength);
    }
  }
  add_mounted_letter(md, L'C');
  MimeFsDrive *extra = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, MIME_FS_MAX_DRIVES * sizeof(MimeFsDrive),
    KI_TAG('M', 't', 'D', 'v'));
  if (extra) {
    ULONG64 extra_cnt = 0;
    if (HalHypercall(
          MIME_HC_FS_DRIVES, HalPhysicalOf(extra), MIME_FS_MAX_DRIVES,
          0, 0, 0, 0, &extra_cnt) == MIME_HC_STATUS_OK) {
      if (extra_cnt > MIME_FS_MAX_DRIVES) {
        extra_cnt = MIME_FS_MAX_DRIVES;
      }
      ULONG lo = MIME_FS_VOLUME_DRIVE + (MIME_FS_DRIVE_FIRST - 'A');
      ULONG hi = MIME_FS_VOLUME_DRIVE + (MIME_FS_DRIVE_LAST - 'A');
      for (ULONG i = 0; i < (ULONG)extra_cnt; i++) {
        if (extra[i].volume >= lo && extra[i].volume <= hi) {
          WCHAR letter =
            (WCHAR)(L'A' + (extra[i].volume - MIME_FS_VOLUME_DRIVE));
          add_mounted_letter(md, letter);
        }
      }
    }
    ExFreePool(extra);
  }
  UCHAR esp_guid[16];
  MimeGptPartGuid(&HalBootInfo->drive, 2, esp_guid);
  UCHAR esp_uid[24];
  memcpy(esp_uid, "DMIO:ID:", 8);
  memcpy(esp_uid + 8, esp_guid, 16);
  GUID evg;
  memcpy(&evg, esp_guid, sizeof(evg));
  WCHAR evol[64];
  _snwprintf(
    evol, RTL_NUMBER_OF(evol) - 1,
    L"\\??\\Volume{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
    evg.Data1, evg.Data2, evg.Data3, evg.Data4[0], evg.Data4[1],
    evg.Data4[2], evg.Data4[3], evg.Data4[4], evg.Data4[5], evg.Data4[6],
    evg.Data4[7]);
  evol[RTL_NUMBER_OF(evol) - 1] = 0;
  set(md, evol, REG_BINARY, esp_uid, sizeof(esp_uid));
}

static void hivelist(PCWSTR user, PCWSTR sid)
{
  static const PCWSTR hl = CONTROL L"\\hivelist";
  open_key(hl);
  set_sz(hl, L"\\REGISTRY\\MACHINE\\HARDWARE", REG_SZ, L"");
  set_sz(
    hl, L"\\REGISTRY\\MACHINE\\BCD00000000", REG_SZ,
    L"\\Device\\HarddiskVolume2\\EFI\\Microsoft\\Boot\\BCD");
  set_sz(
    hl, L"\\REGISTRY\\MACHINE\\SYSTEM", REG_SZ,
    L"\\Device\\HarddiskVolume1\\Windows\\System32\\config\\SYSTEM");
  set_sz(
    hl, L"\\REGISTRY\\MACHINE\\SOFTWARE", REG_SZ,
    L"\\Device\\HarddiskVolume1\\Windows\\System32\\config\\SOFTWARE");
  set_sz(
    hl, L"\\REGISTRY\\MACHINE\\SAM", REG_SZ,
    L"\\Device\\HarddiskVolume1\\Windows\\System32\\config\\SAM");
  set_sz(
    hl, L"\\REGISTRY\\MACHINE\\SECURITY", REG_SZ,
    L"\\Device\\HarddiskVolume1\\Windows\\System32\\config\\SECURITY");
  set_sz(
    hl, L"\\REGISTRY\\USER\\.DEFAULT", REG_SZ,
    L"\\Device\\HarddiskVolume1\\Windows\\System32\\config\\DEFAULT");
  set_sz(
    hl, L"\\REGISTRY\\USER\\S-1-5-19", REG_SZ,
    L"\\Device\\HarddiskVolume1\\Windows\\ServiceProfiles\\LocalService"
    L"\\NTUSER.DAT");
  set_sz(
    hl, L"\\REGISTRY\\USER\\S-1-5-20", REG_SZ,
    L"\\Device\\HarddiskVolume1\\Windows\\ServiceProfiles\\NetworkService"
    L"\\NTUSER.DAT");
  WCHAR key[128] = {};
  WCHAR val[200] = {};
  _snwprintf(key, RTL_NUMBER_OF(key) - 1, L"\\REGISTRY\\USER\\%ls", sid);
  _snwprintf(
    val, RTL_NUMBER_OF(val) - 1,
    L"\\Device\\HarddiskVolume1\\Users\\%ls\\NTUSER.DAT", user);
  set_sz(hl, key, REG_SZ, val);
  _snwprintf(
    key, RTL_NUMBER_OF(key) - 1, L"\\REGISTRY\\USER\\%ls_Classes", sid);
  _snwprintf(
    val, RTL_NUMBER_OF(val) - 1,
    L"\\Device\\HarddiskVolume1\\Users\\%ls\\AppData\\Local\\Microsoft"
    L"\\Windows\\UsrClass.dat",
    user);
  set_sz(hl, key, REG_SZ, val);
}

static void net_fmt_ip4(const UCHAR b[4], WCHAR out[20])
{
  _snwprintf(out, 19, L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
  out[19] = 0;
}

static void net_fmt_mask4(UCHAR prefix, WCHAR out[20])
{
  ULONG m = prefix >= 32 ? 0xFFFFFFFFu : (prefix ? (~0u << (32 - prefix)) : 0u);
  _snwprintf(
    out, 19, L"%u.%u.%u.%u", (m >> 24) & 0xFFu, (m >> 16) & 0xFFu,
    (m >> 8) & 0xFFu, m & 0xFFu);
  out[19] = 0;
}

static void set_multi1(PCWSTR path, PCWSTR name, PCWSTR text)
{
  WCHAR buf[128] = {};
  SIZE_T len = wcslen(text);
  if (len + 2 > RTL_NUMBER_OF(buf)) {
    len = RTL_NUMBER_OF(buf) - 2;
  }
  memcpy(buf, text, len * sizeof(WCHAR));
  buf[len] = 0;
  buf[len + 1] = 0;
  set(path, name, REG_MULTI_SZ, buf, (ULONG)(len + 2) * sizeof(WCHAR));
}

static BOOLEAN wcsistr_hit(PCWSTR hay, PCWSTR needle)
{
  SIZE_T nlen = wcslen(needle);
  if (!nlen)
    return FALSE;
  for (PCWSTR p = hay; *p; p++) {
    if (!_wcsnicmp(p, needle, nlen))
      return TRUE;
  }
  return FALSE;
}

static void nic_driver_for_vendor(USHORT vendor, BOOLEAN is_wifi,
                                  PCWSTR *out_mfr, PCWSTR *out_svc)
{
  switch (vendor) {
  case 0x8086:
    *out_mfr = L"Intel";
    *out_svc = is_wifi ? L"Netwtw10" : L"e1dexpress";
    return;
  case 0x10EC:
    *out_mfr = L"Realtek";
    *out_svc = is_wifi ? L"rtwlane601" : L"rt640x64";
    return;
  case 0x14E4:
    *out_mfr = L"Broadcom";
    *out_svc = is_wifi ? L"BCMWL63A" : L"b57nd60a";
    return;
  case 0x14C3:
    *out_mfr = L"MediaTek";
    *out_svc = is_wifi ? L"mtkwl6ex" : L"NetAdapterCx";
    return;
  case 0x17CB:
  case 0x168C:
  case 0x1969:
    *out_mfr = L"Qualcomm Atheros";
    *out_svc = is_wifi ? L"Qcamain10x64" : L"L1C63x64";
    return;
  case 0x1D6A:
  case 0x11AB:
    *out_mfr = L"Marvell";
    *out_svc = L"aqnic650";
    return;
  case 0x15B3:
    *out_mfr = L"Mellanox";
    *out_svc = L"mlx5";
    return;
  default:
    return;
  }
}

static void nic_driver_from_desc(PCWSTR desc, BOOLEAN is_wifi, PCWSTR *out_mfr,
                                 PCWSTR *out_svc)
{
  if (wcsistr_hit(desc, L"Realtek"))
    nic_driver_for_vendor(0x10EC, is_wifi, out_mfr, out_svc);
  else if (wcsistr_hit(desc, L"Intel"))
    nic_driver_for_vendor(0x8086, is_wifi, out_mfr, out_svc);
  else if (wcsistr_hit(desc, L"Broadcom"))
    nic_driver_for_vendor(0x14E4, is_wifi, out_mfr, out_svc);
  else if (wcsistr_hit(desc, L"MediaTek"))
    nic_driver_for_vendor(0x14C3, is_wifi, out_mfr, out_svc);
  else if (wcsistr_hit(desc, L"Qualcomm") || wcsistr_hit(desc, L"Atheros") ||
           wcsistr_hit(desc, L"Killer"))
    nic_driver_for_vendor(0x17CB, is_wifi, out_mfr, out_svc);
  else if (wcsistr_hit(desc, L"Marvell") || wcsistr_hit(desc, L"Aquantia"))
    nic_driver_for_vendor(0x1D6A, is_wifi, out_mfr, out_svc);
  else if (wcsistr_hit(desc, L"Mellanox") || wcsistr_hit(desc, L"ConnectX"))
    nic_driver_for_vendor(0x15B3, is_wifi, out_mfr, out_svc);
}

static void network_registry(void)
{
  MIME_AFD_CONFIG *c = AfdCopyConfig();
  if (!c) {
    return;
  }
  const MIME_AFD_LINK *links = (const MIME_AFD_LINK *)(c + 1);
  ULONG link_cnt = c->Links;
  ULONG addr_cnt = c->Addresses;
  ULONG route_cnt = c->Routes;
  SIZE_T room = c->Size > sizeof(*c) ? c->Size - sizeof(*c) : 0;
  if (link_cnt > room / sizeof(MIME_AFD_LINK)) {
    link_cnt = (ULONG)(room / sizeof(MIME_AFD_LINK));
  }
  room -= link_cnt * sizeof(MIME_AFD_LINK);
  if (addr_cnt > room / sizeof(MIME_AFD_LINK_ADDRESS)) {
    addr_cnt = (ULONG)(room / sizeof(MIME_AFD_LINK_ADDRESS));
  }
  room -= addr_cnt * sizeof(MIME_AFD_LINK_ADDRESS);
  if (route_cnt > room / sizeof(MIME_AFD_ROUTE)) {
    route_cnt = (ULONG)(room / sizeof(MIME_AFD_ROUTE));
  }
  const MIME_AFD_LINK_ADDRESS *addrs =
    (const MIME_AFD_LINK_ADDRESS *)(links + link_cnt);
  const MIME_AFD_ROUTE *routes = (const MIME_AFD_ROUTE *)(addrs + addr_cnt);

  WCHAR dns_list[128] = {};
  for (ULONG i = 0; i < c->Servers && i < MIME_AFD_MAX_DNS; i++) {
    const MIME_AFD_ADDRESS *s = &c->Server[i];
    if (s->Family != 2) {
      continue;
    }
    const UCHAR *b = s->Data + 2;
    if (b[0] == 127 || !(b[0] | b[1] | b[2] | b[3])) {
      continue;
    }
    WCHAR ip[20];
    net_fmt_ip4(b, ip);
    SIZE_T cur = wcslen(dns_list);
    if (cur + wcslen(ip) + 2 < RTL_NUMBER_OF(dns_list)) {
      if (cur) {
        dns_list[cur++] = L' ';
      }
      wcscpy(dns_list + cur, ip);
    }
  }
  WCHAR dom[64] = {};
  widen(dom, RTL_NUMBER_OF(dom), c->Domain);
  set_sz(SERVICES L"Tcpip\\Parameters", L"DhcpNameServer", REG_SZ, dns_list);
  set_sz(SERVICES L"Tcpip\\Parameters", L"Domain", REG_SZ, dom);

  static const PCWSTR net_cls =
    CONTROL L"\\Class\\{4d36e972-e325-11ce-bfc1-08002be10318}";
  ULONG slot = 0;
  for (ULONG i = 0; i < link_cnt; i++) {
    const MIME_AFD_LINK *l = &links[i];
    if ((l->Flags & MIME_AFD_IF_LOOPBACK) ||
        l->Type == MIME_AFD_LINK_LOOPBACK || !l->Name[0]) {
      continue;
    }
    GUID guid;
    MimeNetGuid(&guid, "adapter ", l->Name);
    char gstr[39] = {};
    MimeNetGuidString(gstr, &guid);
    WCHAR wg[44] = {};
    widen(wg, RTL_NUMBER_OF(wg), gstr);

    WCHAR desc[96] = {};
    if (l->Description[0]) {
      widen(desc, RTL_NUMBER_OF(desc), l->Description);
    }
    else {
      wcscpy(
        desc, l->Type == MIME_AFD_LINK_WIRELESS ? L"Wireless Network Adapter"
                                                : L"Ethernet Network Adapter");
    }
    BOOLEAN is_wifi = l->Type == MIME_AFD_LINK_WIRELESS;
    PCWSTR pci_svc = nullptr;
    PCWSTR pci_mfr = nullptr;
    PCWSTR pci_hwid = nullptr;
#if !defined(__aarch64__)
    {
      const IOP_PCI_DEVICE *plist = nullptr;
      ULONG pcnt = IopPciDevices(&plist);
      ULONG want_idx = slot;
      ULONG seen = 0;
      for (ULONG p = 0; p < pcnt; p++) {
        if (plist[p].Class != 0x02) {
          continue;
        }
        BOOLEAN p_wifi = plist[p].Subclass == 0x80;
        if (p_wifi != is_wifi) {
          continue;
        }
        if (seen++ == want_idx || !pci_hwid) {
          pci_svc = plist[p].Service;
          pci_mfr = plist[p].Manufacturer;
          pci_hwid = plist[p].HardwareIds;
          if (!pci_svc || !pci_svc[0])
            nic_driver_for_vendor(plist[p].Vendor, is_wifi, &pci_mfr, &pci_svc);
          if (seen - 1 == want_idx) {
            break;
          }
        }
      }
    }
#endif
    if (!pci_svc || !pci_svc[0])
      nic_driver_from_desc(desc, is_wifi, &pci_mfr, &pci_svc);
    WCHAR ckey[180] = {};
    _snwprintf(ckey, RTL_NUMBER_OF(ckey) - 1, L"%ls\\%04u", net_cls, slot++);
    set_sz(ckey, L"NetCfgInstanceId", REG_SZ, wg);
    set_sz(ckey, L"DriverDesc", REG_SZ, desc);
    CM_NODE *cn = CmpOpenPath(ckey, FALSE);
    if (!cn || !NT_SUCCESS(CmpLoadValues(cn)) ||
        !CmpFindValue(cn, L"ProviderName", 12)) {
      set_sz(
        ckey, L"ProviderName", REG_SZ,
        (pci_mfr && pci_mfr[0]) ? pci_mfr : L"Microsoft");
    }
    if (pci_hwid && pci_hwid[0]) {
      set_sz(ckey, L"MatchingDeviceId", REG_SZ, pci_hwid);
      set_sz(ckey, L"ComponentId", REG_SZ, pci_hwid);
    }
    set_dword(ckey, L"NetLuidIndex", 32768u + l->Index);
    set_dword(ckey, L"*IfType", is_wifi ? 71u : 6u);
    set_dword(ckey, L"*MediaType", is_wifi ? 16u : 0u);
    set_dword(ckey, L"*PhysicalMediaType", is_wifi ? 9u : 14u);
    set_dword(ckey, L"Characteristics", 0x84u);
    WCHAR ndi[200] = {};
    _snwprintf(ndi, RTL_NUMBER_OF(ndi) - 1, L"%ls\\Ndi", ckey);
    PCWSTR svc_name = (pci_svc && pci_svc[0]) ? pci_svc : L"NetAdapterCx";
    set_sz(ndi, L"Service", REG_SZ, svc_name);
    WCHAR ndi_if[220] = {};
    _snwprintf(ndi_if, RTL_NUMBER_OF(ndi_if) - 1, L"%ls\\Interfaces", ndi);
    set_sz(
      ndi_if, L"LowerRange", REG_SZ,
      is_wifi ? L"wlan,ethernet,vwifi" : L"ethernet");
    set_sz(ndi_if, L"UpperRange", REG_SZ, L"ndis5");

    WCHAR ikey[200] = {};
    _snwprintf(
      ikey, RTL_NUMBER_OF(ikey) - 1,
      SERVICES L"Tcpip\\Parameters\\Interfaces\\%ls", wg);
    WCHAR ip_s[20] = L"0.0.0.0";
    WCHAR mask_s[20] = L"0.0.0.0";
    WCHAR gw_s[20] = L"";
    WCHAR dhcp_s[20] = L"0.0.0.0";
    BOOLEAN have_ip = FALSE;
    BOOLEAN is_dhcp = TRUE;
    for (ULONG k = 0; k < addr_cnt; k++) {
      if (addrs[k].Index == l->Index && addrs[k].Address.Family == 2) {
        net_fmt_ip4(addrs[k].Address.Data + 2, ip_s);
        net_fmt_mask4(addrs[k].Prefix, mask_s);
        have_ip = TRUE;
        is_dhcp = (addrs[k].Flags & MIME_AFD_ADDR_DYNAMIC) != 0;
        break;
      }
    }
    for (ULONG k = 0; k < route_cnt; k++) {
      if (routes[k].Index == l->Index && routes[k].Destination.Family == 2 &&
          routes[k].Prefix == 0) {
        net_fmt_ip4(routes[k].Gateway.Data + 2, gw_s);
        break;
      }
    }
    if (l->DhcpServer[0] || l->DhcpServer[1] || l->DhcpServer[2] ||
        l->DhcpServer[3]) {
      net_fmt_ip4(l->DhcpServer, dhcp_s);
      is_dhcp = TRUE;
    }
    else if (gw_s[0]) {
      wcscpy(dhcp_s, gw_s);
    }
    ULONG lease = l->DhcpLease ? l->DhcpLease : 86400u;
    ULONG obtained = (ULONG)l->DhcpObtained;
    set_dword(ikey, L"EnableDHCP", is_dhcp ? 1u : 0u);
    set_sz(ikey, L"DhcpIPAddress", REG_SZ, have_ip ? ip_s : L"0.0.0.0");
    set_sz(ikey, L"DhcpSubnetMask", REG_SZ, have_ip ? mask_s : L"0.0.0.0");
    set_multi1(ikey, L"IPAddress", is_dhcp ? L"0.0.0.0" : ip_s);
    set_multi1(ikey, L"SubnetMask", is_dhcp ? L"0.0.0.0" : mask_s);
    if (gw_s[0]) {
      set_multi1(ikey, L"DhcpDefaultGateway", gw_s);
    }
    set_sz(ikey, L"DhcpServer", REG_SZ, dhcp_s);
    set_sz(ikey, L"DhcpNameServer", REG_SZ, dns_list);
    set_sz(ikey, L"NameServer", REG_SZ, L"");
    set_sz(ikey, L"DhcpDomain", REG_SZ, dom);
    set_sz(ikey, L"Domain", REG_SZ, L"");
    set_dword(ikey, L"Lease", lease);
    if (obtained) {
      set_dword(ikey, L"LeaseObtainedTime", obtained);
      set_dword(ikey, L"T1", obtained + lease / 2);
      set_dword(ikey, L"T2", obtained + (lease * 7) / 8);
      set_dword(ikey, L"LeaseTerminatesTime", obtained + lease);
    }
    set_dword(ikey, L"RegistrationEnabled", 1u);
    set_dword(ikey, L"RegisterAdapterName", 0u);
    set_dword(ikey, L"UseZeroBroadcast", 0u);

    WCHAR akey[200] = {};
    _snwprintf(
      akey, RTL_NUMBER_OF(akey) - 1,
      SERVICES L"Tcpip\\Parameters\\Adapters\\%ls", wg);
    WCHAR cfg[96] = {};
    _snwprintf(
      cfg, RTL_NUMBER_OF(cfg) - 1,
      L"Tcpip\\Parameters\\Interfaces\\%ls", wg);
    set_multi1(akey, L"IpConfig", cfg);
  }
  ExFreePool(c);
}

void CmpSpecialize(void)
{
    WCHAR computer[16], user[24], sid[96] = {};
    widen(computer, RTL_NUMBER_OF(computer), HalBootInfo->computer_name);
    widen(user, RTL_NUMBER_OF(user), HalBootInfo->user_name);
    _snwprintf(sid, RTL_NUMBER_OF(sid) - 1, L"S-1-5-21-%u-%u-%u-1001", HalBootInfo->user_sid[0],
               HalBootInfo->user_sid[1], HalBootInfo->user_sid[2]);
    ExAcquireFastMutex(&CmpLock);
    version_data(user);
    identity(computer, user, sid);
    security_policy();
    feature_cache();
    service_profiles();
    volatile_environment(computer, user, sid);
    state_repository_user(sid);
    shell_state(sid);
    {
        WCHAR layers[200] = {};
        open_key(NT_CURRENT_VERSION L"\\AppCompatFlags\\Layers");
        _snwprintf(layers, RTL_NUMBER_OF(layers) - 1,
                   L"\\REGISTRY\\USER\\%ls\\Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers", sid);
        open_key(layers);
    }
    machine_guid();
    firmware();
    boot_configuration();
    acpi_description();
    display_adapter();
    time_zone();
    locale(sid);
    hardware();
    devices();
    drivers();
    network_registry();
    mounted_devices();
    hivelist(user, sid);
    processor_environment();
    CmpUnlock();
    UNICODE_STRING z_link = RTL_CONSTANT_STRING(L"\\GLOBAL??\\Z:");
    IoDeleteSymbolicLink(&z_link);
    if (!g_have_i8042_kbd) {
      delete_key_tree(ENUM L"ACPI\\PNP0303");
    }
    if (!g_have_i8042_mou) {
      delete_key_tree(ENUM L"ACPI\\PNP0F13");
    }
    if (!HalBootInfo->host_battery_present) {
      delete_key_tree(ENUM L"ACPI\\PNP0C0A");
      delete_key_tree(SERVICES L"CmBatt");
    }
    if (!g_have_nv) {
      delete_key_tree(SERVICES L"nvlddmkm");
      delete_key_tree(
        L"\\REGISTRY\\MACHINE\\SOFTWARE\\NVIDIA Corporation\\Global\\NGXCore");
    }
    else {
      ExAcquireFastMutex(&CmpLock);
      set_sz(SERVICES L"nvlddmkm\\NGXCore", L"NGXPath", REG_SZ,
             L"C:\\Windows\\System32");
      set_sz(
        L"\\REGISTRY\\MACHINE\\SOFTWARE\\NVIDIA Corporation\\Global\\NGXCore",
        L"FullPath", REG_SZ, L"C:\\Windows\\System32");
      CmpUnlock();
    }
    if (!g_have_amd) {
      delete_key_tree(SERVICES L"amdkmdag");
    }
    if (!g_have_intel64) {
      delete_key_tree(SERVICES L"igdkmd64");
    }
    if (!g_have_inteln64) {
      delete_key_tree(SERVICES L"igdkmdn64");
    }
    if (!g_have_qc) {
      delete_key_tree(SERVICES L"QCDX");
    }
    if (!g_have_nvme) {
      delete_key_tree(SERVICES L"stornvme");
    }
    if (!g_have_netwtw) {
      delete_key_tree(SERVICES L"netwtw");
    }
    if (!g_have_intcaudio) {
      delete_key_tree(SERVICES L"IntcAudioBus");
    }
    if (!HalBootInfo->hvci_enabled) {
      delete_key_tree(
        L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\CI\\State");
    }
    ULONG64 tpm_present = 0;
    HalHypercall(MIME_HC_TPM, MIME_TPM_OP_PRESENT, 0, 0, 0, 0, 0, &tpm_present);
    if (!tpm_present || (HalBootInfo->host_tpm_hid[0] && _stricmp(HalBootInfo->host_tpm_hid, "MSFT0101") != 0))
        delete_key_tree(ENUM L"ACPI\\MSFT0101");
}
