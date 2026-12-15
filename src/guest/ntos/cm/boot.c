/*
 * specializes the template hives for this installation, as windows setup
 * does once and the kernel and session manager redo at each boot: version data,
 * machine and user identity, hardware description, processor variables.
 */
#include "cm.h"
#define MIME_KERNEL_PNP
#include <crypto/crypto.h>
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
/* the data names the x64 system's native folders and build, an arm64 system has its own. */
static void native_names(void)
{
    set_sz(NT_CURRENT_VERSION, L"BuildLabEx", REG_SZ, L"26100.1.arm64fre.ge_release.240331-1435");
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
    static const PCWSTR current = L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion";
    set_sz(current, L"ProgramFilesDir (Arm)", REG_SZ, L"C:\\Program Files (Arm)");
    set_sz(current, L"CommonFilesDir (Arm)", REG_SZ, L"C:\\Program Files (Arm)\\Common Files");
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
  _snwprintf(build, RTL_NUMBER_OF(build) - 1, L"%u", MIME_NT_BUILD_NUMBER);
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
    mime_sha256.update(&ctx, "MimeProductId", 13);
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

  for (ULONG i = 0; i < RTL_NUMBER_OF(keys); i++) {
    PCWSTR key = keys[i];
    set_sz(key, L"SystemRoot", REG_SZ, L"C:\\Windows");
    set_sz(key, L"PathName", REG_SZ, L"C:\\Windows");
    set_sz(key, L"CurrentType", REG_SZ, L"Multiprocessor Free");
    set_sz(key, L"CurrentBuild", REG_SZ, build);
    set_sz(key, L"CurrentBuildNumber", REG_SZ, build);
    set_dword(key, L"CurrentMajorVersionNumber", MIME_NT_MAJOR_VERSION);
    set_dword(key, L"CurrentMinorVersionNumber", MIME_NT_MINOR_VERSION);
    set_dword(key, L"InstallDate", install_unix);
    set_qword(key, L"InstallTime", installed);
    set_sz(key, L"RegisteredOwner", REG_SZ, user);
    set_sz(key, L"RegisteredOrganization", REG_SZ, L"");
    set_sz(key, L"ProductId", REG_SZ, product_id);
    set(key, L"DigitalProductId", REG_BINARY, dpid, sizeof(dpid));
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
#endif
}

/* where fetched feature packages are staged, on the host share so no mime folder appears on C:. */
static void feature_cache(void)
{
    if (!HalBootInfo->feature_cache[0])
        return;
    WCHAR path[260];
    widen(path, RTL_NUMBER_OF(path), HalBootInfo->feature_cache);
    set_sz(L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WindowsFeatures", L"Cache",
           REG_SZ, path);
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
    if (KiProcessorMhz())
      set_dword(path, L"~MHz", KiProcessorMhz());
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
    /* HARDWARE\RESOURCEMAP\System Resources\Physical Memory\.Translated: REG_RESOURCE_LIST of guest RAM. */
    {
        extern NTSTATUS NTAPI RtlCmEncodeMemIoResource(PCM_PARTIAL_RESOURCE_DESCRIPTOR descriptor, UCHAR type,
                                                       ULONGLONG length, ULONGLONG start);
        struct {
            ULONG Count;
            ULONG InterfaceType;
            ULONG BusNumber;
            USHORT Version;
            USHORT Revision;
            ULONG PartialCount;
            CM_PARTIAL_RESOURCE_DESCRIPTOR Desc;
        } list = {
            .Count = 1,
            .InterfaceType = 0, /* Internal */
            .BusNumber = 0,
            .Version = 1,
            .Revision = 1,
            .PartialCount = 1,
        };
        static_assert(offsetof(typeof(list), Desc) == 20);
        list.Desc.ShareDisposition = 1; /* CmResourceShareDeviceExclusive */
        list.Desc.Flags = 0;            /* CM_RESOURCE_MEMORY_READ_WRITE */
        ULONG64 phys_ram = (HalBootInfo->phys_ram_size &&
                            HalBootInfo->phys_ram_size <= HalBootInfo->ram_size)
          ? HalBootInfo->phys_ram_size
          : HalBootInfo->ram_size;
        if (NT_SUCCESS(RtlCmEncodeMemIoResource(
              &list.Desc, CmResourceTypeMemory, phys_ram,
              HalBootInfo->ram_base))) {
            set(L"\\REGISTRY\\MACHINE\\HARDWARE\\RESOURCEMAP\\System Resources\\Physical Memory", L".Translated",
                8 /* REG_RESOURCE_LIST */, &list, sizeof(list));
        }
        if (NT_SUCCESS(RtlCmEncodeMemIoResource(
              &list.Desc, CmResourceTypeMemory, PAGE_SIZE, 0))) {
            set(L"\\REGISTRY\\MACHINE\\HARDWARE\\RESOURCEMAP\\System Resources\\Loader Reserved",
                L".Raw", 8 /* REG_RESOURCE_LIST */, &list, sizeof(list));
            set(L"\\REGISTRY\\MACHINE\\HARDWARE\\RESOURCEMAP\\System Resources\\Loader Reserved",
                L".Translated", 8 /* REG_RESOURCE_LIST */, &list, sizeof(list));
        }
    }
    {
        static const PCWSTR scsi_port =
          L"\\REGISTRY\\MACHINE\\HARDWARE\\DEVICEMAP\\Scsi\\Scsi Port 0";
        static const PCWSTR scsi_lun =
          L"\\REGISTRY\\MACHINE\\HARDWARE\\DEVICEMAP\\Scsi\\Scsi Port 0\\"
          L"Scsi Bus 0\\Target Id 0\\Logical Unit Id 0";
        set_sz(scsi_port, L"Driver", REG_SZ,
               HalBootInfo->drive.is_nvme ? L"stornvme" : L"storahci");
        set_dword(scsi_port, L"FirstBusTimeScanInMs", 1);
        set_dword(scsi_port, L"DMAEnabled", 1);
        WCHAR ident[48] = {};
        WCHAR serial[32] = {};
        for (ULONG i = 0; i < 47 && HalBootInfo->drive.model[i]; i++)
          ident[i] = (WCHAR)(UCHAR)HalBootInfo->drive.model[i];
        for (ULONG i = 0; i < 31 && HalBootInfo->drive.serial[i]; i++)
          serial[i] = (WCHAR)(UCHAR)HalBootInfo->drive.serial[i];
        set_sz(scsi_lun, L"Identifier", REG_SZ,
               ident[0] ? ident : L"NVMe    SSD");
        if (serial[0])
          set_sz(scsi_lun, L"SerialNumber", REG_SZ, serial);
        set_sz(scsi_lun, L"Type", REG_SZ, L"DiskPeripheral");
        set_sz(scsi_lun, L"DeviceName", REG_SZ, L"PhysicalDrive0");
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
    prof_key, L"HwProfileGuid", "MimeHwProfileGuid", FALSE, mg_braced,
    nullptr, nullptr, hw_prof);

  static const WCHAR sqm_key[] =
    L"\\REGISTRY\\MACHINE\\SOFTWARE\\Microsoft\\SQMClient";
  WCHAR sqm_id[44] = {};
  persist_unique_braced_guid(
    sqm_key, L"MachineId", "MimeSqmMachineId", TRUE, mg_braced, hw_prof,
    nullptr, sqm_id);

  static const WCHAR hwcfg_root[] =
    L"\\REGISTRY\\MACHINE\\SYSTEM\\HardwareConfig";
  WCHAR hwcfg_guid[44] = {};
  persist_unique_braced_guid(
    hwcfg_root, L"LastConfig", "MimeHardwareConfigGuid", FALSE, mg_braced,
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
    set_dword(sb_root, L"AvailableUpdates", 0x402u);
    PCWSTR sb_state =
        L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control"
        L"\\SecureBoot\\State";
    open_key(sb_state);
    set_dword(sb_state, L"UEFISecureBootEnabled",
              HalBootInfo->sb_enabled ? 1u : 0u);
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
    _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"%ls\\Elements\\%08X", obj, id);
    open_key(path);
    ULONG format = (id >> 24) & 0xFu;
    if (format == 6) {
        UCHAR flag = value ? 1 : 0;
        set(path, L"Element", REG_BINARY, &flag, sizeof(flag));
    } else {
        set(path, L"Element", REG_BINARY, &value, sizeof(value));
    }
}

static void bcd_element_sz(PCWSTR obj, ULONG id, PCWSTR text)
{
  WCHAR path[180];
  _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"%ls\\Elements\\%08X", obj, id);
  open_key(path);
  set_sz(path, L"Element", REG_SZ, text);
}

static void bcd_element_multi_list(PCWSTR obj, ULONG id, const PCWSTR *items,
                                   ULONG count)
{
  WCHAR path[180];
  _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"%ls\\Elements\\%08X", obj, id);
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
  _snwprintf(path, RTL_NUMBER_OF(path) - 1, L"%ls\\Elements\\%08X", obj, id);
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
  bcd_derive_guid(resume_raw, "MimeBcdResume", 1);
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
    {0x16000060, 1},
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
    if (hv_launch) {
      bcd_element(loader_targets[t], 0x250000F4, 4);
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
} GPU_DRIVER;

static GPU_DRIVER gpu_driver(ULONG vendor) {
  switch (vendor) {
    case 0x10DE:
      return (GPU_DRIVER){L"nvlddmkm", L"Section048", L"nv-vk"};
    case 0x1002:
      return (GPU_DRIVER){L"amdkmdag", L"ati2mtag_R7000", L"amd-vulkan"};
    case 0x8086:
      return (GPU_DRIVER){L"igdkmd64", L"iigd_dch", L"igvk"};
    default:
      return (GPU_DRIVER){L"BasicDisplay", L"MSBDA", L"vk-icd", L"display.inf"};
  }
}
#endif

#define SERVICES L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Services\\"
#define ENUM L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\"
#define DISPLAY_CLASS_KEY CONTROL L"\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}"
#define MONITOR_CLASS_KEY CONTROL L"\\Class\\{4d36e96e-e325-11ce-bfc1-08002be10318}"
#define BASIC_DISPLAY_INSTANCE L"ROOT\\BasicDisplay\\0000"
#define set_multi(path, name, text) set(path, name, REG_MULTI_SZ, text, sizeof(text))
#define WARP_DRIVER_VERSION 0x000A000065F4265Aull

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
  static WCHAR ids[3][40];
  if (slot >= 3) {
    slot = 0;
  }
  if (!ids[slot][0]) {
    derive_braced_guid("MimeVideoId", (UCHAR)slot, ids[slot]);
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
  return !HalBootInfo->gpu_count;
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
    for (ULONG i = 0; !display_basic() && i < HalBootInfo->gpu_count && i < MIME_BOOT_GPUS; i++) {
        const MimeBootGpu *gpu = &HalBootInfo->gpus[i];
        if (gpu->bus == d->Bus && (gpu->slot & 0xFF) == d->Devfn && gpu->vendor == d->Vendor && gpu->device == d->Device)
            return gpu;
    }
    return nullptr;
}

/* what windows' basic display adapter drives: the first vga or xga controller, which display.inf matches. */
static const IOP_PCI_DEVICE *pci_basic_display(void)
{
    const IOP_PCI_DEVICE *list;
    ULONG count = IopPciDevices(&list);
    for (ULONG i = 0; display_basic() && i < count; i++)
        if (list[i].Class == 0x03 && list[i].Subclass <= 0x01)
            return &list[i];
    return nullptr;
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
static void video_device_map(void)
{
  static const PCWSTR map = L"\\REGISTRY\\MACHINE\\HARDWARE\\DEVICEMAP\\VIDEO";
  static const ULONG numbers[2] = {0, 1};
  ULONG last = 1;
  WCHAR video0[180] = {};
  _snwprintf(
    video0, RTL_NUMBER_OF(video0) - 1,
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\"
    L"Video\\%ls\\0000",
    video_id_str(0));
  set_sz(map, L"\\Device\\Video0", REG_SZ, video0);
  set_dword(map, L"MaxObjectNumber", last);
  set(
    map, L"ObjectNumberList", REG_BINARY, numbers, (last + 1) * sizeof(ULONG));
  set_sz(
    map, L"\\Device\\Video1", REG_SZ,
    L"\\REGISTRY\\MACHINE\\SYSTEM\\ControlSet001\\Services\\BasicDisplay");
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
    driver_key(key, desc, L"Microsoft", L"6-21-2006", 0x01C694C5A38C8000,
               L"10.0.26100.1", L"monitor.inf", section, matching, 0);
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

static void monitor_edid(ULONG index, ULONG width, ULONG height, ULONG hz, ULONG width_mm, ULONG height_mm,
                         const USHORT *name, UCHAR edid[128])
{
    static const UCHAR head[] = {
        0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00,
        0x41, 0xD0,             /* "PNP", five bits a letter. */
        0xFF, 0x09,             /* the product, 09FF. */
        0x00, 0x00, 0x00, 0x00, /* the serial number, the monitor's index below. */
        0x01, 0x22,             /* the first week of 2024. */
        0x01, 0x04,             /* edid 1.4. */
        0xA5,                   /* digital, eight bits a color, displayport. */
        0x00, 0x00,             /* the size in centimeters, below. */
        0x78,                   /* gamma 2.2. */
        0x06,                   /* srgb, and the first timing is the native one. */
        0xEE, 0x91, 0xA3, 0x54, 0x4C, 0x99, 0x26, 0x0F, 0x50, 0x54, /* the srgb primaries. */
        0x00, 0x00, 0x00,       /* no established timings. */
        0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    };
    memset(edid, 0, 128);
    memcpy(edid, head, sizeof(head));
    edid[12] = (UCHAR)(index + 1);
    edid[21] = (UCHAR)(width_mm / 10);
    edid[22] = (UCHAR)(height_mm / 10);
    /* a reader derives millimeters from these and rejects a zero, so an unknown physical size still gets one. */
    if (!edid[21])
        edid[21] = 34;
    if (!edid[22])
        edid[22] = 19;
    if (!width || !height || width > 4095 || height > 4095) {
        width = 1920;
        height = 1080;
    }
    if (hz < 24 || hz > 500)
        hz = 60;
    /* reduced blanking: 160 pixels a line, and the lines 460 microseconds take, or the porches and the sync at least. */
    ULONG hblank = 160, hfront = 48, hsync = 32, vfront = 3;
    ULONG vsync = width * 3 == height * 4 ? 4 : width * 10 == height * 16 ? 6 : 5;
    ULONG vblank, clock;
    for (;;) {
        ULONG line_ns = (1000000000 / hz - 460000) / height;
        vblank = 460000 / line_ns + 1;
        if (vblank < vfront + vsync + 6)
            vblank = vfront + vsync + 6;
        clock = (ULONG)((ULONG64)(width + hblank) * (height + vblank) * hz / 10000);
        /* the pixel clock has sixteen bits of ten kilohertz: a mode past it is told at sixty hertz. */
        if (clock <= 0xFFFF || hz == 60)
            break;
        hz = 60;
    }
    if (clock > 0xFFFF)
        clock = 0xFFFF;
    UCHAR *t = edid + 54;
    t[0] = (UCHAR)clock;
    t[1] = (UCHAR)(clock >> 8);
    t[2] = (UCHAR)width;
    t[3] = (UCHAR)hblank;
    t[4] = (UCHAR)((width >> 8) << 4 | hblank >> 8);
    t[5] = (UCHAR)height;
    t[6] = (UCHAR)vblank;
    t[7] = (UCHAR)((height >> 8) << 4 | vblank >> 8);
    t[8] = (UCHAR)hfront;
    t[9] = (UCHAR)hsync;
    t[10] = (UCHAR)(vfront << 4 | vsync);
    t[12] = (UCHAR)width_mm;
    t[13] = (UCHAR)height_mm;
    t[14] = (UCHAR)((width_mm >> 8 & 15) << 4 | (height_mm >> 8 & 15));
    t[17] = 0x1A; /* separate syncs, the horizontal one positive. */
    UCHAR *range = edid + 72;
    ULONG line_khz = clock * 10 / (width + hblank);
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
    for (; chars < 13 && name && name[chars] >= 0x20 && name[chars] < 0x7F; chars++)
        label[5 + chars] = (UCHAR)name[chars];
    if (!chars) {
        memcpy(label + 5, "Monitor", 7);
        chars = 7;
    }
    if (chars < 13) {
        label[5 + chars] = 0x0A;
        memset(label + 6 + chars, 0x20, 12 - chars);
    }
    edid[108 + 3] = 0x10;
    UCHAR sum = 0;
    for (ULONG i = 0; i < 127; i++)
        sum += edid[i];
    edid[127] = (UCHAR)(0 - sum);
}

/*
 * the monitors of the host under the adapter that drives them, each with the instance user32 names it by and the
 * edid a real one leaves in its device key. returns how many there are.
 */
static void monitor_friendly(const UCHAR *edid, WCHAR out[32]);
static void monitor_name(const UCHAR *edid, WCHAR name[16]);

static const MimeBootEdid *find_monitor_edid(const MimeMonitor *m, ULONG index)
{
  ULONG count = HalBootInfo->monitor_edid_count;
  if (count > MIME_BOOT_EDIDS)
    count = MIME_BOOT_EDIDS;
  if (m && m->name[0]) {
    for (ULONG j = 0; j < count; j++) {
      const MimeBootEdid *e = &HalBootInfo->monitor_edids[j];
      if (!e->connector[0] || e->size < 128 || e->size > sizeof(e->data))
        continue;
      ULONG k = 0;
      BOOLEAN match = TRUE;
      while (k < 31 && (m->name[k] || e->connector[k])) {
        WCHAR a = m->name[k];
        WCHAR b = (UCHAR)e->connector[k];
        if (a >= L'A' && a <= L'Z')
          a = (WCHAR)(a - L'A' + L'a');
        if (b >= L'A' && b <= L'Z')
          b = (WCHAR)(b - L'A' + L'a');
        if (a != b) {
          match = FALSE;
          break;
        }
        k++;
      }
      if (match)
        return e;
    }
  }
  if (index < count && HalBootInfo->monitor_edids[index].size >= 128 &&
      HalBootInfo->monitor_edids[index].size <= 256)
    return &HalBootInfo->monitor_edids[index];
  return nullptr;
}

static ULONG host_monitors(PCWSTR parent, ULONG level)
{
    WCHAR prefix[32];
    IopParentIdPrefix(parent, level, prefix, RTL_NUMBER_OF(prefix));
    ULONG count = 0;
    MimeMonitor *list = MmAllocateContiguousPages(4096);
    if (list) {
        ULONG64 value = 0;
        memset(list, 0, MIME_MAX_MONITORS * sizeof(MimeMonitor));
        if (HalMimeHypercall(MIME_HC_MONITORS, (ULONG64)MmGetPhysicalAddress(list).QuadPart, MIME_MAX_MONITORS, 0, 0, 0, 0,
                             &value) == MIME_HC_STATUS_OK &&
            value <= MIME_MAX_MONITORS)
            count = (ULONG)value;
    }
    MimeMonitor only = {};
    if (!count) {
        /* before the host has its monitors, the display of the boot information is the one there is. */
        only.rect.right = (int32_t)HalBootInfo->display.width;
        only.rect.bottom = (int32_t)HalBootInfo->display.height;
        only.refresh_hz = HalBootInfo->display.refresh_hz;
        count = 1;
    }
    for (ULONG i = 0; i < count; i++) {
        const MimeMonitor *m = list && !only.rect.right ? &list[i] : &only;
        UCHAR edid[256] = {};
        ULONG edid_len = 128;
        WCHAR number[8] = {}, instance[64] = {};
        ULONG mw = (ULONG)(m->rect.right - m->rect.left);
        ULONG mh = (ULONG)(m->rect.bottom - m->rect.top);
        WCHAR container[40] = {};
        derive_braced_guid("MimeMonitorContainer", (UCHAR)i, container);
        _snwprintf(number, RTL_NUMBER_OF(number) - 1, L"%04u", i);
        if (display_plain_monitor()) {
            _snwprintf(instance, RTL_NUMBER_OF(instance) - 1,
                       L"DISPLAY\\Default_Monitor\\%ls&UID%u", prefix, i);
            monitor(number, instance, L"Generic Non-PnP Monitor",
                    L"NonPnPMonitor.Install", L"MONITOR\\Default_Monitor",
                    L"MONITOR\\Default_Monitor\0",
                    sizeof(L"MONITOR\\Default_Monitor\0"), L"Generic Monitor",
                    i, container, parent, nullptr, 0, mw, mh);
            continue;
        }
        WCHAR name[16] = L"PNP09FF", class[24] = L"MONITOR\\PNP09FF",
              friendly[32] = L"Generic PnP Monitor";
        const MimeBootEdid *host_edid = find_monitor_edid(m, i);
        if (host_edid) {
          edid_len = host_edid->size;
          memcpy(edid, host_edid->data, edid_len);
          monitor_name(edid, name);
          _snwprintf(class, RTL_NUMBER_OF(class) - 1, L"MONITOR\\%ls", name);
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
          _snwprintf(class, RTL_NUMBER_OF(class) - 1, L"MONITOR\\%ls", name);
          monitor_friendly(edid, friendly);
          if (!friendly[0]) {
            memcpy(friendly, L"Generic PnP Monitor",
                   sizeof(L"Generic PnP Monitor"));
          }
        }
        else {
          monitor_edid(i, mw, mh, m->refresh_hz, m->width_mm, m->height_mm,
                       m->name, edid);
        }
        WCHAR cls[26] = {};
        memcpy(cls, class, sizeof(cls));
        _snwprintf(instance, RTL_NUMBER_OF(instance) - 1,
                   L"DISPLAY\\%ls\\%ls&UID%u", name, prefix, i);
        monitor(number, instance, friendly, L"PnPMonitor.Install", L"*PNP09FF",
                cls, sizeof(cls), L"Generic Monitor", i, container, parent,
                edid, edid_len, mw, mh);
    }
    if (list)
        MmFreeContiguousPages(list, 4096);
    return count;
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
        if (edid[at] || edid[at + 1] || edid[at + 2] || edid[at + 3] != 0xFC || edid[at + 4])
            continue;
        ULONG n = 0;
        for (; n < 13 && edid[at + 5 + n]; n++)
            out[n] = edid[at + 5 + n];
        while (n && out[n - 1] == ' ')
            n--;
        out[n] = 0;
        return;
    }
}

/* the two drivers windows always runs on the root bus, whatever drives the display: its fallback and warp's kernel half. */
static void root_display_drivers(void)
{
    PCWSTR root_vids[2] = {video_id_str(1), video_id_str(2)};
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
    driver_service(L"BasicDisplay",
                   L"\\SystemRoot\\System32\\DriverStore\\FileRepository\\basicdisplay.inf_amd64_9f34636ebdd89def\\BasicDisplay.sys",
                   1, L"Video", 1, L"ROOT\\BasicDisplay\\0000", display_basic() ? basic_display_instance() : nullptr);
    set_multi(SERVICES L"BasicDisplay", L"Owners", L"display.inf\0basicdisplay.inf\0");
    set_dword(SERVICES L"BasicDisplay\\Parameters", L"SingleDeviceInstall", 1);
    driver_service(L"BasicRender",
                   L"\\SystemRoot\\System32\\DriverStore\\FileRepository"
                   L"\\basicrender.inf_amd64_cf45ae7c2c82746d"
                   L"\\BasicRender.sys",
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
  PCWSTR render_vid = video_id_str(2);
  WCHAR video_sub[180] = {};
  _snwprintf(
    video_sub, RTL_NUMBER_OF(video_sub) - 1, CONTROL L"\\Video\\%ls\\0000",
    vid);
  PCWSTR keys[] = {DISPLAY_CLASS_KEY L"\\0000", video_sub};
  for (ULONG i = 0; i < RTL_NUMBER_OF(keys); i++) {
    driver_key(
      keys[i], L"Microsoft Basic Display Adapter", L"Microsoft", L"6-21-2006",
      0x01C694C5A38C8000, L"10.0.26100.1", L"display.inf", L"MSBDA",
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
  video_device_map();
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
  PCWSTR vid = video_id_str(0);
  PCWSTR render_vid = video_id_str(2);
  WCHAR video_sub[180] = {};
  _snwprintf(
    video_sub, RTL_NUMBER_OF(video_sub) - 1, CONTROL L"\\Video\\%ls\\0000",
    vid);
  ULONG luid_base = boot_luid_base();
  ULONG64 drv_ft = HalBootInfo->install_filetime
    ? HalBootInfo->install_filetime
    : KeBootFiletime;
  WCHAR drv_date[24] = {};
  ULONG64 drv_date_data = 0;
  format_driver_date(drv_ft, drv_date, &drv_date_data);
  ULONG gpu_n = HalBootInfo->gpu_count < MIME_BOOT_GPUS
    ? HalBootInfo->gpu_count
    : MIME_BOOT_GPUS;
  for (ULONG g = 0; g < gpu_n; g++) {
    const MimeBootGpu *gpu = &HalBootInfo->gpus[g];
    WCHAR name[128], version[48] = {}, hardware[96], ckey[180] = {};
    WCHAR inf[24] = {};
    USHORT parts[4];
    MimeGpuName(gpu->name, name, RTL_NUMBER_OF(name));
    MimeGpuDriverVersion(gpu->vendor, gpu->driver_version, parts);
    _snwprintf(
      version, RTL_NUMBER_OF(version) - 1, L"%u.%u.%u.%u", parts[0], parts[1],
      parts[2], parts[3]);
    GPU_DRIVER driver = gpu_driver(gpu->vendor);
    if (driver.inf)
      wcscpy(inf, driver.inf);
    else
      _snwprintf(inf, RTL_NUMBER_OF(inf) - 1, L"oem%u.inf", 4u + g);
    gpu_hardware_id(gpu, hardware, RTL_NUMBER_OF(hardware));
    _snwprintf(ckey, RTL_NUMBER_OF(ckey) - 1, L"%ls\\%04u",
               DISPLAY_CLASS_KEY, g);
    if (g == 0) {
      ULONG64 ver64 = ((ULONG64)parts[0] << 48) | ((ULONG64)parts[1] << 32) |
        ((ULONG64)parts[2] << 16) | (ULONG64)parts[3];
      video_key(vid, driver.service, name, 0, DISPLAY_DRIVER);
      video_device_map();
      directx_adapter(
        vid, name, gpu->vendor, gpu->device, ver64, 0x1, luid_base,
        gpu->memory);
      directx_adapter(
        render_vid, L"Microsoft Basic Render Driver", 0x1414, 0x8C,
        WARP_DRIVER_VERSION, 0x105, luid_base + MIME_BOOT_GPUS, 0);
    }
    WCHAR icd[64] = {}, icd_wow[64] = {};
    _snwprintf(icd, RTL_NUMBER_OF(icd) - 2,
               L"C:\\Windows\\System32\\%ls64.json", driver.icd);
    _snwprintf(icd_wow, RTL_NUMBER_OF(icd_wow) - 2,
               L"C:\\Windows\\SysWOW64\\%ls32.json", driver.icd);
    PCWSTR targets[2] = {ckey, g == 0 ? video_sub : nullptr};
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
      set_qword(targets[i], L"HardwareInformation.qwMemorySize", gpu->memory);
      set(targets[i], L"HardwareInformation.AdapterString", REG_BINARY, name,
          (ULONG)(wcslen(name) + 1) * sizeof(WCHAR));
      set(targets[i], L"VulkanDriverName", REG_MULTI_SZ, icd,
          (ULONG)(wcslen(icd) + 2) * sizeof(WCHAR));
      set(targets[i], L"VulkanDriverNameWoW", REG_MULTI_SZ, icd_wow,
          (ULONG)(wcslen(icd_wow) + 2) * sizeof(WCHAR));
    }
  }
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
    mime_sha256.update(&ctx, "MimeMachineGuid", 15);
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
    if (!data || size < 36)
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

static WCHAR g_hid_kbd_instance[80];
static WCHAR g_hid_mou_instance[80];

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
/* the class a firmware tpm of a modern machine enrolls under, and the interface its driver publishes. */
#define SECURITY_DEVICES_CLASS L"{d94ee5d8-d189-4994-83d2-f68d7d41b0e6}"
static const GUID GUID_DEVINTERFACE_TPM = {0xd45b4e28, 0xb3f5, 0x4a1f, {0x8b, 0xc1, 0xe0, 0xc1, 0x4d, 0xb9, 0xe1, 0x2d}};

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
    p.DeviceDesc = p.FriendlyName = name;
    p.Manufacturer = MimeGpuProvider(gpu->vendor);
    p.Service = gpu_driver(gpu->vendor).service;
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
    ULONG idx = gpu ? (ULONG)(gpu - HalBootInfo->gpus) : 0;
    WCHAR drv[64] = {};
    _snwprintf(drv, RTL_NUMBER_OF(drv) - 1, L"%ls\\%04u", DISPLAY_CLASS, idx);
    set_sz(path, L"Driver", REG_SZ, drv);
    if (gpu == HalBootInfo->gpus || basic) {
      wcscat(path, L"\\Device Parameters");
      set_sz(path, L"VideoID", REG_SZ, video_id_str(0));
      host_monitors(d->Instance, d->Level);
    }
    return;
  }
  if (p.ClassGuid && p.ClassGuid[0])
    bind_class_driver(path, p.ClassGuid, p.DeviceDesc, p.Manufacturer);
}

static void usb_root_hubs(const IOP_PCI_DEVICE *list, ULONG count)
{
  for (ULONG i = 0; i < count; i++) {
    const IOP_PCI_DEVICE *d = &list[i];
    if (d->Class != 0x0C || d->Subclass != 0x03 || d->Interface != 0x30)
      continue;
    WCHAR prefix[32] = L"4&1a2b3c4d&0";
    IopParentIdPrefix(d->Instance, d->Level, prefix, RTL_NUMBER_OF(prefix));
    WCHAR instance[160] = {};
    _snwprintf(instance, RTL_NUMBER_OF(instance) - 1,
               L"USB\\ROOT_HUB30\\%ls&0", prefix);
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
    if (gpu_on_bus(gpu))
      continue;
    WCHAR instance[160], hardware[100] = {}, name[128], location[64] = {};
    gpu_instance(gpu, instance, RTL_NUMBER_OF(instance));
    gpu_hardware_id(gpu, hardware, RTL_NUMBER_OF(hardware) - 1);
    MimeGpuName(gpu->name, name, RTL_NUMBER_OF(name));
    _snwprintf(location, RTL_NUMBER_OF(location) - 1,
               L"PCI bus %u, device %u, function %u", gpu->bus,
               gpu->slot >> 3, gpu->slot & 7);
    pnp(instance, root, name, hardware, L"Display", DISPLAY_CLASS,
        MimeGpuProvider(gpu->vendor), gpu_driver(gpu->vendor).service,
        location);
    WCHAR path[220] = ENUM;
    wcscat(path, instance);
    WCHAR drv[64] = {};
    _snwprintf(drv, RTL_NUMBER_OF(drv) - 1, L"%ls\\%04u", DISPLAY_CLASS, i);
    set_sz(path, L"Driver", REG_SZ, drv);
    if (i == 0) {
      host_monitors(instance, 4);
      wcscat(path, L"\\Device Parameters");
      set_sz(path, L"VideoID", REG_SZ, video_id_str(0));
    }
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
    host_monitors(BASIC_DISPLAY_INSTANCE, 4);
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

static void hid_input_register(
  const MimeBootHid *hid, BOOLEAN is_mouse, PCWSTR parent, WCHAR inst_out[80])
{
  USHORT vid = hid->vendor_id ? hid->vendor_id : 0x045Eu;
  USHORT pid = hid->product_id
    ? hid->product_id
    : (is_mouse ? 0x0040u : 0x0750u);
  ULONG id = hid_instance_hash(vid, pid, is_mouse);
  _snwprintf(
    inst_out, 79, L"HID\\VID_%04X&PID_%04X\\7&%08x&0&%04u",
    vid, pid, id, is_mouse ? 1u : 0u);
  inst_out[79] = 0;

  WCHAR desc[64] = {};
  if (hid->name[0]) {
    widen(desc, RTL_NUMBER_OF(desc), hid->name);
  }
  else {
    wcscpy(
      desc, is_mouse ? L"HID-compliant mouse" : L"HID Keyboard Device");
  }

  WCHAR hwids[192] = {};
  ULONG at = 0;
  at += (ULONG)_snwprintf(
    hwids + at, RTL_NUMBER_OF(hwids) - at - 2,
    L"HID\\VID_%04X&PID_%04X", vid, pid) + 1;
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
  pnp(inst_out, parent, desc, hwids, klass, guid, mfg, svc, L"");

  WCHAR path[240] = ENUM;
  wcscat(path, inst_out);
  set_dword(path, L"Capabilities", 0x80u);
  set_dword(path, L"ConfigFlags", 0u);
#if !defined(__aarch64__)
  bind_class_driver(path, guid, desc, L"Microsoft");
#endif
  MimePnpAddInterface(
    inst_out,
    is_mouse ? &GUID_DEVINTERFACE_MOUSE : &GUID_DEVINTERFACE_KEYBOARD,
    is_mouse ? L"\\Device\\PointerClass0" : L"\\Device\\KeyboardClass0");
}

static void devices(void)
{
  static const WCHAR root[] = L"ACPI\\PNP0A08\\0";
  pnp(root, nullptr, L"PCI Express Root Complex",
      L"ACPI\\PNP0A08\0ACPI\\PNP0A03\0", L"System", SYSTEM_CLASS, L"Microsoft",
      L"pci", L"PCI bus 0");
#if !defined(__aarch64__)
  g_class_slot_count = 0;
  const IOP_PCI_DEVICE *list;
  ULONG count = IopPciDevices(&list);
  for (ULONG i = 0; i < count; i++)
    pci_device(list, &list[i], root);
  usb_root_hubs(list, count);
  basic_display_devices(root);
  host_gpus(root);
#endif
  pnp(L"ACPI\\PNP0C01\\0", root, L"System board",
      L"ACPI\\PNP0C01\0*PNP0C01\0", L"System", SYSTEM_CLASS,
      L"(Standard system devices)", L"", L"");
  pnp(L"ACPI\\PNP0C02\\0", root, L"Motherboard resources",
      L"ACPI\\PNP0C02\0*PNP0C02\0", L"System", SYSTEM_CLASS,
      L"(Standard system devices)", L"", L"");
  pnp(L"ACPI\\PNP0103\\0", root, L"High precision event timer",
      L"ACPI\\PNP0103\0*PNP0103\0", L"System", SYSTEM_CLASS,
      L"(Standard system devices)", L"", L"");
  pnp(L"ACPI\\PNP0B00\\0", root, L"System CMOS/real time clock",
      L"ACPI\\PNP0B00\0*PNP0B00\0", L"System", SYSTEM_CLASS,
      L"(Standard system devices)", L"", L"");
  pnp(L"ACPI\\PNP0C0C\\2&daba3ff&0", root, L"ACPI Power Button",
      L"ACPI\\PNP0C0C\0*PNP0C0C\0", L"System", SYSTEM_CLASS,
      L"(Standard system devices)", L"", L"");
  hid_input_register(&HalBootInfo->hid_kbd, FALSE, root, g_hid_kbd_instance);
  hid_input_register(&HalBootInfo->hid_mou, TRUE, root, g_hid_mou_instance);
    if (HalBootInfo->host_battery_present) {
        pnp(L"ACPI\\PNP0C0A\\1", root, L"Microsoft ACPI-Compliant Control Method Battery", L"ACPI\\PNP0C0A\0",
            L"Battery", BATTERY_CLASS, L"Microsoft", L"CmBatt", L"");
    }
    pnp(L"ACPI\\PNP0C0B\\2", root, L"ACPI Thermal Zone", L"ACPI\\PNP0C0B\0", L"System", SYSTEM_CLASS,
        L"Microsoft", L"", L"");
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
        pnp(instance, root, L"Trusted Platform Module 2.0", hwids, L"SecurityDevices",
            SECURITY_DEVICES_CLASS, L"(Standard)", L"TPM", L"");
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
          bcd_derive_guid(ksr_bytes, "MimeTpmKsrGuid", 1);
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
    }
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static PDEVICE_OBJECT g_hid_kbd_pdo;
static PDEVICE_OBJECT g_hid_mou_pdo;
static PDEVICE_OBJECT g_kbdhid_dev;
static PDEVICE_OBJECT g_mouhid_dev;

static NTSTATUS class_driver(PDRIVER_OBJECT driver, PCWSTR device_name,
                             ULONG type, ULONG flags, PDEVICE_OBJECT lower,
                             PCWSTR pnp_instance, PDEVICE_OBJECT *out)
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
    driver, 64, name_ptr, type, 0, FALSE, &device);
  if (NT_SUCCESS(status)) {
    if (lower) {
      IoAttachDeviceToDeviceStack(device, lower);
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
  irp->IoStatus.Status = status;
  irp->IoStatus.Information = information;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return status;
}

static NTSTATUS NTAPI hidclass_entry(PDRIVER_OBJECT driver,
                                     PUNICODE_STRING registry)
{
  NTSTATUS status = class_driver(
    driver, nullptr, FILE_DEVICE_UNKNOWN, DO_BUS_ENUMERATED_DEVICE,
    nullptr, g_hid_kbd_instance, &g_hid_kbd_pdo);
  if (!NT_SUCCESS(status)) {
    return status;
  }
  return class_driver(
    driver, nullptr, FILE_DEVICE_UNKNOWN, DO_BUS_ENUMERATED_DEVICE,
    nullptr, g_hid_mou_instance, &g_hid_mou_pdo);
}

static NTSTATUS NTAPI kbdhid_entry(PDRIVER_OBJECT driver,
                                   PUNICODE_STRING registry)
{
  NTSTATUS status = class_driver(
    driver, nullptr, 0x0b, DO_BUFFERED_IO | DO_POWER_PAGABLE,
    g_hid_kbd_pdo, nullptr, &g_kbdhid_dev);
  driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = keyboard_control;
  return status;
}

static NTSTATUS NTAPI mouhid_entry(PDRIVER_OBJECT driver,
                                   PUNICODE_STRING registry)
{
  NTSTATUS status = class_driver(
    driver, nullptr, 0x0f, DO_BUFFERED_IO | DO_POWER_PAGABLE,
    g_hid_mou_pdo, nullptr, &g_mouhid_dev);
  driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = mouse_control;
  return status;
}

static NTSTATUS NTAPI kbdclass_entry(PDRIVER_OBJECT driver,
                                     PUNICODE_STRING registry)
{
  NTSTATUS status = class_driver(
    driver, L"\\Device\\KeyboardClass0", 0x0b,
    DO_BUFFERED_IO | DO_POWER_PAGABLE, g_kbdhid_dev, nullptr, nullptr);
  driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = keyboard_control;
  return status;
}

static NTSTATUS NTAPI mouclass_entry(PDRIVER_OBJECT driver,
                                     PUNICODE_STRING registry)
{
  NTSTATUS status = class_driver(
    driver, L"\\Device\\PointerClass0", 0x0f,
    DO_BUFFERED_IO | DO_POWER_PAGABLE, g_mouhid_dev, nullptr, nullptr);
  driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = mouse_control;
  return status;
}

static void drivers(void)
{
    IoCreateDriver(L"\\Driver\\hidclass", hidclass_entry, nullptr);
    IoCreateDriver(L"\\Driver\\kbdhid", kbdhid_entry, nullptr);
    IoCreateDriver(L"\\Driver\\mouhid", mouhid_entry, nullptr);
    IoCreateDriver(L"\\Driver\\kbdclass", kbdclass_entry, nullptr);
    IoCreateDriver(L"\\Driver\\mouclass", mouclass_entry, nullptr);
    static const PCWSTR names[] = {
      L"\\Driver\\ACPI", L"\\Driver\\pci", L"\\Driver\\disk",
      L"\\Driver\\partmgr", L"\\Driver\\volmgr", L"\\Driver\\volsnap",
      L"\\Driver\\mountmgr", L"\\Driver\\stornvme", L"\\Driver\\CmBatt",
      L"\\FileSystem\\FltMgr",
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(names); i++) {
      IoCreateDriver(names[i], empty_driver, nullptr);
    }
    if (!g_hid_kbd_pdo && !g_hid_mou_pdo) {
      IoCreateDriver(L"\\Driver\\i8042prt", empty_driver, nullptr);
    }
#if !defined(__aarch64__)
    WCHAR driver[32];
    _snwprintf(driver, RTL_NUMBER_OF(driver), L"\\Driver\\%ls",
               KiProcessorDevice().service);
    IoCreateDriver(driver, empty_driver, nullptr);
    const IOP_PCI_DEVICE *list;
    ULONG count = IopPciDevices(&list);
    BOOLEAN have_xhci = FALSE;
    for (ULONG i = 0; i < count; i++) {
      if (list[i].Class == 0x0C && list[i].Subclass == 0x03 &&
          list[i].Interface == 0x30)
        have_xhci = TRUE;
      BOOLEAN made = !list[i].Service || pci_gpu(&list[i]) ||
                     !_wcsicmp(list[i].Service, L"pci") ||
                     !_wcsicmp(list[i].Service, L"stornvme") ||
                     !_wcsicmp(list[i].Service, L"BasicDisplay");
      for (ULONG j = 0; j < i && !made; j++)
        made = list[j].Service && !_wcsicmp(list[j].Service, list[i].Service);
      if (made)
        continue;
      WCHAR name[48] = L"\\Driver\\";
      wcscat(name, list[i].Service);
      IoCreateDriver(name, empty_driver, nullptr);
    }
    if (have_xhci)
      IoCreateDriver(L"\\Driver\\USBHUB3", empty_driver, nullptr);
#endif
    IoCreateDriver(L"\\Driver\\BasicDisplay", empty_driver, nullptr);
    IoCreateDriver(L"\\Driver\\BasicRender", empty_driver, nullptr);
    IoCreateDriver(L"\\Driver\\monitor", empty_driver, nullptr);
#if !defined(__aarch64__)
    if (!display_basic()) {
        BOOLEAN have_nv = FALSE, have_amd = FALSE, have_intel = FALSE;
        for (ULONG i = 0; i < HalBootInfo->gpu_count && i < MIME_BOOT_GPUS; i++) {
            ULONG v = HalBootInfo->gpus[i].vendor;
            if (v == 0x10DE && !have_nv) {
                IoCreateDriver(L"\\Driver\\nvlddmkm", empty_driver, nullptr);
                have_nv = TRUE;
            } else if (v == 0x1002 && !have_amd) {
                IoCreateDriver(L"\\Driver\\amdkmdag", empty_driver, nullptr);
                have_amd = TRUE;
            } else if (v == 0x8086 && !have_intel) {
                IoCreateDriver(L"\\Driver\\igdkmd64", empty_driver, nullptr);
                have_intel = TRUE;
            }
        }
    }
#endif
}

static void mounted_devices(void)
{
    PCWSTR md = L"\\REGISTRY\\MACHINE\\SYSTEM\\MountedDevices";
    CM_NODE *node = open_key(md);
    if (node) {
        CmpLoadValues(node);
        while (node->Values)
            CmpDeleteValue(node, node->Values->Name, node->Values->NameLength);
    }
    static const WCHAR letters[] = {L'C'};
    for (ULONG i = 0; i < RTL_NUMBER_OF(letters); i++) {
        WCHAR letter = letters[i];
        UCHAR uid[24];
        ULONG uid_len = MountVolumeUniqueId(letter, uid);
        WCHAR dos[32];
        _snwprintf(dos, RTL_NUMBER_OF(dos), L"\\DosDevices\\%c:", letter);
        set(md, dos, REG_BINARY, uid, uid_len);
        GUID vg;
        MountVolumeGuid(letter, &vg);
        WCHAR vol[64];
        _snwprintf(vol, RTL_NUMBER_OF(vol),
                   L"\\??\\Volume{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", vg.Data1, vg.Data2, vg.Data3,
                   vg.Data4[0], vg.Data4[1], vg.Data4[2], vg.Data4[3], vg.Data4[4], vg.Data4[5], vg.Data4[6],
                   vg.Data4[7]);
        set(md, vol, REG_BINARY, uid, uid_len);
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
        /* the compatibility layers of programs: both keys are there on Windows, empty. */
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
    mounted_devices();
    processor_environment();
    CmpUnlock();
    UNICODE_STRING z_link = RTL_CONSTANT_STRING(L"\\GLOBAL??\\Z:");
    IoDeleteSymbolicLink(&z_link);
    delete_key_tree(ENUM L"ACPI\\PNP0303");
    delete_key_tree(ENUM L"ACPI\\PNP0F13");
    if (!HalBootInfo->host_battery_present)
        delete_key_tree(ENUM L"ACPI\\PNP0C0A");
    if (!HalBootInfo->hvci_enabled) {
      delete_key_tree(
        L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control\\CI\\State");
    }
    ULONG64 tpm_present = 0;
    HalHypercall(MIME_HC_TPM, MIME_TPM_OP_PRESENT, 0, 0, 0, 0, 0, &tpm_present);
    if (!tpm_present || (HalBootInfo->host_tpm_hid[0] && _stricmp(HalBootInfo->host_tpm_hid, "MSFT0101") != 0))
        delete_key_tree(ENUM L"ACPI\\MSFT0101");
}
