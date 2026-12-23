#include "vmm.h"
#include "../rom.h"

#include <mime/hyperv.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef __APPLE__
#include <Hypervisor/Hypervisor.h>
#endif

#ifdef __linux__
#include <linux/kvm.h>
#include <sys/ioctl.h>
#endif

#if defined(__x86_64__)
#include <x86intrin.h>
#endif

typedef struct HvVpHeader {
  uint64_t Partition;
  uint32_t Vp;
  uint8_t Vtl;
  uint8_t Rsvd[3];
} HvVpHeader;

typedef struct HvApicHeader {
  uint64_t Partition;
  uint8_t Vtl;
  uint8_t Rsvd[7];
} HvApicHeader;

typedef struct HvVtlProtHeader {
  uint64_t Partition;
  uint32_t MapFlags;
  uint8_t TargetVtl;
  uint8_t Rsvd[3];
} HvVtlProtHeader;

typedef struct HvRefTscPage {
  uint32_t seq;
  uint32_t rsvd;
  uint64_t scale;
  int64_t offset;
} HvRefTscPage;

static uint64_t hv_hns_scale(uint64_t freq)
{
  if (freq <= 10000000ull)
    return 0;
  uint64_t rem = 10000000ull;
  uint64_t q = 0;
  for (int bit = 63; bit >= 0; bit--) {
    rem <<= 1;
    if (rem >= freq) {
      rem -= freq;
      q |= 1ull << bit;
    }
  }
  return q;
}

static uint64_t hv_mul_high(uint64_t a, uint64_t b)
{
  return (uint64_t)(((__uint128_t)a * (__uint128_t)b) >> 64);
}

static uint64_t hv_clock(const MimeVm *vm)
{
#if defined(__linux__) && defined(__x86_64__)
  bool scaled = __atomic_load_n(&vm->tsc_scaled, __ATOMIC_ACQUIRE);
  uint64_t host_hz = __atomic_load_n(&vm->host_tsc_hz, __ATOMIC_ACQUIRE);
  if (scaled && host_hz && vm->hv_boot_host_tsc) {
    uint64_t host_now = __rdtsc();
    uint64_t dtsc = host_now >= vm->hv_boot_host_tsc
                      ? host_now - vm->hv_boot_host_tsc
                      : 0ull;
    return (uint64_t)((__uint128_t)dtsc * 10000000ull / host_hz);
  }
  if (!scaled && vm->tsc_hz > 10000000ull &&
      vm->boot && vm->boot->boot_counter) {
    uint64_t scale = hv_hns_scale(vm->tsc_hz);
    uint64_t base = hv_mul_high(vm->boot->boot_counter, scale);
    uint64_t cur = hv_mul_high(__rdtsc(), scale);
    return cur >= base ? cur - base : 0ull;
  }
#endif
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  uint64_t ns = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
  uint64_t boot = vm->hv_boot_ns;
  return ns >= boot ? (ns - boot) / 100ull : 0ull;
}

/* the counters of two sockets may differ, this time never steps back. */
static uint64_t hv_now(MimeVm *vm)
{
  uint64_t now = hv_clock(vm);
  uint64_t floor = __atomic_load_n(&vm->hv_now_floor, __ATOMIC_ACQUIRE);
  while (now > floor) {
    if (__atomic_compare_exchange_n(&vm->hv_now_floor, &floor, now, true,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
      return now;
  }
  return floor;
}

static uint64_t hv_vp_runtime(MimeVcpu *vcpu)
{
  uint64_t rt_ns = __atomic_load_n(&vcpu->hv_vp_runtime_ns, __ATOMIC_RELAXED);
  uint64_t ent = __atomic_load_n(&vcpu->hv_vp_entry_ns, __ATOMIC_ACQUIRE);
  if (ent) {
    uint64_t now = mime_now_ns();
    if (now > ent)
      rt_ns += now - ent;
  }
  uint64_t ref = hv_now(vcpu->vm);
  uint64_t rt = rt_ns / 100ull;
  return rt <= ref ? rt : ref;
}

void mime_hv_init(MimeVm *vm)
{
  pthread_mutex_init(&vm->hv_lock, nullptr);
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  vm->hv_boot_ns = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
  vm->hv_cpu_mgmt_ver = 2ull;
  vm->hv_vsm_enabled_vtls = 1ull;
  vm->hv_vsm_mbec_vtls = 0ull;
  vm->hv_vsm_partition_cfg = 0ull;
  vm->hv_isolation_state = 0ull;
  vm->hv_crash_ctl = 1ull << 63;
  memset(vm->hv_crash, 0, sizeof(vm->hv_crash));
  vm->hv_reenlightenment_ctl = 0ull;
  vm->hv_tsc_emulation_ctl = 0ull;
  vm->hv_tsc_emulation_status = 0ull;
  vm->hv_tsc_invariant_ctl = 1ull;
  memset(vm->hv_stats_pages, 0, sizeof(vm->hv_stats_pages));
  memset(vm->hv_syndbg, 0, sizeof(vm->hv_syndbg));
  for (uint32_t i = 0; i < MIME_VMM_MAX_VCPUS; i++) {
    vm->vcpus[i].hv_vtl_active = 0;
    vm->vcpus[i].hv_vtl_enabled_mask = 1u;
    for (uint32_t s = 0; s < 16; s++)
      vm->vcpus[i].hv_sint[s] = 0x10000ull;
  }
}

static bool hv_vtl_protect(MimeVm *vm, uint64_t gpa, uint64_t len,
                           bool writable)
{
#ifdef __linux__
  return mime_vm_vtl_protect(vm, gpa, len, writable);
#else
  (void)vm;
  (void)gpa;
  (void)len;
  (void)writable;
  return true;
#endif
}

static bool hv_hypercall_transition(MimeVm *vm, uint64_t new_gpa,
                                    uint64_t old_gpa,
                                    bool old_vtl_protected)
{
#ifdef __linux__
  return mime_vm_hv_hypercall_transition(vm, new_gpa, old_gpa,
                                         old_vtl_protected);
#else
  (void)old_gpa;
  (void)old_vtl_protected;
  __atomic_store_n(&vm->hv_hypercall_gpa, new_gpa, __ATOMIC_RELEASE);
  __atomic_store_n(&vm->hv_hypercall_trap_active, new_gpa != 0,
                   __ATOMIC_RELEASE);
  return true;
#endif
}

static void hv_fill_hypercall_page(uint8_t *page, bool is_amd)
{
  uint8_t hc_op = is_amd ? 0xD9u : 0xC1u;
  memset(page, 0xCC, MIME_PAGE_SIZE);

  page[0] = 0x0Fu;
  page[1] = 0x01u;
  page[2] = hc_op;
  page[3] = 0xC3u;

  uint8_t *vtl_call = page + MIME_HV_VTL_CALL_OFFSET;
  vtl_call[0] = 0xB8u;
  vtl_call[1] = 0x11u;
  vtl_call[2] = 0x00u;
  vtl_call[3] = 0x00u;
  vtl_call[4] = 0x00u;
  vtl_call[5] = 0x0Fu;
  vtl_call[6] = 0x01u;
  vtl_call[7] = hc_op;
  vtl_call[8] = 0xC3u;

  uint8_t *vtl_ret = page + MIME_HV_VTL_RETURN_OFFSET;
  vtl_ret[0] = 0xB8u;
  vtl_ret[1] = 0x12u;
  vtl_ret[2] = 0x00u;
  vtl_ret[3] = 0x00u;
  vtl_ret[4] = 0x00u;
  vtl_ret[5] = 0x0Fu;
  vtl_ret[6] = 0x01u;
  vtl_ret[7] = hc_op;
  vtl_ret[8] = 0xC3u;
}

void mime_hv_destroy(MimeVm *vm)
{
  pthread_mutex_lock(&vm->hv_lock);
  if (vm->hv_hypercall_gpa)
    (void)hv_hypercall_transition(vm, 0, vm->hv_hypercall_gpa, false);
  uint8_t *shadow = vm->hv_hypercall_shadow;
  __atomic_store_n(&vm->hv_hypercall_shadow, nullptr, __ATOMIC_RELEASE);
  free(shadow);
  for (uint32_t i = 0; i < vm->hv_prot_count; i++) {
    uint64_t gpa = vm->hv_prot_ranges[i].start_pfn << 12;
    uint64_t len = vm->hv_prot_ranges[i].page_count << 12;
    hv_vtl_protect(vm, gpa, len, true);
  }
  free(vm->hv_prot_ranges);
  vm->hv_prot_ranges = nullptr;
  vm->hv_prot_count = 0;
  vm->hv_prot_cap = 0;
  pthread_mutex_unlock(&vm->hv_lock);
  pthread_mutex_destroy(&vm->hv_lock);
}

static uint16_t hv_rd16(const uint8_t *p)
{
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t hv_rd32(const uint8_t *p)
{
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static bool hv_parse_vs_fixed(const uint8_t *buf, size_t len, uint32_t *major,
                              uint32_t *minor, uint32_t *build, uint32_t *ubr)
{
  for (size_t off = 0; off + 52u <= len; off += 4u) {
    if (hv_rd32(buf + off) != 0xFEEF04BDu ||
        hv_rd32(buf + off + 4u) != 0x00010000u) {
      continue;
    }
    uint32_t ms = hv_rd32(buf + off + 8u);
    uint32_t ls = hv_rd32(buf + off + 12u);
    uint32_t b = ls >> 16;
    if (!b) {
      continue;
    }
    *major = ms >> 16;
    *minor = ms & 0xFFFFu;
    *build = b;
    *ubr = ls & 0xFFFFu;
    return true;
  }
  return false;
}

static bool hv_rva_to_file_off(const uint8_t *secs, uint16_t nsec,
                               uint32_t rva, size_t len, uint64_t *off_out)
{
  for (uint16_t i = 0; i < nsec; i++) {
    const uint8_t *s = secs + (size_t)i * 40u;
    uint32_t vsz = hv_rd32(s + 8u);
    uint32_t va = hv_rd32(s + 12u);
    uint32_t rsz = hv_rd32(s + 16u);
    uint32_t rptr = hv_rd32(s + 20u);
    uint32_t span = vsz > rsz ? vsz : rsz;
    if (rva >= va && rva - va < span &&
        (uint64_t)(rva - va) + len <= rsz) {
      *off_out = (uint64_t)rptr + (uint64_t)(rva - va);
      return true;
    }
  }
  return false;
}

static bool hv_pread_rva(int fd, const uint8_t *secs, uint16_t nsec,
                         bool mapped, const uint8_t *img, size_t img_sz,
                         uint32_t rva, void *dst, size_t len)
{
  if (mapped) {
    if (!img || (uint64_t)rva + len > img_sz) {
      return false;
    }
    memcpy(dst, img + rva, len);
    return true;
  }
  uint64_t off = 0;
  if (!hv_rva_to_file_off(secs, nsec, rva, len, &off)) {
    return false;
  }
  return pread(fd, dst, len, (off_t)off) == (ssize_t)len;
}

static bool hv_read_pe_version(int fd, const uint8_t *img, size_t img_sz,
                               bool mapped, uint32_t *major, uint32_t *minor,
                               uint32_t *build, uint32_t *ubr)
{
  uint8_t hdr[4096] = {};
  if (mapped) {
    if (!img || img_sz < 0x200u) {
      return false;
    }
    size_t copy_sz = img_sz < sizeof(hdr) ? img_sz : sizeof(hdr);
    memcpy(hdr, img, copy_sz);
  }
  else {
    ssize_t got = pread(fd, hdr, sizeof(hdr), 0);
    if (got < 0x200) {
      return false;
    }
  }
  if (hv_rd16(hdr) != 0x5A4Du) {
    return false;
  }
  uint32_t pe = hv_rd32(hdr + 0x3Cu);
  if (pe > sizeof(hdr) - 0x100u || hv_rd32(hdr + pe) != 0x00004550u) {
    return false;
  }
  uint16_t nsec = hv_rd16(hdr + pe + 6u);
  uint16_t opt_sz = hv_rd16(hdr + pe + 20u);
  uint16_t magic = hv_rd16(hdr + pe + 24u);
  uint32_t dd_off = magic == 0x20Bu ? 112u : (magic == 0x10Bu ? 96u : 0u);
  if (!dd_off || opt_sz < dd_off + 3u * 8u) {
    return false;
  }
  uint32_t num_dd = hv_rd32(hdr + pe + 24u + dd_off - 4u);
  if (num_dd <= 2u) {
    return false;
  }
  uint32_t rsrc_rva = hv_rd32(hdr + pe + 24u + dd_off + 2u * 8u);
  if (!rsrc_rva) {
    return false;
  }
  uint32_t sec_off = pe + 24u + opt_sz;
  if (!mapped && (nsec == 0u || sec_off + (uint32_t)nsec * 40u > sizeof(hdr))) {
    return false;
  }
  const uint8_t *secs = hdr + sec_off;

  uint8_t dir1[16];
  if (!hv_pread_rva(fd, secs, nsec, mapped, img, img_sz, rsrc_rva, dir1,
                    sizeof(dir1))) {
    return false;
  }
  uint16_t named1 = hv_rd16(dir1 + 12u);
  uint16_t id1 = hv_rd16(dir1 + 14u);
  uint32_t ver_off = 0;
  for (uint16_t i = 0; i < id1; i++) {
    uint8_t ent[8];
    uint32_t ent_rva = rsrc_rva + 16u + ((uint32_t)named1 + i) * 8u;
    if (!hv_pread_rva(fd, secs, nsec, mapped, img, img_sz, ent_rva, ent,
                      sizeof(ent))) {
      return false;
    }
    if (hv_rd32(ent) == 16u && (hv_rd32(ent + 4u) & 0x80000000u)) {
      ver_off = hv_rd32(ent + 4u) & 0x7FFFFFFFu;
      break;
    }
  }
  if (!ver_off) {
    return false;
  }

  uint8_t dir2[24];
  if (!hv_pread_rva(fd, secs, nsec, mapped, img, img_sz, rsrc_rva + ver_off,
                    dir2, sizeof(dir2))) {
    return false;
  }
  uint32_t cnt2 = (uint32_t)hv_rd16(dir2 + 12u) + hv_rd16(dir2 + 14u);
  uint32_t lang_dir = hv_rd32(dir2 + 20u);
  if (!cnt2 || !(lang_dir & 0x80000000u)) {
    return false;
  }

  uint8_t dir3[24];
  if (!hv_pread_rva(fd, secs, nsec, mapped, img, img_sz,
                    rsrc_rva + (lang_dir & 0x7FFFFFFFu), dir3, sizeof(dir3))) {
    return false;
  }
  uint32_t cnt3 = (uint32_t)hv_rd16(dir3 + 12u) + hv_rd16(dir3 + 14u);
  uint32_t leaf = hv_rd32(dir3 + 20u);
  if (!cnt3 || (leaf & 0x80000000u)) {
    return false;
  }

  uint8_t data_ent[16];
  if (!hv_pread_rva(fd, secs, nsec, mapped, img, img_sz, rsrc_rva + leaf,
                    data_ent, sizeof(data_ent))) {
    return false;
  }
  uint32_t data_rva = hv_rd32(data_ent);
  uint32_t data_sz = hv_rd32(data_ent + 4u);
  if (!data_rva || data_sz < 52u) {
    return false;
  }
  uint8_t vbuf[2048];
  size_t read_sz = data_sz < sizeof(vbuf) ? data_sz : sizeof(vbuf);
  if (!hv_pread_rva(fd, secs, nsec, mapped, img, img_sz, data_rva, vbuf,
                    read_sz)) {
    return false;
  }
  return hv_parse_vs_fixed(vbuf, read_sz, major, minor, build, ubr);
}

static void hv_resolve_guest_version(MimeVm *vm, uint32_t *major,
                                     uint32_t *minor, uint32_t *build,
                                     uint32_t *ubr)
{
  *major = 10u;
  *minor = 0u;
  *build = 26300u;
  *ubr = 9457u;
  if (vm && vm->boot && vm->boot->os_build) {
    *major = vm->boot->os_major ? vm->boot->os_major : 10u;
    *minor = vm->boot->os_minor;
    *build = vm->boot->os_build;
    *ubr = vm->boot->os_ubr;
    return;
  }
  uint32_t maj = 0, min = 0, bld = 0, rev = 0;
  bool found = false;
  const MimeRomEntry *entry =
    mime_rom_find("\\Windows\\System32\\ntoskrnl.exe");
  if (entry && entry->genuine) {
    int fd = mime_genuine_dup(entry->genuine - 1u, nullptr, 0);
    if (fd >= 0) {
      found = hv_read_pe_version(fd, nullptr, 0, false, &maj, &min, &bld, &rev);
      close(fd);
    }
  }
  if (!found && vm && vm->boot && vm->boot->kernel_phys &&
      vm->boot->kernel_size) {
    const uint8_t *img =
      mime_vm_phys(vm, vm->boot->kernel_phys, vm->boot->kernel_size);
    if (img) {
      found = hv_read_pe_version(-1, img, (size_t)vm->boot->kernel_size, true,
                                 &maj, &min, &bld, &rev);
    }
  }
  if (found && bld) {
    *major = maj ? maj : 10u;
    *minor = min;
    *build = bld == 26100u ? 26300u : bld;
    *ubr = rev;
    if (vm && vm->boot) {
      vm->boot->os_major = (uint16_t)*major;
      vm->boot->os_minor = (uint16_t)*minor;
      vm->boot->os_build = *build;
      vm->boot->os_ubr = *ubr;
    }
  }
}

void mime_hv_cpuid_leaf(MimeVm *vm, uint32_t leaf, uint32_t out[4])
{
  out[0] = out[1] = out[2] = out[3] = 0;
  uint32_t phys_bits = vm && vm->hv_phys_bits ? vm->hv_phys_bits : 40u;
  switch (leaf) {
  case 0x40000000u:
    out[0] = 0x4000000Bu;
    out[1] = 0x7263694Du;
    out[2] = 0x666F736Fu;
    out[3] = 0x76482074u;
    break;
  case 0x40000001u:
    out[0] = 0x31237648u;
    break;
  case 0x40000002u: {
    uint32_t major, minor, build, ubr;
    hv_resolve_guest_version(vm, &major, &minor, &build, &ubr);
    out[0] = build;
    out[1] = (major << 16) | (minor & 0xFFFFu);
    out[2] = 0u;
    out[3] = ubr & 0x00FFFFFFu;
    break;
  }
  case 0x40000003u:
    out[0] = 0x0000BFFFu;
    out[1] = 0x00039137u;
    out[2] = 0u;
#ifdef __linux__
    out[3] = 0x0084DDB8u;
#else
    out[3] = 0x00845CB8u;
#endif
    break;
  case 0x40000004u:
    out[0] = 0x00000C2Cu;
    if (vm && vm->hv_host_apicv)
      out[0] &= ~(1u << 3);
    out[1] = 0xFFFFFFFFu;
    out[2] = phys_bits & 0x7Fu;
    out[3] = 0u;
    break;
  case 0x40000005u:
    out[0] = 0x800u;
    out[1] = 0x800u;
    out[2] = 0x1000u;
    out[3] = 0u;
    break;
  case 0x40000006u: {
    uint32_t hw = (1u << 1) | (1u << 3) | (1u << 16);
    if (vm && vm->hv_host_apicv)
      hw |= (1u << 0) | (1u << 23);
    if (vm && vm->hv_host_pmu)
      hw |= (1u << 2);
    if (vm && vm->hv_host_iommu)
      hw |= (1u << 4) | (1u << 5) | (1u << 7);
    out[0] = hw;
    break;
  }
  case 0x40000007u:
    out[0] = 0x80000007u;
    out[1] = 0x0000000Fu;
    break;
  case 0x40000008u:
  case 0x40000009u:
  case 0x4000000Au:
  case 0x4000000Bu:
    break;
  default:
    break;
  }
}

static bool hv_prot_grow(MimeVm *vm, uint32_t need)
{
  if (need <= vm->hv_prot_cap)
    return true;
  uint32_t cap = vm->hv_prot_cap ? vm->hv_prot_cap * 2u : 64u;
  while (cap < need)
    cap *= 2u;
  if (cap > 65536u)
    return false;
  MimeHvProtRange *next =
      realloc(vm->hv_prot_ranges, (size_t)cap * sizeof(*next));
  if (!next)
    return false;
  vm->hv_prot_ranges = next;
  vm->hv_prot_cap = cap;
  return true;
}

static bool hv_prot_remove_locked(MimeVm *vm, uint64_t start, uint64_t end)
{
  uint32_t i = 0;
  while (i < vm->hv_prot_count) {
    MimeHvProtRange *r = &vm->hv_prot_ranges[i];
    uint64_t rs = r->start_pfn;
    uint64_t re = rs + r->page_count;
    if (re <= start) {
      i++;
      continue;
    }
    if (rs >= end)
      break;
    if (start <= rs && end >= re) {
      memmove(&vm->hv_prot_ranges[i], &vm->hv_prot_ranges[i + 1],
              (size_t)(vm->hv_prot_count - i - 1u) * sizeof(*r));
      vm->hv_prot_count--;
    }
    else if (start <= rs && end < re) {
      r->start_pfn = end;
      r->page_count = re - end;
      i++;
    }
    else if (start > rs && end >= re) {
      r->page_count = start - rs;
      i++;
    }
    else {
      if (!hv_prot_grow(vm, vm->hv_prot_count + 1u))
        return false;
      r = &vm->hv_prot_ranges[i];
      uint32_t perms = r->perms;
      r->page_count = start - rs;
      memmove(&vm->hv_prot_ranges[i + 2], &vm->hv_prot_ranges[i + 1],
              (size_t)(vm->hv_prot_count - i - 1u) * sizeof(*r));
      vm->hv_prot_ranges[i + 1] = (MimeHvProtRange){
        .start_pfn = end,
        .page_count = re - end,
        .perms = perms,
      };
      vm->hv_prot_count++;
      break;
    }
  }
  return true;
}

static bool hv_prot_insert_locked(MimeVm *vm, uint64_t start, uint64_t count,
                                  uint32_t perms)
{
  uint64_t end = start + count;
  if (!hv_prot_remove_locked(vm, start, end))
    return false;
  uint32_t pos = 0;
  while (pos < vm->hv_prot_count &&
         vm->hv_prot_ranges[pos].start_pfn < start)
    pos++;
  if (pos > 0) {
    MimeHvProtRange *prev = &vm->hv_prot_ranges[pos - 1u];
    if (prev->start_pfn + prev->page_count == start && prev->perms == perms) {
      prev->page_count += count;
      if (pos < vm->hv_prot_count &&
          vm->hv_prot_ranges[pos].start_pfn == end &&
          vm->hv_prot_ranges[pos].perms == perms) {
        prev->page_count += vm->hv_prot_ranges[pos].page_count;
        memmove(&vm->hv_prot_ranges[pos], &vm->hv_prot_ranges[pos + 1u],
                (size_t)(vm->hv_prot_count - pos - 1u) * sizeof(*prev));
        vm->hv_prot_count--;
      }
      return true;
    }
  }
  if (pos < vm->hv_prot_count &&
      vm->hv_prot_ranges[pos].start_pfn == end &&
      vm->hv_prot_ranges[pos].perms == perms) {
    vm->hv_prot_ranges[pos].start_pfn = start;
    vm->hv_prot_ranges[pos].page_count += count;
    return true;
  }
  if (!hv_prot_grow(vm, vm->hv_prot_count + 1u))
    return false;
  if (pos < vm->hv_prot_count)
    memmove(&vm->hv_prot_ranges[pos + 1u], &vm->hv_prot_ranges[pos],
            (size_t)(vm->hv_prot_count - pos) * sizeof(MimeHvProtRange));
  vm->hv_prot_ranges[pos] = (MimeHvProtRange){
    .start_pfn = start,
    .page_count = count,
    .perms = perms,
  };
  vm->hv_prot_count++;
  return true;
}

static bool hv_range_protected_locked(MimeVm *vm, uint64_t start_pfn,
                                      uint64_t end_pfn)
{
  if (start_pfn >= end_pfn)
    return false;
  uint64_t cur = start_pfn;
  uint32_t lo = 0;
  uint32_t hi = vm->hv_prot_count;
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2u;
    uint64_t re = vm->hv_prot_ranges[mid].start_pfn +
                  vm->hv_prot_ranges[mid].page_count;
    if (re <= cur)
      lo = mid + 1u;
    else
      hi = mid;
  }
  while (lo < vm->hv_prot_count && cur < end_pfn) {
    uint64_t rs = vm->hv_prot_ranges[lo].start_pfn;
    uint64_t re = rs + vm->hv_prot_ranges[lo].page_count;
    if (rs > cur)
      return false;
    cur = re;
    lo++;
  }
  return cur >= end_pfn;
}

static bool hv_vtl_call_allowed(MimeVcpu *vcpu)
{
#ifdef __linux__
  return mime_vcpu_vtl_call_allowed(vcpu);
#else
  (void)vcpu;
  return true;
#endif
}

static uint64_t hv_apply_vtl_prot_run(MimeVm *vm, uint64_t start_pfn,
                                      uint64_t count, uint32_t perms)
{
  if (!count)
    return MIME_HV_SUCCESS;
  uint64_t gpa = start_pfn << 12;
  uint64_t len = count << 12;
  if (gpa < MIME_RAM_BASE || len / MIME_PAGE_SIZE != count ||
      gpa + len < gpa || gpa + len > MIME_RAM_BASE + vm->ram_size)
    return MIME_HV_INVALID_PARAMETER;
  bool writable = (perms & MIME_HV_VTL_PERM_WRITE) != 0;
  pthread_mutex_lock(&vm->hv_lock);
  if (writable && vm->hv_hypercall_gpa) {
    uint64_t hc_pfn = vm->hv_hypercall_gpa >> 12;
    if (hc_pfn >= start_pfn && hc_pfn < start_pfn + count) {
      pthread_mutex_unlock(&vm->hv_lock);
      return MIME_HV_OPERATION_DENIED;
    }
  }
  if (writable && vm->hv_kernel_text_phys_end > vm->hv_kernel_text_phys_start) {
    uint64_t ts = vm->hv_kernel_text_phys_start >> 12;
    uint64_t te = vm->hv_kernel_text_phys_end >> 12;
    if (start_pfn < te && start_pfn + count > ts) {
      pthread_mutex_unlock(&vm->hv_lock);
      return MIME_HV_OPERATION_DENIED;
    }
  }
  bool ok = hv_vtl_protect(vm, gpa, len, writable);
  if (ok) {
    if (writable) {
      ok = hv_prot_remove_locked(vm, start_pfn, start_pfn + count);
    }
    else {
      ok = hv_prot_insert_locked(vm, start_pfn, count, perms);
      if (ok && !vm->hv_kernel_text_locked &&
          vm->hv_kernel_text_phys_end > vm->hv_kernel_text_phys_start &&
          hv_range_protected_locked(vm, vm->hv_kernel_text_phys_start >> 12,
                                    vm->hv_kernel_text_phys_end >> 12))
        __atomic_store_n(&vm->hv_kernel_text_locked, true, __ATOMIC_RELEASE);
    }
  }
  pthread_mutex_unlock(&vm->hv_lock);
  return ok ? MIME_HV_SUCCESS : MIME_HV_INSUFFICIENT_MEMORY;
}

static bool hv_is_gpa_protected_locked(MimeVm *vm, uint64_t gpa, uint64_t len)
{
  if (!len || gpa < MIME_RAM_BASE || gpa + len < gpa)
    return false;
  uint64_t start_pfn = gpa >> 12;
  uint64_t end_pfn = ((gpa + len - 1ull) >> 12) + 1ull;
  uint32_t lo = 0;
  uint32_t hi = vm->hv_prot_count;
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2u;
    uint64_t re = vm->hv_prot_ranges[mid].start_pfn +
                  vm->hv_prot_ranges[mid].page_count;
    if (re <= start_pfn)
      lo = mid + 1u;
    else
      hi = mid;
  }
  return lo < vm->hv_prot_count &&
         vm->hv_prot_ranges[lo].start_pfn < end_pfn;
}

static bool hv_gpa_protected_locked(MimeVm *vm, uint64_t gpa, uint64_t len)
{
  if (!len || gpa < MIME_RAM_BASE || gpa + len < gpa)
    return false;
  uint64_t start_pfn = gpa >> 12;
  uint64_t end_pfn = ((gpa + len - 1ull) >> 12) + 1ull;
  if (vm->hv_hypercall_gpa) {
    uint64_t hc_pfn = vm->hv_hypercall_gpa >> 12;
    if (hc_pfn >= start_pfn && hc_pfn < end_pfn)
      return true;
  }
  return hv_is_gpa_protected_locked(vm, gpa, len);
}

bool mime_hv_is_gpa_protected(MimeVm *vm, uint64_t gpa, uint64_t len)
{
  pthread_mutex_lock(&vm->hv_lock);
  bool hit = hv_gpa_protected_locked(vm, gpa, len);
  pthread_mutex_unlock(&vm->hv_lock);
  return hit;
}

static bool hv_gpa_valid(MimeVm *vm, uint64_t gpa)
{
  if (gpa & 0xFFFull)
    return false;
  uint32_t bits = vm->hv_phys_bits ? vm->hv_phys_bits : 40u;
  return bits >= 64u || (gpa >> bits) == 0;
}

static void *hv_phys_write_locked(MimeVm *vm, uint64_t gpa, uint64_t len)
{
  if (hv_gpa_protected_locked(vm, gpa, len))
    return nullptr;
#ifdef __linux__
  if (mime_vm_is_exec_trap_gpa(vm, gpa, len))
    return nullptr;
#endif
  return mime_vm_phys(vm, gpa, len);
}

static void hv_clear_ref_tsc_seq_locked(MimeVm *vm, uint64_t gpa)
{
  HvRefTscPage *page = hv_phys_write_locked(vm, gpa, MIME_PAGE_SIZE);
  if (page)
    __atomic_store_n(&page->seq, 0u, __ATOMIC_RELEASE);
}

static bool hv_write_ref_tsc_page_locked(MimeVm *vm, uint64_t gpa)
{
  HvRefTscPage *page = hv_phys_write_locked(vm, gpa, MIME_PAGE_SIZE);
  if (!page)
    return false;
  __atomic_store_n(&page->seq, 0u, __ATOMIC_RELEASE);
  __atomic_thread_fence(__ATOMIC_RELEASE);
  memset((uint8_t *)page + sizeof(page->seq), 0,
         MIME_PAGE_SIZE - sizeof(page->seq));
#if defined(__linux__) && defined(__x86_64__)
  if (!vm->tsc_hz || vm->tsc_hz <= 10000000ull)
    return true;
  uint64_t scale = hv_hns_scale(vm->tsc_hz);
  int64_t offset;
  if (vm->boot && (vm->boot->boot_counter || vm->tsc_scaled)) {
    uint64_t base = hv_mul_high(vm->boot->boot_counter, scale);
    offset = (int64_t)(0ull - base);
  }
  else {
    uint64_t tsc = __rdtsc();
    uint64_t now = hv_now(vm);
    offset = (int64_t)(now - hv_mul_high(tsc, scale));
  }
  page->rsvd = 0u;
  page->scale = scale;
  page->offset = offset;
  __atomic_store_n(&page->seq, 1u, __ATOMIC_RELEASE);
#endif
  return true;
}

static bool hv_set_guest_os_id(MimeVm *vm, uint64_t val)
{
  pthread_mutex_lock(&vm->hv_lock);
  if (!val) {
    if (vm->hv_hypercall_msr & 2ull) {
      pthread_mutex_unlock(&vm->hv_lock);
      return false;
    }
    if (vm->hv_hypercall_gpa) {
      uint64_t old_gpa = vm->hv_hypercall_gpa;
      bool old_prot = hv_is_gpa_protected_locked(vm, old_gpa, MIME_PAGE_SIZE);
      if (!hv_hypercall_transition(vm, 0, old_gpa, old_prot)) {
        pthread_mutex_unlock(&vm->hv_lock);
        return false;
      }
    }
    vm->hv_guest_os_id = 0;
    vm->hv_hypercall_msr &= ~3ull;
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  }
  vm->hv_guest_os_id = val;
  pthread_mutex_unlock(&vm->hv_lock);
  return true;
}

static int hv_syndbg_slot(uint32_t idx)
{
  switch (idx) {
  case MIME_HV_MSR_SYNDBG_OPTIONS:
    return 0;
  case MIME_HV_MSR_SYNDBG_CONTROL:
    return 1;
  case MIME_HV_MSR_SYNDBG_STATUS:
    return 2;
  case MIME_HV_MSR_SYNDBG_SEND_BUFFER:
    return 3;
  case MIME_HV_MSR_SYNDBG_RECV_BUFFER:
    return 4;
  case MIME_HV_MSR_SYNDBG_PENDING_BUFFER:
    return 5;
  default:
    return -1;
  }
}

static bool hv_patch_hypercall_page(MimeVm *vm, uint64_t val)
{
  bool enable = (val & 1ull) != 0;
  bool lock_bit = (val & 2ull) != 0;
  uint64_t gpa = val & ~0xFFFull;
  pthread_mutex_lock(&vm->hv_lock);
  if (vm->hv_hypercall_msr & 2ull) {
    pthread_mutex_unlock(&vm->hv_lock);
    return false;
  }
  if ((val & 0xFFCull) || (!enable && lock_bit) || !hv_gpa_valid(vm, gpa)) {
    pthread_mutex_unlock(&vm->hv_lock);
    return false;
  }
  if (enable) {
    if (!vm->hv_guest_os_id) {
      vm->hv_hypercall_msr = gpa;
      pthread_mutex_unlock(&vm->hv_lock);
      return true;
    }
    if (vm->hv_hypercall_gpa == gpa && (vm->hv_hypercall_msr & 1ull)) {
      if (lock_bit)
        vm->hv_hypercall_msr |= 2ull;
      pthread_mutex_unlock(&vm->hv_lock);
      return true;
    }
    uint8_t *page = hv_phys_write_locked(vm, gpa, MIME_PAGE_SIZE);
    if (!page) {
      pthread_mutex_unlock(&vm->hv_lock);
      return false;
    }
    uint8_t next_page[MIME_PAGE_SIZE];
    hv_fill_hypercall_page(next_page, vm->hv_is_amd);
    uint8_t *shadow = vm->hv_hypercall_shadow;
    if (!shadow) {
      shadow = malloc(MIME_PAGE_SIZE);
      if (!shadow) {
        pthread_mutex_unlock(&vm->hv_lock);
        return false;
      }
      memcpy(shadow, next_page, MIME_PAGE_SIZE);
      __atomic_store_n(&vm->hv_hypercall_shadow, shadow, __ATOMIC_RELEASE);
    }
    else if (memcmp(shadow, next_page, MIME_PAGE_SIZE) != 0) {
      memcpy(shadow, next_page, MIME_PAGE_SIZE);
    }
    uint8_t orig[MIME_PAGE_SIZE];
    memcpy(orig, page, MIME_PAGE_SIZE);
    memcpy(page, next_page, MIME_PAGE_SIZE);
    uint64_t old_gpa = vm->hv_hypercall_gpa;
    bool old_prot = old_gpa &&
                    hv_is_gpa_protected_locked(vm, old_gpa, MIME_PAGE_SIZE);
    if (!hv_hypercall_transition(vm, gpa, old_gpa, old_prot)) {
      memcpy(page, orig, MIME_PAGE_SIZE);
      pthread_mutex_unlock(&vm->hv_lock);
      return false;
    }
    vm->hv_hypercall_msr = gpa | 1ull | (lock_bit ? 2ull : 0ull);
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  }
  if (vm->hv_hypercall_gpa) {
    uint64_t old_gpa = vm->hv_hypercall_gpa;
    bool old_prot = hv_is_gpa_protected_locked(vm, old_gpa, MIME_PAGE_SIZE);
    if (!hv_hypercall_transition(vm, 0, old_gpa, old_prot)) {
      pthread_mutex_unlock(&vm->hv_lock);
      return false;
    }
  }
  vm->hv_hypercall_msr = gpa;
  pthread_mutex_unlock(&vm->hv_lock);
  return true;
}

static uint64_t hv_apic_frequency(const MimeVm *vm)
{
#if defined(__x86_64__)
  uint32_t regs[4] = {};
  __asm__ volatile("cpuid"
                   : "=a"(regs[0]), "=b"(regs[1]), "=c"(regs[2]),
                     "=d"(regs[3])
                   : "a"(0u), "c"(0u));
  if (regs[0] >= 0x15u) {
    uint32_t c15[4] = {};
    __asm__ volatile("cpuid"
                     : "=a"(c15[0]), "=b"(c15[1]), "=c"(c15[2]),
                       "=d"(c15[3])
                     : "a"(0x15u), "c"(0u));
    if (c15[2] >= 1000000u)
      return (uint64_t)c15[2];
    if (c15[0] && c15[1]) {
      uint64_t tsc = 0;
#ifdef __linux__
      if (vm) {
        tsc = vm->host_tsc_hz ? vm->host_tsc_hz
            : (!vm->tsc_scaled && vm->tsc_hz) ? vm->tsc_hz
            : vm->msr_cfg.nominal_mhz * 1000000ull;
      }
#else
      (void)vm;
#endif
      if (tsc) {
        uint64_t freq =
            (uint64_t)(((__uint128_t)tsc * (uint64_t)c15[0]) / c15[1]);
        if (freq >= 1000000ull && freq <= 500000000ull)
          return freq;
      }
    }
  }
#ifndef __linux__
  (void)vm;
#endif
#else
  (void)vm;
#endif
  return 100000000ull;
}

bool mime_hv_msr_read(MimeVcpu *vcpu, uint32_t idx, uint64_t *val)
{
  MimeVm *vm = vcpu->vm;
  if (!vm->hv_vbs_active)
    return false;
  *val = 0;
  switch (idx) {
  case MIME_HV_MSR_GUEST_OS_ID:
    pthread_mutex_lock(&vm->hv_lock);
    *val = vm->hv_guest_os_id;
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  case MIME_HV_MSR_HYPERCALL:
    pthread_mutex_lock(&vm->hv_lock);
    *val = vm->hv_hypercall_msr;
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  case MIME_HV_MSR_VP_INDEX:
    *val = vcpu->index;
    return true;
  case MIME_HV_MSR_RESET:
    *val = 0;
    return true;
  case MIME_HV_MSR_VP_RUNTIME:
    *val = hv_vp_runtime(vcpu);
    return true;
  case MIME_HV_MSR_TIME_REF_COUNT:
    *val = hv_now(vm);
    return true;
  case MIME_HV_MSR_REFERENCE_TSC:
    pthread_mutex_lock(&vm->hv_lock);
    *val = vm->hv_reference_tsc;
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  case MIME_HV_MSR_TSC_FREQUENCY:
#ifdef __linux__
    if (vm->tsc_hz)
      *val = vm->tsc_hz;
    else if (vm->msr_cfg.nominal_mhz)
      *val = vm->msr_cfg.nominal_mhz * 1000000ull;
    else
      *val = 2000000000ull;
#else
    *val = 0;
#endif
    return true;
  case MIME_HV_MSR_APIC_FREQUENCY:
    *val = hv_apic_frequency(vm);
    return true;
  case MIME_HV_MSR_NPIEP_CONFIG:
    *val = vcpu->hv_npiep_config;
    return true;
  case MIME_HV_MSR_ICR:
#ifdef __linux__
    if (vcpu->fd >= 0) {
      struct kvm_lapic_state lapic;
      if (ioctl(vcpu->fd, KVM_GET_LAPIC, &lapic) == 0) {
        uint32_t lo = 0, hi = 0;
        memcpy(&lo, lapic.regs + 0x300, sizeof(lo));
        memcpy(&hi, lapic.regs + 0x310, sizeof(hi));
        *val = ((uint64_t)hi << 32) | lo;
        return true;
      }
    }
#endif
    *val = vcpu->hv_icr;
    return true;
  case MIME_HV_MSR_TPR:
#ifdef __linux__
    if (vcpu->fd >= 0) {
      struct kvm_lapic_state lapic;
      if (ioctl(vcpu->fd, KVM_GET_LAPIC, &lapic) == 0) {
        uint32_t tpr = 0;
        memcpy(&tpr, lapic.regs + 0x080, sizeof(tpr));
        *val = tpr & 0xFFull;
        return true;
      }
      struct kvm_sregs sregs;
      if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) == 0) {
        *val = (sregs.cr8 & 0xFull) << 4;
        return true;
      }
    }
#endif
    *val = vcpu->hv_tpr;
    return true;
  case MIME_HV_MSR_GUEST_IDLE:
    *val = 0;
    return true;
  case MIME_HV_MSR_VP_ASSIST_PAGE:
    *val = vcpu->hv_assist_page;
    return true;
  case MIME_HV_MSR_SCONTROL:
    *val = vcpu->hv_scontrol;
    return true;
  case MIME_HV_MSR_SVERSION:
    *val = 1ull;
    return true;
  case MIME_HV_MSR_SIEFP:
    *val = vcpu->hv_siefp;
    return true;
  case MIME_HV_MSR_SIMP:
    *val = vcpu->hv_simp;
    return true;
  case MIME_HV_MSR_EOM:
    *val = 0;
    return true;
  case MIME_HV_MSR_REENLIGHTENMENT_CONTROL:
    pthread_mutex_lock(&vm->hv_lock);
    *val = vm->hv_reenlightenment_ctl;
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  case MIME_HV_MSR_TSC_EMULATION_CONTROL:
    pthread_mutex_lock(&vm->hv_lock);
    *val = vm->hv_tsc_emulation_ctl;
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  case MIME_HV_MSR_TSC_EMULATION_STATUS:
    pthread_mutex_lock(&vm->hv_lock);
    *val = vm->hv_tsc_emulation_status;
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  case MIME_HV_MSR_STIME_UNHALTED_TIMER_CONFIG:
    *val = vcpu->hv_unhalted_timer_cfg;
    return true;
  case MIME_HV_MSR_STIME_UNHALTED_TIMER_COUNT:
    *val = vcpu->hv_unhalted_timer_cnt;
    return true;
  case MIME_HV_MSR_TSC_INVARIANT_CONTROL:
    pthread_mutex_lock(&vm->hv_lock);
    *val = vm->hv_tsc_invariant_ctl;
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  default: {
    if (idx >= MIME_HV_MSR_SINT0 && idx <= MIME_HV_MSR_SINT15) {
      *val = vcpu->hv_sint[idx - MIME_HV_MSR_SINT0];
      return true;
    }
    if (idx >= MIME_HV_MSR_STIMER0_CONFIG &&
        idx <= MIME_HV_MSR_STIMER3_COUNT) {
      uint32_t off = idx - MIME_HV_MSR_STIMER0_CONFIG;
      *val = (off & 1u) ? vcpu->hv_stimer_cnt[off >> 1]
                        : vcpu->hv_stimer_cfg[off >> 1];
      return true;
    }
    if (idx >= MIME_HV_MSR_STATS_FIRST && idx <= MIME_HV_MSR_STATS_LAST) {
      pthread_mutex_lock(&vm->hv_lock);
      *val = vm->hv_stats_pages[idx - MIME_HV_MSR_STATS_FIRST];
      pthread_mutex_unlock(&vm->hv_lock);
      return true;
    }
    int sd = hv_syndbg_slot(idx);
    if (sd >= 0) {
      pthread_mutex_lock(&vm->hv_lock);
      *val = vm->hv_syndbg[sd];
      pthread_mutex_unlock(&vm->hv_lock);
      return true;
    }
    if (idx >= MIME_HV_MSR_CRASH_P0 && idx < MIME_HV_MSR_CRASH_CTL) {
      pthread_mutex_lock(&vm->hv_lock);
      *val = vm->hv_crash[idx - MIME_HV_MSR_CRASH_P0];
      pthread_mutex_unlock(&vm->hv_lock);
      return true;
    }
    if (idx == MIME_HV_MSR_CRASH_CTL) {
      pthread_mutex_lock(&vm->hv_lock);
      *val = vm->hv_crash_ctl;
      pthread_mutex_unlock(&vm->hv_lock);
      return true;
    }
    return false;
  }
  }
}

#ifdef __linux__
static bool hv_vcpu_is_x2apic(MimeVcpu *vcpu)
{
  if (vcpu->fd < 0)
    return false;
  _Alignas(struct kvm_msrs) uint8_t buf[sizeof(struct kvm_msrs) +
                                        sizeof(struct kvm_msr_entry)] = {};
  struct kvm_msrs *m = (struct kvm_msrs *)buf;
  m->nmsrs = 1;
  m->entries[0].index = 0x1Bu;
  if (ioctl(vcpu->fd, KVM_GET_MSRS, m) != 1)
    return false;
  return (m->entries[0].data & (1ull << 10)) != 0ull;
}

static void hv_send_msi(MimeVm *vm, uint32_t dest, bool logical,
                        uint32_t vector, uint32_t deliv, uint32_t lo)
{
  if (vm->vm_fd < 0)
    return;
  struct kvm_msi msi = {};
  msi.address_lo = 0xFEE00000u | ((dest & 0xFFu) << 12) |
                   (logical ? (1u << 2) : 0u) |
                   (deliv == 1u ? (1u << 3) : 0u);
  msi.address_hi = dest & 0xFFFFFF00u;
  msi.data = (vector & 0xFFu) | ((deliv & 0x7u) << 8) |
             (lo & 0x8000u) | (1u << 14);
  (void)ioctl(vm->vm_fd, KVM_SIGNAL_MSI, &msi);
}

static void hv_deliver_icr_target(MimeVm *vm, MimeVcpu *target,
                                  uint32_t vector, uint32_t deliv, uint32_t lo)
{
  if (!target || target->fd < 0)
    return;
  if (deliv == 4u) {
    (void)ioctl(target->fd, KVM_NMI);
    return;
  }
  if ((deliv == 0u || deliv == 1u) && vector >= 16u)
    hv_send_msi(vm, target->apic_id, false, vector, deliv, lo);
}

static void hv_write_icr(MimeVcpu *vcpu, uint64_t val)
{
  MimeVm *vm = vcpu->vm;
  uint32_t lo = (uint32_t)(val & 0xFFFFFFFFull) & ~(1u << 12);
  uint32_t hi = (uint32_t)(val >> 32);
  vcpu->hv_icr = ((uint64_t)hi << 32) | lo;

  if (vcpu->fd >= 0) {
    struct kvm_lapic_state lapic;
    if (ioctl(vcpu->fd, KVM_GET_LAPIC, &lapic) == 0) {
      memcpy(lapic.regs + 0x300, &lo, sizeof(lo));
      memcpy(lapic.regs + 0x310, &hi, sizeof(hi));
      (void)ioctl(vcpu->fd, KVM_SET_LAPIC, &lapic);
    }
  }

  uint32_t vector = lo & 0xFFu;
  uint32_t deliv = (lo >> 8) & 0x7u;
  bool logical = ((lo >> 11) & 1u) != 0u;
  uint32_t shorthand = (lo >> 18) & 0x3u;
  if (deliv != 0u && deliv != 1u && deliv != 4u)
    return;

  if (shorthand == 1u) {
    hv_deliver_icr_target(vm, vcpu, vector, deliv, lo);
    return;
  }
  if (shorthand == 2u || shorthand == 3u) {
    for (uint32_t i = 0; i < vm->vcpu_count; i++) {
      if (shorthand == 3u && i == vcpu->index)
        continue;
      hv_deliver_icr_target(vm, &vm->vcpus[i], vector, deliv, lo);
    }
    return;
  }

  bool x2apic = hv_vcpu_is_x2apic(vcpu);
  uint32_t dest = 0;
  bool bcast = false;
  if (x2apic && (hi & 0x00FFFFFFu) != 0u) {
    dest = hi;
    bcast = hi == 0xFFFFFFFFu;
  }
  else {
    dest = (hi >> 24) & 0xFFu;
    bcast = dest == 0xFFu;
  }

  if (logical) {
    if (deliv == 4u || vector >= 16u)
      hv_send_msi(vm, dest, true, vector, deliv, lo);
    return;
  }

  for (uint32_t i = 0; i < vm->vcpu_count; i++) {
    if (bcast || vm->vcpus[i].apic_id == dest)
      hv_deliver_icr_target(vm, &vm->vcpus[i], vector, deliv, lo);
  }
}
#endif

bool mime_hv_msr_write(MimeVcpu *vcpu, uint32_t idx, uint64_t val)
{
  MimeVm *vm = vcpu->vm;
  if (!vm->hv_vbs_active)
    return false;
  switch (idx) {
  case MIME_HV_MSR_GUEST_OS_ID:
    return hv_set_guest_os_id(vm, val);
  case MIME_HV_MSR_HYPERCALL:
    return hv_patch_hypercall_page(vm, val);
  case MIME_HV_MSR_RESET:
    if (val & ~1ull)
      return false;
    if (val & 1ull)
      mime_vm_request_stop(vm, 0);
    return true;
  case MIME_HV_MSR_REFERENCE_TSC: {
    uint64_t gpa = val & ~0xFFFull;
    if ((val & 0xFFEull) || !hv_gpa_valid(vm, gpa))
      return false;
    pthread_mutex_lock(&vm->hv_lock);
    uint64_t prev = vm->hv_reference_tsc;
    if (val & 1ull) {
      if (!hv_write_ref_tsc_page_locked(vm, gpa)) {
        pthread_mutex_unlock(&vm->hv_lock);
        return false;
      }
      if ((prev & 1ull) && (prev & ~0xFFFull) != gpa)
        hv_clear_ref_tsc_seq_locked(vm, prev & ~0xFFFull);
    }
    else if (prev & 1ull) {
      hv_clear_ref_tsc_seq_locked(vm, prev & ~0xFFFull);
    }
    vm->hv_reference_tsc = val;
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  }
  case MIME_HV_MSR_EOI:
#ifdef __linux__
    if (vcpu->fd >= 0) {
      struct kvm_lapic_state lapic;
      if (ioctl(vcpu->fd, KVM_GET_LAPIC, &lapic) == 0) {
        for (int i = 7; i >= 0; i--) {
          uint32_t isr = 0;
          memcpy(&isr, lapic.regs + 0x100 + i * 0x10, sizeof(isr));
          if (isr) {
            int bit = 31 - __builtin_clz(isr);
            isr &= ~(1u << bit);
            memcpy(lapic.regs + 0x100 + i * 0x10, &isr, sizeof(isr));
            (void)ioctl(vcpu->fd, KVM_SET_LAPIC, &lapic);
            break;
          }
        }
      }
    }
#endif
    return true;
  case MIME_HV_MSR_EOM:
    return true;
  case MIME_HV_MSR_ICR:
#ifdef __linux__
    hv_write_icr(vcpu, val);
#else
    vcpu->hv_icr = val & ~(1ull << 12);
#endif
    return true;
  case MIME_HV_MSR_TPR:
    if (val & ~0xFFull)
      return false;
    vcpu->hv_tpr = val;
#ifdef __linux__
    if (vcpu->fd >= 0) {
      struct kvm_sregs sregs;
      if (ioctl(vcpu->fd, KVM_GET_SREGS, &sregs) == 0) {
        sregs.cr8 = (val >> 4) & 0xFull;
        (void)ioctl(vcpu->fd, KVM_SET_SREGS, &sregs);
      }
      if (val & 0xFull) {
        struct kvm_lapic_state lapic;
        if (ioctl(vcpu->fd, KVM_GET_LAPIC, &lapic) == 0) {
          uint32_t tpr = (uint32_t)(val & 0xFFu);
          memcpy(lapic.regs + 0x080, &tpr, sizeof(tpr));
          (void)ioctl(vcpu->fd, KVM_SET_LAPIC, &lapic);
        }
      }
    }
#endif
    return true;
  case MIME_HV_MSR_NPIEP_CONFIG:
    if ((val & ~0x8000000Full) || (vcpu->hv_npiep_config & 0x80000000ull))
      return false;
    vcpu->hv_npiep_config = val;
    return true;
  case MIME_HV_MSR_VP_ASSIST_PAGE: {
    uint64_t gpa = val & ~0xFFFull;
    if ((val & 0xFFEull) || !hv_gpa_valid(vm, gpa))
      return false;
    if (val & 1ull) {
      pthread_mutex_lock(&vm->hv_lock);
      void *p = hv_phys_write_locked(vm, gpa, MIME_PAGE_SIZE);
      if (!p) {
        pthread_mutex_unlock(&vm->hv_lock);
        return false;
      }
      memset(p, 0, MIME_PAGE_SIZE);
      pthread_mutex_unlock(&vm->hv_lock);
    }
    vcpu->hv_assist_page = val;
    return true;
  }
  case MIME_HV_MSR_SCONTROL:
    if (val & ~1ull)
      return false;
    vcpu->hv_scontrol = val;
    return true;
  case MIME_HV_MSR_SIEFP: {
    uint64_t gpa = val & ~0xFFFull;
    if ((val & 0xFFEull) || !hv_gpa_valid(vm, gpa))
      return false;
    if (val & 1ull) {
      pthread_mutex_lock(&vm->hv_lock);
      void *p = hv_phys_write_locked(vm, gpa, MIME_PAGE_SIZE);
      if (!p) {
        pthread_mutex_unlock(&vm->hv_lock);
        return false;
      }
      memset(p, 0, MIME_PAGE_SIZE);
      pthread_mutex_unlock(&vm->hv_lock);
    }
    vcpu->hv_siefp = val;
    return true;
  }
  case MIME_HV_MSR_SIMP: {
    uint64_t gpa = val & ~0xFFFull;
    if ((val & 0xFFEull) || !hv_gpa_valid(vm, gpa))
      return false;
    if (val & 1ull) {
      pthread_mutex_lock(&vm->hv_lock);
      void *p = hv_phys_write_locked(vm, gpa, MIME_PAGE_SIZE);
      if (!p) {
        pthread_mutex_unlock(&vm->hv_lock);
        return false;
      }
      memset(p, 0, MIME_PAGE_SIZE);
      pthread_mutex_unlock(&vm->hv_lock);
    }
    vcpu->hv_simp = val;
    return true;
  }
  case MIME_HV_MSR_REENLIGHTENMENT_CONTROL:
    if (val & 0xFFFEFF00ull)
      return false;
    if ((val & (1ull << 16)) && (val >> 32) >= vm->vcpu_count)
      return false;
    pthread_mutex_lock(&vm->hv_lock);
    vm->hv_reenlightenment_ctl = val;
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  case MIME_HV_MSR_TSC_EMULATION_CONTROL:
    if (val & ~1ull)
      return false;
    pthread_mutex_lock(&vm->hv_lock);
    vm->hv_tsc_emulation_ctl = val;
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  case MIME_HV_MSR_TSC_EMULATION_STATUS:
    if (val & ~1ull)
      return false;
    pthread_mutex_lock(&vm->hv_lock);
    vm->hv_tsc_emulation_status = val;
    pthread_mutex_unlock(&vm->hv_lock);
    return true;
  case MIME_HV_MSR_STIME_UNHALTED_TIMER_CONFIG: {
    if (val & ~0x1FFull)
      return false;
    uint32_t vec = (uint32_t)(val & 0xFFu);
    if ((val & 0x100ull) && vec != 2u && vec < 16u)
      return false;
    vcpu->hv_unhalted_timer_cfg = val;
    return true;
  }
  case MIME_HV_MSR_STIME_UNHALTED_TIMER_COUNT:
    vcpu->hv_unhalted_timer_cnt = val;
    return true;
  case MIME_HV_MSR_TSC_INVARIANT_CONTROL:
    if (val & ~1ull)
      return false;
    pthread_mutex_lock(&vm->hv_lock);
    vm->hv_tsc_invariant_ctl = val;
    pthread_mutex_unlock(&vm->hv_lock);
#ifdef __linux__
    {
      alignas(struct kvm_msrs) uint8_t inv_buf[sizeof(struct kvm_msrs) +
                                               sizeof(struct kvm_msr_entry)];
      memset(inv_buf, 0, sizeof(inv_buf));
      struct kvm_msrs *inv_msr = (struct kvm_msrs *)inv_buf;
      inv_msr->nmsrs = 1;
      inv_msr->entries[0].index = MIME_HV_MSR_TSC_INVARIANT_CONTROL;
      inv_msr->entries[0].data = val;
      (void)ioctl(vcpu->fd, KVM_SET_MSRS, inv_msr);
    }
#endif
    return true;
  default: {
    if (idx >= MIME_HV_MSR_SINT0 && idx <= MIME_HV_MSR_SINT15) {
      if (val & ~0x300FFull)
        return false;
      if (!(val & 0x10000ull) && (val & 0xFFu) < 16u)
        return false;
      vcpu->hv_sint[idx - MIME_HV_MSR_SINT0] = val;
      return true;
    }
    if (idx >= MIME_HV_MSR_STIMER0_CONFIG &&
        idx <= MIME_HV_MSR_STIMER3_COUNT) {
      uint32_t off = idx - MIME_HV_MSR_STIMER0_CONFIG;
      uint32_t t = off >> 1;
      if (off & 1u) {
        vcpu->hv_stimer_cnt[t] = val;
        if (!val) {
          vcpu->hv_stimer_cfg[t] &= ~1ull;
        }
        else if (vcpu->hv_stimer_cfg[t] & 8ull) {
          uint64_t cfg = vcpu->hv_stimer_cfg[t];
          bool direct = (cfg & (1ull << 12)) != 0ull;
          uint32_t vec = (uint32_t)((cfg >> 4) & 0xFFu);
          if ((direct && vec >= 16u) ||
              (!direct && ((cfg >> 16) & 0xFu) != 0ull))
            vcpu->hv_stimer_cfg[t] |= 1ull;
        }
      }
      else {
        if (val & ~0xF1FFFull)
          return false;
        bool direct = (val & (1ull << 12)) != 0ull;
        if (direct) {
          uint32_t vec = (uint32_t)((val >> 4) & 0xFFu);
          if ((val & 1ull) && vec < 16u)
            return false;
        }
        else {
          if (val & 0xFF0ull)
            return false;
          if (((val >> 16) & 0xFu) == 0ull)
            val &= ~1ull;
        }
        vcpu->hv_stimer_cfg[t] = val;
      }
      return true;
    }
    if (idx >= MIME_HV_MSR_STATS_FIRST && idx <= MIME_HV_MSR_STATS_LAST) {
      uint64_t gpa = val & ~0xFFFull;
      if ((val & 0xFFEull) || !hv_gpa_valid(vm, gpa))
        return false;
      pthread_mutex_lock(&vm->hv_lock);
      vm->hv_stats_pages[idx - MIME_HV_MSR_STATS_FIRST] = val;
      pthread_mutex_unlock(&vm->hv_lock);
      return true;
    }
    int sd = hv_syndbg_slot(idx);
    if (sd >= 0) {
      pthread_mutex_lock(&vm->hv_lock);
      vm->hv_syndbg[sd] = sd == 0 ? 0ull : val;
      pthread_mutex_unlock(&vm->hv_lock);
      return true;
    }
    if (idx >= MIME_HV_MSR_CRASH_P0 && idx < MIME_HV_MSR_CRASH_CTL) {
      pthread_mutex_lock(&vm->hv_lock);
      vm->hv_crash[idx - MIME_HV_MSR_CRASH_P0] = val;
      pthread_mutex_unlock(&vm->hv_lock);
      return true;
    }
    if (idx == MIME_HV_MSR_CRASH_CTL) {
      if (val & ~(0xFull << 60))
        return false;
      pthread_mutex_lock(&vm->hv_lock);
      vm->hv_crash_ctl = (val & (0xFull << 60)) | (1ull << 63);
      pthread_mutex_unlock(&vm->hv_lock);
      return true;
    }
    return false;
  }
  }
}

static bool hv_mem(MimeVcpu *vcpu, uint64_t gpa, uint64_t len, void **at)
{
  *at = nullptr;
  if (!len)
    return true;
  if ((gpa & 7ull) || (gpa & (MIME_PAGE_SIZE - 1ull)) + len > MIME_PAGE_SIZE)
    return false;
  *at = mime_vm_phys(vcpu->vm, gpa, len);
  return *at != nullptr;
}

static uint64_t hv_mem_write(MimeVcpu *vcpu, uint64_t gpa, uint64_t len,
                             void **at)
{
  *at = nullptr;
  if (!len)
    return MIME_HV_SUCCESS;
  if ((gpa & 7ull) || (gpa & (MIME_PAGE_SIZE - 1ull)) + len > MIME_PAGE_SIZE)
    return MIME_HV_INVALID_ALIGNMENT;
  *at = mime_vm_phys_write(vcpu->vm, gpa, len);
  if (*at)
    return MIME_HV_SUCCESS;
  return mime_hv_is_gpa_protected(vcpu->vm, gpa, len)
             ? MIME_HV_ACCESS_DENIED
             : MIME_HV_INVALID_ALIGNMENT;
}

static bool hv_partition_valid(uint64_t partition)
{
  return partition == MIME_HV_PARTITION_SELF ||
         partition == MIME_HV_PARTITION_ROOT || partition == 1ull;
}

static uint64_t hv_vp(MimeVm *vm, uint64_t partition, uint32_t vp,
                      uint8_t vtl, MimeVcpu **target)
{
  if (!hv_partition_valid(partition))
    return MIME_HV_INVALID_PARTITION_ID;
  if (vp == 0xFFFFFFFEu)
    vp = 0;
  if (vp >= vm->vcpu_count)
    return MIME_HV_INVALID_VP_INDEX;
  if (vtl > MIME_HV_VTL_1)
    return MIME_HV_INVALID_PARAMETER;
  *target = &vm->vcpus[vp];
  return MIME_HV_SUCCESS;
}

static uint64_t hv_leaf(MimeVm *vm, unsigned name, uint64_t value[2])
{
  static const struct {
    unsigned Name;
    uint32_t Leaf;
  } aliases[] = {
    {MIME_HV_REG_HYPERVISOR_VERSION, 0x40000002u},
    {MIME_HV_REG_PRIVILEGES_AND_FEATURES, 0x40000003u},
    {MIME_HV_REG_FEATURES, 0x40000004u},
    {MIME_HV_REG_IMPLEMENTATION_LIMITS, 0x40000005u},
    {MIME_HV_REG_HARDWARE_FEATURES, 0x40000006u},
    {MIME_HV_REG_CPU_MANAGEMENT_FEATURES, 0x40000007u},
    {MIME_HV_REG_SVM_FEATURES, 0x40000008u},
  };
  for (unsigned i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++) {
    if (aliases[i].Name != name)
      continue;
    uint32_t leaf[4];
    mime_hv_cpuid_leaf(vm, aliases[i].Leaf, leaf);
    value[0] = (uint64_t)leaf[0] | ((uint64_t)leaf[1] << 32);
    value[1] = (uint64_t)leaf[2] | ((uint64_t)leaf[3] << 32);
    return MIME_HV_SUCCESS;
  }
  return MIME_HV_INVALID_REGISTER_VALUE;
}

static uint64_t hv_get_register(MimeVcpu *vcpu, unsigned name,
                                uint64_t value[2])
{
  MimeVm *vm = vcpu->vm;
  value[0] = value[1] = 0;
  switch (name) {
  case MIME_HV_REG_GUEST_OS_ID:
    pthread_mutex_lock(&vm->hv_lock);
    value[0] = vm->hv_guest_os_id ? vm->hv_guest_os_id : MIME_HV_WINDOWS_OS_ID;
    pthread_mutex_unlock(&vm->hv_lock);
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_VP_INDEX:
    value[0] = vcpu->index;
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_VP_RUNTIME:
    value[0] = hv_vp_runtime(vcpu);
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_TIME_REF_COUNT:
    value[0] = hv_now(vm);
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_CPU_MANAGEMENT_VERSION:
    pthread_mutex_lock(&vm->hv_lock);
    value[0] = vm->hv_cpu_mgmt_ver ? vm->hv_cpu_mgmt_ver : 2ull;
    pthread_mutex_unlock(&vm->hv_lock);
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_VP_ASSIST_PAGE:
    value[0] = vcpu->hv_assist_page;
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_ROOT_VP_ASSIST_PAGE:
    value[0] = vcpu->hv_root_assist_page;
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_REFERENCE_TSC:
    pthread_mutex_lock(&vm->hv_lock);
    value[0] = vm->hv_reference_tsc;
    pthread_mutex_unlock(&vm->hv_lock);
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_VSM_CAPABILITIES:
    value[0] = 0x0000000000020007ull;
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_VSM_CODE_PAGE_OFFSETS:
    value[0] = MIME_HV_VTL_CODE_PAGE_OFFSETS;
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_VSM_VP_STATUS: {
    uint64_t mbec = (vcpu->hv_vtl_enabled_mask & 2u) ? 2ull : 0ull;
    value[0] = ((uint64_t)vcpu->hv_vtl_active & 0xFull) | (mbec << 4) |
               ((uint64_t)vcpu->hv_vtl_enabled_mask << 8);
    return MIME_HV_SUCCESS;
  }
  case MIME_HV_REG_VSM_PARTITION_STATUS: {
    pthread_mutex_lock(&vm->hv_lock);
    uint64_t vtls = vm->hv_vsm_enabled_vtls ? vm->hv_vsm_enabled_vtls : 1ull;
    uint64_t mbec = vm->hv_vsm_mbec_vtls & 0xFFFFull;
    pthread_mutex_unlock(&vm->hv_lock);
    uint64_t max_vtl = vm->hv_vbs_active ? 1ull : 0ull;
    value[0] = (vtls & 0xFFFFull) | (max_vtl << 16) | (mbec << 20);
    return MIME_HV_SUCCESS;
  }
  case MIME_HV_REG_VSM_VINA:
    value[0] = vcpu->hv_vsm_vina;
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_VSM_PARTITION_CONFIG:
    pthread_mutex_lock(&vm->hv_lock);
    value[0] = vm->hv_vsm_partition_cfg;
    pthread_mutex_unlock(&vm->hv_lock);
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_VSM_VP_SECURE_CONFIG_VTL0:
    value[0] = vcpu->hv_vsm_vp_secure_cfg_vtl0;
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_GUEST_CRASH_CTL:
    pthread_mutex_lock(&vm->hv_lock);
    value[0] = vm->hv_crash_ctl;
    pthread_mutex_unlock(&vm->hv_lock);
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_GUEST_CRASH_P0:
  case MIME_HV_REG_GUEST_CRASH_P1:
  case MIME_HV_REG_GUEST_CRASH_P2:
  case MIME_HV_REG_GUEST_CRASH_P3:
  case MIME_HV_REG_GUEST_CRASH_P4:
    pthread_mutex_lock(&vm->hv_lock);
    value[0] = vm->hv_crash[name - MIME_HV_REG_GUEST_CRASH_P0];
    pthread_mutex_unlock(&vm->hv_lock);
    return MIME_HV_SUCCESS;
  default:
    return hv_leaf(vm, name, value);
  }
}

static uint64_t hv_set_register(MimeVcpu *vcpu, unsigned name,
                                const uint64_t value[2])
{
  MimeVm *vm = vcpu->vm;
  switch (name) {
  case MIME_HV_REG_GUEST_OS_ID:
    return hv_set_guest_os_id(vm, value[0])
               ? MIME_HV_SUCCESS
               : MIME_HV_OPERATION_DENIED;
  case MIME_HV_REG_CPU_MANAGEMENT_VERSION:
    pthread_mutex_lock(&vm->hv_lock);
    if (value[0] == 1ull)
      vm->hv_cpu_mgmt_ver = 0x4000000000000001ull;
    else
      vm->hv_cpu_mgmt_ver = value[0];
    pthread_mutex_unlock(&vm->hv_lock);
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_VP_ASSIST_PAGE: {
    uint64_t gpa = value[0] & ~0xFFFull;
    if ((value[0] & 0xFFEull) || !hv_gpa_valid(vm, gpa))
      return MIME_HV_INVALID_REGISTER_VALUE;
    if (value[0] & 1ull) {
      pthread_mutex_lock(&vm->hv_lock);
      void *p = hv_phys_write_locked(vm, gpa, MIME_PAGE_SIZE);
      if (!p) {
        pthread_mutex_unlock(&vm->hv_lock);
        return MIME_HV_ACCESS_DENIED;
      }
      memset(p, 0, MIME_PAGE_SIZE);
      pthread_mutex_unlock(&vm->hv_lock);
    }
    vcpu->hv_assist_page = value[0];
    return MIME_HV_SUCCESS;
  }
  case MIME_HV_REG_ROOT_VP_ASSIST_PAGE:
    vcpu->hv_root_assist_page = value[0];
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_REFERENCE_TSC: {
    uint64_t gpa = value[0] & ~0xFFFull;
    if ((value[0] & 0xFFEull) || !hv_gpa_valid(vm, gpa))
      return MIME_HV_INVALID_REGISTER_VALUE;
    pthread_mutex_lock(&vm->hv_lock);
    uint64_t prev = vm->hv_reference_tsc;
    if (value[0] & 1ull) {
      if (!hv_write_ref_tsc_page_locked(vm, gpa)) {
        pthread_mutex_unlock(&vm->hv_lock);
        return MIME_HV_ACCESS_DENIED;
      }
      if ((prev & 1ull) && (prev & ~0xFFFull) != gpa)
        hv_clear_ref_tsc_seq_locked(vm, prev & ~0xFFFull);
    }
    else if (prev & 1ull) {
      hv_clear_ref_tsc_seq_locked(vm, prev & ~0xFFFull);
    }
    vm->hv_reference_tsc = value[0];
    pthread_mutex_unlock(&vm->hv_lock);
    return MIME_HV_SUCCESS;
  }
  case MIME_HV_REG_VSM_VINA:
    vcpu->hv_vsm_vina = value[0];
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_VSM_PARTITION_CONFIG:
    pthread_mutex_lock(&vm->hv_lock);
    vm->hv_vsm_partition_cfg = value[0];
    pthread_mutex_unlock(&vm->hv_lock);
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_VSM_VP_SECURE_CONFIG_VTL0:
    vcpu->hv_vsm_vp_secure_cfg_vtl0 = value[0];
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_GUEST_CRASH_CTL:
    if (value[0] & ~(0xFull << 60))
      return MIME_HV_INVALID_REGISTER_VALUE;
    pthread_mutex_lock(&vm->hv_lock);
    vm->hv_crash_ctl = (value[0] & (0xFull << 60)) | (1ull << 63);
    pthread_mutex_unlock(&vm->hv_lock);
    return MIME_HV_SUCCESS;
  case MIME_HV_REG_GUEST_CRASH_P0:
  case MIME_HV_REG_GUEST_CRASH_P1:
  case MIME_HV_REG_GUEST_CRASH_P2:
  case MIME_HV_REG_GUEST_CRASH_P3:
  case MIME_HV_REG_GUEST_CRASH_P4:
    pthread_mutex_lock(&vm->hv_lock);
    vm->hv_crash[name - MIME_HV_REG_GUEST_CRASH_P0] = value[0];
    pthread_mutex_unlock(&vm->hv_lock);
    return MIME_HV_SUCCESS;
  default:
    return MIME_HV_INVALID_REGISTER_VALUE;
  }
}

static bool hv_early(unsigned name)
{
  switch (name) {
  case MIME_HV_REG_GUEST_OS_ID:
  case MIME_HV_REG_HYPERVISOR_VERSION:
  case MIME_HV_REG_PRIVILEGES_AND_FEATURES:
  case MIME_HV_REG_FEATURES:
  case MIME_HV_REG_IMPLEMENTATION_LIMITS:
  case MIME_HV_REG_HARDWARE_FEATURES:
  case MIME_HV_REG_CPU_MANAGEMENT_FEATURES:
  case MIME_HV_REG_SVM_FEATURES:
  case MIME_HV_REG_TIME_REF_COUNT:
  case MIME_HV_REG_GUEST_CRASH_P0:
  case MIME_HV_REG_GUEST_CRASH_P1:
  case MIME_HV_REG_GUEST_CRASH_P2:
  case MIME_HV_REG_GUEST_CRASH_P3:
  case MIME_HV_REG_GUEST_CRASH_P4:
  case MIME_HV_REG_GUEST_CRASH_CTL:
    return true;
  default:
    return false;
  }
}

static bool hv_identified(MimeVm *vm)
{
  pthread_mutex_lock(&vm->hv_lock);
  bool ok = vm->hv_guest_os_id != 0;
  pthread_mutex_unlock(&vm->hv_lock);
  return ok;
}

static uint64_t hv_property(MimeVm *vm, unsigned property, uint64_t *value)
{
  switch (property) {
  case MIME_HV_PROPERTY_PRIVILEGE_FLAGS: {
    uint32_t leaf[4];
    mime_hv_cpuid_leaf(vm, 0x40000003u, leaf);
    *value = (uint64_t)leaf[0] | ((uint64_t)leaf[1] << 32);
    return MIME_HV_SUCCESS;
  }
  case MIME_HV_PROPERTY_SYNTHETIC_PROC_FEATURES:
    *value = 0;
    return MIME_HV_SUCCESS;
  case MIME_HV_PROPERTY_REFERENCE_TIME:
    *value = hv_now(vm);
    return MIME_HV_SUCCESS;
  case MIME_HV_PROPERTY_ISOLATION_STATE:
    *value = vm->hv_isolation_state;
    return MIME_HV_SUCCESS;
  case MIME_HV_PROPERTY_PHYSICAL_ADDRESS_BITS:
  case MIME_HV_PROPERTY_ADDRESS_WIDTH:
    *value = vm->hv_phys_bits ? vm->hv_phys_bits : 40u;
    return MIME_HV_SUCCESS;
  case MIME_HV_PROPERTY_PROCESSOR_VENDOR: {
    uint64_t vendor = 0;
    bool found = false;
#ifdef __linux__
    if (vm->msr_cfg.vendor == MIME_CPU_VENDOR_AMD) {
      vendor = 0ull;
      found = true;
    }
    else if (vm->msr_cfg.vendor == MIME_CPU_VENDOR_INTEL) {
      vendor = 1ull;
      found = true;
    }
    else if (vm->msr_cfg.vendor == MIME_CPU_VENDOR_HYGON) {
      vendor = 2ull;
      found = true;
    }
#endif
#if defined(__x86_64__)
    if (!found) {
      uint32_t regs[4] = {};
      __asm__ volatile("cpuid"
                       : "=a"(regs[0]), "=b"(regs[1]), "=c"(regs[2]),
                         "=d"(regs[3])
                       : "a"(0u), "c"(0u));
      char cpu_vendor[13] = {};
      memcpy(cpu_vendor + 0, &regs[1], 4);
      memcpy(cpu_vendor + 4, &regs[3], 4);
      memcpy(cpu_vendor + 8, &regs[2], 4);
      if (strcmp(cpu_vendor, "AuthenticAMD") == 0) {
        vendor = 0ull;
        found = true;
      }
      else if (strcmp(cpu_vendor, "GenuineIntel") == 0) {
        vendor = 1ull;
        found = true;
      }
      else if (strcmp(cpu_vendor, "HygonGenuine") == 0) {
        vendor = 2ull;
        found = true;
      }
    }
#endif
    (void)found;
    *value = vendor;
    return MIME_HV_SUCCESS;
  }
  case MIME_HV_PROPERTY_COMPATIBILITY_VERSION:
    *value = 0;
    return MIME_HV_SUCCESS;
  case MIME_HV_PROPERTY_GUEST_OS_ID:
    pthread_mutex_lock(&vm->hv_lock);
    *value = vm->hv_guest_os_id ? vm->hv_guest_os_id : MIME_HV_WINDOWS_OS_ID;
    pthread_mutex_unlock(&vm->hv_lock);
    return MIME_HV_SUCCESS;
  default:
    return MIME_HV_UNKNOWN_PROPERTY;
  }
}

static uint64_t hv_set_property(MimeVm *vm, unsigned property, uint64_t value)
{
  switch (property) {
  case MIME_HV_PROPERTY_GUEST_OS_ID:
    return hv_set_guest_os_id(vm, value)
               ? MIME_HV_SUCCESS
               : MIME_HV_OPERATION_DENIED;
  case MIME_HV_PROPERTY_PRIVILEGE_FLAGS:
  case MIME_HV_PROPERTY_REFERENCE_TIME:
    return MIME_HV_SUCCESS;
  default:
    return MIME_HV_UNKNOWN_PROPERTY;
  }
}

static uint64_t hv_translate(MimeVcpu *vcpu, uint64_t va, uint64_t result[2])
{
  result[0] = 1;
  result[1] = 0;
#ifdef __APPLE__
  uint64_t ttbr = va < MIME_USER_ADDRESS_LIMIT
                      ? mime_vcpu_sysreg(vcpu, HV_SYS_REG_TTBR0_EL1)
                      : mime_vcpu_sysreg(vcpu, HV_SYS_REG_TTBR1_EL1);
  uint64_t table = ttbr & 0x0000FFFFFFFFF000ull;
  for (int level = 0; level < 4; level++) {
    int shift = 39 - 9 * level;
    uint64_t *entry =
        mime_vm_phys(vcpu->vm, table + ((va >> shift) & 0x1FFull) * 8ull, 8);
    if (!entry || !(*entry & 1ull))
      return MIME_HV_SUCCESS;
    if (level == 3 || !(*entry & 2ull)) {
      uint64_t mask = (1ull << shift) - 1ull;
      uint64_t pa = (*entry & 0x0000FFFFFFFFF000ull & ~mask) | (va & mask);
      result[0] = 0;
      result[1] = pa >> 12;
      return MIME_HV_SUCCESS;
    }
    table = *entry & 0x0000FFFFFFFFF000ull;
  }
#elif defined(__linux__) && defined(__x86_64__)
  uint64_t cr3 = 0;
  if (!mime_vcpu_get_cr3(vcpu, &cr3))
    return MIME_HV_SUCCESS;
  uint64_t table = cr3 & 0x000FFFFFFFFFF000ull;
  for (int level = 0; level < 4; level++) {
    int shift = 39 - 9 * level;
    uint64_t *entry =
        mime_vm_phys(vcpu->vm, table + ((va >> shift) & 0x1FFull) * 8ull, 8);
    if (!entry || !(*entry & 1ull))
      return MIME_HV_SUCCESS;
    if (level == 3 || ((level == 1 || level == 2) && (*entry & (1ull << 7)))) {
      uint64_t mask = (1ull << shift) - 1ull;
      uint64_t pa = (*entry & 0x000FFFFFFFFFF000ull & ~mask) | (va & mask);
      result[0] = 0;
      result[1] = pa >> 12;
      return MIME_HV_SUCCESS;
    }
    table = *entry & 0x000FFFFFFFFFF000ull;
  }
#endif
  return MIME_HV_SUCCESS;
}

static bool hv_rep(unsigned call)
{
  switch (call) {
  case MIME_HV_CALL_FLUSH_VIRTUAL_ADDRESS_LIST:
  case MIME_HV_CALL_FLUSH_VIRTUAL_ADDRESS_LIST_EX:
  case MIME_HV_CALL_MODIFY_VTL_PROTECTION_MASK:
  case MIME_HV_CALL_GET_VP_REGISTERS:
  case MIME_HV_CALL_SET_VP_REGISTERS:
  case MIME_HV_CALL_GET_VP_INDEX_FROM_APIC_ID:
  case MIME_HV_CALL_FLUSH_GPA_LIST:
  case MIME_HV_CALL_MAP_DEVICE_GPA_PAGES:
  case MIME_HV_CALL_UNMAP_DEVICE_GPA_PAGES:
    return true;
  default:
    return false;
  }
}

static uint64_t hv_dispatch_common(MimeVcpu *vcpu, uint64_t input,
                                   uint64_t in_gpa, uint64_t out_gpa,
                                   uint8_t *fast_buf, bool *fast_out,
                                   bool is_x64)
{
  MimeVm *vm = vcpu->vm;
  unsigned call = (unsigned)(input & 0xFFFFu);
  uint32_t count = (uint32_t)MIME_HV_REP_COUNT(input);
  uint32_t start = (uint32_t)MIME_HV_REP_START(input);
  bool fast = (input & MIME_HV_FAST) != 0;
  uint64_t result = MIME_HV_INVALID_HYPERCALL_INPUT;
  void *in = nullptr;
  void *out = nullptr;

  if ((input & 0x7C000000ull) || (input & 0x0000F00000000000ull) ||
      (input & 0xF000000000000000ull))
    return result;
  if (hv_rep(call) ? count <= start : (count || start))
    return result;

  switch (call) {
  case MIME_HV_CALL_GET_VP_REGISTERS: {
    if (count == 0)
      break;
    HvVpHeader header;
    const uint8_t *names_ptr = nullptr;
    uint8_t *out_ptr = nullptr;
    uint32_t name_stride = is_x64 ? 4u : 16u;
    if (fast) {
      if (!fast_buf)
        break;
      uint32_t in_sz = (uint32_t)sizeof(HvVpHeader) + count * 4u;
      uint32_t out_off = (in_sz + 15u) & ~15u;
      if (out_off + count * 16u > 112u)
        break;
      memcpy(&header, fast_buf, sizeof(header));
      names_ptr = fast_buf + sizeof(header);
      out_ptr = fast_buf + out_off;
      name_stride = 4u;
    }
    else {
      uint64_t size = sizeof(HvVpHeader) + (uint64_t)count * name_stride;
      if (!hv_mem(vcpu, in_gpa, size, &in)) {
        result = MIME_HV_INVALID_ALIGNMENT;
        break;
      }
      result = hv_mem_write(vcpu, out_gpa, (uint64_t)count * 16u, &out);
      if (result)
        break;
      memcpy(&header, in, sizeof(header));
      names_ptr = (const uint8_t *)in + sizeof(header);
      out_ptr = (uint8_t *)out;
    }
    MimeVcpu *target = nullptr;
    result = hv_vp(vm, header.Partition, header.Vp, header.Vtl, &target);
    if (result)
      break;
    uint32_t done = 0;
    for (uint32_t i = start; i < count; i++) {
      uint32_t name = 0;
      memcpy(&name, names_ptr + (uint64_t)i * name_stride, sizeof(name));
      if (!hv_identified(vm) && (vcpu->index != 0 || !hv_early(name))) {
        result = MIME_HV_ACCESS_DENIED;
        break;
      }
      uint64_t value[2];
      result = hv_get_register(target, name, value);
      done = i + 1u;
      if (result)
        break;
      uint32_t out_idx = fast ? (i - start) : i;
      memcpy(out_ptr + (uint64_t)out_idx * 16u, value, sizeof(value));
    }
    if (MIME_HV_STATUS(result) == MIME_HV_SUCCESS) {
      if (fast && fast_out)
        *fast_out = true;
      result = MIME_HV_RESULT(0, count);
    }
    else {
      result = MIME_HV_RESULT(MIME_HV_STATUS(result), done);
    }
    break;
  }
  case MIME_HV_CALL_SET_VP_REGISTERS: {
    if (count == 0)
      break;
    HvVpHeader header;
    const uint8_t *elems = nullptr;
    if (fast) {
      if (!fast_buf || sizeof(HvVpHeader) + (uint64_t)count * 32u > 112u)
        break;
      memcpy(&header, fast_buf, sizeof(header));
      elems = fast_buf + sizeof(header);
    }
    else {
      uint64_t size = sizeof(HvVpHeader) + (uint64_t)count * 32u;
      if (!hv_mem(vcpu, in_gpa, size, &in)) {
        result = MIME_HV_INVALID_ALIGNMENT;
        break;
      }
      memcpy(&header, in, sizeof(header));
      elems = (const uint8_t *)in + sizeof(header);
    }
    MimeVcpu *target = nullptr;
    result = hv_vp(vm, header.Partition, header.Vp, header.Vtl, &target);
    if (result)
      break;
    uint32_t done = 0;
    for (uint32_t i = start; i < count; i++) {
      const uint8_t *el = elems + (uint64_t)i * 32u;
      uint32_t name = 0;
      uint64_t val[2];
      memcpy(&name, el, sizeof(name));
      memcpy(val, el + 16, sizeof(val));
      if (!hv_identified(vm) && (vcpu->index != 0 || !hv_early(name))) {
        result = MIME_HV_ACCESS_DENIED;
        break;
      }
      result = hv_set_register(target, name, val);
      done = i + 1u;
      if (result)
        break;
    }
    if (MIME_HV_STATUS(result) == MIME_HV_SUCCESS)
      result = MIME_HV_RESULT(0, count);
    else
      result = MIME_HV_RESULT(MIME_HV_STATUS(result), done);
    break;
  }
  case MIME_HV_CALL_MODIFY_VTL_PROTECTION_MASK: {
    if (fast || count == 0)
      break;
    uint64_t size = sizeof(HvVtlProtHeader) + (uint64_t)count * 8u;
    if (!hv_mem(vcpu, in_gpa, size, &in)) {
      result = MIME_HV_INVALID_ALIGNMENT;
      break;
    }
    if (!hv_identified(vm) || vcpu->hv_vtl_active != MIME_HV_VTL_1) {
      result = MIME_HV_ACCESS_DENIED;
      break;
    }
    HvVtlProtHeader *hdr = in;
    if (!hv_partition_valid(hdr->Partition) ||
        hdr->TargetVtl > MIME_HV_VTL_1) {
      result = MIME_HV_INVALID_PARAMETER;
      break;
    }
    const uint64_t *pfns =
        (const uint64_t *)((const uint8_t *)in + sizeof(*hdr));
    uint32_t i = start;
    result = MIME_HV_SUCCESS;
    while (i < count) {
      uint64_t run_start = pfns[i];
      uint64_t run_len = 1u;
      while (i + run_len < count && pfns[i + run_len] == run_start + run_len)
        run_len++;
      uint64_t st = hv_apply_vtl_prot_run(vm, run_start, run_len,
                                          hdr->MapFlags);
      if (st != MIME_HV_SUCCESS) {
        result = MIME_HV_RESULT(st, i);
        break;
      }
      i += (uint32_t)run_len;
    }
    if (MIME_HV_STATUS(result) == MIME_HV_SUCCESS)
      result = MIME_HV_RESULT(0, count);
    break;
  }
  case MIME_HV_CALL_ENABLE_PARTITION_VTL: {
    uint64_t part = MIME_HV_PARTITION_SELF;
    uint8_t target_vtl = MIME_HV_VTL_1;
    if (!fast) {
      if (!hv_mem(vcpu, in_gpa, 16, &in)) {
        result = MIME_HV_INVALID_ALIGNMENT;
        break;
      }
      memcpy(&part, in, sizeof(part));
      target_vtl = ((const uint8_t *)in)[8];
    }
    else if (fast_buf) {
      memcpy(&part, fast_buf, sizeof(part));
      target_vtl = fast_buf[8];
    }
    if (!hv_partition_valid(part) || target_vtl > MIME_HV_VTL_1) {
      result = MIME_HV_INVALID_PARAMETER;
      break;
    }
    pthread_mutex_lock(&vm->hv_lock);
    vm->hv_vsm_enabled_vtls |= (1ull << target_vtl);
    if (target_vtl == MIME_HV_VTL_1) {
      vm->hv_vsm_mbec_vtls |= 2ull;
      vm->hv_vsm_partition_cfg |= 1ull;
    }
    pthread_mutex_unlock(&vm->hv_lock);
    result = MIME_HV_SUCCESS;
    break;
  }
  case MIME_HV_CALL_DISABLE_PARTITION_VTL: {
    uint64_t part = MIME_HV_PARTITION_SELF;
    uint8_t target_vtl = MIME_HV_VTL_1;
    if (!fast) {
      if (!hv_mem(vcpu, in_gpa, 16, &in)) {
        result = MIME_HV_INVALID_ALIGNMENT;
        break;
      }
      memcpy(&part, in, sizeof(part));
      target_vtl = ((const uint8_t *)in)[8];
    }
    else if (fast_buf) {
      memcpy(&part, fast_buf, sizeof(part));
      target_vtl = fast_buf[8];
    }
    if (!hv_partition_valid(part) || target_vtl != MIME_HV_VTL_1) {
      result = MIME_HV_INVALID_PARAMETER;
      break;
    }
    pthread_mutex_lock(&vm->hv_lock);
    if (vm->hv_vsm_partition_cfg & 1ull) {
      pthread_mutex_unlock(&vm->hv_lock);
      result = MIME_HV_OPERATION_DENIED;
      break;
    }
    vm->hv_vsm_enabled_vtls &= ~(1ull << target_vtl);
    vm->hv_vsm_mbec_vtls &= ~2ull;
    pthread_mutex_unlock(&vm->hv_lock);
    result = MIME_HV_SUCCESS;
    break;
  }
  case MIME_HV_CALL_ENABLE_VP_VTL: {
    uint64_t part = MIME_HV_PARTITION_SELF;
    uint32_t vp = vcpu->index;
    uint8_t target_vtl = MIME_HV_VTL_1;
    if (!fast) {
      if (!hv_mem(vcpu, in_gpa, 16, &in)) {
        result = MIME_HV_INVALID_ALIGNMENT;
        break;
      }
      memcpy(&part, in, sizeof(part));
      memcpy(&vp, (const uint8_t *)in + 8, sizeof(vp));
      target_vtl = ((const uint8_t *)in)[12];
    }
    else if (fast_buf) {
      memcpy(&part, fast_buf, sizeof(part));
      memcpy(&vp, fast_buf + 8, sizeof(vp));
      target_vtl = fast_buf[12];
    }
    MimeVcpu *target = nullptr;
    result = hv_vp(vm, part, vp, target_vtl, &target);
    if (result)
      break;
    target->hv_vtl_enabled_mask |= (uint8_t)(1u << target_vtl);
    result = MIME_HV_SUCCESS;
    break;
  }
  case MIME_HV_CALL_DISABLE_VP_VTL: {
    uint64_t part = MIME_HV_PARTITION_SELF;
    uint32_t vp = vcpu->index;
    uint8_t target_vtl = MIME_HV_VTL_1;
    if (!fast) {
      if (!hv_mem(vcpu, in_gpa, 16, &in)) {
        result = MIME_HV_INVALID_ALIGNMENT;
        break;
      }
      memcpy(&part, in, sizeof(part));
      memcpy(&vp, (const uint8_t *)in + 8, sizeof(vp));
      target_vtl = ((const uint8_t *)in)[12];
    }
    MimeVcpu *target = nullptr;
    result = hv_vp(vm, part, vp, target_vtl, &target);
    if (result)
      break;
    target->hv_vtl_enabled_mask &= (uint8_t)~(1u << target_vtl);
    result = MIME_HV_SUCCESS;
    break;
  }
  case MIME_HV_CALL_VTL_CALL: {
    pthread_mutex_lock(&vm->hv_lock);
    uint64_t enabled_vtls = vm->hv_vsm_enabled_vtls;
    pthread_mutex_unlock(&vm->hv_lock);
    if (!((vcpu->hv_vtl_enabled_mask & 2u) || (enabled_vtls & 2ull))) {
      result = MIME_HV_OPERATION_DENIED;
      break;
    }
    if (!hv_vtl_call_allowed(vcpu)) {
      result = MIME_HV_ACCESS_DENIED;
      break;
    }
    vcpu->hv_vtl_active = MIME_HV_VTL_1;
    result = MIME_HV_SUCCESS;
    break;
  }
  case MIME_HV_CALL_VTL_RETURN:
    if (vcpu->hv_vtl_active != MIME_HV_VTL_1) {
      result = MIME_HV_OPERATION_DENIED;
      break;
    }
    vcpu->hv_vtl_active = MIME_HV_VTL_ROOT;
    result = MIME_HV_SUCCESS;
    break;
  case MIME_HV_CALL_GET_PARTITION_PROPERTY: {
    if (fast)
      break;
    if (!hv_mem(vcpu, in_gpa, 16, &in)) {
      result = MIME_HV_INVALID_ALIGNMENT;
      break;
    }
    result = hv_mem_write(vcpu, out_gpa, 8, &out);
    if (result)
      break;
    if (!hv_identified(vm)) {
      result = MIME_HV_ACCESS_DENIED;
      break;
    }
    uint64_t *p = in;
    if (!hv_partition_valid(p[0]) || (uint32_t)(p[1] >> 32)) {
      result = MIME_HV_INVALID_PARAMETER;
      break;
    }
    result = hv_property(vm, (unsigned)p[1], out);
    break;
  }
  case MIME_HV_CALL_SET_PARTITION_PROPERTY: {
    uint64_t p[3] = {};
    if (fast) {
      if (!fast_buf)
        break;
      memcpy(p, fast_buf, sizeof(p));
    }
    else {
      if (!hv_mem(vcpu, in_gpa, 24, &in)) {
        result = MIME_HV_INVALID_ALIGNMENT;
        break;
      }
      memcpy(p, in, sizeof(p));
    }
    if (!hv_identified(vm)) {
      result = MIME_HV_ACCESS_DENIED;
      break;
    }
    if (!hv_partition_valid(p[0])) {
      result = MIME_HV_INVALID_PARAMETER;
      break;
    }
    result = hv_set_property(vm, (unsigned)p[1], p[2]);
    break;
  }
  case MIME_HV_CALL_GET_PARTITION_ID: {
    if (fast) {
      if (!fast_buf)
        break;
      uint64_t id = is_x64 ? 1ull : MIME_HV_PARTITION_ROOT;
      memcpy(fast_buf, &id, sizeof(id));
      if (fast_out)
        *fast_out = true;
      result = MIME_HV_SUCCESS;
      break;
    }
    result = hv_mem_write(vcpu, out_gpa, 8, &out);
    if (result)
      break;
    *(uint64_t *)out = is_x64 ? 1ull : MIME_HV_PARTITION_ROOT;
    result = MIME_HV_SUCCESS;
    break;
  }
  case MIME_HV_CALL_GET_SYSTEM_PROPERTY: {
    uint32_t prop = 0;
    if (fast) {
      if (!fast_buf)
        break;
      memcpy(&prop, fast_buf, sizeof(prop));
      if (prop == MIME_HV_SYS_PROP_SCHEDULER_TYPE) {
        uint64_t val = MIME_HV_SCHEDULER_TYPE_ROOT;
        memcpy(fast_buf + 16, &val, sizeof(val));
        if (fast_out)
          *fast_out = true;
        result = MIME_HV_SUCCESS;
      }
      else {
        result = MIME_HV_UNKNOWN_PROPERTY;
      }
      break;
    }
    if (!hv_mem(vcpu, in_gpa, 8, &in)) {
      result = MIME_HV_INVALID_ALIGNMENT;
      break;
    }
    result = hv_mem_write(vcpu, out_gpa, 8, &out);
    if (result)
      break;
    memcpy(&prop, in, sizeof(prop));
    if (prop == MIME_HV_SYS_PROP_SCHEDULER_TYPE) {
      *(uint64_t *)out = MIME_HV_SCHEDULER_TYPE_ROOT;
      result = MIME_HV_SUCCESS;
    }
    else {
      result = MIME_HV_UNKNOWN_PROPERTY;
    }
    break;
  }
  case MIME_HV_CALL_GET_NUMA_DISTANCE: {
    if (fast)
      break;
    if (!hv_mem(vcpu, in_gpa, 8, &in)) {
      result = MIME_HV_INVALID_ALIGNMENT;
      break;
    }
    result = hv_mem_write(vcpu, out_gpa, 8, &out);
    if (result)
      break;
    *(uint64_t *)out = 0;
    result = MIME_HV_SUCCESS;
    break;
  }
  case MIME_HV_EXT_CALL_QUERY_CAPABILITIES: {
    if (fast)
      break;
    result = hv_mem_write(vcpu, out_gpa, 8, &out);
    if (result)
      break;
    *(uint64_t *)out = 1ull;
    result = MIME_HV_SUCCESS;
    break;
  }
  case MIME_HV_CALL_TRANSLATE_VIRTUAL_ADDRESS: {
    if (fast)
      break;
    if (!hv_mem(vcpu, in_gpa, 32, &in)) {
      result = MIME_HV_INVALID_ALIGNMENT;
      break;
    }
    result = hv_mem_write(vcpu, out_gpa, 16, &out);
    if (result)
      break;
    uint64_t *p = in;
    if (!hv_partition_valid(p[0])) {
      result = MIME_HV_INVALID_PARAMETER;
      break;
    }
    uint32_t vp = (uint32_t)p[1];
    MimeVcpu *target = vp < vm->vcpu_count ? &vm->vcpus[vp] : vcpu;
    result = hv_translate(target, p[3] << 12, out);
    break;
  }
  case MIME_HV_CALL_GET_VP_INDEX_FROM_APIC_ID: {
    if (fast || count == 0)
      break;
    uint64_t size = sizeof(HvApicHeader) + (uint64_t)count * 8u;
    if (!hv_mem(vcpu, in_gpa, size, &in)) {
      result = MIME_HV_INVALID_ALIGNMENT;
      break;
    }
    result = hv_mem_write(vcpu, out_gpa, (uint64_t)count * 8u, &out);
    if (result)
      break;
    HvApicHeader *header = in;
    if (!hv_partition_valid(header->Partition)) {
      result = MIME_HV_INVALID_PARAMETER;
      break;
    }
    result = MIME_HV_SUCCESS;
    for (uint32_t i = start; i < count; i++) {
      uint64_t id = 0;
      memcpy(&id, (const uint8_t *)in + sizeof(*header) + (uint64_t)i * 8u,
             sizeof(id));
      uint64_t index = vm->vcpu_count;
#ifdef __linux__
      for (uint32_t j = 0; j < vm->vcpu_count; j++) {
        if (vm->vcpus[j].apic_id == (uint32_t)id) {
          index = j;
          break;
        }
      }
#else
      index = id & 0xFFu;
#endif
      if (index >= vm->vcpu_count) {
        result = MIME_HV_RESULT(MIME_HV_INVALID_PARAMETER, i);
        break;
      }
      memcpy((uint8_t *)out + (uint64_t)i * 8u, &index, sizeof(index));
    }
    if (MIME_HV_STATUS(result) == MIME_HV_SUCCESS)
      result = MIME_HV_RESULT(0, count);
    break;
  }
  case MIME_HV_CALL_FLUSH_VIRTUAL_ADDRESS_SPACE:
  case MIME_HV_CALL_FLUSH_VIRTUAL_ADDRESS_SPACE_EX:
  case MIME_HV_CALL_FLUSH_GPA_SPACE:
  case MIME_HV_CALL_SWITCH_VIRTUAL_ADDRESS_SPACE:
  case MIME_HV_CALL_NOTIFY_LONG_SPIN_WAIT:
  case MIME_HV_CALL_SEND_SYNTHETIC_CLUSTER_IPI:
  case MIME_HV_CALL_SEND_SYNTHETIC_CLUSTER_IPI_EX:
  case MIME_HV_CALL_CLEAR_VIRTUAL_INTERRUPT:
  case MIME_HV_CALL_ASSERT_VIRTUAL_INTERRUPT:
  case MIME_HV_CALL_START_VP:
  case MIME_HV_CALL_UPDATE_PERF_STATE_COUNTERS:
  case MIME_HV_CALL_DISABLE_HYP_EX:
    result = MIME_HV_SUCCESS;
    break;
  case MIME_HV_CALL_FLUSH_VIRTUAL_ADDRESS_LIST:
  case MIME_HV_CALL_FLUSH_VIRTUAL_ADDRESS_LIST_EX:
  case MIME_HV_CALL_FLUSH_GPA_LIST: {
    uint64_t size = 32u + (uint64_t)count * 8u;
    if (fast || count == 0)
      break;
    if (!hv_mem(vcpu, in_gpa, size, &in)) {
      result = MIME_HV_INVALID_ALIGNMENT;
      break;
    }
    result = MIME_HV_RESULT(0, count);
    break;
  }
  case MIME_HV_CALL_MAP_DEVICE_GPA_PAGES:
  case MIME_HV_CALL_UNMAP_DEVICE_GPA_PAGES: {
    uint64_t size = (uint64_t)count * 16u;
    if (fast || count == 0)
      break;
    if (!hv_mem(vcpu, in_gpa, size, &in)) {
      result = MIME_HV_INVALID_ALIGNMENT;
      break;
    }
    result = MIME_HV_RESULT(0, count);
    break;
  }
  case MIME_HV_CALL_POST_MESSAGE:
  case MIME_HV_CALL_SIGNAL_EVENT:
    result = MIME_HV_INVALID_CONNECTION_ID;
    break;
  default:
    result = MIME_HV_INVALID_HYPERCALL_CODE;
    break;
  }
  return result;
}

void mime_hv_dispatch(MimeVcpu *vcpu, bool legacy, uint64_t regs[18])
{
  uint64_t input = regs[legacy ? 0 : 1];
  uint64_t in_gpa = regs[legacy ? 1 : 2];
  uint64_t out_gpa = regs[legacy ? 2 : 3];
  uint8_t fast_buf[112] = {};
  uint64_t *param = &regs[legacy ? 1 : 2];
  memcpy(fast_buf, param, 24);
  bool fast_out = false;
  regs[0] = hv_dispatch_common(vcpu, input, in_gpa, out_gpa, fast_buf,
                               &fast_out, false);
}

void mime_hv_dispatch_x64(MimeVcpu *vcpu, uint64_t control,
                          uint64_t *rdx_io, uint64_t *r8_io,
                          uint8_t xmm[6][16], bool *xmm_dirty,
                          uint64_t *rax_out)
{
  *xmm_dirty = false;
  uint8_t fast_buf[112] = {};
  bool fast = (control & MIME_HV_FAST) != 0;
  if (fast) {
    memcpy(fast_buf + 0, rdx_io, 8);
    memcpy(fast_buf + 8, r8_io, 8);
    if (xmm)
      memcpy(fast_buf + 16, xmm, 96);
  }
  bool fast_out = false;
  *rax_out = hv_dispatch_common(vcpu, control, *rdx_io, *r8_io, fast_buf,
                                &fast_out, true);
  if (fast && fast_out) {
    memcpy(rdx_io, fast_buf + 0, 8);
    memcpy(r8_io, fast_buf + 8, 8);
    if (xmm) {
      memcpy(xmm, fast_buf + 16, 96);
      *xmm_dirty = true;
    }
  }
}
