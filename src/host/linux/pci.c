#include "../vmm/vmm.h"
#include "../rom_hardware.h"
#include "../vmm/pci.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/ethtool.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#define PCI_DEVICES "/sys/bus/pci/devices"

static unsigned long read_hex(const char *device, const char *name)
{
    char path[512], text[32] = "";
    snprintf(path, sizeof(path), PCI_DEVICES "/%s/%s", device, name);
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    if (!fgets(text, sizeof(text), f))
        text[0] = 0;
    fclose(f);
    return strtoul(text, nullptr, 16);
}

typedef struct GpuPciEntry {
  uint32_t domain;
  uint8_t bus;
  uint8_t devfn;
  MimeBootGpu gpu;
} GpuPciEntry;

static int gpu_entry_cmp(const void *a, const void *b)
{
  const GpuPciEntry *x = a;
  const GpuPciEntry *y = b;
  if (x->domain != y->domain)
    return x->domain < y->domain ? -1 : 1;
  if (x->bus != y->bus)
    return (int)x->bus - (int)y->bus;
  return (int)x->devfn - (int)y->devfn;
}

uint32_t mime_host_gpu_pci(MimeBootGpu *gpus, uint32_t *vendors)
{
  *vendors = 0;
  DIR *dir = opendir(PCI_DEVICES);
  if (!dir)
    return 0;

  GpuPciEntry found[16];
  uint32_t found_count = 0;
  struct dirent *entry;
  while ((entry = readdir(dir))) {
    unsigned domain, bus, slot, function;
    const char *name = entry->d_name;
    if (sscanf(name, "%x:%x:%x.%x", &domain, &bus, &slot, &function) != 4 ||
        bus > 255u || slot > 31u || function > 7u ||
        read_hex(name, "class") >> 16 != 0x03)
      continue;

    uint32_t vendor = (uint32_t)read_hex(name, "vendor");
    if (!vendor || vendor == 0xffff)
      continue;

    *vendors |= mime_gpu_mask(vendor);
    if (found_count >= 16u)
      continue;

    found[found_count++] = (GpuPciEntry){
      .domain = domain,
      .bus = (uint8_t)bus,
      .devfn = (uint8_t)(slot << 3 | function),
      .gpu = {
        .vendor = vendor,
        .device = (uint32_t)read_hex(name, "device"),
        .subsystem = (uint32_t)(read_hex(name, "subsystem_device") << 16 |
                                read_hex(name, "subsystem_vendor")),
        .revision = (uint32_t)read_hex(name, "revision"),
        .bus = bus,
        .slot = slot << 3 | function,
      },
    };
  }
  closedir(dir);

  if (found_count > 1u)
    qsort(found, found_count, sizeof(found[0]), gpu_entry_cmp);

  uint32_t count = found_count < MIME_BOOT_GPUS
    ? found_count
    : MIME_BOOT_GPUS;
  for (uint32_t i = 0; i < count; i++)
    gpus[i] = found[i].gpu;
  return count;
}

static bool parse_address(const char *name, unsigned *domain, unsigned *bus,
                          unsigned *devfn)
{
  unsigned slot, function;
  if (sscanf(name, "%x:%x:%x.%x", domain, bus, &slot, &function) != 4 ||
      *bus > 255u || slot > 31u || function > 7u)
    return false;
  *devfn = slot << 3 | function;
  return true;
}

/* the directory a function's sysfs entry sits in is the bridge above it, or a pciDDDD:BB host bridge. */
static uint16_t parent_of(const char *name, unsigned expected_domain)
{
    char path[512], target[512];
    snprintf(path, sizeof(path), PCI_DEVICES "/%s", name);
    ssize_t length = readlink(path, target, sizeof(target) - 1);
    if (length <= 0)
        return MIME_PCI_ROOT;
    target[length] = 0;
    char *last = strrchr(target, '/');
    if (!last)
        return MIME_PCI_ROOT;
    *last = 0;
    const char *above = strrchr(target, '/');
    above = above ? above + 1 : target;
    unsigned domain, bus, devfn;
    return parse_address(above, &domain, &bus, &devfn) && domain == expected_domain ? (uint16_t)(bus << 8 | devfn)
                                                                                     : MIME_PCI_ROOT;
}

/* root reads the whole space, a user the 64 bytes of the header. */
static uint32_t read_config(const char *name, uint8_t *out)
{
    char path[512];
    snprintf(path, sizeof(path), PCI_DEVICES "/%s/config", name);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return 0;
    size_t total = 0;
    while (total < MIME_PCI_CONFIG) {
        ssize_t got = pread(fd, out + total, MIME_PCI_CONFIG - total, (off_t)total);
        if (got <= 0)
            break;
        total += (size_t)got;
    }
    close(fd);
    return (uint32_t)total;
}

/* an unassigned bar keeps its size in sysfs, from 0 to its size less one. */
static void read_sizes(const char *name, uint64_t sizes[7])
{
    char path[512], line[160];
    snprintf(path, sizeof(path), PCI_DEVICES "/%s/resource", name);
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    for (int i = 0; i < 7 && fgets(line, sizeof(line), f); i++) {
        unsigned long long start, end, flags;
        if (sscanf(line, "%llx %llx %llx", &start, &end, &flags) == 3 && end > start)
            sizes[i] = end - start + 1;
    }
    fclose(f);
}

static bool read_attr(const char *device, const char *attr, char *buf,
                      size_t cap)
{
  char path[512];
  snprintf(path, sizeof(path), PCI_DEVICES "/%s/%s", device, attr);
  FILE *f = fopen(path, "r");
  if (!f)
    return false;
  bool ok = fgets(buf, (int)cap, f) != nullptr;
  fclose(f);
  return ok;
}

static uint8_t parse_link_speed(const char *text)
{
  if (!text || !text[0])
    return 0;
  if (strstr(text, "64.0"))
    return 6;
  if (strstr(text, "32.0"))
    return 5;
  if (strstr(text, "16.0"))
    return 4;
  if (strstr(text, "8.0"))
    return 3;
  if (strstr(text, "5.0"))
    return 2;
  if (strstr(text, "2.5"))
    return 1;
  return 0;
}

static uint8_t read_link_width(const char *device, const char *attr)
{
  char text[32] = "";
  if (!read_attr(device, attr, text, sizeof(text)))
    return 0;
  unsigned long w = strtoul(text, nullptr, 10);
  if (w == 1 || w == 2 || w == 4 || w == 8 || w == 12 || w == 16 || w == 32)
    return (uint8_t)w;
  return 0;
}

static void put16(uint8_t *p, uint16_t v)
{
  memcpy(p, &v, sizeof(v));
}

static void put32(uint8_t *p, uint32_t v)
{
  memcpy(p, &v, sizeof(v));
}

static uint32_t ext_cap_hdr(uint16_t id, uint8_t ver, uint16_t next)
{
  return (uint32_t)id | ((uint32_t)(ver & 0xFu) << 16) |
         ((uint32_t)(next & 0xFFCu) << 20);
}

static bool has_sysfs_attr(const char *device, const char *attr)
{
  char path[512];
  snprintf(path, sizeof(path), PCI_DEVICES "/%s/%s", device, attr);
  return access(path, F_OK) == 0;
}

static bool mac_is_valid(const uint8_t mac[6])
{
  bool all_zero = true;
  bool all_ff = true;
  for (int i = 0; i < 6; i++) {
    if (mac[i] != 0x00u) {
      all_zero = false;
    }
    if (mac[i] != 0xFFu) {
      all_ff = false;
    }
  }
  return !all_zero && !all_ff;
}

static bool read_nic_perm_mac(const char *device, uint8_t mac[6])
{
  if (!device || !device[0]) {
    return false;
  }
  char net_dir[512];
  snprintf(net_dir, sizeof(net_dir), PCI_DEVICES "/%s/net", device);
  DIR *dir = opendir(net_dir);
  if (!dir) {
    return false;
  }
  char ifname[IFNAMSIZ] = "";
  struct dirent *e;
  while ((e = readdir(dir))) {
    if (e->d_name[0] == '.') {
      continue;
    }
    mime_strlcpy(ifname, e->d_name, sizeof(ifname));
    break;
  }
  closedir(dir);
  if (!ifname[0]) {
    return false;
  }

  int sock = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (sock >= 0) {
    _Alignas(struct ethtool_perm_addr)
      uint8_t buf[sizeof(struct ethtool_perm_addr) + 32u] = {};
    struct ethtool_perm_addr *perm = (struct ethtool_perm_addr *)buf;
    perm->cmd = ETHTOOL_GPERMADDR;
    perm->size = 32u;
    struct ifreq ifr = {};
    mime_strlcpy(ifr.ifr_name, ifname, sizeof(ifr.ifr_name));
    ifr.ifr_data = (char *)perm;
    if (ioctl(sock, SIOCETHTOOL, &ifr) == 0 && perm->size == 6u &&
        mac_is_valid(perm->data)) {
      memcpy(mac, perm->data, 6u);
      close(sock);
      return true;
    }
    close(sock);
  }

  char addr_path[640];
  snprintf(addr_path, sizeof(addr_path), PCI_DEVICES "/%s/net/%s/address",
           device, ifname);
  FILE *f = fopen(addr_path, "r");
  if (!f) {
    return false;
  }
  unsigned b[6] = {};
  int n = fscanf(f, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4],
                 &b[5]);
  fclose(f);
  if (n != 6) {
    return false;
  }
  for (int i = 0; i < 6; i++) {
    mac[i] = (uint8_t)b[i];
  }
  return mac_is_valid(mac);
}

static uint64_t pci_dsn(
  const char *device, uint16_t domain, uint8_t bus, uint8_t devfn,
  const uint8_t *cfg)
{
  if (cfg[0x0B] == 0x02) {
    uint8_t mac[6];
    if (read_nic_perm_mac(device, mac)) {
      uint32_t hi = ((uint32_t)mac[0] << 24) | ((uint32_t)mac[1] << 16) |
                    ((uint32_t)mac[2] << 8) | 0xFFu;
      uint32_t lo = (0xFEu << 24) | ((uint32_t)mac[3] << 16) |
                    ((uint32_t)mac[4] << 8) | (uint32_t)mac[5];
      return ((uint64_t)hi << 32) | lo;
    }
  }

  uint64_t h = 0xCBF29CE484222325ull;
  uint8_t key[16] = {
    (uint8_t)domain, (uint8_t)(domain >> 8), bus, devfn,
    cfg[0x00], cfg[0x01], cfg[0x02], cfg[0x03],
    cfg[0x08], cfg[0x09], cfg[0x0A], cfg[0x0B],
    cfg[0x2C], cfg[0x2D], cfg[0x2E], cfg[0x2F],
  };
  for (size_t i = 0; i < sizeof(key); i++) {
    h ^= key[i];
    h *= 0x100000001B3ull;
  }
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDull;
  h ^= h >> 33;

  if (cfg[0x0B] == 0x02) {
    uint32_t hi = ((uint32_t)(h >> 32) & 0xFCFFFF00u) | 0xFFu;
    uint32_t lo = ((uint32_t)h & 0x00FFFFFFu) | 0xFE000000u;
    if ((hi & 0xFFFFFF00u) == 0) {
      hi |= 0x00100000u;
    }
    if ((lo & 0x00FFFFFFu) == 0) {
      lo |= 0x00000001u;
    }
    return ((uint64_t)hi << 32) | lo;
  }

  uint16_t vid = (uint16_t)(cfg[0x00] | ((uint16_t)cfg[0x01] << 8));
  uint64_t serial = ((uint64_t)vid << 48) | (h & 0x0000FFFFFFFFFFFFull);
  if ((serial & 0x0000FFFFFFFFFFFFull) == 0) {
    serial |= 1ull;
  }
  return serial;
}

static bool has_std_cap(const uint8_t *cfg, uint8_t id)
{
  if (!(cfg[0x06] & 0x10)) {
    return false;
  }
  uint32_t at = cfg[0x34] & 0xFCu;
  for (int n = 0; n < 48 && at >= 0x40; n++, at = cfg[at + 1] & 0xFCu) {
    if (cfg[at] == id) {
      return true;
    }
  }
  return false;
}

static bool is_pcie_function(
  const char *name, const MimePciHostFunction *f,
  uint8_t max_spd, uint8_t cur_spd)
{
  if (max_spd || cur_spd || has_sysfs_attr(name, "aer_dev_correctable")) {
    return true;
  }
  if (f->parent != MIME_PCI_ROOT) {
    return true;
  }
  uint8_t cls = f->config[0x0B];
  uint8_t sub = f->config[0x0A];
  uint8_t prog = f->config[0x09];
  return cls == 0x03 || cls == 0x02 || (cls == 0x01 && sub == 0x08) ||
         (cls == 0x0C && sub == 0x03 && prog == 0x30) ||
         (cls == 0x04 && sub == 0x03);
}

static bool should_have_dsn(const MimePciHostFunction *f)
{
  uint8_t hdr = f->config[0x0E] & 0x7Fu;
  uint8_t cls = f->config[0x0B];
  uint8_t sub = f->config[0x0A];
  if (cls == 0x01 && sub == 0x08) {
    return true;
  }
  if (cls == 0x02 || cls == 0x03) {
    return true;
  }
  return hdr == 1 && f->parent != MIME_PCI_ROOT;
}

static bool find_msix_bar(
  const MimePciHostFunction *f, uint8_t *bir,
  uint32_t *table_off, uint32_t *pba_off, uint16_t *entries)
{
  const uint8_t *cfg = f->config;
  const uint64_t *sizes = f->sizes;
  if ((cfg[0x0E] & 0x7Fu) != 0) {
    return false;
  }
  uint8_t cls = cfg[0x0B];
  uint8_t sub = cfg[0x0A];
  uint8_t prog = cfg[0x09];
  uint16_t vid = (uint16_t)(cfg[0x00] | ((uint16_t)cfg[0x01] << 8));
  if (cls == 0x03 && vid == 0x8086u &&
      (f->parent == MIME_PCI_ROOT || f->bus == 0)) {
    return false;
  }
  uint16_t count = 0;
  if (cls == 0x01 && sub == 0x08) {
    count = 16;
  }
  else if (cls == 0x02 || cls == 0x03 ||
           (cls == 0x0C && sub == 0x03 && prog == 0x30)) {
    count = 8;
  }
  else {
    return false;
  }

  for (uint32_t i = 0; i < 6; i++) {
    uint32_t bar;
    memcpy(&bar, cfg + 0x10 + 4 * i, sizeof(bar));
    bool is_io = (bar & 1u) != 0;
    bool is_64 = !is_io && (bar & 6u) == 4u;
    if (!is_io && sizes[i] >= 0x1000u) {
      *bir = (uint8_t)i;
      if (sizes[i] >= 0x4000u) {
        *table_off = 0x2000u;
        *pba_off = 0x3000u;
      }
      else if (sizes[i] >= 0x2000u) {
        *table_off = 0x1000u;
        *pba_off = 0x1800u;
      }
      else {
        *table_off = 0x0800u;
        *pba_off = 0x0C00u;
      }
      *entries = count;
      return true;
    }
    if (is_64) {
      i++;
    }
  }
  return false;
}

static bool find_rebar_bar(
  const MimePciHostFunction *f, uint8_t *bar_idx, uint8_t *size_pow)
{
  if ((f->config[0x0E] & 0x7Fu) != 0 || f->config[0x0B] != 0x03 ||
      f->parent == MIME_PCI_ROOT) {
    return false;
  }
  uint64_t best = 0;
  uint8_t best_idx = 0;
  for (uint32_t i = 0; i < 6; i++) {
    uint32_t bar;
    memcpy(&bar, f->config + 0x10 + 4 * i, sizeof(bar));
    bool is_io = (bar & 1u) != 0;
    bool is_64 = !is_io && (bar & 6u) == 4u;
    if (!is_io && f->sizes[i] >= (256ull << 20) && f->sizes[i] > best) {
      best = f->sizes[i];
      best_idx = (uint8_t)i;
    }
    if (is_64) {
      i++;
    }
  }
  if (!best) {
    return false;
  }
  uint64_t mib = best >> 20;
  uint8_t pow = 0;
  while ((1ull << pow) < mib && pow < 19u) {
    pow++;
  }
  if (pow < 8u) {
    pow = 8u;
  }
  *bar_idx = best_idx;
  *size_pow = pow;
  return true;
}

static void ext_cap_chain_link(
  uint8_t *cfg, uint16_t *prev_off, uint16_t off, uint16_t id, uint8_t ver)
{
  if (*prev_off) {
    uint32_t prev;
    memcpy(&prev, cfg + *prev_off, sizeof(prev));
    prev = (prev & 0x000FFFFFu) | ((uint32_t)(off & 0xFFCu) << 20);
    put32(cfg + *prev_off, prev);
  }
  put32(cfg + off, ext_cap_hdr(id, ver, 0x000u));
  *prev_off = off;
}

static void synthesize_ext_caps(const char *name, MimePciHostFunction *f)
{
  uint8_t hdr = f->config[0x0E] & 0x7Fu;
  if (hdr > 1) {
    return;
  }
  uint32_t existing;
  memcpy(&existing, f->config + 0x100, sizeof(existing));
  if (existing != 0) {
    return;
  }

  bool is_bridge = hdr == 1;
  bool is_endpoint = !is_bridge && f->parent != MIME_PCI_ROOT;
  bool has_dsn = should_have_dsn(f);
  bool has_aer = is_bridge || has_dsn || is_endpoint ||
                 has_sysfs_attr(name, "aer_dev_correctable");
  if (!has_aer && !has_dsn && !is_bridge) {
    return;
  }

  uint8_t cls = f->config[0x0B];
  uint8_t sub = f->config[0x0A];
  uint16_t vid = (uint16_t)(f->config[0x00] | ((uint16_t)f->config[0x01] << 8));
  uint16_t dsn_off = 0x148u;
  uint16_t acs_off = 0x148u;
  if (cls == 0x03) {
    dsn_off = vid == 0x10DEu ? 0x258u : vid == 0x1002u ? 0x160u : 0x148u;
  }
  else if (cls == 0x02) {
    dsn_off = 0x150u;
  }
  else if (cls == 0x01 && sub == 0x08) {
    dsn_off = 0x148u;
  }
  else if (is_bridge) {
    dsn_off = 0x150u;
    acs_off = has_dsn ? 0x170u : 0x148u;
  }

  uint16_t prev = 0;
  ext_cap_chain_link(f->config, &prev, 0x100u, 0x0001u, 2u);
  put32(f->config + 0x10C, 0x00062030u);
  put32(f->config + 0x114, 0x00002000u);
  put32(f->config + 0x118, 0x000000A0u);
  uint16_t cursor = 0x148u;

  if (has_dsn) {
    uint64_t dsn = pci_dsn(name, f->domain, f->bus, f->devfn, f->config);
    ext_cap_chain_link(f->config, &prev, dsn_off, 0x0003u, 1u);
    put32(f->config + dsn_off + 4u, (uint32_t)dsn);
    put32(f->config + dsn_off + 8u, (uint32_t)(dsn >> 32));
    if (dsn_off + 0x10u > cursor) {
      cursor = (uint16_t)(dsn_off + 0x10u);
    }
  }

  if (is_bridge) {
    ext_cap_chain_link(f->config, &prev, acs_off, 0x000Du, 1u);
    put16(f->config + acs_off + 4u, 0x001Fu);
    put16(f->config + acs_off + 6u, 0x0000u);
    if (acs_off + 0x10u > cursor) {
      cursor = (uint16_t)(acs_off + 0x10u);
    }
  }

  uint8_t rebar_idx = 0;
  uint8_t rebar_pow = 0;
  if (find_rebar_bar(f, &rebar_idx, &rebar_pow) &&
      cursor + 0x10u <= MIME_PCI_CONFIG) {
    uint32_t cap_bits = 0;
    for (uint8_t p = 8u; p <= rebar_pow; p++) {
      cap_bits |= 1u << (4u + p);
    }
    uint32_t ctrl = (uint32_t)(rebar_idx & 7u) | (1u << 5) |
                    ((uint32_t)(rebar_pow & 0x3Fu) << 8);
    ext_cap_chain_link(f->config, &prev, cursor, 0x0015u, 1u);
    put32(f->config + cursor + 4u, cap_bits);
    put32(f->config + cursor + 8u, ctrl);
    cursor = (uint16_t)(cursor + 0x10u);
  }

  if (is_endpoint && cursor + 0x20u <= MIME_PCI_CONFIG) {
    ext_cap_chain_link(f->config, &prev, cursor, 0x0018u, 1u);
    put16(f->config + cursor + 4u, 0x1003u);
    put16(f->config + cursor + 6u, 0x1003u);
    cursor = (uint16_t)(cursor + 0x10u);

    ext_cap_chain_link(f->config, &prev, cursor, 0x001Eu, 1u);
    put32(f->config + cursor + 4u, 0x0028001Fu);
    put32(f->config + cursor + 8u, 0x00000000u);
    put32(f->config + cursor + 12u, 0x00000000u);
  }
}

typedef struct StdCapLayout {
  uint8_t order[4];
  uint8_t off[4];
} StdCapLayout;

static StdCapLayout pick_std_layout(const MimePciHostFunction *f, bool is_pcie)
{
  uint8_t hdr = f->config[0x0E] & 0x7Fu;
  uint8_t cls = f->config[0x0B];
  uint8_t sub = f->config[0x0A];
  uint16_t vid = (uint16_t)(f->config[0x00] | ((uint16_t)f->config[0x01] << 8));

  if (!is_pcie) {
    if (hdr == 1) {
      return (StdCapLayout){{0x01, 0x00, 0x00, 0x00}, {0x50, 0, 0, 0}};
    }
    return (StdCapLayout){{0x01, 0x05, 0x00, 0x00}, {0x40, 0x50, 0, 0}};
  }
  if (cls == 0x03) {
    if (vid == 0x10DEu) {
      return (StdCapLayout){{0x01, 0x05, 0x10, 0x11}, {0x60, 0x68, 0x78, 0xB4}};
    }
    if (vid == 0x1002u) {
      return (StdCapLayout){{0x01, 0x10, 0x05, 0x11}, {0x48, 0x58, 0xA0, 0xC0}};
    }
    return (StdCapLayout){{0x01, 0x05, 0x10, 0x11}, {0x48, 0x58, 0x78, 0xB8}};
  }
  if (cls == 0x01 && sub == 0x08) {
    return (StdCapLayout){{0x01, 0x05, 0x10, 0x11}, {0x40, 0x50, 0x70, 0xB0}};
  }
  if (cls == 0x02) {
    return (StdCapLayout){{0x01, 0x05, 0x11, 0x10}, {0x40, 0x50, 0x70, 0xA0}};
  }
  if (hdr == 1) {
    return (StdCapLayout){{0x01, 0x10, 0x05, 0x00}, {0x50, 0x58, 0xA0, 0}};
  }
  if (cls == 0x0C && sub == 0x03) {
    return (StdCapLayout){{0x01, 0x05, 0x11, 0x10}, {0x50, 0x70, 0x90, 0xA0}};
  }
  if (cls == 0x04 && sub == 0x03) {
    return (StdCapLayout){{0x01, 0x05, 0x10, 0x00}, {0x50, 0x60, 0x78, 0}};
  }
  return (StdCapLayout){{0x01, 0x05, 0x10, 0x11}, {0x48, 0x58, 0x80, 0xC0}};
}

static void synthesize_host_caps(const char *name, MimePciHostFunction *f)
{
  if (f->length >= MIME_PCI_CONFIG) {
    return;
  }
  if (f->length >= 256) {
    if (has_std_cap(f->config, 0x10)) {
      synthesize_ext_caps(name, f);
      f->length = MIME_PCI_CONFIG;
    }
    return;
  }
  if (!(f->config[0x06] & 0x10)) {
    return;
  }

  uint8_t hdr = f->config[0x0E] & 0x7Fu;
  if (hdr > 1) {
    return;
  }
  uint8_t cls = f->config[0x0B];
  uint8_t sub = f->config[0x0A];
  bool is_root = f->parent == MIME_PCI_ROOT;

  char text[64] = "";
  uint8_t max_spd = read_attr(name, "max_link_speed", text, sizeof(text))
    ? parse_link_speed(text)
    : 0;
  uint8_t cur_spd = read_attr(name, "current_link_speed", text, sizeof(text))
    ? parse_link_speed(text)
    : 0;
  uint8_t max_w = read_link_width(name, "max_link_width");
  uint8_t cur_w = read_link_width(name, "current_link_width");

  bool is_pcie = is_pcie_function(name, f, max_spd, cur_spd);
  if (!max_spd) {
    max_spd = (cls == 0x03 || (cls == 0x01 && sub == 0x08)) ? 3u : 2u;
  }
  if (!cur_spd) {
    cur_spd = max_spd;
  }
  if (!max_w) {
    max_w = cls == 0x03 ? 16u : (cls == 0x01 && sub == 0x08) ? 4u : 1u;
  }
  if (!cur_w) {
    cur_w = max_w;
  }

  uint8_t bir = 0;
  uint32_t table_off = 0, pba_off = 0;
  uint16_t msix_entries = 0;
  bool add_msix = is_pcie && find_msix_bar(
    f, &bir, &table_off, &pba_off, &msix_entries);

  StdCapLayout lay = pick_std_layout(f, is_pcie);
  uint8_t active_id[4];
  uint8_t active_off[4];
  int active_n = 0;
  for (int i = 0; i < 4; i++) {
    uint8_t id = lay.order[i];
    if (!id) {
      continue;
    }
    if (id == 0x11 && !add_msix) {
      continue;
    }
    if (id == 0x10 && !is_pcie) {
      continue;
    }
    active_id[active_n] = id;
    active_off[active_n] = lay.off[i];
    active_n++;
  }
  if (!active_n) {
    return;
  }

  f->config[0x34] = active_off[0];
  uint16_t port_type = hdr == 1 ? (is_root ? 4u : 6u) : (is_root ? 9u : 0u);

  for (int i = 0; i < active_n; i++) {
    uint8_t id = active_id[i];
    uint8_t off = active_off[i];
    uint8_t next = (i + 1 < active_n) ? active_off[i + 1] : 0x00u;
    if (id == 0x01) {
      f->config[off] = 0x01;
      f->config[off + 1] = next;
      put16(f->config + off + 2, 0x0003u);
      put16(f->config + off + 4, 0x0008u);
    }
    else if (id == 0x05) {
      f->config[off] = 0x05;
      f->config[off + 1] = next;
      put16(f->config + off + 2, 0x0080u);
    }
    else if (id == 0x10) {
      f->config[off] = 0x10;
      f->config[off + 1] = next;
      put16(f->config + off + 2, (uint16_t)(0x0002u | (port_type << 4)));
      put32(f->config + off + 4, 0x00008001u);
      put16(f->config + off + 8, 0x2010u);
      put32(f->config + off + 0x24,
            port_type == 0u ? 0x00000810u : 0x00000010u);
      if (port_type != 9u) {
        uint32_t lcap = (uint32_t)max_spd | ((uint32_t)max_w << 4);
        uint16_t lsta = (uint16_t)(cur_spd | ((uint16_t)cur_w << 4));
        uint32_t lcap2 = max_spd <= 7u ? (((1u << max_spd) - 1u) << 1) : 0x7Eu;
        put32(f->config + off + 0x0C, lcap);
        put16(f->config + off + 0x12, lsta);
        put32(f->config + off + 0x2C, lcap2);
        put16(f->config + off + 0x30, (uint16_t)(cur_spd & 0xFu));
      }
    }
    else if (id == 0x11) {
      f->config[off] = 0x11;
      f->config[off + 1] = next;
      put16(f->config + off + 2, (uint16_t)(msix_entries - 1u));
      put32(f->config + off + 4, (table_off & ~7u) | (bir & 7u));
      put32(f->config + off + 8, (pba_off & ~7u) | (bir & 7u));
    }
  }

  if (is_pcie) {
    synthesize_ext_caps(name, f);
    f->length = MIME_PCI_CONFIG;
  }
  else {
    f->length = 256;
  }
}

static int by_address(const void *a, const void *b)
{
    const MimePciHostFunction *x = a, *y = b;
    if (x->domain != y->domain)
        return (int)x->domain - (int)y->domain;
    return (x->bus << 8 | x->devfn) - (y->bus << 8 | y->devfn);
}

typedef struct PciDomainMapEntry {
  uint32_t host;
  uint16_t guest;
} PciDomainMapEntry;

static int cmp_u32(const void *a, const void *b)
{
  uint32_t x = *(const uint32_t *)a;
  uint32_t y = *(const uint32_t *)b;
  if (x == y)
    return 0;
  return x < y ? -1 : 1;
}

static bool pci_domain_remap(const PciDomainMapEntry *map, size_t count,
                             uint32_t host, uint16_t *guest_out)
{
  if (host <= 0xFFFFu) {
    *guest_out = (uint16_t)host;
    return true;
  }
  for (size_t i = 0; i < count; i++) {
    if (map[i].host == host) {
      *guest_out = map[i].guest;
      return true;
    }
  }
  return false;
}

#define CONFIG_READERS 8

typedef char PciName[32];

typedef struct ConfigReads {
  MimePciHostFunction *functions;
  const PciName *names;
  uint32_t count;
  uint32_t next;
} ConfigReads;

static void *read_functions(void *context)
{
  ConfigReads *reads = context;
  uint32_t i;
  while ((i = __atomic_fetch_add(&reads->next, 1, __ATOMIC_RELAXED)) <
         reads->count) {
    MimePciHostFunction *f = &reads->functions[i];
    f->length = read_config(reads->names[i], f->config);
    if (f->length < 64)
      continue;
    read_sizes(reads->names[i], f->sizes);
    synthesize_host_caps(reads->names[i], f);
  }
  return nullptr;
}

/* A sleeping device takes 10 ms and more to wake for its read. */
static void read_all_functions(MimePciCapture *capture, const PciName *names)
{
  ConfigReads reads = {
    .functions = capture->functions,
    .names = names,
    .count = capture->count,
  };
  pthread_t readers[CONFIG_READERS];
  uint32_t started = 0;
  while (started < CONFIG_READERS && started + 1 < capture->count &&
         pthread_create(&readers[started], nullptr, read_functions, &reads) ==
           0)
    started++;
  read_functions(&reads);
  while (started)
    pthread_join(readers[--started], nullptr);

  uint32_t kept = 0;
  for (uint32_t i = 0; i < capture->count; i++) {
    if (capture->functions[i].length < 64)
      continue;
    if (kept != i)
      capture->functions[kept] = capture->functions[i];
    kept++;
  }
  capture->count = kept;
}

bool mime_pci_capture(MimePciCapture **out, size_t *size)
{
  DIR *dir = opendir(PCI_DEVICES);
  MimePciCapture *capture = dir ? calloc(1, sizeof(*capture)) : nullptr;
  uint32_t room = 0;
  uint8_t *used_seg = nullptr;
  uint32_t *ext_domains = nullptr;
  size_t ext_count = 0;
  size_t ext_cap = 0;
  PciDomainMapEntry *dmap = nullptr;
  size_t dmap_count = 0;
  PciName *names = nullptr;
  struct dirent *e;

  if (capture) {
    used_seg = calloc(8192, 1);
    while (used_seg && (e = readdir(dir))) {
      unsigned domain, bus, devfn;
      if (!parse_address(e->d_name, &domain, &bus, &devfn))
        continue;
      if (domain <= 0xFFFFu) {
        used_seg[domain >> 3] |= (uint8_t)(1u << (domain & 7u));
        continue;
      }
      bool seen = false;
      for (size_t i = 0; i < ext_count; i++) {
        if (ext_domains[i] == domain) {
          seen = true;
          break;
        }
      }
      if (!seen) {
        if (ext_count == ext_cap) {
          size_t ncap = ext_cap ? ext_cap * 2u : 8u;
          uint32_t *grown = realloc(ext_domains, ncap * sizeof(*grown));
          if (!grown)
            break;
          ext_domains = grown;
          ext_cap = ncap;
        }
        ext_domains[ext_count++] = domain;
      }
    }
    if (ext_count > 1u)
      qsort(ext_domains, ext_count, sizeof(ext_domains[0]), cmp_u32);
    if (ext_count && used_seg) {
      dmap = calloc(ext_count, sizeof(*dmap));
      uint32_t next_seg = 1u;
      for (size_t i = 0; dmap && i < ext_count; i++) {
        bool placed = false;
        for (uint32_t tried = 0; tried < 0x10000u; tried++) {
          uint32_t cand = (next_seg + tried) & 0xFFFFu;
          if (!(used_seg[cand >> 3] & (1u << (cand & 7u)))) {
            used_seg[cand >> 3] |= (uint8_t)(1u << (cand & 7u));
            dmap[dmap_count].host = ext_domains[i];
            dmap[dmap_count].guest = (uint16_t)cand;
            dmap_count++;
            next_seg = (cand + 1u) & 0xFFFFu;
            placed = true;
            break;
          }
        }
        if (!placed)
          break;
      }
    }
    free(ext_domains);
    free(used_seg);
    rewinddir(dir);
  }

  while (capture && (e = readdir(dir))) {
    unsigned domain, bus, devfn;
    char path[512];
    if (!parse_address(e->d_name, &domain, &bus, &devfn))
      continue;
    uint16_t guest_seg = 0;
    if (!pci_domain_remap(dmap, dmap_count, domain, &guest_seg))
      continue;
    snprintf(path, sizeof(path), PCI_DEVICES "/%s/physfn", e->d_name);
    if (access(path, F_OK) == 0)
      continue;
    if (capture->count == room) {
      room = room ? room * 2 : 32;
      MimePciCapture *grown = realloc(
        capture, sizeof(*capture) + room * sizeof(MimePciHostFunction));
      PciName *more = realloc(names, room * sizeof(*names));
      capture = grown ? grown : capture;
      names = more ? more : names;
      if (!grown || !more) {
        free(capture);
        capture = nullptr;
        break;
      }
    }
    MimePciHostFunction *f = &capture->functions[capture->count];
    memset(f, 0, sizeof(*f));
    f->domain = guest_seg;
    f->bus = (uint8_t)bus;
    f->devfn = (uint8_t)devfn;
    f->parent = parent_of(e->d_name, domain);
    mime_strlcpy(names[capture->count], e->d_name, sizeof(names[0]));
    capture->count++;
  }
  if (capture)
    read_all_functions(capture, names);
  free(names);
  free(dmap);
  if (dir)
    closedir(dir);
  if (!capture || !capture->count) {
    free(capture);
    mime_error(
      "cannot read this machine's pci devices from " PCI_DEVICES
      ", so the machine does not start");
    return false;
  }
  capture->magic = MIME_PCI_MAGIC;
  qsort(capture->functions, capture->count, sizeof(MimePciHostFunction),
        by_address);
  *out = capture;
  *size = sizeof(*capture) + capture->count * sizeof(MimePciHostFunction);
  return true;
}
