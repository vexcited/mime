#include "../vmm/vmm.h"
#include "../rom_hardware.h"
#include "../vmm/pci.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
  uint16_t domain;
  uint8_t bus;
  uint8_t devfn;
  MimeBootGpu gpu;
} GpuPciEntry;

static int gpu_entry_cmp(const void *a, const void *b)
{
  const GpuPciEntry *x = a;
  const GpuPciEntry *y = b;
  if (x->domain != y->domain)
    return (int)x->domain - (int)y->domain;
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
        domain > 0xFFFFu || bus > 255u || slot > 31u || function > 7u ||
        read_hex(name, "class") >> 16 != 0x03)
      continue;

    uint32_t vendor = (uint32_t)read_hex(name, "vendor");
    if (!vendor || vendor == 0xffff)
      continue;

    /* Count every vendor even when the boot table is full. */
    *vendors |= mime_gpu_mask(vendor);
    if (found_count >= 16u)
      continue;

    found[found_count++] = (GpuPciEntry){
      .domain = (uint16_t)domain,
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

static bool parse_address(const char *name, unsigned *domain, unsigned *bus, unsigned *devfn)
{
    unsigned slot, function;
    if (sscanf(name, "%x:%x:%x.%x", domain, bus, &slot, &function) != 4 || *domain > 0xFFFFu || *bus > 255 ||
        slot > 31 || function > 7)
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

/* Reconstruct standard PM, MSI, and PCIe caps when sysfs returns 64 bytes. */
static void synthesize_host_caps(const char *name, MimePciHostFunction *f)
{
  if (f->length >= 256 || !(f->config[0x06] & 0x10))
    return;

  uint8_t hdr = f->config[0x0E] & 0x7Fu;
  if (hdr > 1)
    return;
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

  if (!max_spd)
    max_spd = (cls == 0x03 || (cls == 0x01 && sub == 0x08)) ? 3u : 2u;
  if (!cur_spd)
    cur_spd = max_spd;
  if (!max_w)
    max_w = cls == 0x03 ? 16u : (cls == 0x01 && sub == 0x08) ? 4u : 1u;
  if (!cur_w)
    cur_w = max_w;

  f->config[0x34] = 0x40;

  /* Power Management capability at 0x40. */
  f->config[0x40] = 0x01;
  f->config[0x41] = 0x50;
  put16(f->config + 0x42, 0x0003u);
  put16(f->config + 0x44, 0x0008u);

  /* MSI 64-bit capability at 0x50. */
  f->config[0x50] = 0x05;
  f->config[0x51] = 0x70;
  put16(f->config + 0x52, 0x0080u);

  /* PCI Express v2 capability at 0x70. */
  uint16_t port_type = 0;
  if (hdr == 1)
    port_type = is_root ? 4u : 6u;
  else
    port_type = is_root ? 9u : 0u;
  f->config[0x70] = 0x10;
  f->config[0x71] = 0x00;
  put16(f->config + 0x72, (uint16_t)(0x0002u | (port_type << 4)));
  put32(f->config + 0x74, 0x00008001u);
  if (port_type != 9u) {
    uint32_t lcap = (uint32_t)max_spd | ((uint32_t)max_w << 4);
    uint16_t lsta = (uint16_t)(cur_spd | ((uint16_t)cur_w << 4));
    put32(f->config + 0x7C, lcap);
    put16(f->config + 0x82, lsta);
  }
  f->length = 256;
}

static int by_address(const void *a, const void *b)
{
    const MimePciHostFunction *x = a, *y = b;
    if (x->domain != y->domain)
        return (int)x->domain - (int)y->domain;
    return (x->bus << 8 | x->devfn) - (y->bus << 8 | y->devfn);
}

bool mime_pci_capture(MimePciCapture **out, size_t *size)
{
    DIR *dir = opendir(PCI_DEVICES);
    MimePciCapture *capture = dir ? calloc(1, sizeof(*capture)) : nullptr;
    uint32_t room = 0;
    struct dirent *e;
    while (capture && (e = readdir(dir))) {
        unsigned domain, bus, devfn;
        char path[512];
        if (!parse_address(e->d_name, &domain, &bus, &devfn))
            continue;
        /* a virtual function answers no configuration cycle, its vendor reads all ones. */
        snprintf(path, sizeof(path), PCI_DEVICES "/%s/physfn", e->d_name);
        if (access(path, F_OK) == 0)
            continue;
        if (capture->count == room) {
            room = room ? room * 2 : 32;
            MimePciCapture *grown = realloc(capture, sizeof(*capture) + room * sizeof(MimePciHostFunction));
            if (!grown) {
                free(capture);
                capture = nullptr;
                break;
            }
            capture = grown;
        }
        MimePciHostFunction *f = &capture->functions[capture->count];
        memset(f, 0, sizeof(*f));
        f->domain = (uint16_t)domain;
        f->bus = (uint8_t)bus;
        f->devfn = (uint8_t)devfn;
        f->parent = parent_of(e->d_name, domain);
        f->length = read_config(e->d_name, f->config);
        if (f->length < 64)
            continue;
        synthesize_host_caps(e->d_name, f);
        read_sizes(e->d_name, f->sizes);
        capture->count++;
    }
    if (dir)
        closedir(dir);
    if (!capture || !capture->count) {
        free(capture);
        mime_error("cannot read this machine's pci devices from " PCI_DEVICES ", so the machine does not start");
        return false;
    }
    capture->magic = MIME_PCI_MAGIC;
    qsort(capture->functions, capture->count, sizeof(MimePciHostFunction), by_address);
    *out = capture;
    *size = sizeof(*capture) + capture->count * sizeof(MimePciHostFunction);
    return true;
}
