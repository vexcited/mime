#pragma once

static inline ULONG64 MimeDefaultWarpVersion(void)
{
  return ((ULONG64)MIME_NT_MAJOR_VERSION << 48) |
         ((ULONG64)MIME_NT_MINOR_VERSION << 32) |
         ((ULONG64)MIME_NT_BUILD_NUMBER << 16);
}

static inline BOOL MimeGpuCodename(const char *text, ULONG length)
{
    if (length > 5 && (!memcmp(text, "RADV ", 5) || !memcmp(text, "LLVM ", 5)))
        return TRUE;
    if (length > 4 && !memcmp(text, "NVK ", 4))
        return TRUE;
    for (ULONG i = 0; i < length; i++)
        if (!((text[i] >= 'A' && text[i] <= 'Z') || (text[i] >= '0' && text[i] <= '9') || text[i] == ' ' ||
              text[i] == '-'))
            return FALSE;
    return length != 0;
}

static inline void MimeGpuName(const char *name, WCHAR *out, ULONG count)
{
  ULONG length = 0;
  while (name[length])
    length++;
  if (length > 5 && !memcmp(name, "Mesa ", 5)) {
    name += 5;
    length -= 5;
  }
  if (length > 3 && name[length - 1] == ')') {
    ULONG open = length - 1;
    while (open && name[open] != '(')
      open--;
    if (open > 1 && name[open - 1] == ' ' &&
        MimeGpuCodename(name + open + 1, length - open - 2))
      length = open - 1;
  }
  ULONG n = 0;
  for (; n < length && n + 1 < count; n++)
    out[n] = (WCHAR)(unsigned char)name[n];
  out[n] = 0;
  for (ULONG i = 0; i + 2 < n; i++) {
    if (out[i] != '(')
      continue;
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

static inline ULONG MimeGpuNvidiaVersion(ULONG driver, ULONG *major_out,
                                         ULONG *minor_out)
{
  ULONG major = (driver >> 22) & 0x3FFu;
  ULONG minor = (driver >> 14) & 0xFFu;
  if (minor > 99u)
    minor = 99u;
  ULONG combined = major * 100u + minor;
  if (combined < 45000u || combined > 99999u) {
    major = 560u;
    minor = 94u;
    combined = 56094u;
  }
  if (major_out)
    *major_out = major;
  if (minor_out)
    *minor_out = minor;
  return combined;
}

static inline void MimeGpuDriverVersion(ULONG vendor, ULONG driver,
                                        USHORT version[4])
{
  version[0] = 32;
  version[1] = 0;
  if (vendor == 0x10DE) {
    ULONG n = MimeGpuNvidiaVersion(driver, nullptr, nullptr);
    version[2] = (USHORT)(10u + n / 10000u);
    version[3] = (USHORT)(n % 10000u);
    return;
  }
  if (vendor == 0x8086 && (driver >> 14) == 101u &&
      (driver & 0x3FFFu) >= 1000u) {
    version[2] = 101;
    version[3] = (USHORT)(driver & 0x3FFFu);
    return;
  }
  ULONG major = (driver >> 22) & 0x7Fu;
  ULONG minor = (driver >> 12) & 0x3FFu;
  ULONG patch = driver & 0xFFFu;
  if (vendor == 0x1002) {
    version[2] = (USHORT)(10000u + (major % 50u) * 400u +
      (minor % 30u) * 10u + (patch % 10u));
    version[3] = (USHORT)(1000u + (patch * 10u) % 8000u);
  }
  else if (vendor == 0x8086) {
    version[2] = 101;
    version[3] = (USHORT)(5000u + (major * 100u + minor * 10u + patch) % 4000u);
  }
  else {
    version[2] = (USHORT)(100u + major);
    version[3] = (USHORT)(1000u + (minor * 100u + patch) % 8000u);
  }
}

static inline ULONG MimeGpuVulkanDriverVersion(ULONG vendor, ULONG driver)
{
  if (vendor == 0x10DE) {
    ULONG maj = 0, min = 0;
    MimeGpuNvidiaVersion(driver, &maj, &min);
    return (maj << 22) | (min << 14);
  }
  if (vendor == 0x5143)
    return (31u << 22) | (63u << 12) | 7u;
  USHORT parts[4] = {};
  MimeGpuDriverVersion(vendor, driver, parts);
  if (vendor == 0x8086)
    return ((ULONG)parts[2] << 14) | ((ULONG)parts[3] & 0x3FFFu);
  if (vendor == 0x1002)
    return (2u << 22) | (280u + ((ULONG)parts[3] % 100u));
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
