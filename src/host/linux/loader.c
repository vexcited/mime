/*
 * loads ntoskrnl.exe and x64 page tables for direct entry in long mode. all kernel-half root entries exist
 * initially, so copied process roots share kernel tables added later.
 */
#include "../vmm/vmm.h"

#include "../rom.h"
#include "../vmm/kernel_image.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <unistd.h>

#define LAYOUT_KERNEL MIME_LAYOUT_KERNEL
#define KERNEL_KASLR_MIN 0x400000ull
#define KERNEL_KASLR_WINDOW 0x800000000ull

#define PTE_P (1ull << 0)
#define PTE_RW (1ull << 1)
#define PTE_PS (1ull << 7)
#define PTE_G (1ull << 8)
#define PTE_NX (1ull << 63)
#define PTE_A (1ull << 5)
#define PTE_D (1ull << 6)
#define PTE_ADDR_MASK 0x000FFFFFFFFFF000ull

typedef struct TableAlloc {
    MimeVm *vm;
    uint64_t next;
    uint64_t end;
} TableAlloc;

static uint64_t alloc_table(TableAlloc *ta)
{
    if (ta->next + MIME_PAGE_SIZE > ta->end)
        mime_fatal("out of boot page table memory");
    uint64_t pa = ta->next;
    ta->next += MIME_PAGE_SIZE;
    memset(mime_vm_phys(ta->vm, pa, MIME_PAGE_SIZE), 0, MIME_PAGE_SIZE);
    return pa;
}

static uint64_t *table_ptr(TableAlloc *ta, uint64_t pa)
{
    return mime_vm_phys(ta->vm, pa, MIME_PAGE_SIZE);
}

/* returns the table for `level` covering va, creating intermediate tables. */
static uint64_t *walk(TableAlloc *ta, uint64_t root, uint64_t va, int level)
{
    uint64_t *table = table_ptr(ta, root);
    for (int l = 0; l < level; l++) {
        int shift = 39 - 9 * l;
        uint64_t idx = (va >> shift) & 0x1FF;
        if (!(table[idx] & PTE_P))
            table[idx] = alloc_table(ta) | PTE_P | PTE_RW | PTE_A;
        table = table_ptr(ta, table[idx] & PTE_ADDR_MASK);
    }
    return table;
}

static void map_page(TableAlloc *ta, uint64_t root, uint64_t va, uint64_t pa, uint64_t attrs)
{
    uint64_t *pt = walk(ta, root, va, 3);
    pt[(va >> 12) & 0x1FF] = (pa & PTE_ADDR_MASK) | attrs | PTE_P | PTE_A;
}

static void map_physmap(
  TableAlloc *ta, uint64_t root, uint64_t physmap_base,
  uint64_t ram_base, uint64_t ram_size, uint64_t fine_end)
{
  uint64_t ram_end = ram_base + ram_size;
  if (fine_end > ram_end) {
    fine_end = ram_end;
  }
  for (uint64_t pa = ram_base; pa < fine_end; pa += MIME_PAGE_SIZE) {
    map_page(ta, root, physmap_base + pa, pa, PTE_RW | PTE_G | PTE_NX | PTE_D);
  }
  for (uint64_t pa = fine_end; pa < ram_end; pa += 1ull << 21) {
    uint64_t va = physmap_base + pa;
    uint64_t *pd = walk(ta, root, va, 2);
    pd[(va >> 21) & 0x1FF] =
      pa | PTE_P | PTE_RW | PTE_PS | PTE_G | PTE_NX | PTE_A | PTE_D;
  }
}

static void map_low_physmap(
  TableAlloc *ta, uint64_t root, uint64_t physmap_base,
  const MimeBootInfo *boot)
{
  map_page(ta, root, physmap_base, 0ull, PTE_G | PTE_NX);
  if (boot->low_base_size) {
    uint64_t end = boot->low_base_phys + boot->low_base_size;
    for (uint64_t pa = boot->low_base_phys; pa < end; pa += MIME_PAGE_SIZE) {
      map_page(ta, root, physmap_base + pa, pa,
               PTE_RW | PTE_G | PTE_NX | PTE_D);
    }
  }
  for (uint64_t pa = 0xE0000ull; pa < 0x100000ull; pa += MIME_PAGE_SIZE) {
    map_page(ta, root, physmap_base + pa, pa, PTE_G | PTE_NX);
  }
  if (boot->low_ram_size) {
    uint64_t start = boot->low_ram_base;
    uint64_t end = start + boot->low_ram_size;
    uint64_t split = MIME_ALIGN_UP(start, 1ull << 21);
    if (split > end) {
      split = end;
    }
    for (uint64_t pa = start; pa < split; pa += MIME_PAGE_SIZE) {
      map_page(ta, root, physmap_base + pa, pa,
               PTE_RW | PTE_G | PTE_NX | PTE_D);
    }
    uint64_t tail = MIME_ALIGN_DOWN(end, 1ull << 21);
    for (uint64_t pa = split; pa < tail; pa += 1ull << 21) {
      uint64_t va = physmap_base + pa;
      uint64_t *pd = walk(ta, root, va, 2);
      pd[(va >> 21) & 0x1FF] =
        pa | PTE_P | PTE_RW | PTE_PS | PTE_G | PTE_NX | PTE_A | PTE_D;
    }
    for (uint64_t pa = tail > split ? tail : split; pa < end;
         pa += MIME_PAGE_SIZE) {
      map_page(ta, root, physmap_base + pa, pa,
               PTE_RW | PTE_G | PTE_NX | PTE_D);
    }
  }
  if (boot->acpi_reclaim_size) {
    uint64_t start = boot->acpi_reclaim_base;
    uint64_t end = start + boot->acpi_reclaim_size;
    if ((start & ((1ull << 21) - 1ull)) == 0 &&
        (end & ((1ull << 21) - 1ull)) == 0) {
      for (uint64_t pa = start; pa < end; pa += 1ull << 21) {
        uint64_t va = physmap_base + pa;
        uint64_t *pd = walk(ta, root, va, 2);
        pd[(va >> 21) & 0x1FF] =
          pa | PTE_P | PTE_RW | PTE_PS | PTE_G | PTE_NX | PTE_A | PTE_D;
      }
    }
    else {
      for (uint64_t pa = start; pa < end; pa += MIME_PAGE_SIZE) {
        map_page(ta, root, physmap_base + pa, pa,
                 PTE_RW | PTE_G | PTE_NX | PTE_D);
      }
    }
  }
}

static void map_windows(TableAlloc *ta, uint64_t root, uint64_t physmap_base)
{
  for (uint64_t pa = MIME_WINDOW_BASE;
       pa < MIME_WINDOW_BASE + MIME_WINDOW_SIZE; pa += 1ull << 30) {
    uint64_t va = physmap_base + pa;
    uint64_t *pdpt = walk(ta, root, va, 1);
    pdpt[(va >> 30) & 0x1FF] = pa | PTE_P | PTE_PS | PTE_G | PTE_NX | PTE_A;
  }
}

static void map_rom(
  TableAlloc *ta, uint64_t root, uint64_t physmap_base,
  uint64_t pa, uint64_t size)
{
  for (uint64_t off = 0; off < size; off += MIME_PAGE_SIZE) {
    map_page(ta, root, physmap_base + pa + off, pa + off, PTE_G | PTE_NX);
  }
}

static uint64_t host_random_u64(void)
{
  uint64_t v = 0;
  if (getrandom(&v, sizeof(v), 0) == (ssize_t)sizeof(v))
    return v;
  int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (fd >= 0) {
    ssize_t r = read(fd, &v, sizeof(v));
    close(fd);
    if (r == (ssize_t)sizeof(v))
      return v;
  }
  return 0x5A3C9E17B4D20819ull ^ (uintptr_t)&v;
}

static int pick_self_map_slot(void)
{
  uint64_t r = host_random_u64() % 232ull;
  int slot = (int)(260ull + r);
  if (slot >= 444)
    slot++;
  return slot;
}

static int pick_physmap_slot(int self_slot)
{
  for (int tries = 0; tries < 64; tries++) {
    int slot = (int)(257ull + (host_random_u64() % 237ull));
    if (slot != 444 && slot != self_slot) {
      return slot;
    }
  }
  return self_slot == 257 ? 258 : 257;
}

static uint64_t pick_kernel_virt(uint64_t span, uint32_t reloc_size)
{
  if (!reloc_size)
    return MIME_KVA_KERNEL + LAYOUT_KERNEL;
  uint64_t aligned = MIME_ALIGN_UP(span, 1ull << 21);
  if (aligned + KERNEL_KASLR_MIN >= KERNEL_KASLR_WINDOW)
    return MIME_KVA_KERNEL + LAYOUT_KERNEL;
  uint64_t slots = (KERNEL_KASLR_WINDOW - KERNEL_KASLR_MIN - aligned) >> 21;
  if (!slots)
    return MIME_KVA_KERNEL + LAYOUT_KERNEL;
  uint64_t slot = host_random_u64() % slots;
  return MIME_KVA_KERNEL + KERNEL_KASLR_MIN + (slot << 21);
}

static bool verify_genuine_kernel_signature(const MimeRomEntry *entry,
                                            uint8_t *image, uint32_t pe,
                                            uint16_t opt_size,
                                            MimeBootInfo *boot)
{
  boot->kernel_signed = 0;
  boot->kernel_sig_level = 0;
  boot->kernel_sig_type = 0;
  boot->kernel_sec_dir_off = 0;
  boot->kernel_sec_dir_size = 0;
  if (!entry->genuine)
    return true;
  int fd = mime_genuine_dup(entry->genuine - 1, nullptr, 0);
  if (fd < 0)
    return false;
  uint8_t hdr[1024];
  ssize_t got = pread(fd, hdr, sizeof(hdr), 0);
  bool ok = false;
  if (got >= 0x200 && rd16(hdr) == 0x5A4D) {
    uint32_t gpe = rd32(hdr + 0x3C);
    if (gpe + 24 + 112 + 5 * 8 <= (size_t)got &&
        rd32(hdr + gpe) == 0x00004550 &&
        rd16(hdr + gpe + 4) == 0x8664 &&
        rd16(hdr + gpe + 24) == 0x20B) {
      uint32_t sec_off = rd32(hdr + gpe + 24 + 112 + 4 * 8);
      uint32_t sec_sz = rd32(hdr + gpe + 24 + 112 + 4 * 8 + 4);
      off_t fsize = lseek(fd, 0, SEEK_END);
      if (sec_off && sec_sz >= 16 && fsize > 0 &&
          (uint64_t)sec_off + sec_sz <= (uint64_t)fsize) {
        uint8_t wincert[12];
        if (pread(fd, wincert, sizeof(wincert), (off_t)sec_off) ==
            (ssize_t)sizeof(wincert)) {
          uint32_t cert_len = rd32(wincert);
          uint16_t cert_type = rd16(wincert + 6);
          if (cert_len >= 12 && cert_len <= sec_sz && cert_type == 2 &&
              wincert[8] == 0x30) {
            if (opt_size >= 112 + 5 * 8) {
              memcpy(image + pe + 24 + 112 + 4 * 8, &sec_off, sizeof(sec_off));
              memcpy(image + pe + 24 + 112 + 4 * 8 + 4, &sec_sz,
                     sizeof(sec_sz));
            }
            boot->kernel_signed = 1;
            boot->kernel_sig_level = 12;
            boot->kernel_sig_type = 1;
            boot->kernel_sec_dir_off = sec_off;
            boot->kernel_sec_dir_size = sec_sz;
            ok = true;
          }
        }
      }
    }
  }
  close(fd);
  return ok;
}

bool mime_vm_load_kernel(MimeVm *vm)
{
    const char *path = "\\Windows\\System32\\ntoskrnl.exe";
    const MimeRomEntry *entry = mime_rom_find(path);
    if (!entry) {
        mime_error("this mime binary embeds no kernel");
        return false;
    }
    const uint8_t *file = mime_rom + entry->offset;
    size_t file_size = entry->size;
    bool ok = false;
    if (file_size < 0x200 || rd16(file) != 0x5A4D)
        goto out;
    uint32_t pe = rd32(file + 0x3C);
    if (pe + 0x108 > file_size || rd32(file + pe) != 0x00004550)
        goto out;
    uint16_t machine = rd16(file + pe + 4);
    uint16_t nsections = rd16(file + pe + 6);
    uint16_t opt_size = rd16(file + pe + 20);
    const uint8_t *opt = file + pe + 24;
    if (machine != 0x8664 || rd16(opt) != 0x20B) {
        mime_error("kernel image is not a pe32+ x64 image");
        goto out;
    }
    uint32_t entry_rva = rd32(opt + 16);
    uint64_t image_base = rd64(opt + 24);
    uint32_t image_size = rd32(opt + 56);
    uint32_t headers_size = rd32(opt + 60);
    uint32_t reloc_rva = rd32(opt + 112 + 5 * 8);
    uint32_t reloc_size = rd32(opt + 112 + 5 * 8 + 4);
    const uint8_t *sections = opt + opt_size;
    if ((size_t)(sections - file) + (size_t)nsections * 40 > file_size)
        goto out;

  MimeBootInfo *boot = vm->boot;
  uint64_t span = MIME_ALIGN_UP((uint64_t)image_size, MIME_PAGE_SIZE);
  uint64_t kernel_phys = MIME_RAM_BASE + LAYOUT_KERNEL;
  uint64_t kernel_virt = pick_kernel_virt(span, reloc_size);
  uint8_t *image = mime_vm_phys(vm, kernel_phys, span);
    if (!image)
        goto out;
    memset(image, 0, MIME_ALIGN_UP((uint64_t)headers_size, MIME_PAGE_SIZE));
    memcpy(image, file, MIME_MIN((size_t)headers_size, file_size));

    /*
     * the image is as large as the kernel of windows and mostly empty. the memory of the machine starts as zeros, and
     * what a section has past its bytes of the file stays zeros when nothing can write it, so only the bytes of the
     * file and the sections that can be written are cleared: the host backs no memory for the rest.
     */
    for (uint16_t i = 0; i < nsections; i++) {
        const uint8_t *s = sections + i * 40;
        uint32_t vsize = rd32(s + 8);
        uint32_t rva = rd32(s + 12);
        uint32_t raw_size = rd32(s + 16);
        uint32_t raw_ptr = rd32(s + 20);
        uint32_t chars = rd32(s + 36);
        uint32_t copy = MIME_MIN(raw_size, vsize ? vsize : raw_size);
        if ((uint64_t)rva + MIME_MAX(vsize, copy) > span || (uint64_t)raw_ptr + copy > file_size)
            goto out;
        if (is_padding(chars))
            continue;
        uint64_t clear = chars & IMAGE_SCN_MEM_WRITE ? MIME_MAX(vsize, copy) : copy;
        memset(image + rva, 0, MIME_MIN(MIME_ALIGN_UP(clear, MIME_PAGE_SIZE), span - rva));
        memcpy(image + rva, file + raw_ptr, copy);
    }

  int64_t delta = (int64_t)(kernel_virt - image_base);
  if (delta) {
    if (!reloc_size ||
        !apply_relocations(image, (uint32_t)span, reloc_rva, reloc_size,
                           delta)) {
      mime_error("bad relocations in kernel image");
      goto out;
    }
    memcpy(image + pe + 24 + 24, &kernel_virt, sizeof(kernel_virt));
  }
  boot->boot_entropy[0] = host_random_u64();
  boot->boot_entropy[1] = host_random_u64();
  init_kernel_security_cookie(image, span, kernel_virt, opt, opt_size,
                              &boot->kernel_cookie);
  if (!verify_genuine_kernel_signature(entry, image, pe, opt_size, boot)) {
    mime_error("genuine kernel image failed boot signature check");
    goto out;
  }

  uint64_t tables = MIME_ALIGN_UP(kernel_phys + span, 1ull << 21);
  uint64_t pre_tables_2m = (tables - boot->ram_base) >> 21;
  uint64_t table_pages = 1 + 16 + (vm->ram_size >> 30) + 4 +
                         (boot->rom_size >> 21) + 4 + (span >> 21) +
                         pre_tables_2m + 64;
  uint64_t first_free_phys =
    MIME_ALIGN_UP(tables + table_pages * MIME_PAGE_SIZE, 1ull << 21);
  TableAlloc ta = {vm, tables, tables + table_pages * MIME_PAGE_SIZE};
  uint64_t root = alloc_table(&ta);
  uint64_t *root_table = table_ptr(&ta, root);
  static const int kernel_slots[] = {444, 495, 496, 498, 499};
  for (size_t i = 0; i < sizeof(kernel_slots) / sizeof(kernel_slots[0]); i++) {
    root_table[kernel_slots[i]] = alloc_table(&ta) | PTE_P | PTE_RW | PTE_A;
  }
  int self_slot = pick_self_map_slot();
  int physmap_slot = pick_physmap_slot(self_slot);
  uint64_t pte_base = 0xFFFF000000000000ull | ((uint64_t)self_slot << 39);
  uint64_t physmap_base =
    0xFFFF000000000000ull | ((uint64_t)physmap_slot << 39);
  root_table[physmap_slot] = alloc_table(&ta) | PTE_P | PTE_RW | PTE_A;
  root_table[self_slot] = root | PTE_P | PTE_RW | PTE_A | PTE_D | PTE_NX;
  map_low_physmap(&ta, root, physmap_base, boot);
  map_physmap(&ta, root, physmap_base, boot->ram_base, boot->ram_size,
              first_free_phys);
  map_rom(&ta, root, physmap_base, boot->rom_phys,
          MIME_ALIGN_UP(boot->rom_size, MIME_PAGE_SIZE));
  map_windows(&ta, root, physmap_base);
  map_page(&ta, root, physmap_base + MIME_APIC_BASE, MIME_APIC_BASE,
           PTE_RW | PTE_G | PTE_NX | PTE_D);

    for (uint64_t off = 0; off < MIME_ALIGN_UP((uint64_t)headers_size, MIME_PAGE_SIZE); off += MIME_PAGE_SIZE)
        map_page(&ta, root, kernel_virt + off, kernel_phys + off, PTE_G | PTE_NX);
    uint64_t text_start = ~0ull;
    uint64_t text_end = 0;
    for (uint16_t i = 0; i < nsections; i++) {
      const uint8_t *s = sections + i * 40;
      uint32_t vsize = rd32(s + 8);
      uint32_t rva = rd32(s + 12);
      uint32_t raw_size = rd32(s + 16);
      uint32_t chars = rd32(s + 36);
      if (is_padding(chars))
        continue;
      uint32_t map_size = vsize ? vsize : raw_size;
      uint64_t attrs = PTE_G;
      if (!(chars & IMAGE_SCN_MEM_EXECUTE))
        attrs |= PTE_NX;
      if (chars & IMAGE_SCN_MEM_WRITE)
        attrs |= PTE_RW | PTE_D;
      uint64_t start = MIME_ALIGN_DOWN((uint64_t)rva, MIME_PAGE_SIZE);
      uint64_t end = MIME_ALIGN_UP((uint64_t)rva + map_size, MIME_PAGE_SIZE);
      for (uint64_t off = start; off < end; off += MIME_PAGE_SIZE)
        map_page(&ta, root, kernel_virt + off, kernel_phys + off, attrs);
      if ((chars & IMAGE_SCN_MEM_EXECUTE) &&
          !(chars & (IMAGE_SCN_MEM_WRITE | 0x02000000u)) && end > start) {
        if (kernel_virt + start < text_start)
          text_start = kernel_virt + start;
        if (kernel_virt + end > text_end)
          text_end = kernel_virt + end;
      }
    }

  boot->kernel_phys = kernel_phys;
  boot->kernel_virt = kernel_virt;
  boot->kernel_size = span;
  boot->ttbr1_phys = root;
  boot->pte_base = pte_base;
  boot->physmap_base = physmap_base;
  boot->first_free_phys = first_free_phys;
  vm->physmap_base = physmap_base;
  vm->boot_stack_top =
    physmap_base + boot->boot_stack_phys + boot->boot_stack_size;
    boot->reserved_count = 0;
    vm->kernel_entry = kernel_virt + entry_rva;
    if (text_start < text_end) {
      vm->kernel_text_start = text_start;
      vm->kernel_text_end = text_end;
    }
    ok = true;
out:
    if (!ok)
        mime_error("invalid kernel image %s", path);
    return ok;
}
