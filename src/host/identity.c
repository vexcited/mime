#include "identity.h"
#include "locale.h"

#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

static void ini_path(const MimePaths *paths, char *out, size_t size)
{
    snprintf(out, size, "%s/machine.ini", paths->data);
}

static bool contains_ci(const char *hay, const char *needle)
{
  size_t nlen = strlen(needle);
  if (!nlen) {
    return false;
  }
  for (const char *p = hay; *p; p++) {
    if (strncasecmp(p, needle, nlen) == 0) {
      return true;
    }
  }
  return false;
}

static bool has_token_ci(const char *name, const char *tok)
{
  size_t tlen = strlen(tok);
  const char *p = name;
  while (*p) {
    while (*p == '-') {
      p++;
    }
    const char *start = p;
    while (*p && *p != '-') {
      p++;
    }
    size_t len = (size_t)(p - start);
    if (len == tlen && strncasecmp(start, tok, tlen) == 0) {
      return true;
    }
    if (len > tlen && strncasecmp(start, tok, tlen) == 0) {
      bool all_digits = true;
      for (size_t i = tlen; i < len; i++) {
        if (start[i] < '0' || start[i] > '9') {
          all_digits = false;
          break;
        }
      }
      if (all_digits) {
        return true;
      }
    }
  }
  return false;
}

static bool is_rejected_hostname(const char *name)
{
  static const char *const subs[] = {
    "LINUX", "ARCHLINUX", "FEDORA", "UBUNTU", "NIXOS", "DEBIAN",
    "MANJARO", "CACHYOS", "POP-OS", "STEAMOS", "ENDEAVOUR", "GENTOO",
    "OPENSUSE", "KALI", "BAZZITE",
  };
  static const char *const toks[] = {
    "LOCALHOST", "ARCH", "MINT", "SUSE", "NIX",
  };
  for (size_t i = 0; i < sizeof(subs) / sizeof(subs[0]); i++) {
    if (contains_ci(name, subs[i])) {
      return true;
    }
  }
  for (size_t i = 0; i < sizeof(toks) / sizeof(toks[0]); i++) {
    if (has_token_ci(name, toks[i])) {
      return true;
    }
  }
  return false;
}

static void make_computer_name(char *out, size_t size, const char *seed)
{
#ifdef __linux__
  char host[64] = {};
  if (gethostname(host, sizeof(host) - 1) == 0 && host[0]) {
    char *dot = strchr(host, '.');
    if (dot) {
      *dot = 0;
    }
    char clean[16] = {};
    size_t n = 0;
    for (const char *p = host; *p && n < 15 && n + 1 < size; p++) {
      unsigned char c = (unsigned char)*p;
      if (c >= 'a' && c <= 'z') {
        c = (unsigned char)(c - 'a' + 'A');
      }
      if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') {
        clean[n++] = (char)c;
      }
    }
    while (n && clean[n - 1] == '-') {
      clean[--n] = 0;
    }
    size_t lead = 0;
    while (lead < n && clean[lead] == '-') {
      lead++;
    }
    if (n > lead && !is_rejected_hostname(clean + lead)) {
      mime_strlcpy(out, clean + lead, size);
      return;
    }
  }
#endif
  static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  char suffix[8];
  if (seed && seed[0]) {
    uint64_t h = 14695981039346656037ull;
    for (const char *p = seed; *p; p++) {
      h = (h ^ (uint8_t)*p) * 1099511628211ull;
    }
    for (int i = 0; i < 7; i++) {
      h += 0x9E3779B97F4A7C15ull;
      uint64_t z = h;
      z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
      z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
      z ^= z >> 31;
      suffix[i] = alphabet[z % (sizeof(alphabet) - 1)];
    }
  }
  else {
    for (int i = 0; i < 7; i++) {
      suffix[i] = alphabet[arc4random_uniform(sizeof(alphabet) - 1)];
    }
  }
  suffix[7] = 0;
  snprintf(out, size, "DESKTOP-%s", suffix);
}

#ifdef __linux__
static void read_dmi_field(const char *name, char *out, size_t size)
{
  char path[96];
  snprintf(path, sizeof(path), "/sys/class/dmi/id/%s", name);
  out[0] = 0;
  FILE *f = fopen(path, "r");
  if (!f) {
    return;
  }
  if (!fgets(out, (int)size, f)) {
    out[0] = 0;
  }
  fclose(f);
  out[strcspn(out, "\r\n")] = 0;
}

static bool dmi_serial_usable(const char *s)
{
  if (!s || !s[0]) {
    return false;
  }
  static const char *const bad[] = {
    "To Be Filled By O.E.M.",
    "Default string",
    "System Serial Number",
    "Chassis Serial Number",
    "None",
    "N/A",
    "Not Specified",
    "Not Applicable",
    "0",
    "00000000",
    "123456789",
  };
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    if (strcasecmp(s, bad[i]) == 0) {
      return false;
    }
  }
  bool has_alnum = false;
  for (const char *p = s; *p; p++) {
    unsigned char c = (unsigned char)*p;
    if (c < 0x20 || c >= 0x7F) {
      return false;
    }
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
        (c >= 'a' && c <= 'z')) {
      has_alnum = true;
    }
  }
  return has_alnum;
}

static bool dmi_uuid_usable(const char *raw, char *out, size_t size)
{
  if (strlen(raw) != 36 || size < 37) {
    return false;
  }
  char tmp[37];
  bool all_zero = true;
  bool all_ff = true;
  for (int i = 0; i < 36; i++) {
    char c = raw[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-') {
        return false;
      }
      tmp[i] = '-';
      continue;
    }
    if (c >= 'a' && c <= 'f') {
      c = (char)(c - 'a' + 'A');
    }
    if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
    if (c != '0') {
      all_zero = false;
    }
    if (c != 'F') {
      all_ff = false;
    }
    tmp[i] = c;
  }
  tmp[36] = 0;
  if (all_zero || all_ff) {
    return false;
  }
  mime_strlcpy(out, tmp, size);
  return true;
}
#endif

static void make_machine_serial(char *out, size_t size)
{
#ifdef __linux__
  static const char *const fields[] = {
    "product_serial",
    "board_serial",
    "chassis_serial",
  };
  for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
    char buf[64];
    read_dmi_field(fields[i], buf, sizeof(buf));
    char *start = buf;
    while (*start == ' ' || *start == '\t') {
      start++;
    }
    size_t len = strlen(start);
    while (len && (start[len - 1] == ' ' || start[len - 1] == '\t')) {
      start[--len] = 0;
    }
    if (dmi_serial_usable(start)) {
      mime_strlcpy(out, start, size);
      return;
    }
  }
#endif
  size = MIME_MIN(size, 15);
  for (size_t i = 0; i + 1 < size; i++) {
    out[i] = (char)('0' + arc4random_uniform(10));
  }
  out[size - 1] = 0;
}

static void make_machine_uuid(char *out, size_t size)
{
#ifdef __linux__
  char dmi[64];
  read_dmi_field("product_uuid", dmi, sizeof(dmi));
  if (dmi_uuid_usable(dmi, out, size)) {
    return;
  }
  FILE *f = fopen("/etc/machine-id", "r");
  if (f) {
    char hex[40] = {};
    if (fgets(hex, sizeof(hex), f)) {
      hex[strcspn(hex, "\r\n")] = 0;
      if (strlen(hex) == 32) {
        for (int i = 0; i < 32; i++) {
          if (hex[i] >= 'a' && hex[i] <= 'f') {
            hex[i] = (char)(hex[i] - 'a' + 'A');
          }
        }
        snprintf(
          out, size, "%.8s-%.4s-%.4s-%.4s-%.12s", hex, hex + 8, hex + 12,
          hex + 16, hex + 20);
        fclose(f);
        return;
      }
    }
    fclose(f);
  }
#endif
  uint32_t r[4];
  for (int i = 0; i < 4; i++) {
    r[i] = arc4random();
  }
  r[1] = (r[1] & 0xFFFF0FFF) | 0x00004000;
  r[2] = (r[2] & 0x3FFFFFFF) | 0x80000000;
  snprintf(
    out, size, "%08X-%04X-%04X-%04X-%04X%08X", r[0], r[1] >> 16,
    r[1] & 0xFFFF, r[2] >> 16, r[2] & 0xFFFF, r[3]);
}

#ifdef __linux__

#include <cpuid.h>

/* a line of the kernel's view of the firmware, which every user can read; empty when the firmware has none. */
static void dmi_text(const char *name, char *out, size_t size)
{
    char path[96];
    snprintf(path, sizeof(path), "/sys/class/dmi/id/%s", name);
    out[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    if (!fgets(out, (int)size, f))
        out[0] = 0;
    fclose(f);
    out[strcspn(out, "\n")] = 0;
}

/*
 * the machine mime runs on: its processor, as cpuid names it, and its maker, model and firmware, as the dmi table
 * names them. a guest runs the host's instructions, so any other processor would contradict what it executes. what
 * the firmware leaves blank stays blank.
 */
const MimeHardwareProfile *mime_hardware_profile(void)
{
    static char vendor[13], name[49], manufacturer[64], product[64], family[64], sku[64], bios_vendor[64],
        bios_version[64], bios_date[16];
    static MimeHardwareProfile profile = {
        .cpu_name = name,
        .cpu_vendor = vendor,
        .manufacturer = manufacturer,
        .product = product,
        .family = family,
        .sku = sku,
        .bios_vendor = bios_vendor,
        .bios_version = bios_version,
        .bios_date = bios_date,
    };
    if (vendor[0])
        return &profile;
    unsigned int r[4] = {};
    __get_cpuid(0, &r[0], &r[1], &r[2], &r[3]);
    memcpy(vendor, &r[1], 4);
    memcpy(vendor + 4, &r[3], 4);
    memcpy(vendor + 8, &r[2], 4);
    __get_cpuid(1, &r[0], &r[1], &r[2], &r[3]);
    const uint32_t base = (r[0] >> 8) & 0xF;
    profile.cpu_family = base == 0xF ? base + ((r[0] >> 20) & 0xFF) : base;
    profile.cpu_model = ((r[0] >> 4) & 0xF) | (base == 6 || base == 0xF ? ((r[0] >> 16) & 0xF) << 4 : 0);
    profile.cpu_stepping = r[0] & 0xF;
    char brand[49] = {};
    for (unsigned int i = 0; i < 3; i++)
        if (__get_cpuid(0x80000002 + i, &r[0], &r[1], &r[2], &r[3]))
            memcpy(brand + i * 16, r, 16);
    size_t from = strspn(brand, " "), length = strlen(brand + from);
    while (length && brand[from + length - 1] == ' ')
        length--;
    memcpy(name, brand + from, length);
    FILE *f = fopen("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq", "r");
    unsigned long khz = 0;
    if (f) {
        if (fscanf(f, "%lu", &khz) != 1)
            khz = 0;
        fclose(f);
    }
    profile.cpu_mhz = (uint32_t)(khz / 1000);
    static const struct {
        const char *file;
        char *out;
        size_t size;
    } fields[] = {
        {"sys_vendor", manufacturer, sizeof(manufacturer)},
        {"product_name", product, sizeof(product)},
        {"product_family", family, sizeof(family)},
        {"product_sku", sku, sizeof(sku)},
        {"bios_vendor", bios_vendor, sizeof(bios_vendor)},
        {"bios_version", bios_version, sizeof(bios_version)},
        {"bios_date", bios_date, sizeof(bios_date)},
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
        dmi_text(fields[i].file, fields[i].out, fields[i].size);
    return &profile;
}
#else
/*
 * ARM64 identity models a Windows 11 Microsoft Surface Laptop 7 with Snapdragon X Elite. the registry, SMBIOS tables
 * and environment expose these processor and firmware values.
 */
const MimeHardwareProfile *mime_hardware_profile(void)
{
    static const MimeHardwareProfile profile = {
        .cpu_name = "Qualcomm(R) Snapdragon(TM) X Elite - X1E-80-100",
        .cpu_vendor = "Qualcomm",
        .cpu_mhz = 3800,
        /* qualcomm oryon: implementer 0x51, part 0x001. */
        .cpu_midr = 0x511F0012ull,
        .cpu_family = 8,
        .cpu_model = 1,
        .cpu_stepping = 2,
        .manufacturer = "Microsoft Corporation",
        .product = "Microsoft Surface Laptop, 7th Edition",
        .family = "Surface",
        .sku = "Surface_Laptop_7th_Edition_2036",
        .bios_vendor = "Microsoft Corporation",
        .bios_version = "1.14.140.0",
        .bios_date = "03/03/2025",
    };
    return &profile;
}

#endif

/* restricts the host login name to characters allowed in Windows account names. */
static void make_user_name(char *out, size_t size)
{
    const struct passwd *pw = getpwuid(getuid());
    const char *name = pw && pw->pw_name ? pw->pw_name : "User";
    size_t n = 0;
    for (const char *c = name; *c && n + 1 < size && n < 20; c++)
        if (!strchr("\"/\\[]:;|=,+*?<>@ ", *c) && (unsigned char)*c >= 0x20 && (unsigned char)*c < 0x7F)
            out[n++] = *c;
    out[n] = 0;
    if (n == 0)
        mime_strlcpy(out, "User", size);
}

static void save(const MimePaths *paths, const MimeIdentity *id)
{
    char path[MIME_PATH_MAX], text[600];
    ini_path(paths, path, sizeof(path));
    int n = snprintf(text, sizeof(text),
                     "[machine]\ncomputer=%s\nuser=%s\nsid=S-1-5-21-%u-%u-%u\nserial=%08X\ninstalled=%llu\n"
                     "machineserial=%s\nuuid=%s\nlocale=%s\n",
                     id->computer_name, id->user_name, id->sid[0], id->sid[1], id->sid[2], id->volume_serial,
                     (unsigned long long)id->install_filetime, id->machine_serial, id->machine_uuid, id->locale);
    mime_write_file(path, text, (size_t)n);
}

bool mime_identity_load(const MimePaths *paths, MimeIdentity *out)
{
    memset(out, 0, sizeof(*out));
    char path[MIME_PATH_MAX];
    ini_path(paths, path, sizeof(path));
    size_t size;
    char *text = mime_read_file(path, &size);
    if (text) {
        for (char *line = strtok(text, "\n"); line; line = strtok(nullptr, "\n")) {
            char *eq = strchr(line, '=');
            if (!eq)
                continue;
            *eq = 0;
            const char *v = eq + 1;
            if (strcmp(line, "computer") == 0)
                mime_strlcpy(out->computer_name, v, sizeof(out->computer_name));
            else if (strcmp(line, "user") == 0)
                mime_strlcpy(out->user_name, v, sizeof(out->user_name));
            else if (strcmp(line, "sid") == 0)
                sscanf(v, "S-1-5-21-%u-%u-%u", &out->sid[0], &out->sid[1], &out->sid[2]);
            else if (strcmp(line, "serial") == 0)
                out->volume_serial = (uint32_t)strtoul(v, nullptr, 16);
            else if (strcmp(line, "installed") == 0)
                out->install_filetime = strtoull(v, nullptr, 10);
            else if (strcmp(line, "machineserial") == 0)
                mime_strlcpy(out->machine_serial, v, sizeof(out->machine_serial));
            else if (strcmp(line, "uuid") == 0)
                mime_strlcpy(out->machine_uuid, v, sizeof(out->machine_uuid));
            else if (strcmp(line, "locale") == 0)
                mime_strlcpy(out->locale, v, sizeof(out->locale));
        }
        free(text);
    }
    bool changed = false;
    if (!out->machine_uuid[0]) {
        make_machine_uuid(out->machine_uuid, sizeof(out->machine_uuid));
        changed = true;
    }
    if (!out->computer_name[0] || is_rejected_hostname(out->computer_name)) {
        make_computer_name(
          out->computer_name, sizeof(out->computer_name), out->machine_uuid);
        changed = true;
    }
    if (!out->user_name[0]) {
        make_user_name(out->user_name, sizeof(out->user_name));
        changed = true;
    }
    if (!out->sid[0]) {
        /* the three sub authorities windows draws at install, never below 2^28 in practice. */
        for (int i = 0; i < 3; i++)
            out->sid[i] = 0x10000000u + arc4random_uniform(0xE0000000u);
        changed = true;
    }
    if (!out->volume_serial) {
        out->volume_serial = arc4random() | 1;
        changed = true;
    }
    if (!out->install_filetime) {
        out->install_filetime = ((uint64_t)time(nullptr) + 11644473600ull) * 10000000ull;
        changed = true;
    }
    if (!out->machine_serial[0]) {
        make_machine_serial(out->machine_serial, sizeof(out->machine_serial));
        changed = true;
    }
    /* chooses the installation language from host settings on first use. */
    MimeLocale locale;
    if (!out->locale[0] || !mime_locale_find(out->locale, &locale)) {
        mime_locale_from_host(&locale);
        mime_strlcpy(out->locale, locale.name, sizeof(out->locale));
        changed = true;
    }
    if (changed)
        save(paths, out);
    return true;
}

bool mime_identity_set_locale(const MimePaths *paths, const char *name)
{
    MimeLocale locale;
    if (!mime_locale_find(name, &locale))
        return false;
    MimeIdentity id;
    mime_identity_load(paths, &id);
    mime_strlcpy(id.locale, locale.name, sizeof(id.locale));
    save(paths, &id);
    return true;
}
