#pragma once

static inline ULONG64 MimeDefaultWarpVersion(void)
{
  return ((ULONG64)MIME_NT_MAJOR_VERSION << 48) |
         ((ULONG64)MIME_NT_MINOR_VERSION << 32) |
         ((ULONG64)MIME_NT_BUILD_NUMBER << 16);
}

static inline ULONG MimeGpuHashLower(const char *text, ULONG length)
{
  ULONG h = 2166136261u;
  for (ULONG i = 0; i < length; i++) {
    UCHAR c = (UCHAR)text[i];
    if (c >= 'A' && c <= 'Z') {
      c = (UCHAR)(c - 'A' + 'a');
    }
    h = (h ^ c) * 16777619u;
  }
  return h;
}

static inline BOOL MimeGpuCodename(const char *text, ULONG length)
{
  static const struct {
    UCHAR len;
    ULONG hash;
  } tags[] = {
    {4, 0xAA00CCE7u},
    {4, 0x9FAA943Au},
    {4, 0x1119A78Cu},
    {3, 0x147922EAu},
    {3, 0x1D29D8B0u},
    {4, 0xBD1B8E57u},
    {6, 0xE05BB9DBu},
    {5, 0xCE279BDFu},
    {10, 0x6FC990D7u},
    {11, 0x74428FEAu},
    {8, 0x33A6ED85u},
    {5, 0xA19A8CA6u},
    {5, 0x54F7C149u},
    {4, 0x25857FF8u},
    {5, 0x22F4EBECu},
    {8, 0x31A116F7u},
    {11, 0x472BD8E9u},
    {5, 0xC6919DDDu},
    {6, 0xCA61390Au},
    {4, 0x2EA984A6u},
    {8, 0xC321286Eu},
    {7, 0x6C718E96u},
    {8, 0x5F87CC70u},
    {8, 0xDF6E01A9u},
    {9, 0x17CEB3F7u},
    {7, 0x3F94A192u},
    {4, 0x03E34570u},
    {8, 0x85FC5836u},
    {5, 0x20F00917u},
    {5, 0xFC59438Fu},
    {9, 0xF90BC918u},
    {3, 0x9AFD41A0u},
    {3, 0x333905DCu},
    {3, 0x4ED8C069u},
    {3, 0xC5827318u},
    {3, 0x376F2622u},
    {3, 0x5A53BA69u},
    {3, 0x4F764297u},
    {3, 0x83C21EEDu},
    {3, 0x28540A37u},
    {3, 0x29540BCAu},
    {3, 0xC22B7DE5u},
    {3, 0x7304909Cu},
    {3, 0x0C76A410u},
    {3, 0x7BE106ABu},
    {3, 0x2BF42C22u},
    {3, 0xEE924B53u},
    {3, 0x7E7F8A9Cu},
    {3, 0xC3CB0C92u},
    {3, 0x4D172602u},
    {3, 0x63B0A36Cu},
    {3, 0x01920FC1u},
    {3, 0x97FD093Cu},
    {3, 0xBA33C012u},
  };
  if (!length) {
    return FALSE;
  }
  for (ULONG i = 0; i < (ULONG)(sizeof(tags) / sizeof(tags[0])); i++) {
    ULONG n = tags[i].len;
    if (length >= n &&
        (length == n || text[n] == ' ' || text[n] == '-' ||
         text[n] == '/' || text[n] == ',') &&
        MimeGpuHashLower(text, n) == tags[i].hash) {
      return TRUE;
    }
  }
  return FALSE;
}

static inline void MimeGpuName(const char *name, WCHAR *out, ULONG count)
{
  ULONG length = 0;
  while (name[length]) {
    length++;
  }
  if (length > 5 && MimeGpuHashLower(name, 5) == 0x66425D45u) {
    name += 5;
    length -= 5;
  }
  while (length > 3 && name[length - 1] == ')') {
    ULONG open = length - 1;
    while (open && name[open] != '(') {
      open--;
    }
    if (open > 1 && name[open - 1] == ' ' &&
        MimeGpuCodename(name + open + 1, length - open - 2)) {
      length = open - 1;
    }
    else {
      break;
    }
  }
  ULONG n = 0;
  for (; n < length && n + 1 < count; n++) {
    out[n] = (WCHAR)(unsigned char)name[n];
  }
  out[n] = 0;
  for (ULONG i = 0; i + 2 < n; i++) {
    if (out[i] != '(') {
      continue;
    }
    if (out[i + 1] == 'r' && out[i + 2] == ')') {
      out[i + 1] = 'R';
    }
    else if (i + 3 < n && out[i + 1] == 't' && out[i + 2] == 'm' &&
             out[i + 3] == ')') {
      out[i + 1] = 'T';
      out[i + 2] = 'M';
    }
  }
}

static inline ULONG MimeGpuMesaVersion(ULONG driver)
{
  return ((driver >> 22) & 0x3FFu) * 100u + ((driver >> 12) & 0x3FFu);
}

/* mesa's versions name no windows release, so each tells one of its time. */
static inline ULONG MimeGpuNvidiaVersion(ULONG driver, ULONG *major_out,
                                         ULONG *minor_out)
{
  static const struct {
    USHORT Mesa;
    ULONG Release;
  } releases[] = {
    {0, 55599},
    {2402, 56094},
    {2403, 56636},
    {2500, 57247},
    {2501, 57652},
    {2502, 58097},
    {2503, 58180},
  };
  ULONG major = (driver >> 22) & 0x3FFu;
  ULONG minor = (driver >> 14) & 0xFFu;
  if (minor > 99u)
    minor = 99u;
  ULONG combined = major * 100u + minor;
  if (combined < 45000u || combined > 99999u) {
    ULONG mesa = MimeGpuMesaVersion(driver);
    ULONG row = 0;
    while (row + 1 < RTL_NUMBER_OF(releases) &&
           mesa >= releases[row + 1].Mesa) {
      row++;
    }
    combined = releases[row].Release;
    major = combined / 100u;
    minor = combined % 100u;
  }
  if (major_out)
    *major_out = major;
  if (minor_out)
    *minor_out = minor;
  return combined;
}

typedef struct {
  USHORT Mesa;
  USHORT Year, Month, Revision;
  USHORT Build, SubBuild;
  USHORT VulkanPatch;
  ULONG GlDate;
} MIME_GPU_AMD_RELEASE;

/*
 * amd's own vulkan driver counts 2.0.patch, which is also what a program
 * reads back, so a patch leads to the release that ships it.
 */
static inline const MIME_GPU_AMD_RELEASE *MimeGpuAmdRelease(ULONG driver)
{
  static const MIME_GPU_AMD_RELEASE releases[] = {
    {0, 24, 7, 1, 11029, 1008, 302, 240711},
    {2402, 24, 8, 1, 11037, 4004, 310, 240822},
    {2403, 24, 12, 1, 12033, 1030, 317, 241127},
    {2500, 25, 3, 1, 13031, 3015, 331, 250220},
    {2501, 25, 5, 1, 21001, 9024, 342, 250417},
    {2502, 25, 8, 1, 21025, 1024, 353, 250723},
  };
  ULONG mesa = MimeGpuMesaVersion(driver);
  ULONG patch = driver & 0xFFFu;
  BOOL own = mesa == 200u;
  ULONG row = 0;
  while (row + 1 < RTL_NUMBER_OF(releases) &&
         (own ? patch >= releases[row + 1].VulkanPatch
              : mesa >= releases[row + 1].Mesa)) {
    row++;
  }
  return &releases[row];
}

static inline ULONG MimeGpuIntelBuild(ULONG driver)
{
  static const struct {
    USHORT Mesa, Build;
  } releases[] = {
    {0, 5768},
    {2402, 6127},
    {2403, 6325},
    {2500, 6647},
    {2501, 6790},
    {2502, 6987},
    {2503, 7026},
  };
  if ((driver >> 14) == 101u && (driver & 0x3FFFu) >= 1000u) {
    return driver & 0x3FFFu;
  }
  ULONG mesa = MimeGpuMesaVersion(driver);
  ULONG row = 0;
  while (row + 1 < RTL_NUMBER_OF(releases) &&
         mesa >= releases[row + 1].Mesa) {
    row++;
  }
  return releases[row].Build;
}

static inline void MimeGpuDriverVersion(ULONG vendor, ULONG driver,
                                        USHORT version[4])
{
  if (vendor == 0x5143) {
    version[0] = 31;
    version[1] = 0;
    version[2] = 63;
    version[3] = 7;
    return;
  }
  version[0] = 32;
  version[1] = 0;
  if (vendor == 0x10DE) {
    ULONG n = MimeGpuNvidiaVersion(driver, nullptr, nullptr);
    version[2] = (USHORT)(10u + n / 10000u);
    version[3] = (USHORT)(n % 10000u);
    return;
  }
  if (vendor == 0x1002) {
    const MIME_GPU_AMD_RELEASE *release = MimeGpuAmdRelease(driver);
    version[2] = release->Build;
    version[3] = release->SubBuild;
    return;
  }
  if (vendor == 0x8086) {
    version[2] = 101;
    version[3] = (USHORT)MimeGpuIntelBuild(driver);
    return;
  }
  ULONG major = (driver >> 22) & 0x7Fu;
  ULONG minor = (driver >> 12) & 0x3FFu;
  ULONG patch = driver & 0xFFFu;
  version[2] = (USHORT)(100u + major);
  version[3] = (USHORT)(1000u + (minor * 100u + patch) % 8000u);
}

static inline ULONG MimeGpuVulkanDriverVersion(ULONG vendor, ULONG driver)
{
  if (vendor == 0x10DE) {
    ULONG maj = 0, min = 0;
    MimeGpuNvidiaVersion(driver, &maj, &min);
    return (maj << 22) | (min << 14);
  }
  if (vendor == 0x5143) {
    return (31u << 22) | (63u << 12) | 7u;
  }
  if (vendor == 0x8086) {
    return (101u << 14) | (MimeGpuIntelBuild(driver) & 0x3FFFu);
  }
  if (vendor == 0x1002) {
    return (2u << 22) | MimeGpuAmdRelease(driver)->VulkanPatch;
  }
  USHORT parts[4] = {};
  MimeGpuDriverVersion(vendor, driver, parts);
  return ((ULONG)parts[0] << 22) | ((ULONG)parts[2] << 12) |
         ((ULONG)parts[3] & 0xFFFu);
}

/* the company that ships the vendor's windows driver, as its package names itself. */
static inline const WCHAR *MimeGpuProvider(ULONG vendor)
{
    switch (vendor) {
    case 0x10DE:
        return L"NVIDIA";
    case 0x1002:
        return L"Advanced Micro Devices, Inc.";
    case 0x8086:
        return L"Intel Corporation";
    default:
        return L"Microsoft";
    }
}
