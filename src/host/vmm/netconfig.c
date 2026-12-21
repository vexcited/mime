/*
 * host network configuration for guest IP Helper: links, addresses and lifetimes, gateway routes, DNS servers
 * and domains. Linux uses netlink, sysfs and resolv.conf; macOS uses routing sysctl, interface ioctls and
 * resolv.conf.
 */
#include "vmm.h"

#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <ifaddrs.h>
#include <net/if_dl.h>
#include <net/if_media.h>
#include <net/route.h>
#include <sys/sysctl.h>
#else
#include <dirent.h>
#include <linux/ethtool.h>
#include <linux/genetlink.h>
#include <linux/if_arp.h>
#include <linux/netlink.h>
#include <linux/nl80211.h>
#include <linux/rtnetlink.h>
#include <linux/sockios.h>
#include <linux/wireless.h>
#include <sys/stat.h>
#endif

#define WIN_AF_INET 2
#define WIN_AF_INET6 23

#define CONFIG_LINKS 64
#define CONFIG_ADDRESSES 512
#define CONFIG_ROUTES 256
#define CONFIG_NEIGHBORS 256

typedef enum NicVendor {
  NIC_VENDOR_UNKNOWN = 0,
  NIC_VENDOR_INTEL,
  NIC_VENDOR_REALTEK,
  NIC_VENDOR_BROADCOM,
  NIC_VENDOR_MEDIATEK,
  NIC_VENDOR_QUALCOMM,
  NIC_VENDOR_MARVELL,
  NIC_VENDOR_MELLANOX,
  NIC_VENDOR_AMD,
} NicVendor;

typedef struct {
    MimeNetConfig head;
    MimeNetLink links[CONFIG_LINKS];
    MimeNetAddress addresses[CONFIG_ADDRESSES];
    MimeNetRoute routes[CONFIG_ROUTES];
    MimeNetNeighbor neighbors[CONFIG_NEIGHBORS];
    NicVendor fallback_wired;
    NicVendor fallback_wireless;
    uint32_t link_master[CONFIG_LINKS];
    struct {
      uint32_t from;
      uint32_t to;
    } remaps[CONFIG_LINKS];
    uint32_t remap_count;
    bool dropped_vpn;
} Config;

static bool contains_ci(const char *hay, const char *needle)
{
  size_t nlen = strlen(needle);
  if (!nlen) {
    return true;
  }
  for (const char *p = hay; *p; p++) {
    if (strncasecmp(p, needle, nlen) == 0) {
      return true;
    }
  }
  return false;
}

static NicVendor vendor_from_pci_id(unsigned int vid)
{
  switch (vid) {
    case 0x8086u:
      return NIC_VENDOR_INTEL;
    case 0x10ECu:
      return NIC_VENDOR_REALTEK;
    case 0x14E4u:
      return NIC_VENDOR_BROADCOM;
    case 0x14C3u:
      return NIC_VENDOR_MEDIATEK;
    case 0x168Cu:
    case 0x17CBu:
    case 0x1969u:
      return NIC_VENDOR_QUALCOMM;
    case 0x11ABu:
    case 0x1D6Au:
      return NIC_VENDOR_MARVELL;
    case 0x15B3u:
      return NIC_VENDOR_MELLANOX;
    case 0x1022u:
      return NIC_VENDOR_AMD;
    default:
      return NIC_VENDOR_UNKNOWN;
  }
}

static NicVendor vendor_from_text(const char *text)
{
  if (!text || !text[0]) {
    return NIC_VENDOR_UNKNOWN;
  }
  if (contains_ci(text, "intel")) {
    return NIC_VENDOR_INTEL;
  }
  if (contains_ci(text, "realtek")) {
    return NIC_VENDOR_REALTEK;
  }
  if (contains_ci(text, "broadcom")) {
    return NIC_VENDOR_BROADCOM;
  }
  if (contains_ci(text, "mediatek") || contains_ci(text, "mt79")) {
    return NIC_VENDOR_MEDIATEK;
  }
  if (contains_ci(text, "qualcomm") || contains_ci(text, "atheros") ||
      contains_ci(text, "snapdragon") || contains_ci(text, "killer")) {
    return NIC_VENDOR_QUALCOMM;
  }
  if (contains_ci(text, "marvell") || contains_ci(text, "aquantia") ||
      contains_ci(text, "aqtion")) {
    return NIC_VENDOR_MARVELL;
  }
  if (contains_ci(text, "mellanox") || contains_ci(text, "connectx")) {
    return NIC_VENDOR_MELLANOX;
  }
  if (!strncasecmp(text, "amd ", 4) || !strcasecmp(text, "amd") ||
      contains_ci(text, " amd ") || contains_ci(text, "pcnet")) {
    return NIC_VENDOR_AMD;
  }
  return NIC_VENDOR_UNKNOWN;
}

static void fallback_nic_name(
  NicVendor vendor, bool wireless, char *out, size_t size)
{
  const char *name = nullptr;
  switch (vendor) {
    case NIC_VENDOR_INTEL:
      name = wireless ? "Intel(R) Wi-Fi 6E AX210 160MHz"
                      : "Intel(R) Ethernet Controller I225-V";
      break;
    case NIC_VENDOR_REALTEK:
      name = wireless ? "Realtek 8852BE Wireless LAN WiFi 6 PCI-E NIC"
                      : "Realtek PCIe GbE Family Controller";
      break;
    case NIC_VENDOR_BROADCOM:
      name = wireless ? "Broadcom 802.11ac Network Adapter"
                      : "Broadcom NetXtreme Gigabit Ethernet";
      break;
    case NIC_VENDOR_MEDIATEK:
      name = wireless ? "MediaTek Wi-Fi 6 MT7921 Wireless LAN Card"
                      : "MediaTek PCIe GBE Family Controller";
      break;
    case NIC_VENDOR_QUALCOMM:
      name = wireless ? "Qualcomm FastConnect 6900 Wi-Fi 6E Adapter"
                      : "Qualcomm Atheros PCI-E Gigabit Ethernet Controller";
      break;
    case NIC_VENDOR_MARVELL:
      name = wireless ? "Wireless Network Adapter"
                      : "Marvell AQtion 10Gbit Network Adapter";
      break;
    case NIC_VENDOR_MELLANOX:
      name = wireless ? "Wireless Network Adapter"
                      : "Mellanox ConnectX-6 Lx Ethernet Adapter";
      break;
    case NIC_VENDOR_AMD:
      name = wireless ? "AMD RZ616 Wi-Fi 6E 160MHz"
                      : "AMD PCIe GbE Family Controller";
      break;
    default:
      name = wireless ? "Wireless Network Adapter"
                      : "PCIe GBE Family Controller";
      break;
  }
  mime_strlcpy(out, name, size);
}

static void vendor_oui(NicVendor vendor, const uint8_t seed[16], uint8_t out[3])
{
  static const uint8_t intel_ouis[][3] = {
    {0xE4, 0xC7, 0x67},
    {0xA0, 0x02, 0xA5},
    {0x44, 0x49, 0x88},
    {0x8C, 0xF8, 0xC5},
  };
  static const uint8_t realtek_ouis[][3] = {
    {0x00, 0xE0, 0x4C},
    {0xFC, 0x93, 0x4E},
  };
  static const uint8_t broadcom_ouis[][3] = {
    {0x00, 0x62, 0x0B},
    {0x5C, 0x6F, 0x69},
    {0xBC, 0x97, 0xE1},
    {0x00, 0x1B, 0xE9},
  };
  static const uint8_t mediatek_ouis[][3] = {
    {0x00, 0x0C, 0x43},
    {0x00, 0x0C, 0xE7},
  };
  static const uint8_t qualcomm_ouis[][3] = {
    {0x88, 0x12, 0x4E},
    {0xA0, 0xBD, 0x71},
    {0x00, 0xB0, 0x52},
    {0x64, 0x9C, 0x81},
  };
  static const uint8_t marvell_ouis[][3] = {
    {0x00, 0x50, 0x43},
    {0x00, 0x17, 0xB6},
  };
  static const uint8_t mellanox_ouis[][3] = {
    {0x00, 0x02, 0xC9},
    {0x24, 0x8A, 0x07},
    {0xE4, 0x1D, 0x2D},
  };
  static const uint8_t amd_ouis[][3] = {
    {0x00, 0x00, 0x1A},
    {0x00, 0x0C, 0x87},
  };

  const uint8_t (*table)[3] = realtek_ouis;
  size_t count = sizeof(realtek_ouis) / sizeof(realtek_ouis[0]);
  switch (vendor) {
    case NIC_VENDOR_INTEL:
      table = intel_ouis;
      count = sizeof(intel_ouis) / sizeof(intel_ouis[0]);
      break;
    case NIC_VENDOR_BROADCOM:
      table = broadcom_ouis;
      count = sizeof(broadcom_ouis) / sizeof(broadcom_ouis[0]);
      break;
    case NIC_VENDOR_MEDIATEK:
      table = mediatek_ouis;
      count = sizeof(mediatek_ouis) / sizeof(mediatek_ouis[0]);
      break;
    case NIC_VENDOR_QUALCOMM:
      table = qualcomm_ouis;
      count = sizeof(qualcomm_ouis) / sizeof(qualcomm_ouis[0]);
      break;
    case NIC_VENDOR_MARVELL:
      table = marvell_ouis;
      count = sizeof(marvell_ouis) / sizeof(marvell_ouis[0]);
      break;
    case NIC_VENDOR_MELLANOX:
      table = mellanox_ouis;
      count = sizeof(mellanox_ouis) / sizeof(mellanox_ouis[0]);
      break;
    case NIC_VENDOR_AMD:
      table = amd_ouis;
      count = sizeof(amd_ouis) / sizeof(amd_ouis[0]);
      break;
    case NIC_VENDOR_REALTEK:
    default:
      break;
  }
  uint32_t idx = (uint32_t)(seed[0] ^ seed[7]) % (uint32_t)count;
  memcpy(out, table[idx], 3);
}

#ifndef __APPLE__
static unsigned long read_pci_hex(const char *dev, const char *attr)
{
  char path[256], buf[32] = "";
  snprintf(path, sizeof(path), "/sys/bus/pci/devices/%s/%s", dev, attr);
  FILE *f = fopen(path, "r");
  if (!f) {
    return 0;
  }
  if (!fgets(buf, sizeof(buf), f)) {
    buf[0] = 0;
  }
  fclose(f);
  return strtoul(buf, nullptr, 16);
}

static bool read_dmi_str(const char *attr, char *out, size_t size)
{
  char path[128];
  snprintf(path, sizeof(path), "/sys/devices/virtual/dmi/id/%s", attr);
  FILE *f = fopen(path, "r");
  if (!f) {
    return false;
  }
  bool ok = fgets(out, (int)size, f) != nullptr;
  fclose(f);
  if (ok) {
    out[strcspn(out, "\r\n")] = 0;
  }
  return ok && out[0] != 0;
}

static NicVendor detect_host_pci_nic_vendor(bool wireless)
{
  DIR *dir = opendir("/sys/bus/pci/devices");
  if (!dir) {
    return NIC_VENDOR_UNKNOWN;
  }
  NicVendor any = NIC_VENDOR_UNKNOWN;
  NicVendor exact = NIC_VENDOR_UNKNOWN;
  struct dirent *e;
  while ((e = readdir(dir))) {
    if (e->d_name[0] == '.') {
      continue;
    }
    unsigned long cls = read_pci_hex(e->d_name, "class");
    if ((cls >> 16) != 0x02u) {
      continue;
    }
    unsigned int vid = (unsigned int)read_pci_hex(e->d_name, "vendor");
    NicVendor v = vendor_from_pci_id(vid);
    if (v == NIC_VENDOR_UNKNOWN) {
      continue;
    }
    if (any == NIC_VENDOR_UNKNOWN) {
      any = v;
    }
    bool dev_wifi = ((cls >> 8) & 0xFFu) == 0x80u;
    if (dev_wifi == wireless) {
      exact = v;
      break;
    }
  }
  closedir(dir);
  return exact != NIC_VENDOR_UNKNOWN ? exact : any;
}
#endif

static NicVendor detect_platform_nic_vendor(
  const MimeBootInfo *boot, bool wireless)
{
#ifndef __APPLE__
  NicVendor pci_v = detect_host_pci_nic_vendor(wireless);
  if (pci_v != NIC_VENDOR_UNKNOWN) {
    return pci_v;
  }
#else
  (void)wireless;
#endif
  if (boot) {
    NicVendor v = vendor_from_text(boot->system_manufacturer);
    if (v != NIC_VENDOR_UNKNOWN) {
      return v;
    }
    v = vendor_from_text(boot->system_product);
    if (v != NIC_VENDOR_UNKNOWN) {
      return v;
    }
    v = vendor_from_text(boot->bios_vendor);
    if (v != NIC_VENDOR_UNKNOWN) {
      return v;
    }
    if (contains_ci(boot->cpu_name, "qualcomm") ||
        contains_ci(boot->cpu_name, "snapdragon")) {
      return NIC_VENDOR_QUALCOMM;
    }
    if (contains_ci(boot->cpu_name, "amd") ||
        contains_ci(boot->cpu_name, "ryzen") ||
        contains_ci(boot->cpu_name, "epyc")) {
      return NIC_VENDOR_REALTEK;
    }
    if (contains_ci(boot->cpu_name, "intel")) {
      return NIC_VENDOR_INTEL;
    }
  }
#ifndef __APPLE__
  char dmi[64] = {};
  if (read_dmi_str("board_vendor", dmi, sizeof(dmi))) {
    NicVendor v = vendor_from_text(dmi);
    if (v != NIC_VENDOR_UNKNOWN) {
      return v;
    }
  }
  if (read_dmi_str("sys_vendor", dmi, sizeof(dmi))) {
    NicVendor v = vendor_from_text(dmi);
    if (v != NIC_VENDOR_UNKNOWN) {
      return v;
    }
  }
#endif
  return NIC_VENDOR_UNKNOWN;
}

static void set_addr(MimeNetAddr *a, int family, const void *bytes, uint32_t scope)
{
    memset(a, 0, sizeof(*a));
    if (family == AF_INET) {
        a->family = WIN_AF_INET;
        memcpy(a->data + 2, bytes, 4);
    } else {
        a->family = WIN_AF_INET6;
        memcpy(a->data + 6, bytes, 16);
        memcpy(a->data + 22, &scope, 4);
    }
}

static bool link_local6(const uint8_t *b)
{
    return b[0] == 0xFE && (b[1] & 0xC0) == 0x80;
}

static MimeNetLink *find_link(Config *c, uint32_t index)
{
    for (uint32_t i = 0; i < c->head.links; i++)
        if (c->links[i].index == index)
            return &c->links[i];
    return nullptr;
}

static void add_route(Config *c, uint32_t index, int family, const void *destination, uint8_t prefix,
                      const void *gateway, uint32_t metric, uint8_t origin)
{
    if (c->head.routes >= CONFIG_ROUTES)
        return;
    MimeNetRoute *r = &c->routes[c->head.routes++];
    memset(r, 0, sizeof(*r));
    r->index = index;
    r->metric = metric;
    r->prefix = prefix;
    r->origin = origin;
    static const uint8_t zero[16];
    set_addr(&r->destination, family, destination ? destination : zero, 0);
    set_addr(&r->gateway, family, gateway, family == AF_INET6 && link_local6(gateway) ? index : 0);
}

/* ------------------------------------------------------------ the resolver. */

static bool is_tailscale_dns(int family, const uint8_t *b)
{
  if (family == AF_INET) {
    return b[0] == 100 && b[1] == 100 && b[2] == 100 && b[3] == 100;
  }
  static const uint8_t ts6[16] = {
    0xFD, 0x7A, 0x11, 0x5C, 0xA1, 0xE0, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x53,
  };
  return memcmp(b, ts6, 16) == 0;
}

static bool has_domain_suffix(const char *dom, const char *suffix)
{
  size_t dlen = strlen(dom);
  while (dlen > 0 && dom[dlen - 1] == '.') {
    dlen--;
  }
  size_t slen = strlen(suffix);
  if (dlen < slen) {
    return false;
  }
  if (strncasecmp(dom + dlen - slen, suffix, slen) != 0) {
    return false;
  }
  return dlen == slen || dom[dlen - slen - 1] == '.';
}

static bool is_vpn_domain(const char *dom)
{
  static const char *const suffixes[] = {
    "ts.net", "tailscale.net", "wireguard", "mullvad.net",
    "nordvpn.com", "protonvpn.net",
  };
  if (!dom || !dom[0]) {
    return false;
  }
  for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
    if (has_domain_suffix(dom, suffixes[i])) {
      return true;
    }
  }
  return false;
}

static bool is_loopback_dns(int family, const uint8_t *b)
{
  if (family == AF_INET) {
    if (b[0] == 127) {
      return true;
    }
    return (b[0] | b[1] | b[2] | b[3]) == 0;
  }
  static const uint8_t zero6[16] = {};
  static const uint8_t loop6[16] = {[15] = 1};
  return !memcmp(b, zero6, 16) || !memcmp(b, loop6, 16);
}

static void add_dns_server(
  Config *c, int family, const uint8_t *bytes, uint32_t scope)
{
  if (c->head.servers >= MIME_NET_MAX_DNS ||
      is_loopback_dns(family, bytes) ||
      is_tailscale_dns(family, bytes)) {
    return;
  }
  MimeNetAddr cand;
  set_addr(&cand, family, bytes, scope);
  for (uint32_t i = 0; i < c->head.servers; i++) {
    if (memcmp(&c->head.server[i], &cand, sizeof(cand)) == 0) {
      return;
    }
  }
  c->head.server[c->head.servers++] = cand;
}

static void parse_dns_token(Config *c, const char *tok)
{
  char value[80];
  mime_strlcpy(value, tok, sizeof(value));
  uint32_t scope = 0;
  char *percent = strchr(value, '%');
  if (percent) {
    *percent = 0;
    scope = if_nametoindex(percent + 1);
    if (!scope) {
      scope = (uint32_t)strtoul(percent + 1, nullptr, 10);
    }
  }
  uint8_t bytes[16];
  if (inet_pton(AF_INET, value, bytes) == 1) {
    add_dns_server(c, AF_INET, bytes, 0);
  }
  else if (inet_pton(AF_INET6, value, bytes) == 1) {
    add_dns_server(c, AF_INET6, bytes, scope);
  }
}

static void parse_resolv_file(Config *c, const char *path, bool read_domains)
{
  FILE *f = fopen(path, "r");
  if (!f) {
    return;
  }
  char line[512];
  while (fgets(line, sizeof(line), f)) {
    line[strcspn(line, "#;")] = 0;
    char *save = nullptr;
    char *key = strtok_r(line, " \t\r\n", &save);
    if (!key) {
      continue;
    }
    if (!strcmp(key, "nameserver")) {
      char *value = strtok_r(nullptr, " \t\r\n", &save);
      if (value) {
        parse_dns_token(c, value);
      }
    }
    else if (read_domains && !strcmp(key, "domain")) {
      char *value = strtok_r(nullptr, " \t\r\n", &save);
      if (value && !is_vpn_domain(value)) {
        c->head.search[0] = 0;
        mime_strlcpy(c->head.domain, value, sizeof(c->head.domain));
      }
    }
    else if (read_domains && !strcmp(key, "search")) {
      c->head.domain[0] = 0;
      c->head.search[0] = 0;
      for (char *value; (value = strtok_r(nullptr, " \t\r\n", &save));) {
        if (is_vpn_domain(value)) {
          continue;
        }
        size_t used = strlen(c->head.search);
        if (used + strlen(value) + 2 > sizeof(c->head.search)) {
          break;
        }
        if (used) {
          c->head.search[used++] = ' ';
        }
        mime_strlcpy(
          c->head.search + used, value, sizeof(c->head.search) - used);
      }
    }
  }
  fclose(f);
}

#ifndef __APPLE__
static bool file_value(const char *path, const char *key, char *out,
                       size_t size);
#endif

static void read_resolver(Config *c)
{
  parse_resolv_file(c, "/etc/resolv.conf", true);
#ifndef __APPLE__
  static const char *const upstreams[] = {
    "/run/systemd/resolve/resolv.conf",
    "/run/NetworkManager/resolv.conf",
    "/run/NetworkManager/no-stub-resolv.conf",
  };
  for (size_t i = 0;
       !c->head.servers && i < sizeof(upstreams) / sizeof(upstreams[0]);
       i++) {
    parse_resolv_file(c, upstreams[i], false);
  }
  if (!c->head.servers) {
    for (uint32_t i = 0; i < c->head.links && !c->head.servers; i++) {
      if (c->links[i].flags & MIME_NET_IF_LOOPBACK) {
        continue;
      }
      char path[128], dns[256] = {};
      snprintf(
        path, sizeof(path), "/run/NetworkManager/devices/%u",
        c->links[i].index);
      if (!file_value(path, "dhcp4.domain_name_servers", dns, sizeof(dns))) {
        snprintf(
          path, sizeof(path), "/run/systemd/netif/leases/%u",
          c->links[i].index);
        file_value(path, "DNS", dns, sizeof(dns));
      }
      char *save = nullptr;
      for (char *tok = strtok_r(dns, " ,\t\r\n", &save); tok;
           tok = strtok_r(nullptr, " ,\t\r\n", &save)) {
        parse_dns_token(c, tok);
      }
    }
  }
  if (!c->head.servers) {
    for (uint32_t i = 0; i < c->remap_count && !c->head.servers; i++) {
      char path[128], dns[256] = {};
      snprintf(
        path, sizeof(path), "/run/NetworkManager/devices/%u",
        c->remaps[i].from);
      if (!file_value(path, "dhcp4.domain_name_servers", dns, sizeof(dns))) {
        snprintf(
          path, sizeof(path), "/run/systemd/netif/leases/%u",
          c->remaps[i].from);
        file_value(path, "DNS", dns, sizeof(dns));
      }
      char *save = nullptr;
      for (char *tok = strtok_r(dns, " ,\t\r\n", &save); tok;
           tok = strtok_r(nullptr, " ,\t\r\n", &save)) {
        parse_dns_token(c, tok);
      }
    }
  }
#endif
  if (!c->head.servers) {
    for (uint32_t i = 0; i < c->head.routes; i++) {
      const MimeNetRoute *r = &c->routes[i];
      if (r->prefix == 0 && r->gateway.family == WIN_AF_INET) {
        add_dns_server(c, AF_INET, r->gateway.data + 2, 0);
      }
    }
  }
  if (!c->head.servers) {
    for (uint32_t i = 0; i < c->head.links; i++) {
      if (!(c->links[i].flags & MIME_NET_IF_LOOPBACK) &&
          (c->links[i].flags & MIME_NET_IF_UP) &&
          (c->links[i].flags & MIME_NET_IF_RUNNING)) {
        static const uint8_t fallback_dns[4] = {1, 1, 1, 1};
        add_dns_server(c, AF_INET, fallback_dns, 0);
        break;
      }
    }
  }
}

#ifdef __APPLE__
/* ------------------------------------------------------------ macOS. */

static void read_links(Config *c)
{
    struct ifaddrs *list;
    if (getifaddrs(&list) < 0)
        return;
    int probe = socket(AF_INET, SOCK_DGRAM, 0);
    for (struct ifaddrs *ifa = list; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_LINK || c->head.links >= CONFIG_LINKS)
            continue;
        const struct sockaddr_dl *dl = (const struct sockaddr_dl *)ifa->ifa_addr;
        MimeNetLink *l = &c->links[c->head.links++];
        memset(l, 0, sizeof(*l));
        mime_strlcpy(l->name, ifa->ifa_name, sizeof(l->name));
        l->index = dl->sdl_index;
        if (ifa->ifa_flags & IFF_UP)
            l->flags |= MIME_NET_IF_UP;
        if (ifa->ifa_flags & IFF_RUNNING)
            l->flags |= MIME_NET_IF_RUNNING;
        if (ifa->ifa_flags & IFF_LOOPBACK)
            l->flags |= MIME_NET_IF_LOOPBACK;
        if (ifa->ifa_flags & IFF_BROADCAST)
            l->flags |= MIME_NET_IF_BROADCAST;
        if (ifa->ifa_flags & IFF_MULTICAST)
            l->flags |= MIME_NET_IF_MULTICAST;
        if (ifa->ifa_flags & IFF_POINTOPOINT)
            l->flags |= MIME_NET_IF_POINTTOPOINT;
        if (dl->sdl_alen && dl->sdl_alen <= sizeof(l->mac)) {
            l->mac_length = dl->sdl_alen;
            memcpy(l->mac, LLADDR(dl), dl->sdl_alen);
            if (dl->sdl_alen == 6) {
                memcpy(l->perm_mac, LLADDR(dl), 6);
            }
        }
        const struct if_data *data = ifa->ifa_data;
        if (data) {
            l->mtu = data->ifi_mtu;
            l->speed = data->ifi_baudrate;
            l->rx_bytes = data->ifi_ibytes;
            l->rx_packets = data->ifi_ipackets;
            l->rx_multicast = data->ifi_imcasts;
            l->rx_errors = data->ifi_ierrors;
            l->rx_dropped = data->ifi_iqdrops;
            l->tx_bytes = data->ifi_obytes;
            l->tx_packets = data->ifi_opackets;
            l->tx_errors = data->ifi_oerrors;
        }
        if (ifa->ifa_flags & IFF_LOOPBACK)
            l->type = MIME_NET_LINK_LOOPBACK;
        else if (dl->sdl_type == 0x06) /* IFT_ETHER */
            l->type = MIME_NET_LINK_ETHERNET;
        else if (dl->sdl_type == 0x17) /* IFT_PPP */
            l->type = MIME_NET_LINK_PPP;
        else if (ifa->ifa_flags & IFF_POINTOPOINT)
            l->type = MIME_NET_LINK_TUNNEL;
        else
            l->type = MIME_NET_LINK_OTHER;
        if (probe >= 0 && l->type == MIME_NET_LINK_ETHERNET) {
            struct ifmediareq media;
            memset(&media, 0, sizeof(media));
            mime_strlcpy(media.ifm_name, ifa->ifa_name, sizeof(media.ifm_name));
            if (ioctl(probe, SIOCGIFMEDIA, &media) == 0) {
                if (IFM_TYPE(media.ifm_current) == IFM_IEEE80211)
                    l->type = MIME_NET_LINK_WIRELESS;
            } else {
                l->flags |= MIME_NET_IF_VIRTUAL;
            }
        }
        if (!strncmp(l->name, "bridge", 6) || !strncmp(l->name, "utun", 4) || !strncmp(l->name, "awdl", 4) ||
            !strncmp(l->name, "llw", 3) || !strncmp(l->name, "vmenet", 6))
            l->flags |= MIME_NET_IF_VIRTUAL;
    }
    if (probe >= 0)
        close(probe);
    freeifaddrs(list);
}

static uint8_t mask_bits(const struct sockaddr *mask, size_t full)
{
    if (!mask)
        return 0;
    const uint8_t *b = mask->sa_family == AF_INET6 ? (const uint8_t *)&((const struct sockaddr_in6 *)mask)->sin6_addr
                                                   : (const uint8_t *)&((const struct sockaddr_in *)mask)->sin_addr;
    uint8_t bits = 0;
    for (size_t i = 0; i < full; i++)
        bits += (uint8_t)__builtin_popcount(b[i]);
    return bits;
}

static void read_addresses(Config *c)
{
    struct ifaddrs *list;
    if (getifaddrs(&list) < 0)
        return;
    for (struct ifaddrs *ifa = list; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || c->head.addresses >= CONFIG_ADDRESSES)
            continue;
        int family = ifa->ifa_addr->sa_family;
        if (family != AF_INET && family != AF_INET6)
            continue;
        MimeNetAddress *a = &c->addresses[c->head.addresses++];
        memset(a, 0, sizeof(*a));
        a->index = if_nametoindex(ifa->ifa_name);
        a->valid = a->preferred = UINT32_MAX;
        if (family == AF_INET) {
            a->prefix = mask_bits(ifa->ifa_netmask, 4);
            set_addr(&a->addr, AF_INET, &((const struct sockaddr_in *)ifa->ifa_addr)->sin_addr, 0);
        } else {
            const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)ifa->ifa_addr;
            struct in6_addr bytes = in6->sin6_addr;
            uint32_t scope = in6->sin6_scope_id;
            /* the kernel's embedded scope of link local addresses. */
            if (link_local6(bytes.s6_addr)) {
                bytes.s6_addr[2] = bytes.s6_addr[3] = 0;
                scope = a->index;
            }
            a->prefix = mask_bits(ifa->ifa_netmask, 16);
            set_addr(&a->addr, AF_INET6, &bytes, scope);
        }
    }
    freeifaddrs(list);
}

#define SA_ROUND(n) ((n) > 0 ? (1 + (((n) - 1) | (sizeof(uint32_t) - 1))) : sizeof(uint32_t))

static void read_routes_family(Config *c, int family)
{
    int mib[6] = {CTL_NET, PF_ROUTE, 0, family, NET_RT_FLAGS, RTF_GATEWAY};
    size_t size = 0;
    if (sysctl(mib, 6, nullptr, &size, nullptr, 0) < 0 || !size)
        return;
    char *buffer = malloc(size);
    if (!buffer)
        return;
    if (sysctl(mib, 6, buffer, &size, nullptr, 0) < 0) {
        free(buffer);
        return;
    }
    for (char *p = buffer; p + sizeof(struct rt_msghdr) <= buffer + size;) {
        const struct rt_msghdr *m = (const struct rt_msghdr *)p;
        if (!m->rtm_msglen)
            break;
        p += m->rtm_msglen;
        if (!(m->rtm_flags & RTF_GATEWAY) || (m->rtm_flags & (RTF_REJECT | RTF_BLACKHOLE)))
            continue;
        const struct sockaddr *sa[RTAX_MAX] = {};
        const char *at = (const char *)(m + 1);
        for (int i = 0; i < RTAX_MAX; i++) {
            if (!(m->rtm_addrs & (1 << i)))
                continue;
            sa[i] = (const struct sockaddr *)at;
            at += SA_ROUND(sa[i]->sa_len);
        }
        const struct sockaddr *dst = sa[RTAX_DST], *gw = sa[RTAX_GATEWAY], *mask = sa[RTAX_NETMASK];
        if (!dst || !gw || dst->sa_family != family || gw->sa_family != family)
            continue;
        size_t full = family == AF_INET ? 4 : 16;
        uint8_t prefix = (uint8_t)(full * 8);
        if (!(m->rtm_flags & RTF_HOST)) {
            /* the mask may be cut after its last nonzero byte, or missing for a default route. */
            size_t offset = family == AF_INET ? 4 : 8;
            size_t have = mask && mask->sa_len > offset ? mask->sa_len - offset : 0;
            prefix = 0;
            for (size_t i = 0; i < have && i < full; i++)
                prefix += (uint8_t)__builtin_popcount(((const uint8_t *)mask)[offset + i]);
        }
        if (family == AF_INET) {
            add_route(c, m->rtm_index, AF_INET, &((const struct sockaddr_in *)dst)->sin_addr, prefix,
                      &((const struct sockaddr_in *)gw)->sin_addr, 0, MIME_NET_ROUTE_STATIC);
        } else {
            struct in6_addr d = ((const struct sockaddr_in6 *)dst)->sin6_addr;
            struct in6_addr g = ((const struct sockaddr_in6 *)gw)->sin6_addr;
            if (link_local6(g.s6_addr))
                g.s6_addr[2] = g.s6_addr[3] = 0;
            add_route(c, m->rtm_index, AF_INET6, &d, prefix, &g, 0, MIME_NET_ROUTE_STATIC);
        }
    }
    free(buffer);
}

static void read_routes(Config *c)
{
    read_routes_family(c, AF_INET);
    read_routes_family(c, AF_INET6);
}

#else
/* ------------------------------------------------------------ Linux. */

static bool sys_read(const char *name, const char *file, char *out, size_t size)
{
    char path[128];
    snprintf(path, sizeof(path), "/sys/class/net/%s/%s", name, file);
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    bool ok = fgets(out, (int)size, f) != nullptr;
    fclose(f);
    return ok;
}

static bool sys_exists(const char *name, const char *file)
{
    char path[128];
    snprintf(path, sizeof(path), "/sys/class/net/%s/%s", name, file);
    return access(path, F_OK) == 0;
}

/* calls each for every message in a netlink dump. */
static void netlink_dump(Config *c, int type, int family, void (*each)(Config *, const struct nlmsghdr *))
{
    int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
    if (fd < 0)
        return;
    struct {
        struct nlmsghdr header;
        struct rtgenmsg message;
    } request = {};
    request.header.nlmsg_len = sizeof(request);
    request.header.nlmsg_type = (uint16_t)type;
    request.header.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    request.header.nlmsg_seq = 1;
    request.message.rtgen_family = (uint8_t)family;
    struct sockaddr_nl kernel = {.nl_family = AF_NETLINK};
    if (sendto(fd, &request, sizeof(request), 0, (struct sockaddr *)&kernel, sizeof(kernel)) < 0) {
        close(fd);
        return;
    }
    static char buffer[65536];
    for (bool done = false; !done;) {
        struct timeval timeout = {.tv_sec = 1};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
        if (n <= 0)
            break;
        for (const struct nlmsghdr *h = (const struct nlmsghdr *)buffer; NLMSG_OK(h, (size_t)n);
             h = NLMSG_NEXT(h, n)) {
            if (h->nlmsg_type == NLMSG_DONE || h->nlmsg_type == NLMSG_ERROR) {
                done = true;
                break;
            }
            each(c, h);
        }
    }
    close(fd);
}

static void each_address(Config *c, const struct nlmsghdr *h)
{
    if (h->nlmsg_type != RTM_NEWADDR || c->head.addresses >= CONFIG_ADDRESSES)
        return;
    const struct ifaddrmsg *m = NLMSG_DATA(h);
    if (m->ifa_family != AF_INET && m->ifa_family != AF_INET6)
        return;
    const void *local = nullptr, *address = nullptr;
    const struct ifa_cacheinfo *cache = nullptr;
    uint32_t flags = m->ifa_flags;
    int length = (int)IFA_PAYLOAD(h);
    for (const struct rtattr *a = IFA_RTA(m); RTA_OK(a, length); a = RTA_NEXT(a, length)) {
        if (a->rta_type == IFA_LOCAL)
            local = RTA_DATA(a);
        else if (a->rta_type == IFA_ADDRESS)
            address = RTA_DATA(a);
        else if (a->rta_type == IFA_CACHEINFO)
            cache = RTA_DATA(a);
        else if (a->rta_type == IFA_FLAGS)
            memcpy(&flags, RTA_DATA(a), 4);
    }
    /* IPv4 local address identifies this host; the other address identifies a point-to-point peer. */
    const void *bytes = local ? local : address;
    if (!bytes)
        return;
    MimeNetAddress *e = &c->addresses[c->head.addresses++];
    memset(e, 0, sizeof(*e));
    e->index = m->ifa_index;
    e->prefix = m->ifa_prefixlen;
    e->valid = cache ? cache->ifa_valid : UINT32_MAX;
    e->preferred = cache ? cache->ifa_prefered : UINT32_MAX;
    if (!(flags & IFA_F_PERMANENT) && e->valid != UINT32_MAX)
        e->flags |= MIME_NET_ADDR_DYNAMIC;
    if (flags & IFA_F_TEMPORARY)
        e->flags |= MIME_NET_ADDR_TEMPORARY;
    if (flags & IFA_F_DEPRECATED)
        e->flags |= MIME_NET_ADDR_DEPRECATED;
    if (flags & (IFA_F_TENTATIVE | IFA_F_DADFAILED))
        e->flags |= MIME_NET_ADDR_TENTATIVE;
    uint32_t scope = m->ifa_family == AF_INET6 && link_local6(bytes) ? m->ifa_index : 0;
    set_addr(&e->addr, m->ifa_family, bytes, scope);
}

static void each_route(Config *c, const struct nlmsghdr *h)
{
    if (h->nlmsg_type != RTM_NEWROUTE)
        return;
    const struct rtmsg *m = NLMSG_DATA(h);
    if ((m->rtm_family != AF_INET && m->rtm_family != AF_INET6) || m->rtm_type != RTN_UNICAST)
        return;
    uint32_t table = m->rtm_table, index = 0, metric = 0;
    const void *destination = nullptr, *gateway = nullptr;
    int length = (int)RTM_PAYLOAD(h);
    for (const struct rtattr *a = RTM_RTA(m); RTA_OK(a, length); a = RTA_NEXT(a, length)) {
        if (a->rta_type == RTA_TABLE)
            memcpy(&table, RTA_DATA(a), 4);
        else if (a->rta_type == RTA_DST)
            destination = RTA_DATA(a);
        else if (a->rta_type == RTA_GATEWAY)
            gateway = RTA_DATA(a);
        else if (a->rta_type == RTA_OIF)
            memcpy(&index, RTA_DATA(a), 4);
        else if (a->rta_type == RTA_PRIORITY)
            memcpy(&metric, RTA_DATA(a), 4);
    }
    if (table != RT_TABLE_MAIN || !gateway || !index)
        return;
    uint8_t origin = m->rtm_protocol == RTPROT_DHCP ? MIME_NET_ROUTE_DHCP
                     : m->rtm_protocol == RTPROT_RA  ? MIME_NET_ROUTE_RA
                                                     : MIME_NET_ROUTE_STATIC;
    add_route(c, index, m->rtm_family, destination, m->rtm_dst_len, gateway, metric, origin);
}

static bool is_linux_usb_str(const char *s)
{
  return contains_ci(s, "linux") || contains_ci(s, "gadget") ||
         contains_ci(s, "g_ether") || contains_ci(s, "usbnet") ||
         contains_ci(s, "libcomposite") || contains_ci(s, "dwc3") ||
         contains_ci(s, "musb") || contains_ci(s, "f_rndis") ||
         contains_ci(s, "f_ncm") || contains_ci(s, "f_ecm") ||
         contains_ci(s, "qemu") || contains_ci(s, "virtio") ||
         contains_ci(s, "vmware") || contains_ci(s, "virtualbox");
}

static void lookup_usb_nic_name(const char *ifname, char *out, size_t size)
{
  char mfg[64] = {}, prod[64] = {};
  if (!sys_read(ifname, "device/../product", prod, sizeof(prod))) {
    return;
  }
  prod[strcspn(prod, "\r\n")] = 0;
  if (!prod[0]) {
    return;
  }
  if (sys_read(ifname, "device/../manufacturer", mfg, sizeof(mfg))) {
    mfg[strcspn(mfg, "\r\n")] = 0;
  }
  if (contains_ci(prod, "rndis") || contains_ci(mfg, "rndis")) {
    mime_strlcpy(out, "Remote NDIS Compatible Device", size);
    return;
  }
  if (contains_ci(prod, "ncm")) {
    mime_strlcpy(out, "UsbNcm Host Device", size);
    return;
  }
  if (is_linux_usb_str(prod) || contains_ci(prod, "cdc") ||
      contains_ci(prod, "ecm")) {
    mime_strlcpy(out, "USB Ethernet Adapter", size);
    return;
  }
  if (is_linux_usb_str(mfg)) {
    mfg[0] = 0;
  }
  if (mfg[0] && strncasecmp(prod, mfg, strlen(mfg)) != 0) {
    snprintf(out, size, "%s %s", mfg, prod);
    return;
  }
  mime_strlcpy(out, prod, size);
}

static bool is_virtual_nic_vendor(unsigned int vid, const char *dev)
{
  if (vid == 0x1AF4u || vid == 0x1234u || vid == 0x15ADu || vid == 0x80EEu ||
      vid == 0x1414u || vid == 0x5853u) {
    return true;
  }
  return contains_ci(dev, "virtio") || contains_ci(dev, "qemu") ||
         contains_ci(dev, "vmware") || contains_ci(dev, "virtualbox");
}

static const char *short_nic_vendor(const char *vendor_name, unsigned int vid)
{
  switch (vid) {
  case 0x8086u:
    return "Intel(R)";
  case 0x10ECu:
    return "Realtek";
  case 0x14E4u:
    return "Broadcom";
  case 0x168Cu:
  case 0x17CBu:
  case 0x1969u:
    return "Qualcomm";
  case 0x14C3u:
    return "MediaTek";
  case 0x11ABu:
  case 0x1D6Au:
    return "Marvell";
  case 0x15B3u:
    return "Mellanox";
  case 0x1022u:
    return "AMD";
  default:
    return vendor_name;
  }
}

static void format_pci_nic_name(
  unsigned int vid, const char *vendor_name, const char *device_name,
  NicVendor fallback, bool wireless, char *out, size_t size)
{
  if (is_virtual_nic_vendor(vid, device_name)) {
    fallback_nic_name(fallback, wireless, out, size);
    return;
  }
  const char *sv = short_nic_vendor(vendor_name, vid);
  if (device_name[0]) {
    const char *word_end = sv;
    while (*word_end && *word_end != ' ' && *word_end != '(') {
      word_end++;
    }
    size_t wlen = (size_t)(word_end - sv);
    bool has_vendor = wlen > 0 && strncasecmp(device_name, sv, wlen) == 0;
    if (sv[0] && !has_vendor) {
      snprintf(out, size, "%s %s", sv, device_name);
    }
    else {
      mime_strlcpy(out, device_name, size);
    }
    return;
  }
  if (sv[0]) {
    snprintf(out, size, "%s Network Adapter", sv);
    return;
  }
  fallback_nic_name(fallback, wireless, out, size);
}

static void lookup_pci_nic_name(
  const char *ifname, NicVendor fallback, bool wireless, char *out,
  size_t size)
{
  if (!size) {
    return;
  }
  out[0] = 0;
  char vbuf[32] = {}, dbuf[32] = {};
  if (!sys_read(ifname, "device/vendor", vbuf, sizeof(vbuf)) ||
      !sys_read(ifname, "device/device", dbuf, sizeof(dbuf))) {
    lookup_usb_nic_name(ifname, out, size);
    return;
  }
  unsigned int vid = (unsigned int)strtoul(vbuf, nullptr, 16);
  unsigned int did = (unsigned int)strtoul(dbuf, nullptr, 16);
  if (!vid || !did) {
    return;
  }
  static struct {
    unsigned int vid, did;
    NicVendor fallback;
    bool wireless;
    char name[64];
  } cache[16];
  static size_t cache_count;
  for (size_t i = 0; i < cache_count; i++) {
    if (cache[i].vid == vid && cache[i].did == did &&
        cache[i].fallback == fallback && cache[i].wireless == wireless) {
      mime_strlcpy(out, cache[i].name, size);
      return;
    }
  }
  char vhex[8], dhex[8];
  snprintf(vhex, sizeof(vhex), "%04x", vid & 0xFFFFu);
  snprintf(dhex, sizeof(dhex), "%04x", did & 0xFFFFu);
  char vendor_name[64] = {}, device_name[64] = {};
  static const char *const id_paths[] = {
    "/usr/share/hwdata/pci.ids",
    "/usr/share/misc/pci.ids",
  };
  FILE *f = nullptr;
  for (size_t i = 0; !f && i < sizeof(id_paths) / sizeof(id_paths[0]); i++) {
    f = fopen(id_paths[i], "r");
  }
  if (f) {
    char line[256];
    bool in_vendor = false;
    while (fgets(line, sizeof(line), f)) {
      if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') {
        continue;
      }
      if (line[0] != '\t') {
        if (in_vendor) {
          break;
        }
        if (strncasecmp(line, vhex, 4) == 0 &&
            (line[4] == ' ' || line[4] == '\t')) {
          const char *p = line + 4;
          while (*p == ' ' || *p == '\t') {
            p++;
          }
          mime_strlcpy(vendor_name, p, sizeof(vendor_name));
          vendor_name[strcspn(vendor_name, "\r\n")] = 0;
          in_vendor = true;
        }
      }
      else if (in_vendor && line[1] != '\t') {
        if (strncasecmp(line + 1, dhex, 4) == 0 &&
            (line[5] == ' ' || line[5] == '\t')) {
          const char *p = line + 5;
          while (*p == ' ' || *p == '\t') {
            p++;
          }
          mime_strlcpy(device_name, p, sizeof(device_name));
          device_name[strcspn(device_name, "\r\n")] = 0;
          break;
        }
      }
    }
    fclose(f);
  }
  char combined[64] = {};
  format_pci_nic_name(
    vid, vendor_name, device_name, fallback, wireless, combined,
    sizeof(combined));
  if (combined[0] && cache_count < sizeof(cache) / sizeof(cache[0])) {
    cache[cache_count].vid = vid;
    cache[cache_count].did = did;
    cache[cache_count].fallback = fallback;
    cache[cache_count].wireless = wireless;
    mime_strlcpy(
      cache[cache_count].name, combined, sizeof(cache[cache_count].name));
    cache_count++;
  }
  mime_strlcpy(out, combined, size);
}

static bool read_ethtool_perm_mac(const char *ifname, uint8_t out[6])
{
  int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    return false;
  }
  uint8_t buf[sizeof(struct ethtool_perm_addr) + 6] = {};
  struct ethtool_perm_addr *ep = (struct ethtool_perm_addr *)buf;
  ep->cmd = ETHTOOL_GPERMADDR;
  ep->size = 6;
  struct ifreq ifr = {};
  mime_strlcpy(ifr.ifr_name, ifname, sizeof(ifr.ifr_name));
  ifr.ifr_data = (char *)ep;
  bool ok = ioctl(fd, SIOCETHTOOL, &ifr) == 0 && ep->size == 6;
  close(fd);
  if (!ok) {
    return false;
  }
  const uint8_t *m = buf + sizeof(struct ethtool_perm_addr);
  if ((m[0] | m[1] | m[2] | m[3] | m[4] | m[5]) == 0) {
    return false;
  }
  memcpy(out, m, 6);
  return true;
}

static uint64_t nl80211_parse_rate(const uint8_t *buf, size_t len)
{
  uint64_t rate = 0;
  size_t off = 0;
  while (off + sizeof(struct nlattr) <= len) {
    struct nlattr attr;
    memcpy(&attr, buf + off, sizeof(attr));
    if (attr.nla_len < sizeof(attr) || off + attr.nla_len > len)
      break;
    uint16_t type = attr.nla_type & NLA_TYPE_MASK;
    size_t plen = attr.nla_len - sizeof(attr);
    const uint8_t *p = buf + off + sizeof(attr);
    if (type == NL80211_RATE_INFO_BITRATE32 && plen >= sizeof(uint32_t)) {
      uint32_t v = 0;
      memcpy(&v, p, sizeof(v));
      if (v)
        return (uint64_t)v * 100000ull;
    }
    else if (type == NL80211_RATE_INFO_BITRATE && plen >= sizeof(uint16_t)) {
      uint16_t v = 0;
      memcpy(&v, p, sizeof(v));
      if (v && !rate)
        rate = (uint64_t)v * 100000ull;
    }
    off += NLA_ALIGN(attr.nla_len);
  }
  return rate;
}

static uint64_t nl80211_parse_sta_info(const uint8_t *buf, size_t len)
{
  uint64_t tx = 0;
  uint64_t rx = 0;
  size_t off = 0;
  while (off + sizeof(struct nlattr) <= len) {
    struct nlattr attr;
    memcpy(&attr, buf + off, sizeof(attr));
    if (attr.nla_len < sizeof(attr) || off + attr.nla_len > len)
      break;
    uint16_t type = attr.nla_type & NLA_TYPE_MASK;
    size_t plen = attr.nla_len - sizeof(attr);
    const uint8_t *p = buf + off + sizeof(attr);
    if (type == NL80211_STA_INFO_TX_BITRATE)
      tx = nl80211_parse_rate(p, plen);
    else if (type == NL80211_STA_INFO_RX_BITRATE)
      rx = nl80211_parse_rate(p, plen);
    off += NLA_ALIGN(attr.nla_len);
  }
  return tx ? tx : rx;
}

static int nl80211_family_id(int fd)
{
  static int cached = 0;
  if (cached != 0)
    return cached;
  struct {
    struct nlmsghdr nh;
    struct genlmsghdr gh;
    struct nlattr na;
    char name[12];
  } req;
  memset(&req, 0, sizeof(req));
  const char fam[] = "nl80211";
  req.na.nla_len = (uint16_t)(sizeof(req.na) + sizeof(fam));
  req.na.nla_type = CTRL_ATTR_FAMILY_NAME;
  memcpy(req.name, fam, sizeof(fam));
  req.gh.cmd = CTRL_CMD_GETFAMILY;
  req.gh.version = 1;
  req.nh.nlmsg_len = (uint32_t)(NLMSG_LENGTH(sizeof(req.gh)) +
                                NLA_ALIGN(req.na.nla_len));
  req.nh.nlmsg_type = GENL_ID_CTRL;
  req.nh.nlmsg_flags = NLM_F_REQUEST;
  req.nh.nlmsg_seq = 1;
  if (send(fd, &req, req.nh.nlmsg_len, 0) < 0)
    return -1;
  uint8_t buf[4096];
  ssize_t n = recv(fd, buf, sizeof(buf), 0);
  if (n < (ssize_t)NLMSG_HDRLEN)
    return -1;
  for (struct nlmsghdr *h = (struct nlmsghdr *)buf; NLMSG_OK(h, (size_t)n);
       h = NLMSG_NEXT(h, n)) {
    if (h->nlmsg_type == NLMSG_ERROR || h->nlmsg_type == NLMSG_DONE)
      break;
    size_t pay = NLMSG_PAYLOAD(h, 0);
    if (pay < sizeof(struct genlmsghdr))
      continue;
    const uint8_t *ab = (const uint8_t *)NLMSG_DATA(h) +
                        sizeof(struct genlmsghdr);
    size_t alen = pay - sizeof(struct genlmsghdr);
    size_t off = 0;
    while (off + sizeof(struct nlattr) <= alen) {
      struct nlattr attr;
      memcpy(&attr, ab + off, sizeof(attr));
      if (attr.nla_len < sizeof(attr) || off + attr.nla_len > alen)
        break;
      if ((attr.nla_type & NLA_TYPE_MASK) == CTRL_ATTR_FAMILY_ID &&
          attr.nla_len >= sizeof(attr) + sizeof(uint16_t)) {
        uint16_t id = 0;
        memcpy(&id, ab + off + sizeof(attr), sizeof(id));
        cached = (int)id;
        return cached;
      }
      off += NLA_ALIGN(attr.nla_len);
    }
  }
  cached = -1;
  return -1;
}

static uint64_t nl80211_wifi_speed(uint32_t ifindex)
{
  int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC);
  if (fd < 0)
    return 0;
  struct timeval tv = {.tv_sec = 0, .tv_usec = 50000};
  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  struct sockaddr_nl sa = {.nl_family = AF_NETLINK};
  if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
    close(fd);
    return 0;
  }
  int fam = nl80211_family_id(fd);
  if (fam <= 0) {
    close(fd);
    return 0;
  }
  struct {
    struct nlmsghdr nh;
    struct genlmsghdr gh;
    struct nlattr na;
    uint32_t ifindex;
  } req;
  memset(&req, 0, sizeof(req));
  req.na.nla_len = (uint16_t)(sizeof(req.na) + sizeof(req.ifindex));
  req.na.nla_type = NL80211_ATTR_IFINDEX;
  req.ifindex = ifindex;
  req.gh.cmd = NL80211_CMD_GET_STATION;
  req.gh.version = 1;
  req.nh.nlmsg_len = (uint32_t)(NLMSG_LENGTH(sizeof(req.gh)) +
                                NLA_ALIGN(req.na.nla_len));
  req.nh.nlmsg_type = (uint16_t)fam;
  req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
  req.nh.nlmsg_seq = 2;
  if (send(fd, &req, req.nh.nlmsg_len, 0) < 0) {
    close(fd);
    return 0;
  }
  uint64_t best = 0;
  uint8_t buf[16384];
  bool done = false;
  while (!done) {
    ssize_t n = recv(fd, buf, sizeof(buf), 0);
    if (n <= 0)
      break;
    for (struct nlmsghdr *h = (struct nlmsghdr *)buf; NLMSG_OK(h, (size_t)n);
         h = NLMSG_NEXT(h, n)) {
      if (h->nlmsg_type == NLMSG_DONE || h->nlmsg_type == NLMSG_ERROR) {
        done = true;
        break;
      }
      if ((int)h->nlmsg_type != fam)
        continue;
      size_t pay = NLMSG_PAYLOAD(h, 0);
      if (pay < sizeof(struct genlmsghdr))
        continue;
      const uint8_t *ab = (const uint8_t *)NLMSG_DATA(h) +
                          sizeof(struct genlmsghdr);
      size_t alen = pay - sizeof(struct genlmsghdr);
      size_t off = 0;
      while (off + sizeof(struct nlattr) <= alen) {
        struct nlattr attr;
        memcpy(&attr, ab + off, sizeof(attr));
        if (attr.nla_len < sizeof(attr) || off + attr.nla_len > alen)
          break;
        if ((attr.nla_type & NLA_TYPE_MASK) == NL80211_ATTR_STA_INFO) {
          uint64_t r = nl80211_parse_sta_info(
            ab + off + sizeof(attr), attr.nla_len - sizeof(attr));
          if (r > best)
            best = r;
        }
        off += NLA_ALIGN(attr.nla_len);
      }
    }
  }
  close(fd);
  return best;
}

static uint32_t nl80211_parse_iftype_data(const uint8_t *buf, size_t len)
{
  uint32_t mask = 0;
  size_t off = 0;
  while (off + sizeof(struct nlattr) <= len) {
    struct nlattr entry;
    memcpy(&entry, buf + off, sizeof(entry));
    if (entry.nla_len < sizeof(entry) || off + entry.nla_len > len)
      break;
    const uint8_t *eb = buf + off + sizeof(entry);
    size_t elen = entry.nla_len - sizeof(entry);
    size_t eoff = 0;
    while (eoff + sizeof(struct nlattr) <= elen) {
      struct nlattr attr;
      memcpy(&attr, eb + eoff, sizeof(attr));
      if (attr.nla_len < sizeof(attr) || eoff + attr.nla_len > elen)
        break;
      uint16_t t = attr.nla_type & NLA_TYPE_MASK;
      if (t == NL80211_BAND_IFTYPE_ATTR_HE_CAP_PHY)
        mask |= MIME_WIFI_PHY_AX;
      if (t == NL80211_BAND_IFTYPE_ATTR_EHT_CAP_PHY)
        mask |= MIME_WIFI_PHY_BE;
      eoff += NLA_ALIGN(attr.nla_len);
    }
    off += NLA_ALIGN(entry.nla_len);
  }
  return mask;
}

static uint32_t nl80211_parse_bands(const uint8_t *buf, size_t len)
{
  uint32_t mask = 0;
  size_t off = 0;
  while (off + sizeof(struct nlattr) <= len) {
    struct nlattr band;
    memcpy(&band, buf + off, sizeof(band));
    if (band.nla_len < sizeof(band) || off + band.nla_len > len)
      break;
    uint16_t bid = band.nla_type & NLA_TYPE_MASK;
    if (bid == NL80211_BAND_2GHZ)
      mask |= MIME_WIFI_PHY_B | MIME_WIFI_PHY_G;
    else if (bid == NL80211_BAND_5GHZ)
      mask |= MIME_WIFI_PHY_A;

    const uint8_t *bb = buf + off + sizeof(band);
    size_t blen = band.nla_len - sizeof(band);
    size_t boff = 0;
    while (boff + sizeof(struct nlattr) <= blen) {
      struct nlattr attr;
      memcpy(&attr, bb + boff, sizeof(attr));
      if (attr.nla_len < sizeof(attr) || boff + attr.nla_len > blen)
        break;
      uint16_t t = attr.nla_type & NLA_TYPE_MASK;
      if (t == NL80211_BAND_ATTR_HT_CAPA)
        mask |= MIME_WIFI_PHY_N;
      else if (t == NL80211_BAND_ATTR_VHT_CAPA)
        mask |= MIME_WIFI_PHY_AC;
      else if (t == NL80211_BAND_ATTR_IFTYPE_DATA)
        mask |= nl80211_parse_iftype_data(bb + boff + sizeof(attr),
                                          attr.nla_len - sizeof(attr));
      boff += NLA_ALIGN(attr.nla_len);
    }
    off += NLA_ALIGN(band.nla_len);
  }
  return mask;
}

static uint32_t nl80211_wifi_phy_mask(uint32_t ifindex, const char *ifname)
{
  int want_wiphy = -1;
  char idxbuf[32] = {};
  if (sys_read(ifname, "phy80211/index", idxbuf, sizeof(idxbuf))) {
    char *end = nullptr;
    long v = strtol(idxbuf, &end, 10);
    if (end != idxbuf && v >= 0)
      want_wiphy = (int)v;
  }

  int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC);
  if (fd < 0)
    return 0;
  struct timeval tv = {.tv_sec = 0, .tv_usec = 50000};
  (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  struct sockaddr_nl sa = {.nl_family = AF_NETLINK};
  if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
    close(fd);
    return 0;
  }
  int fam = nl80211_family_id(fd);
  if (fam <= 0) {
    close(fd);
    return 0;
  }

  struct {
    struct nlmsghdr nh;
    struct genlmsghdr gh;
    struct nlattr na_if;
    uint32_t ifindex;
    struct nlattr na_split;
  } req;
  memset(&req, 0, sizeof(req));
  req.na_if.nla_len = (uint16_t)(sizeof(req.na_if) + sizeof(req.ifindex));
  req.na_if.nla_type = NL80211_ATTR_IFINDEX;
  req.ifindex = ifindex;
  req.na_split.nla_len = (uint16_t)sizeof(req.na_split);
  req.na_split.nla_type = NL80211_ATTR_SPLIT_WIPHY_DUMP;
  uint32_t msg_len = (uint32_t)(NLMSG_LENGTH(sizeof(req.gh)) +
                                NLA_ALIGN(req.na_if.nla_len) +
                                NLA_ALIGN(req.na_split.nla_len));
  req.gh.cmd = NL80211_CMD_GET_WIPHY;
  req.gh.version = 1;
  req.nh.nlmsg_len = msg_len;
  req.nh.nlmsg_type = (uint16_t)fam;
  req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
  req.nh.nlmsg_seq = 3;
  if (send(fd, &req, req.nh.nlmsg_len, 0) < 0) {
    close(fd);
    return 0;
  }

  uint32_t mask = 0;
  uint8_t buf[32768];
  bool done = false;
  while (!done) {
    ssize_t n = recv(fd, buf, sizeof(buf), 0);
    if (n <= 0)
      break;
    for (struct nlmsghdr *h = (struct nlmsghdr *)buf; NLMSG_OK(h, (size_t)n);
         h = NLMSG_NEXT(h, n)) {
      if (h->nlmsg_type == NLMSG_DONE || h->nlmsg_type == NLMSG_ERROR) {
        done = true;
        break;
      }
      if ((int)h->nlmsg_type != fam)
        continue;
      size_t pay = NLMSG_PAYLOAD(h, 0);
      if (pay < sizeof(struct genlmsghdr))
        continue;
      const uint8_t *ab = (const uint8_t *)NLMSG_DATA(h) +
                          sizeof(struct genlmsghdr);
      size_t alen = pay - sizeof(struct genlmsghdr);
      bool wiphy_match = true;
      uint32_t msg_mask = 0;
      size_t off = 0;
      while (off + sizeof(struct nlattr) <= alen) {
        struct nlattr attr;
        memcpy(&attr, ab + off, sizeof(attr));
        if (attr.nla_len < sizeof(attr) || off + attr.nla_len > alen)
          break;
        uint16_t t = attr.nla_type & NLA_TYPE_MASK;
        if (t == NL80211_ATTR_WIPHY && want_wiphy >= 0 &&
            attr.nla_len >= sizeof(attr) + sizeof(uint32_t)) {
          uint32_t wid = 0;
          memcpy(&wid, ab + off + sizeof(attr), sizeof(wid));
          if ((int)wid != want_wiphy)
            wiphy_match = false;
        }
        else if (t == NL80211_ATTR_WIPHY_BANDS) {
          msg_mask |= nl80211_parse_bands(
            ab + off + sizeof(attr), attr.nla_len - sizeof(attr));
        }
        off += NLA_ALIGN(attr.nla_len);
      }
      if (wiphy_match)
        mask |= msg_mask;
    }
  }
  close(fd);
  return mask;
}

static void each_link(Config *c, const struct nlmsghdr *h)
{
    if (h->nlmsg_type != RTM_NEWLINK || c->head.links >= CONFIG_LINKS)
        return;
    const struct ifinfomsg *m = NLMSG_DATA(h);
    MimeNetLink *l = &c->links[c->head.links];
    memset(l, 0, sizeof(*l));
    uint32_t master = 0;
    int length = (int)IFLA_PAYLOAD(h);
    for (const struct rtattr *a = IFLA_RTA(m); RTA_OK(a, length); a = RTA_NEXT(a, length)) {
        size_t size = RTA_PAYLOAD(a);
        if (a->rta_type == IFLA_IFNAME)
            mime_strlcpy(l->name, RTA_DATA(a), size < sizeof(l->name) ? size : sizeof(l->name));
        else if (a->rta_type == IFLA_MTU && size >= 4)
            memcpy(&l->mtu, RTA_DATA(a), 4);
        else if (a->rta_type == IFLA_MASTER && size >= 4)
            memcpy(&master, RTA_DATA(a), 4);
        else if (a->rta_type == IFLA_ADDRESS && size && size <= sizeof(l->mac) && m->ifi_type != ARPHRD_NONE &&
                 m->ifi_type != ARPHRD_LOOPBACK) {
            l->mac_length = (uint8_t)size;
            memcpy(l->mac, RTA_DATA(a), size);
        }
#ifdef IFLA_PERM_ADDRESS
        else if (a->rta_type == IFLA_PERM_ADDRESS && size == 6 &&
                 m->ifi_type != ARPHRD_NONE &&
                 m->ifi_type != ARPHRD_LOOPBACK) {
            memcpy(l->perm_mac, RTA_DATA(a), 6);
        }
#endif
        else if (a->rta_type == IFLA_STATS64 && size >= sizeof(struct rtnl_link_stats64)) {
            struct rtnl_link_stats64 stats;
            memcpy(&stats, RTA_DATA(a), sizeof(stats));
            l->rx_bytes = stats.rx_bytes;
            l->rx_packets = stats.rx_packets;
            l->rx_multicast = stats.multicast;
            l->rx_errors = stats.rx_errors;
            l->rx_dropped = stats.rx_dropped;
            l->tx_bytes = stats.tx_bytes;
            l->tx_packets = stats.tx_packets;
            l->tx_errors = stats.tx_errors;
            l->tx_dropped = stats.tx_dropped;
        }
    }
    if (!l->name[0])
        return;
    if (m->ifi_type != ARPHRD_NONE && m->ifi_type != ARPHRD_LOOPBACK &&
        (l->perm_mac[0] | l->perm_mac[1] | l->perm_mac[2] |
         l->perm_mac[3] | l->perm_mac[4] | l->perm_mac[5]) == 0) {
        read_ethtool_perm_mac(l->name, l->perm_mac);
    }
    c->link_master[c->head.links] = master;
    c->head.links++;
    l->index = (uint32_t)m->ifi_index;
    if (m->ifi_flags & IFF_UP)
        l->flags |= MIME_NET_IF_UP;
    if (m->ifi_flags & IFF_RUNNING)
        l->flags |= MIME_NET_IF_RUNNING;
    if (m->ifi_flags & IFF_LOOPBACK)
        l->flags |= MIME_NET_IF_LOOPBACK;
    if (m->ifi_flags & IFF_BROADCAST)
        l->flags |= MIME_NET_IF_BROADCAST;
    if (m->ifi_flags & IFF_MULTICAST)
        l->flags |= MIME_NET_IF_MULTICAST;
    if (m->ifi_flags & IFF_POINTOPOINT)
        l->flags |= MIME_NET_IF_POINTTOPOINT;
    switch (m->ifi_type) {
    case ARPHRD_ETHER:
        l->type = sys_exists(l->name, "wireless") || sys_exists(l->name, "phy80211") ? MIME_NET_LINK_WIRELESS
                                                                                     : MIME_NET_LINK_ETHERNET;
        break;
    case ARPHRD_LOOPBACK:
        l->type = MIME_NET_LINK_LOOPBACK;
        break;
    case ARPHRD_PPP:
        l->type = MIME_NET_LINK_PPP;
        break;
    case ARPHRD_NONE:
    case ARPHRD_TUNNEL:
    case ARPHRD_TUNNEL6:
    case ARPHRD_SIT:
    case ARPHRD_IPGRE:
        l->type = MIME_NET_LINK_TUNNEL;
        break;
    default:
        l->type = MIME_NET_LINK_OTHER;
        break;
    }
    /* a device link means hardware, or at least a bus, behind the interface. */
    if (!sys_exists(l->name, "device") && l->type != MIME_NET_LINK_LOOPBACK) {
        l->flags |= MIME_NET_IF_VIRTUAL;
    }
    else if (l->type != MIME_NET_LINK_LOOPBACK) {
        bool wireless = l->type == MIME_NET_LINK_WIRELESS;
        NicVendor fb = wireless ? c->fallback_wireless : c->fallback_wired;
        lookup_pci_nic_name(
          l->name, fb, wireless, l->description, sizeof(l->description));
    }
    if (l->type == MIME_NET_LINK_WIRELESS) {
        l->wifi_phy_mask = nl80211_wifi_phy_mask(l->index, l->name);
    }
    if (!(l->flags & MIME_NET_IF_RUNNING))
        return;
    char text[64];
    if (sys_read(l->name, "speed", text, sizeof(text))) {
        long mbps = strtol(text, nullptr, 10);
        if (mbps > 0)
            l->speed = (uint64_t)mbps * 1000000;
    }
    if (sys_read(l->name, "duplex", text, sizeof(text))) {
        text[strcspn(text, "\r\n")] = 0;
        if (!strcmp(text, "full"))
            l->duplex = 2;
        else if (!strcmp(text, "half"))
            l->duplex = 1;
    }
    if (l->type == MIME_NET_LINK_WIRELESS && !l->speed) {
      l->speed = nl80211_wifi_speed(l->index);
      if (!l->speed) {
        int probe = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
        struct iwreq wrq;
        memset(&wrq, 0, sizeof(wrq));
        mime_strlcpy(wrq.ifr_name, l->name, sizeof(wrq.ifr_name));
        if (probe >= 0 && ioctl(probe, SIOCGIWRATE, &wrq) == 0 &&
            wrq.u.bitrate.value > 0) {
          l->speed = (uint64_t)wrq.u.bitrate.value;
        }
        if (probe >= 0)
          close(probe);
      }
    }
}

/* the value of a "key=value" line of a file, false when the file or the key is not there. */
static bool file_value(const char *path, const char *key, char *out, size_t size)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    char line[512];
    size_t length = strlen(key);
    bool found = false;
    while (!found && fgets(line, sizeof(line), f)) {
        if (strncmp(line, key, length) || line[length] != '=')
            continue;
        line[strcspn(line, "\r\n")] = 0;
        mime_strlcpy(out, line + length + 1, size);
        found = true;
    }
    fclose(f);
    return found;
}

static int64_t file_time(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? (int64_t)st.st_mtime : 0;
}

/*
 * the DHCP lease of a link, from whichever client the host runs. NetworkManager keeps the options of the lease in
 * /run/NetworkManager/devices/<index>, with the time it ends. systemd-networkd writes
 * /run/systemd/netif/leases/<index> when it takes the lease, and dhcpcd keeps the last packet of the server in
 * /var/lib/dhcpcd/<name>.lease. a link none of them leased keeps its zeros.
 */
static void read_lease(MimeNetLink *l)
{
    char path[128], server[64] = "", lease[32] = "", expiry[32] = "";
    struct in_addr address;
    snprintf(path, sizeof(path), "/run/NetworkManager/devices/%u", l->index);
    if (file_value(path, "dhcp4.dhcp_server_identifier", server, sizeof(server)) &&
        file_value(path, "dhcp4.dhcp_lease_time", lease, sizeof(lease)) && inet_pton(AF_INET, server, &address) == 1) {
        memcpy(l->dhcp_server, &address, 4);
        l->dhcp_lease = (uint32_t)strtoul(lease, nullptr, 10);
        if (file_value(path, "dhcp4.expiry", expiry, sizeof(expiry))) {
            uint64_t ends = strtoull(expiry, nullptr, 10);
            l->dhcp_obtained = ends > l->dhcp_lease ? ends - l->dhcp_lease : 0;
        }
        return;
    }
    snprintf(path, sizeof(path), "/run/systemd/netif/leases/%u", l->index);
    if (file_value(path, "SERVER_ADDRESS", server, sizeof(server)) && inet_pton(AF_INET, server, &address) == 1) {
        memcpy(l->dhcp_server, &address, 4);
        if (file_value(path, "LIFETIME", lease, sizeof(lease)))
            l->dhcp_lease = (uint32_t)strtoul(lease, nullptr, 10);
        l->dhcp_obtained = (uint64_t)file_time(path);
        return;
    }
    snprintf(path, sizeof(path), "/var/lib/dhcpcd/%s.lease", l->name);
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    uint8_t packet[1500];
    size_t size = fread(packet, 1, sizeof(packet), f);
    fclose(f);
    /* a BOOTP packet: the options follow the magic cookie at 236, each a code, a length and its bytes. */
    if (size < 240 || memcmp(packet + 236, "\x63\x82\x53\x63", 4))
        return;
    for (size_t at = 240; at + 2 <= size && packet[at] != 255;) {
        if (!packet[at]) {
            at++;
            continue;
        }
        uint8_t code = packet[at], length = packet[at + 1];
        if (at + 2 + length > size)
            break;
        if (code == 54 && length == 4)
            memcpy(l->dhcp_server, packet + at + 2, 4);
        else if (code == 51 && length == 4)
            l->dhcp_lease = (uint32_t)packet[at + 2] << 24 | (uint32_t)packet[at + 3] << 16 | (uint32_t)packet[at + 4] << 8 |
                            packet[at + 5];
        at += 2 + (size_t)length;
    }
    if (l->dhcp_server[0] || l->dhcp_server[1] || l->dhcp_server[2] || l->dhcp_server[3])
        l->dhcp_obtained = (uint64_t)file_time(path);
    else
        l->dhcp_lease = 0;
}

static void read_links(Config *c)
{
    netlink_dump(c, RTM_GETLINK, AF_UNSPEC, each_link);
    for (uint32_t i = 0; i < c->head.links; i++)
        if (!(c->links[i].flags & MIME_NET_IF_LOOPBACK))
            read_lease(&c->links[i]);
}

static void read_addresses(Config *c)
{
    netlink_dump(c, RTM_GETADDR, AF_UNSPEC, each_address);
}

static void read_routes(Config *c)
{
    netlink_dump(c, RTM_GETROUTE, AF_INET, each_route);
    netlink_dump(c, RTM_GETROUTE, AF_INET6, each_route);
}

static void each_neighbor(Config *c, const struct nlmsghdr *h)
{
    if (h->nlmsg_type != RTM_NEWNEIGH || c->head.neighbors >= CONFIG_NEIGHBORS)
        return;
    const struct ndmsg *m = NLMSG_DATA(h);
    if (m->ndm_family != AF_INET && m->ndm_family != AF_INET6)
        return;
    uint8_t state = 0;
    if (m->ndm_state & NUD_PERMANENT)
        state = 7; /* NlnsPermanent */
    else if (m->ndm_state & NUD_REACHABLE)
        state = 6; /* NlnsReachable */
    else if (m->ndm_state & NUD_STALE)
        state = 5; /* NlnsStale */
    else if (m->ndm_state & NUD_DELAY)
        state = 4; /* NlnsDelay */
    else if (m->ndm_state & NUD_PROBE)
        state = 3; /* NlnsProbe */
    else
        return;
    const void *dst = nullptr, *lladdr = nullptr;
    size_t ll_len = 0;
    int length = (int)RTM_PAYLOAD(h);
    for (const struct rtattr *a = RTM_RTA(m); RTA_OK(a, length); a = RTA_NEXT(a, length)) {
        if (a->rta_type == NDA_DST)
            dst = RTA_DATA(a);
        else if (a->rta_type == NDA_LLADDR) {
            lladdr = RTA_DATA(a);
            ll_len = RTA_PAYLOAD(a);
        }
    }
    if (!dst || !lladdr || !ll_len || ll_len > 8 || m->ndm_ifindex <= 0)
        return;
    MimeNetNeighbor *nb = &c->neighbors[c->head.neighbors++];
    memset(nb, 0, sizeof(*nb));
    nb->index = (uint32_t)m->ndm_ifindex;
    nb->state = state;
    nb->flags = (m->ndm_flags & NTF_ROUTER) ? 1 : 0;
    nb->mac_length = (uint8_t)ll_len;
    memcpy(nb->mac, lladdr, ll_len);
    uint32_t scope = m->ndm_family == AF_INET6 && link_local6(dst) ? (uint32_t)m->ndm_ifindex : 0;
    set_addr(&nb->addr, m->ndm_family, dst, scope);
}

static void read_neighbors(Config *c)
{
    netlink_dump(c, RTM_GETNEIGH, AF_INET, each_neighbor);
    netlink_dump(c, RTM_GETNEIGH, AF_INET6, each_neighbor);
}
#endif

static bool is_host_virtual_name(const char *name)
{
  static const char *const prefixes[] = {
    "docker", "virbr", "veth", "br-", "podman", "cni", "lxc",
    "vnet", "vmnet", "vboxnet", "tun", "tap", "wg", "tailscale",
    "zt", "sit", "ip6tnl", "gre", "dummy", "incus", "lxd",
    "flannel", "calico", "cilium", "kube-", "br0", "br1", "bond",
    "anbox", "waydroid", "utun", "nordlynx", "mullvad", "proton",
    "ppp", "ifb", "macvtap", "macvlan", "vxlan", "geneve", "erspan",
    "ip_vti", "xfrm", "bridge", "awdl", "llw", "vmenet", "anpi",
    "gif", "stf", "feth", "ipsec", "pktap", "ap1",
  };
  for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
    size_t n = strlen(prefixes[i]);
    if (strncmp(name, prefixes[i], n) == 0) {
      return true;
    }
  }
  return false;
}

static bool is_host_virtual_link(const MimeNetLink *l)
{
  if (l->flags & MIME_NET_IF_LOOPBACK) {
    return false;
  }
  if (is_host_virtual_name(l->name)) {
    return true;
  }
  if (l->flags & MIME_NET_IF_VIRTUAL) {
    return true;
  }
  if (l->type == MIME_NET_LINK_TUNNEL || l->type == MIME_NET_LINK_PPP ||
      l->type == MIME_NET_LINK_OTHER) {
    return true;
  }
  return false;
}

static bool has_default_route(const Config *c, uint32_t index)
{
  for (uint32_t i = 0; i < c->head.routes; i++) {
    if (c->routes[i].index == index && c->routes[i].prefix == 0) {
      return true;
    }
  }
  return false;
}

static void fill_mac_tail(
  const uint8_t seed[16], const MimeNetLink *l, uint8_t out[3])
{
  uint32_t h = 2166136261u ^ l->index;
  for (size_t i = 0; i < 16; i++) {
    h = (h ^ seed[i]) * 16777619u;
  }
  for (const char *p = l->name; *p; p++) {
    h = (h ^ (uint8_t)*p) * 16777619u;
  }
  out[0] = (uint8_t)(h & 0xFFu);
  out[1] = (uint8_t)((h >> 8) & 0xFFu);
  out[2] = (uint8_t)((h >> 16) & 0xFFu);
  if ((out[0] | out[1] | out[2]) == 0) {
    out[2] = 1;
  }
}

static bool is_zero_mac(const uint8_t mac[6])
{
  return (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) == 0;
}

static bool is_vm_oui(const uint8_t mac[6])
{
  static const uint8_t vm_ouis[][3] = {
    {0x52, 0x54, 0x00},
    {0x00, 0x05, 0x69},
    {0x00, 0x0C, 0x29},
    {0x00, 0x50, 0x56},
    {0x08, 0x00, 0x27},
    {0x00, 0x15, 0x5D},
    {0x00, 0x16, 0x3E},
  };
  for (size_t i = 0; i < sizeof(vm_ouis) / sizeof(vm_ouis[0]); i++) {
    if (memcmp(mac, vm_ouis[i], 3) == 0) {
      return true;
    }
  }
  return false;
}

static bool is_valid_perm_mac(const uint8_t mac[6])
{
  return !is_zero_mac(mac) && (mac[0] & 0x03u) == 0 && !is_vm_oui(mac);
}

static void sanitize_virtual_mac(
  const uint8_t seed[16], MimeNetLink *l, NicVendor vendor)
{
  if (l->flags & MIME_NET_IF_LOOPBACK) {
    return;
  }
  bool have_hw_perm = is_valid_perm_mac(l->perm_mac);
  if (!have_hw_perm) {
    if (l->mac_length == 6 && is_valid_perm_mac(l->mac)) {
      memcpy(l->perm_mac, l->mac, 6);
      have_hw_perm = true;
    }
    else {
      vendor_oui(vendor, seed, l->perm_mac);
      if (l->mac_length == 6 && !is_zero_mac(l->mac)) {
        memcpy(l->perm_mac + 3, l->mac + 3, 3);
      }
      else {
        fill_mac_tail(seed, l, l->perm_mac + 3);
      }
    }
  }
  if (l->mac_length != 6 || is_zero_mac(l->mac) || (l->mac[0] & 0x01u) != 0 ||
      is_vm_oui(l->mac)) {
    l->mac_length = 6;
    memcpy(l->mac, l->perm_mac, 6);
    return;
  }
  if ((l->mac[0] & 0x02u) != 0 && !have_hw_perm) {
    memcpy(l->mac, l->perm_mac, 6);
  }
}

static bool is_vpn_link_name(const char *name)
{
  static const char *const prefixes[] = {
    "tailscale", "wg", "tun", "utun", "zt", "nordlynx",
    "mullvad", "proton", "ppp", "ipsec",
  };
  for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
    size_t n = strlen(prefixes[i]);
    if (strncmp(name, prefixes[i], n) == 0) {
      return true;
    }
  }
  return false;
}

#ifndef __APPLE__
static void remap_scope(MimeNetAddr *a, uint32_t from, uint32_t to)
{
  if (a->family != WIN_AF_INET6) {
    return;
  }
  uint32_t scope = 0;
  memcpy(&scope, a->data + 22, sizeof(scope));
  if (scope == from) {
    memcpy(a->data + 22, &to, sizeof(to));
  }
}

static void migrate_linux_bridges(Config *c)
{
  for (uint32_t i = 0; i < c->head.links; i++) {
    MimeNetLink *b = &c->links[i];
    if (!is_host_virtual_link(b) || !sys_exists(b->name, "bridge")) {
      continue;
    }
    int best = -1;
    int best_score = -1;
    for (uint32_t j = 0; j < c->head.links; j++) {
      MimeNetLink *s = &c->links[j];
      if ((s->flags & MIME_NET_IF_LOOPBACK) || is_host_virtual_link(s)) {
        continue;
      }
      bool is_slave = c->link_master[j] == b->index;
      if (!is_slave) {
        char rel[96];
        snprintf(rel, sizeof(rel), "brif/%s", s->name);
        is_slave = sys_exists(b->name, rel);
      }
      if (!is_slave) {
        continue;
      }
      int score = (s->flags & MIME_NET_IF_RUNNING) ? 2
                : (s->flags & MIME_NET_IF_UP) ? 1 : 0;
      if (score > best_score) {
        best = (int)j;
        best_score = score;
      }
    }
    if (best < 0) {
      continue;
    }
    MimeNetLink *slave = &c->links[best];
    uint32_t from = b->index;
    uint32_t to = slave->index;
    for (uint32_t a = 0; a < c->head.addresses; a++) {
      if (c->addresses[a].index != from) {
        continue;
      }
      MimeNetAddr cand = c->addresses[a].addr;
      remap_scope(&cand, from, to);
      bool dup = false;
      for (uint32_t k = 0; k < c->head.addresses; k++) {
        if (c->addresses[k].index == to &&
            c->addresses[k].prefix == c->addresses[a].prefix &&
            memcmp(&c->addresses[k].addr, &cand, sizeof(cand)) == 0) {
          dup = true;
          break;
        }
      }
      if (!dup) {
        c->addresses[a].index = to;
        c->addresses[a].addr = cand;
      }
    }
    for (uint32_t r = 0; r < c->head.routes; r++) {
      if (c->routes[r].index != from) {
        continue;
      }
      c->routes[r].index = to;
      remap_scope(&c->routes[r].gateway, from, to);
    }
    bool slave_dhcp = slave->dhcp_server[0] || slave->dhcp_server[1] ||
                      slave->dhcp_server[2] || slave->dhcp_server[3];
    bool br_dhcp = b->dhcp_server[0] || b->dhcp_server[1] ||
                   b->dhcp_server[2] || b->dhcp_server[3];
    if (!slave_dhcp && br_dhcp) {
      memcpy(slave->dhcp_server, b->dhcp_server, 4);
      slave->dhcp_lease = b->dhcp_lease;
      slave->dhcp_obtained = b->dhcp_obtained;
    }
    if (c->remap_count < CONFIG_LINKS) {
      c->remaps[c->remap_count].from = from;
      c->remaps[c->remap_count].to = to;
      c->remap_count++;
    }
  }
}

static void remap_bridge_neighbors(Config *c)
{
  for (uint32_t i = 0; i < c->head.neighbors; i++) {
    for (uint32_t k = 0; k < c->remap_count; k++) {
      if (c->neighbors[i].index == c->remaps[k].from) {
        c->neighbors[i].index = c->remaps[k].to;
        remap_scope(&c->neighbors[i].addr, c->remaps[k].from, c->remaps[k].to);
        break;
      }
    }
  }
}
#endif

static void fill_dhcp_fallbacks(Config *c)
{
  uint64_t now = (uint64_t)time(nullptr);
  for (uint32_t i = 0; i < c->head.links; i++) {
    MimeNetLink *l = &c->links[i];
    if ((l->flags & MIME_NET_IF_LOOPBACK) || !(l->flags & MIME_NET_IF_UP)) {
      continue;
    }
    if (l->dhcp_server[0] || l->dhcp_server[1] || l->dhcp_server[2] ||
        l->dhcp_server[3]) {
      continue;
    }
    for (uint32_t r = 0; r < c->head.routes; r++) {
      const MimeNetRoute *rt = &c->routes[r];
      if (rt->index != l->index || rt->prefix != 0 ||
          rt->gateway.family != WIN_AF_INET) {
        continue;
      }
      const uint8_t *gw = rt->gateway.data + 2;
      if (gw[0] || gw[1] || gw[2] || gw[3]) {
        memcpy(l->dhcp_server, gw, 4);
        if (!l->dhcp_lease) {
          l->dhcp_lease = 86400;
        }
        if (!l->dhcp_obtained && now > 600) {
          l->dhcp_obtained = now - 600;
        }
        break;
      }
    }
  }
}

static uint32_t fallback_wifi_phy_mask(const char *desc)
{
  uint32_t mask = MIME_WIFI_PHY_A | MIME_WIFI_PHY_B |
                  MIME_WIFI_PHY_G | MIME_WIFI_PHY_N;
  if (!desc || !desc[0])
    return mask;
  if (contains_ci(desc, "wi-fi 7") || contains_ci(desc, "wifi 7") ||
      contains_ci(desc, "802.11be") || contains_ci(desc, "be200") ||
      contains_ci(desc, "be202")) {
    mask |= MIME_WIFI_PHY_AC | MIME_WIFI_PHY_AX | MIME_WIFI_PHY_BE;
  }
  else if (contains_ci(desc, "wi-fi 6") || contains_ci(desc, "wifi 6") ||
           contains_ci(desc, "802.11ax") || contains_ci(desc, "ax2") ||
           contains_ci(desc, "mt79") || contains_ci(desc, "8852") ||
           contains_ci(desc, "rz616") || contains_ci(desc, "fastconnect 6")) {
    mask |= MIME_WIFI_PHY_AC | MIME_WIFI_PHY_AX;
  }
  else if (contains_ci(desc, "802.11ac")) {
    mask |= MIME_WIFI_PHY_AC;
  }
  return mask;
}

static void filter_host_virtual_links(Config *c)
{
#ifndef __APPLE__
  migrate_linux_bridges(c);
#endif
  bool has_hw = false;
  for (uint32_t i = 0; i < c->head.links; i++) {
    if (!(c->links[i].flags & MIME_NET_IF_LOOPBACK) &&
        !is_host_virtual_link(&c->links[i])) {
      has_hw = true;
      NicVendor v = vendor_from_text(c->links[i].description);
      if (v != NIC_VENDOR_UNKNOWN) {
        if (c->links[i].type == MIME_NET_LINK_WIRELESS &&
            c->fallback_wireless == NIC_VENDOR_UNKNOWN) {
          c->fallback_wireless = v;
        }
        else if (c->links[i].type != MIME_NET_LINK_WIRELESS &&
                 c->fallback_wired == NIC_VENDOR_UNKNOWN) {
          c->fallback_wired = v;
        }
      }
    }
  }

  uint32_t kept = 0;
  for (uint32_t i = 0; i < c->head.links; i++) {
    MimeNetLink *l = &c->links[i];
    if (is_host_virtual_link(l)) {
      if (has_hw || !has_default_route(c, l->index)) {
        if (is_vpn_link_name(l->name)) {
          c->dropped_vpn = true;
        }
        continue;
      }
      l->flags &= ~(uint32_t)MIME_NET_IF_VIRTUAL;
      if (l->type != MIME_NET_LINK_WIRELESS) {
        l->type = MIME_NET_LINK_ETHERNET;
      }
    }
    if (!(l->flags & MIME_NET_IF_LOOPBACK)) {
      bool wireless = l->type == MIME_NET_LINK_WIRELESS;
      NicVendor fb = wireless ? c->fallback_wireless : c->fallback_wired;
      if (!l->description[0]) {
        fallback_nic_name(fb, wireless, l->description, sizeof(l->description));
      }
      if (wireless && !l->wifi_phy_mask) {
        l->wifi_phy_mask = fallback_wifi_phy_mask(l->description);
      }
      NicVendor mac_v = vendor_from_text(l->description);
      if (mac_v == NIC_VENDOR_UNKNOWN) {
        mac_v = fb;
      }
      sanitize_virtual_mac(c->head.seed, l, mac_v);
    }
    c->links[kept++] = *l;
  }
  c->head.links = kept;
  fill_dhcp_fallbacks(c);
}

static void sanitize_link_names(Config *c)
{
  uint32_t ethernet = 0;
  uint32_t wireless = 0;
  for (uint32_t i = 0; i < c->head.links; i++) {
    MimeNetLink *l = &c->links[i];
    if (l->flags & MIME_NET_IF_LOOPBACK) {
      mime_strlcpy(l->name, "Loopback", sizeof(l->name));
    }
    else if (l->type == MIME_NET_LINK_WIRELESS) {
      if (++wireless == 1) {
        mime_strlcpy(l->name, "Wi-Fi", sizeof(l->name));
      }
      else {
        snprintf(l->name, sizeof(l->name), "Wi-Fi %u", wireless);
      }
    }
    else {
      if (++ethernet == 1) {
        mime_strlcpy(l->name, "Ethernet", sizeof(l->name));
      }
      else {
        snprintf(l->name, sizeof(l->name), "Ethernet %u", ethernet);
      }
    }
  }
}

/* ------------------------------------------------------------ the hypercall. */

static pthread_mutex_t g_config_lock = PTHREAD_MUTEX_INITIALIZER;
static Config g_config;

static void populate_config(Config *c, MimeVm *vm, bool full)
{
  memset(&c->head, 0, sizeof(c->head));
  memset(c->link_master, 0, sizeof(c->link_master));
  c->remap_count = 0;
  c->dropped_vpn = false;
  const MimeBootInfo *boot = vm ? vm->boot : nullptr;
  if (boot) {
    memcpy(c->head.seed, boot->system_uuid, 16);
  }
  c->fallback_wired = detect_platform_nic_vendor(boot, false);
  c->fallback_wireless = detect_platform_nic_vendor(boot, true);

  read_links(c);
  read_addresses(c);
  read_routes(c);
  filter_host_virtual_links(c);
  if (full) {
#ifndef __APPLE__
    read_neighbors(c);
    remap_bridge_neighbors(c);
#endif
    read_resolver(c);
  }

  /* Offline keeps only the loopback link without resolver data. */
  if (mime_net_offline()) {
    uint32_t kept = 0;
    for (uint32_t i = 0; i < c->head.links; i++) {
      if (c->links[i].flags & MIME_NET_IF_LOOPBACK) {
        c->links[kept++] = c->links[i];
      }
    }
    c->head.links = kept;
    c->head.servers = 0;
    c->head.domain[0] = 0;
    c->head.search[0] = 0;
  }

  /* Drop entries whose links were filtered out or disappeared. */
  uint32_t kept = 0;
  for (uint32_t i = 0; i < c->head.addresses; i++) {
    if (find_link(c, c->addresses[i].index)) {
      c->addresses[kept++] = c->addresses[i];
    }
  }
  c->head.addresses = kept;
  kept = 0;
  for (uint32_t i = 0; i < c->head.routes; i++) {
    if (find_link(c, c->routes[i].index)) {
      c->routes[kept++] = c->routes[i];
    }
  }
  c->head.routes = kept;
  kept = 0;
  for (uint32_t i = 0; i < c->head.neighbors; i++) {
    if (find_link(c, c->neighbors[i].index)) {
      c->neighbors[kept++] = c->neighbors[i];
    }
  }
  c->head.neighbors = kept;

  sanitize_link_names(c);
}

uint64_t mime_net_interfaces(
  MimeVm *vm, uint64_t pa, uint64_t max, uint64_t *value)
{
  if (max > UINT64_MAX / sizeof(MimeNetInterface)) {
    return MIME_HC_STATUS_INVALID;
  }
  MimeNetInterface *out = max
    ? mime_vm_phys(vm, pa, max * sizeof(MimeNetInterface))
    : nullptr;
  if (max && !out) {
    return MIME_HC_STATUS_INVALID;
  }

  pthread_mutex_lock(&g_config_lock);
  Config *c = &g_config;
  populate_config(c, vm, false);

  uint64_t n = 0;
  for (uint32_t i = 0; i < c->head.addresses; i++) {
    const MimeNetAddress *a = &c->addresses[i];
    const MimeNetLink *l = find_link(c, a->index);
    if (!l) {
      continue;
    }
    if (n < max) {
      MimeNetInterface *e = &out[n];
      memset(e, 0, sizeof(*e));
      mime_strlcpy(e->name, l->name, sizeof(e->name));
      e->index = l->index;
      e->flags = l->flags;
      e->mtu = l->mtu;
      e->prefix = a->prefix;
      e->mac_length = l->mac_length;
      memcpy(e->mac, l->mac, sizeof(e->mac));
      e->addr = a->addr;
    }
    n++;
  }
  pthread_mutex_unlock(&g_config_lock);

  *value = n < max ? n : max;
  return MIME_HC_STATUS_OK;
}

uint64_t mime_net_config(MimeVm *vm, uint64_t pa, uint64_t size, uint64_t *value)
{
    if (size < sizeof(MimeNetConfig))
        return MIME_HC_STATUS_INVALID;
    uint8_t *out = mime_vm_phys(vm, pa, size);
    if (!out)
        return MIME_HC_STATUS_INVALID;
    pthread_mutex_lock(&g_config_lock);
    Config *c = &g_config;
    populate_config(c, vm, true);
    /* as many entries as fit, links first. */
    uint64_t room = size - sizeof(MimeNetConfig);
    uint32_t links = c->head.links, addresses = c->head.addresses, routes = c->head.routes,
             neighbors = c->head.neighbors;
    if (links * sizeof(MimeNetLink) > room)
        links = (uint32_t)(room / sizeof(MimeNetLink));
    room -= links * sizeof(MimeNetLink);
    if (addresses * sizeof(MimeNetAddress) > room)
        addresses = (uint32_t)(room / sizeof(MimeNetAddress));
    room -= addresses * sizeof(MimeNetAddress);
    if (routes * sizeof(MimeNetRoute) > room)
        routes = (uint32_t)(room / sizeof(MimeNetRoute));
    room -= routes * sizeof(MimeNetRoute);
    if (neighbors * sizeof(MimeNetNeighbor) > room)
        neighbors = (uint32_t)(room / sizeof(MimeNetNeighbor));
    MimeNetConfig head = c->head;
    head.links = links;
    head.addresses = addresses;
    head.routes = routes;
    head.neighbors = neighbors;
    uint8_t *p = out + sizeof(head);
    memcpy(p, c->links, links * sizeof(MimeNetLink));
    p += links * sizeof(MimeNetLink);
    memcpy(p, c->addresses, addresses * sizeof(MimeNetAddress));
    p += addresses * sizeof(MimeNetAddress);
    memcpy(p, c->routes, routes * sizeof(MimeNetRoute));
    p += routes * sizeof(MimeNetRoute);
    memcpy(p, c->neighbors, neighbors * sizeof(MimeNetNeighbor));
    p += neighbors * sizeof(MimeNetNeighbor);
    head.size = (uint32_t)(p - out);
    memcpy(out, &head, sizeof(head));
    pthread_mutex_unlock(&g_config_lock);
    *value = head.size;
    return MIME_HC_STATUS_OK;
}
