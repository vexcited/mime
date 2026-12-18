#include "../ntos.h"
#include "../ex/firmware.h"

/*
 * windows keeps every image of the kernel in PsLoadedModuleList: the kernel, the hal, the boot drivers and each driver
 * loaded since. most of what those images do is built into this kernel, so the list is the one of the reference, row
 * by row in its load order: a row with no object is part of every installation, a row with one is listed while that
 * driver exists, and a row mime loads an image of its own for is that image.
 *
 * the other rows are microsoft's files, which the manifest names: the record of such a row describes the image of its
 * file and its memory is that image, with the relocations of the base it stands at and the base in its headers, as
 * the loader of windows leaves it. nothing runs it and nothing resolves its imports. a row whose file this machine
 * does not have is not listed.
 */
typedef struct {
    PCSTR Path;
    ULONG Flags;
    USHORT LoadCount;
    PCWSTR Object;
} SYSTEM_IMAGE_ROW;

static const SYSTEM_IMAGE_ROW g_rows[] = {
#include "sysmodules.h"
};

/*
 * the pages of an image come on their first use, out of the file: 160 images are 72 MB and a driver reads a few
 * pages of some. the first page of the headers is there from the start. a page is read by the host into a frame of
 * its own, relocated and mapped read only, with interrupts off under one lock, so a read at any irql finds it: on
 * windows the sections that are not pageable are resident, and a pageable one that is resident reads the same.
 */
typedef struct {
  PKLDR_DATA_TABLE_ENTRY Entry;
  BOOLEAN Tried;
  PUCHAR Base;
  volatile ULONG Pages;
  ULONG64 Handle;
  ULONG64 Headers;
  ULONG_PTR Preferred;
  ULONG RelocRva, RelocSize, SizeOfHeaders;
  ULONG SlackRva, SlackLimit, SlackUsed;
} SYSTEM_IMAGE;

static SYSTEM_IMAGE g_images[RTL_NUMBER_OF(g_rows)];
static PKLDR_DATA_TABLE_ENTRY g_records;
static FAST_MUTEX g_sync_lock;
static volatile LONG g_fill_lock;
static ULONG64 g_scratch; /* a frame for the bytes of a fixup that lies across two pages. */

typedef struct {
  ULONG_PTR Source;
  ULONG_PTR Target;
} SYSTEM_IMAGE_CALL_ENTRY;

typedef struct {
  const MIME_SYSIMAGE_CALL *Calls;
  ULONG Count;
} SYSTEM_IMAGE_CALL_GROUP;

#define CALL_ENTRY_CAPACITY 16384u
#define CALL_HASH_SLOTS 32768u

MIME_STATIC_ASSERT(sizeof(SYSTEM_IMAGE_CALL_ENTRY) == 16,
                   "SYSTEM_IMAGE_CALL_ENTRY size");
MIME_STATIC_ASSERT(offsetof(SYSTEM_IMAGE_CALL_ENTRY, Source) == 0,
                   "SYSTEM_IMAGE_CALL_ENTRY Source");
MIME_STATIC_ASSERT(offsetof(SYSTEM_IMAGE_CALL_ENTRY, Target) == 8,
                   "SYSTEM_IMAGE_CALL_ENTRY Target");

static SYSTEM_IMAGE_CALL_GROUP g_call_groups[8];
static ULONG g_call_group_count;
SYSTEM_IMAGE_CALL_ENTRY *MiCallEntries;
static volatile ULONG g_call_entry_count;
volatile ULONG *MiCallHash;
static volatile LONG g_call_lock;
static PKLDR_DATA_TABLE_ENTRY g_backing_images[64];
static ULONG g_backing_shadow_idx[64];
static volatile ULONG g_backing_image_count;
#define BACKING_FRAME_SLOTS 16384u
static volatile ULONG64 *g_backing_frames;
static volatile ULONG g_backing_frame_overflow;

typedef struct _PIDDB_CACHE_ENTRY {
  LIST_ENTRY List;
  UNICODE_STRING DriverName;
  ULONG TimeDateStamp;
  NTSTATUS LoadStatus;
  UCHAR StubData[16];
} PIDDB_CACHE_ENTRY, *PPIDDB_CACHE_ENTRY;
MIME_STATIC_ASSERT(sizeof(PIDDB_CACHE_ENTRY) == 0x38, "PIDDB_CACHE_ENTRY");

static PLIST_ENTRY g_piddb_list;
static PRTL_AVL_TABLE g_piddb_table;
static PVOID g_piddb_saved_cmp;
static PVOID g_piddb_saved_alloc;
static PVOID g_piddb_saved_free;
static volatile LONG g_piddb_spin;
static BOOLEAN g_piddb_ready;
static BOOLEAN g_piddb_genuine;
static BOOLEAN g_hal_tables_bound;
static PDRIVER_DISPATCH g_genuine_invalid_device_req;
static ULONG_PTR g_genuine_driver_entry_ret;
static ULONG g_ci_options_rva;
static BOOLEAN g_ci_options_probed;
#ifdef __x86_64__
static ULONG g_kernel_dvrt_rva;
static ULONG g_kernel_dvrt_size;
static BOOLEAN g_kernel_traps_installed;
#endif

static void resolve_image_calls(ULONG index);
static void sync_ci_image(ULONG index);
static void sync_win32k_image(ULONG index);
static void sync_win32kbase_image(ULONG index);
static void sync_win32k_dispatch_slots(void);
static ULONG resolve_export_rva(const SYSTEM_IMAGE *image, ULONG image_size,
                                PCSTR name);
static BOOLEAN read_sysimage_bytes(const SYSTEM_IMAGE *image, ULONG image_size,
                                   ULONG rva, PVOID dst, ULONG len);
static BOOLEAN is_exec_rva(const SYSTEM_IMAGE *image, ULONG rva);
static void add_call_entry(ULONG_PTR source, PVOID target, PCSTR name);
#ifdef __x86_64__
static void replace_call_entry(ULONG_PTR source, PVOID target, PCSTR name);
#endif

static WCHAR fold(WCHAR c)
{
    return c >= L'A' && c <= L'Z' ? (WCHAR)(c + 32) : c;
}

static PCSTR leaf_of(PCSTR path)
{
    PCSTR leaf = path + strlen(path);
    while (leaf > path && leaf[-1] != '\\')
        leaf--;
    return leaf;
}

static BOOLEAN leaf_is(PCSTR leaf, PCUNICODE_STRING name)
{
    ULONG n = name->Length / sizeof(WCHAR), i = 0;
    for (; i < n && leaf[i]; i++)
        if (fold((WCHAR)(UCHAR)leaf[i]) != fold(name->Buffer[i]))
            return FALSE;
    return i == n && !leaf[i];
}

BOOLEAN MiIsSystemImageRecord(PKLDR_DATA_TABLE_ENTRY module)
{
  return g_records && module >= g_records &&
         module < g_records + RTL_NUMBER_OF(g_rows);
}

/* ------------------------------------------------------------------ the pages */

static const IMAGE_NT_HEADERS64 *headers_of(const SYSTEM_IMAGE *image)
{
    const UCHAR *page = HalPhysmap(image->Headers);
    return (const void *)(page + ((const IMAGE_DOS_HEADER *)page)->e_lfanew);
}

static BOOLEAN read_file(const SYSTEM_IMAGE *image, ULONG64 offset, ULONG64 pa, ULONG length)
{
    ULONG64 got = 0;
    return HalHypercall(MIME_HC_FS_READ, image->Handle, offset, pa, length, 0, 0, &got) == MIME_HC_STATUS_OK &&
           got == length;
}

/* the bytes the file has for a run of the image that lies in one page, into zeroed memory at pa. */
static BOOLEAN read_image(const SYSTEM_IMAGE *image, ULONG rva, ULONG length, ULONG64 pa)
{
    const IMAGE_NT_HEADERS64 *nt = headers_of(image);
    const IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    ULONG end = rva + length;
    if (rva < image->SizeOfHeaders) {
        ULONG stop = end < image->SizeOfHeaders ? end : image->SizeOfHeaders;
        if (!read_file(image, rva, pa, stop - rva))
            return FALSE;
    }
    for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        ULONG raw = MiImageRawSize(nt, &section[i]);
        ULONG from = rva > section[i].VirtualAddress ? rva : section[i].VirtualAddress;
        ULONG to = end < section[i].VirtualAddress + raw ? end : section[i].VirtualAddress + raw;
        if (from >= to || !section[i].PointerToRawData)
            continue;
        if (!read_file(image, section[i].PointerToRawData + (from - section[i].VirtualAddress), pa + (from - rva),
                       to - from))
            return FALSE;
    }
    return TRUE;
}

static BOOLEAN ensure_page(SYSTEM_IMAGE *image, ULONG index);

#ifdef __x86_64__
static ULONG64 dvrt_target_symbol(ULONG64 sym)
{
  ULONG64 self = (MmPteBase >> 39) & 0x1FFull;
  ULONG64 pte_base = 0xFFFF000000000000ull | (self << 39);
  ULONG64 pde_base = pte_base | (self << 30);
  ULONG64 ppe_base = pde_base | (self << 21);
  ULONG64 pxe_base = ppe_base | (self << 12);
  switch (sym) {
  case 0xFFFFF68000000000ull:
    return pte_base;
  case 0xFFFFF6FB40000000ull:
    return pde_base;
  case 0xFFFFF6FB7DA00000ull:
    return ppe_base;
  case 0xFFFFF6FB7DBED000ull:
    return pxe_base;
  case 0xFFFFF6FB7DBEDF68ull:
    return pxe_base | (self << 3);
  case 0xFFFFF6FB7DBEDFFFull:
    return pxe_base | 0xFFFull;
  case 0xFFFFF6FB7FFFFFFFull:
    return pde_base | 0x3FFFFFFFull;
  case 0xFFFFF6FFFFFFFFFFull:
    return pte_base | 0x7FFFFFFFFFull;
  case 0xFFFFDE0000000000ull:
    return 0xFFFFDE0000000000ull;
  default:
    return 0;
  }
}

static BOOLEAN apply_reloc_block(SYSTEM_IMAGE *image, ULONG rva, PUCHAR page,
                                 ULONG block_rva, ULONG block_va,
                                 ULONG block_size, ULONG64 delta,
                                 BOOLEAN dir64_only)
{
  for (ULONG p = block_rva >> PAGE_SHIFT;
       p <= (block_rva + block_size - 1u) >> PAGE_SHIFT; p++) {
    if (!ensure_page(image, p))
      return FALSE;
  }
  const UCHAR *entries = image->Base + block_rva + sizeof(IMAGE_BASE_RELOCATION);
  ULONG count = (block_size - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(USHORT);
  for (ULONG i = 0; i < count; i++) {
    USHORT entry;
    memcpy(&entry, entries + i * sizeof(USHORT), sizeof(entry));
    if (dir64_only) {
      if ((entry >> 12) != IMAGE_REL_BASED_DIR64)
        continue;
    }
    else if (!entry) {
      continue;
    }
    ULONG target = block_va + (entry & 0xFFFu);
    if (target + sizeof(ULONG64) <= rva || target >= rva + PAGE_SIZE)
      continue;
    ULONG64 value;
    if (target >= rva && target + sizeof(ULONG64) <= rva + PAGE_SIZE) {
      memcpy(&value, page + (target - rva), sizeof(value));
      value += delta;
      memcpy(page + (target - rva), &value, sizeof(value));
      continue;
    }
    PUCHAR bytes = HalPhysmap(g_scratch);
    memset(bytes, 0, 2 * sizeof(ULONG64));
    ULONG first = PAGE_SIZE - (target & (PAGE_SIZE - 1u));
    if (!read_image(image, target, first, g_scratch) ||
        !read_image(image, target + first, sizeof(ULONG64) - first,
                    g_scratch + first))
      return FALSE;
    memcpy(&value, bytes, sizeof(value));
    value += delta;
    memcpy(bytes, &value, sizeof(value));
    for (ULONG k = 0; k < sizeof(ULONG64); k++) {
      if (target + k >= rva && target + k < rva + PAGE_SIZE)
        page[target + k - rva] = bytes[k];
    }
  }
  return TRUE;
}

static BOOLEAN relocate_kernel_dvrt_page(SYSTEM_IMAGE *image, ULONG rva,
                                         PUCHAR page)
{
  if (image != &g_images[0] || !g_kernel_dvrt_size)
    return TRUE;
  if (rva + PAGE_SIZE > g_kernel_dvrt_rva &&
      rva < g_kernel_dvrt_rva + g_kernel_dvrt_size)
    return TRUE;
  for (ULONG pos = 0; pos + 12u <= g_kernel_dvrt_size;) {
    ULONG hdr_rva = g_kernel_dvrt_rva + pos;
    if (!ensure_page(image, hdr_rva >> PAGE_SHIFT) ||
        !ensure_page(image, (hdr_rva + 11u) >> PAGE_SHIFT))
      return FALSE;
    ULONG64 sym = 0;
    ULONG bsz = 0;
    memcpy(&sym, image->Base + hdr_rva, sizeof(sym));
    memcpy(&bsz, image->Base + hdr_rva + 8u, sizeof(bsz));
    if (bsz > g_kernel_dvrt_size - pos - 12u)
      break;
    ULONG64 target_sym = dvrt_target_symbol(sym);
    if (target_sym && target_sym != sym) {
      ULONG64 dvrt_delta = target_sym - sym;
      ULONG list_rva = hdr_rva + 12u;
      for (ULONG at = 0; at + sizeof(IMAGE_BASE_RELOCATION) <= bsz;) {
        ULONG block_rva = list_rva + at;
        if (!ensure_page(image, block_rva >> PAGE_SHIFT) ||
            !ensure_page(image,
                         (block_rva + sizeof(IMAGE_BASE_RELOCATION) - 1u) >>
                           PAGE_SHIFT))
          return FALSE;
        IMAGE_BASE_RELOCATION block;
        memcpy(&block, image->Base + block_rva, sizeof(block));
        if (block.SizeOfBlock < sizeof(block) || block.SizeOfBlock > bsz - at)
          break;
        if (block.VirtualAddress == rva ||
            block.VirtualAddress + PAGE_SIZE == rva) {
          if (!apply_reloc_block(image, rva, page, block_rva,
                                 block.VirtualAddress, block.SizeOfBlock,
                                 dvrt_delta, FALSE))
            return FALSE;
        }
        at += block.SizeOfBlock;
      }
    }
    pos += 12u + bsz;
  }
  return TRUE;
}
#endif

/*
 * the fixups of one page, read from the table in the image itself. a fixup that starts in the page before or ends in
 * the page after is computed from the bytes of the file, and the part of it in this page is written.
 */
static BOOLEAN relocate_page(SYSTEM_IMAGE *image, ULONG rva, PUCHAR page)
{
    ULONG64 delta = (ULONG64)((ULONG_PTR)image->Base - image->Preferred);
    /* the table has no fixups of its own. */
    if (image->RelocSize && rva + PAGE_SIZE > image->RelocRva &&
        rva < image->RelocRva + image->RelocSize)
        return TRUE;
#ifdef __x86_64__
    if (image == &g_images[0] && g_kernel_dvrt_size &&
        rva + PAGE_SIZE > g_kernel_dvrt_rva &&
        rva < g_kernel_dvrt_rva + g_kernel_dvrt_size)
        return TRUE;
#endif
    if (delta && image->RelocSize) {
      for (ULONG at = 0; at + sizeof(IMAGE_BASE_RELOCATION) <= image->RelocSize;) {
          ULONG block_rva = image->RelocRva + at;
          if (!ensure_page(image, block_rva >> PAGE_SHIFT) ||
              !ensure_page(image, (block_rva + sizeof(IMAGE_BASE_RELOCATION) - 1) >> PAGE_SHIFT))
              return FALSE;
          IMAGE_BASE_RELOCATION block;
          memcpy(&block, image->Base + block_rva, sizeof(block));
          if (block.SizeOfBlock < sizeof(block) || block.SizeOfBlock > image->RelocSize - at)
              break;
          if (block.VirtualAddress == rva || block.VirtualAddress + PAGE_SIZE == rva) {
#ifdef __x86_64__
              if (!apply_reloc_block(image, rva, page, block_rva,
                                     block.VirtualAddress, block.SizeOfBlock,
                                     delta, TRUE))
                  return FALSE;
#else
              for (ULONG p = block_rva >> PAGE_SHIFT; p <= (block_rva + block.SizeOfBlock - 1) >> PAGE_SHIFT; p++)
                  if (!ensure_page(image, p))
                      return FALSE;
              const UCHAR *entries = image->Base + block_rva + sizeof(block);
              for (ULONG i = 0; i < (block.SizeOfBlock - sizeof(block)) / sizeof(USHORT); i++) {
                  USHORT entry;
                  memcpy(&entry, entries + i * sizeof(USHORT), sizeof(entry));
                  if ((entry >> 12) != IMAGE_REL_BASED_DIR64)
                      continue;
                  ULONG target = block.VirtualAddress + (entry & 0xFFF);
                  if (target + sizeof(ULONG64) <= rva || target >= rva + PAGE_SIZE)
                      continue;
                  ULONG64 value;
                  if (target >= rva && target + sizeof(ULONG64) <= rva + PAGE_SIZE) {
                      memcpy(&value, page + (target - rva), sizeof(value));
                      value += delta;
                      memcpy(page + (target - rva), &value, sizeof(value));
                      continue;
                  }
                  PUCHAR bytes = HalPhysmap(g_scratch);
                  memset(bytes, 0, 2 * sizeof(ULONG64));
                  ULONG first = PAGE_SIZE - (target & (PAGE_SIZE - 1));
                  if (!read_image(image, target, first, g_scratch) ||
                      !read_image(image, target + first, sizeof(ULONG64) - first, g_scratch + first))
                      return FALSE;
                  memcpy(&value, bytes, sizeof(value));
                  value += delta;
                  memcpy(bytes, &value, sizeof(value));
                  for (ULONG k = 0; k < sizeof(ULONG64); k++)
                      if (target + k >= rva && target + k < rva + PAGE_SIZE)
                          page[target + k - rva] = bytes[k];
              }
#endif
          }
          at += block.SizeOfBlock;
      }
    }
#ifdef __x86_64__
    if (!relocate_kernel_dvrt_page(image, rva, page))
      return FALSE;
#endif
    return TRUE;
}

static BOOLEAN is_runtime_rw_rva(const SYSTEM_IMAGE *image, ULONG rva)
{
  /* without hvci windows keeps driver images writable, as their unpackers expect. */
  if (!VslIsHvciEnabled())
    return TRUE;
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    ULONG ch = sec[i].Characteristics;
    if ((ch & (IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE |
               IMAGE_SCN_MEM_DISCARDABLE)) != IMAGE_SCN_MEM_WRITE)
      continue;
    if (!memcmp(sec[i].Name, "ALMOSTRO", 8) ||
        !memcmp(sec[i].Name, "CFGRO\0\0\0", 8) ||
        !memcmp(sec[i].Name, "CiPolicy", 8))
      continue;
    ULONG vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize
                                          : sec[i].SizeOfRawData;
    if (rva >= sec[i].VirtualAddress &&
        rva - sec[i].VirtualAddress < vsize)
      return TRUE;
  }
  return FALSE;
}

/* the caller holds the fill lock. */
static BOOLEAN ensure_page(SYSTEM_IMAGE *image, ULONG index)
{
  ULONG_PTR va = (ULONG_PTR)image->Base + (ULONG_PTR)index * PAGE_SIZE;
  if (MiReadPte(MiKernelRoot(), va) & MM_PTE_VALID)
    return TRUE;
  ULONG rva = index << PAGE_SHIFT;
  ULONG64 pa = MmAllocatePage();
  if (!pa)
    return FALSE;
  ULONG64 attrs = is_runtime_rw_rva(image, rva) ? MM_KERNEL_RW : MM_KERNEL_RO;
#ifdef MM_PTE_GLOBAL
  attrs |= MM_PTE_GLOBAL;
#endif
  if (!read_image(image, rva, PAGE_SIZE, pa) ||
      !relocate_page(image, rva, HalPhysmap(pa)) ||
      !MiMapPage(MiKernelRoot(), va, pa, attrs)) {
    MmFreePage(pa);
    return FALSE;
  }
  return TRUE;
}

/*
 * a page of such an image that is not there yet is made present, at any irql: for the page fault of a read, and for
 * the routines that ask whether an address is valid or which frame it has. FALSE for any other address.
 */
BOOLEAN MiSystemImageFault(ULONG_PTR va)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_images); i++) {
        SYSTEM_IMAGE *image = &g_images[i];
        ULONG pages = __atomic_load_n(&image->Pages, __ATOMIC_ACQUIRE);
        if (!pages || va < (ULONG_PTR)image->Base || va >= (ULONG_PTR)image->Base + (ULONG_PTR)pages * PAGE_SIZE)
            continue;
        ULONG64 state = KiDisableInterrupts();
        while (__atomic_exchange_n(&g_fill_lock, 1, __ATOMIC_ACQUIRE))
            KiPause();
        BOOLEAN ok = ensure_page(image, (ULONG)((va - (ULONG_PTR)image->Base) >> PAGE_SHIFT));
        __atomic_store_n(&g_fill_lock, 0, __ATOMIC_RELEASE);
        KiRestoreInterrupts(state);
        return ok;
    }
    return FALSE;
}

/* ------------------------------------------------------------------ the records */

/* the file a row stands on, in the rom: \SystemRoot is \Windows there. */
static const MimeRomEntry *row_file(PCSTR path)
{
    static const char root[] = "\\SystemRoot\\";
    if (strncmp(path, root, sizeof(root) - 1))
        return nullptr;
    WCHAR wide[160] = L"\\Windows\\";
    ULONG n = 9;
    PCSTR leaf = leaf_of(path);
    /*
     * the crash dump stack loads its drivers under dump_ names. no file has such a name,
     * and the size, the checksum and the time stamp of the row are those of the driver's file.
     */
    BOOLEAN dump = !_strnicmp(leaf, "dump_", 5);
    for (PCSTR p = path + sizeof(root) - 1; *p && n < RTL_NUMBER_OF(wide); p++) {
        if (dump && p == leaf)
            p += 5;
        wide[n++] = (WCHAR)(UCHAR)*p;
    }
    const MimeRomEntry *rom = n < RTL_NUMBER_OF(wide) ? HalRomFind(wide, n) : nullptr;
    return rom && rom->genuine ? rom : nullptr;
}

static PUCHAR pick_genuine_kernel_va(SIZE_T pages)
{
  ULONG64 span = (ULONG64)pages << PAGE_SHIFT;
  ULONG64 aligned = (span + 0x1FFFFFull) & ~0x1FFFFFull;
  ULONG64 kmin = MIME_KVA_KERNEL + 0x400000ull;
  ULONG64 kmax = MIME_KVA_KERNEL + 0x800000000ull;
  ULONG64 bstart = HalBootInfo->kernel_virt & ~0x1FFFFFull;
  ULONG64 bend = (HalBootInfo->kernel_virt + HalBootInfo->kernel_size +
                  0x1FFFFFull) & ~0x1FFFFFull;
  if (aligned >= kmax - kmin)
    return nullptr;
  ULONG64 slots = (kmax - kmin - aligned) >> 21;
  if (!slots)
    return nullptr;
  for (ULONG attempt = 0; attempt < 64; attempt++) {
    ULONG64 slot = MiRandom() % slots;
    ULONG64 va = kmin + (slot << 21);
    if (va + aligned <= bstart || va >= bend)
      return (PUCHAR)(ULONG_PTR)va;
  }
  if (bend + aligned <= kmax)
    return (PUCHAR)(ULONG_PTR)bend;
  if (bstart >= kmin + aligned)
    return (PUCHAR)(ULONG_PTR)kmin;
  return nullptr;
}

static BOOLEAN prepare(ULONG index)
{
  const SYSTEM_IMAGE_ROW *row = &g_rows[index];
  SYSTEM_IMAGE *image = &g_images[index];
  PCSTR path = row->Path;
  const MimeRomEntry *rom = row_file(path);
  if (!rom)
    return FALSE;
  ULONG chars = (ULONG)strlen(path);
  MimeFsInfo *info = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*info),
                                     KI_TAG('M', 'm', 'S', 'i'));
  PWSTR name = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                               (chars + 1) * sizeof(WCHAR),
                               KI_TAG('M', 'm', 'S', 'i'));
  ULONG64 first = MmAllocatePage(), handle = 0;
  if (!g_scratch)
    g_scratch = MmAllocatePage();
  BOOLEAN ok =
    info && name && first && g_scratch &&
    HalHypercallUnlocked(MIME_HC_GENUINE_OPEN, rom->genuine - 1,
                         HalPhysicalOf(info), 0, 0, 0, 0, &handle) ==
      MIME_HC_STATUS_OK &&
    handle;
  ULONG length = ok && info->size < PAGE_SIZE ? (ULONG)info->size : PAGE_SIZE;
  ULONG64 got = 0;
  ok = ok &&
       HalHypercallUnlocked(MIME_HC_FS_READ, handle, 0, first, length, 0, 0,
                            &got) == MIME_HC_STATUS_OK &&
       got == length;
  MI_IMAGE_INFO parsed;
  ok = ok && NT_SUCCESS(MiParseImageHeaders(HalPhysmap(first), length,
                                            &parsed)) &&
       parsed.Machine == MIME_NATIVE_MACHINE &&
       parsed.BaseFieldWidth == sizeof(ULONG64) &&
       parsed.BaseFieldRva + sizeof(ULONG64) <= PAGE_SIZE;
  PUCHAR page = HalPhysmap(first);
  const IMAGE_NT_HEADERS64 *nt =
    ok ? (const void *)(page + ((const IMAGE_DOS_HEADER *)page)->e_lfanew)
       : nullptr;
  ok = ok &&
       (const UCHAR *)(IMAGE_FIRST_SECTION(nt) +
                       nt->FileHeader.NumberOfSections) <= page + length;
  SIZE_T pages = ok ? BYTES_TO_PAGES(parsed.SizeOfImage) : 0;
  PUCHAR room = nullptr;
  PUCHAR base = nullptr;
  BOOLEAN from_sysva = FALSE;
  if (pages) {
    if (index == 0) {
      base = pick_genuine_kernel_va(pages);
      room = base;
    }
    if (!room) {
      room = MmAllocateSystemVa(pages + 15);
      if (room) {
        from_sysva = TRUE;
        base = (PUCHAR)(((ULONG_PTR)room + 0xFFFFu) & ~(ULONG_PTR)0xFFFFu);
      }
    }
  }
  for (SIZE_T i = 0; room && i < pages; i++) {
    if (!MiWalk(MiKernelRoot(), (ULONG_PTR)base + i * PAGE_SIZE, TRUE, 3))
      ok = FALSE;
  }
  if (!ok || !room) {
    if (from_sysva && room)
      MmFreeSystemVa(room, pages + 15);
    if (handle)
      HalHypercallUnlocked(MIME_HC_FS_CLOSE, handle, 0, 0, 0, 0, 0, nullptr);
    if (first)
      MmFreePage(first);
    if (info)
      ExFreePool(info);
    if (name)
      ExFreePool(name);
    return FALSE;
  }
  ExFreePool(info);
  if (parsed.SizeOfHeaders < PAGE_SIZE)
    memset(page + parsed.SizeOfHeaders, 0, PAGE_SIZE - parsed.SizeOfHeaders);
  ULONG64 stands = (ULONG_PTR)base;
  memcpy(page + parsed.BaseFieldRva, &stands, sizeof(stands));
  ULONG64 hdr_attrs = MM_KERNEL_RO;
#ifdef MM_PTE_GLOBAL
  hdr_attrs |= MM_PTE_GLOBAL;
#endif
  MiMapPage(MiKernelRoot(), (ULONG_PTR)base, first, hdr_attrs);

  image->Base = base;
  image->Handle = handle;
  image->Headers = first;
  image->Preferred = parsed.ImageBase;
  image->SizeOfHeaders = parsed.SizeOfHeaders;
  image->RelocRva =
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC]
      .VirtualAddress;
  image->RelocSize =
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC].Size;
  if ((ULONG64)image->RelocRva + image->RelocSize > parsed.SizeOfImage)
    image->RelocSize = 0;
  image->SlackRva = 0;
  image->SlackLimit = 0;
  image->SlackUsed = 0;

    PKLDR_DATA_TABLE_ENTRY m = &g_records[index];
    for (ULONG i = 0; i <= chars; i++)
        name[i] = (WCHAR)(UCHAR)path[i];
    m->FullDllName.Buffer = name;
    m->FullDllName.Length = (USHORT)(chars * sizeof(WCHAR));
    m->FullDllName.MaximumLength = (USHORT)((chars + 1) * sizeof(WCHAR));
    ULONG leaf = (ULONG)(leaf_of(path) - path);
    m->BaseDllName.Buffer = name + leaf;
    m->BaseDllName.Length = (USHORT)((chars - leaf) * sizeof(WCHAR));
    m->BaseDllName.MaximumLength = (USHORT)(m->BaseDllName.Length + sizeof(WCHAR));
    m->DllBase = base;
    m->EntryPoint = parsed.EntryPoint ? base + parsed.EntryPoint : nullptr;
    m->SizeOfImage = parsed.SizeOfImage;
    IMAGE_DATA_DIRECTORY exceptions = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (exceptions.VirtualAddress && (ULONG64)exceptions.VirtualAddress + exceptions.Size <= parsed.SizeOfImage) {
        m->ExceptionTable = base + exceptions.VirtualAddress;
        m->ExceptionTableSize = exceptions.Size;
    }
    m->CheckSum = parsed.CheckSum;
    m->TimeDateStamp = nt->FileHeader.TimeDateStamp;
    m->SizeOfImageNotRounded = parsed.SizeOfImage;
    m->Flags = row->Flags;
    m->LoadCount = row->LoadCount;
    m->SignatureInfo = 0x001Cu;
    __atomic_store_n(&image->Pages, (ULONG)pages, __ATOMIC_RELEASE);
#ifdef __x86_64__
    if (index == 0) {
      IMAGE_DATA_DIRECTORY lc =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG];
      ULONG lc_size = 0;
      ULONG dvrt_off = 0;
      USHORT dvrt_sec = 0;
      if (lc.VirtualAddress &&
          (ULONG64)lc.VirtualAddress + 0xE8u <= parsed.SizeOfImage &&
          read_sysimage_bytes(image, parsed.SizeOfImage, lc.VirtualAddress,
                              &lc_size, sizeof(lc_size)) &&
          lc_size >= 0xE8u &&
          read_sysimage_bytes(image, parsed.SizeOfImage,
                              lc.VirtualAddress + 0xE0u, &dvrt_off,
                              sizeof(dvrt_off)) &&
          read_sysimage_bytes(image, parsed.SizeOfImage,
                              lc.VirtualAddress + 0xE4u, &dvrt_sec,
                              sizeof(dvrt_sec)) &&
          dvrt_sec > 0 && dvrt_sec <= nt->FileHeader.NumberOfSections) {
        const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
        ULONG dvrt_rva = sec[dvrt_sec - 1u].VirtualAddress + dvrt_off;
        ULONG ver = 0;
        ULONG dsz = 0;
        if ((ULONG64)dvrt_rva + 8u <= parsed.SizeOfImage &&
            read_sysimage_bytes(image, parsed.SizeOfImage, dvrt_rva, &ver,
                                sizeof(ver)) &&
            read_sysimage_bytes(image, parsed.SizeOfImage, dvrt_rva + 4u, &dsz,
                                sizeof(dsz)) &&
            ver == 1u && dsz >= 12u &&
            (ULONG64)dvrt_rva + 8u + dsz <= parsed.SizeOfImage) {
          g_kernel_dvrt_rva = dvrt_rva + 8u;
          g_kernel_dvrt_size = dsz;
        }
      }
    }
#endif
    resolve_image_calls(index);
    return TRUE;
}

static BOOLEAN driver_exists(PCWSTR name)
{
  UNICODE_STRING n;
  RtlInitUnicodeString(&n, name);
  PDRIVER_OBJECT driver = nullptr;
  if (!NT_SUCCESS(ObReferenceObjectByName(&n, OBJ_CASE_INSENSITIVE, nullptr, 0,
                                          IoDriverObjectType, KernelMode,
                                          nullptr, (PVOID *)&driver)))
    return FALSE;
  ObDereferenceObject(driver);
  return TRUE;
}

static BOOLEAN gpu_vendor_present(ULONG vendor)
{
  if (!HalBootInfo)
    return FALSE;
  for (ULONG i = 0; i < HalBootInfo->gpu_count && i < MIME_BOOT_GPUS; i++) {
    if (HalBootInfo->gpus[i].vendor == vendor)
      return TRUE;
  }
  return FALSE;
}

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
    if ((s[i] == 'X' || s[i] == 'x') && (s[i + 1] == 'e' || s[i + 1] == 'E'))
      return TRUE;
    if ((s[i] == 'A' || s[i] == 'a') && (s[i + 1] == 'r' || s[i + 1] == 'R') &&
        (s[i + 2] == 'c' || s[i + 2] == 'C'))
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN intel_gpu_has_gen12_plus(void)
{
  if (!HalBootInfo)
    return FALSE;
  for (ULONG i = 0; i < HalBootInfo->gpu_count && i < MIME_BOOT_GPUS; i++) {
    if (HalBootInfo->gpus[i].vendor == 0x8086u &&
        intel_is_gen12_plus(&HalBootInfo->gpus[i]))
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN intel_gpu_has_legacy(void)
{
  if (!HalBootInfo)
    return FALSE;
  for (ULONG i = 0; i < HalBootInfo->gpu_count && i < MIME_BOOT_GPUS; i++) {
    if (HalBootInfo->gpus[i].vendor == 0x8086u &&
        !intel_is_gen12_plus(&HalBootInfo->gpus[i]))
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN nvme_present(void)
{
  if (HalBootInfo && HalBootInfo->drive.is_nvme)
    return TRUE;
  const IOP_PCI_DEVICE *list = nullptr;
  ULONG count = IopPciDevices(&list);
  for (ULONG i = 0; i < count; i++) {
    if (list[i].Class == 0x01 && list[i].Subclass == 0x08)
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN row_vendor_allowed(PCSTR path)
{
  PCSTR leaf = leaf_of(path);
  if (!_stricmp(leaf, "winhv.sys"))
    return VslIsVsmEnabled();
  if (!_stricmp(leaf, "stornvme.sys") || !_stricmp(leaf, "nvmedisk.sys") ||
      !_stricmp(leaf, "dump_stornvme.sys"))
    return nvme_present();
  if (!_stricmp(leaf, "nvlddmkm.sys"))
    return gpu_vendor_present(0x10DEu);
  if (!_stricmp(leaf, "amdkmdag.sys"))
    return gpu_vendor_present(0x1002u);
  if (!_stricmp(leaf, "igdkmdn64.sys"))
    return intel_gpu_has_gen12_plus();
  if (!_stricmp(leaf, "igdkmd64.sys"))
    return intel_gpu_has_legacy();
#if defined(__x86_64__)
  PCSTR vendor = KiProcessorVendor();
  BOOLEAN intel = !strcmp(vendor, "GenuineIntel") ||
                  !strcmp(vendor, "CentaurHauls") ||
                  !strcmp(vendor, "  Shanghai  ");
  BOOLEAN amd = !strcmp(vendor, "AuthenticAMD") ||
                !strcmp(vendor, "HygonGenuine");
  if (!_stricmp(leaf, "processr.sys"))
    return !intel && !amd;
  if (!_stricmp(leaf, "mcupdate_AuthenticAMD.dll"))
    return amd && !VslIsVsmEnabled();
  if (!_stricmp(leaf, "mcupdate_GenuineIntel.dll"))
    return intel && !VslIsVsmEnabled();
  if (!_stricmp(leaf, "amdppm.sys") || !_stricmp(leaf, "amdwps.sys"))
    return amd;
  if (!_stricmp(leaf, "intelppm.sys") || !_stricmp(leaf, "intelpep.sys") ||
      !_stricmp(leaf, "IntelPMT.sys"))
    return intel;
#endif
  return TRUE;
}

static BOOLEAN driver_name_matches_module(PCUNICODE_STRING driver_name,
                                          PCUNICODE_STRING base_name)
{
  ULONG dn = driver_name->Length / sizeof(WCHAR);
  ULONG start = dn;
  while (start > 0 && driver_name->Buffer[start - 1] != L'\\')
    start--;
  ULONG stem = dn - start;
  ULONG bn = base_name->Length / sizeof(WCHAR);
  if (!stem || bn != stem + 4)
    return FALSE;
  for (ULONG i = 0; i < stem; i++) {
    if (fold(driver_name->Buffer[start + i]) != fold(base_name->Buffer[i]))
      return FALSE;
  }
  static const WCHAR ext[4] = {L'.', L's', L'y', L's'};
  for (ULONG i = 0; i < 4; i++) {
    if (fold(base_name->Buffer[stem + i]) != ext[i])
      return FALSE;
  }
  return TRUE;
}

#ifndef __x86_64__
static BOOLEAN find_code_slack(SYSTEM_IMAGE *image,
                               PKLDR_DATA_TABLE_ENTRY entry, ULONG need_bytes)
{
  if (image->SlackRva)
    return image->SlackLimit - image->SlackRva >= image->SlackUsed + need_bytes;
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    ULONG ch = sec[i].Characteristics;
    if ((ch & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_DISCARDABLE)) !=
        IMAGE_SCN_MEM_EXECUTE)
      continue;
    ULONG vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize
                                          : sec[i].SizeOfRawData;
    ULONG span = sec[i].SizeOfRawData > vsize ? sec[i].SizeOfRawData : vsize;
    if (sec[i].VirtualAddress >= entry->SizeOfImage ||
        span > entry->SizeOfImage - sec[i].VirtualAddress)
      continue;
    ULONG sec_end = sec[i].VirtualAddress + span;
    ULONG page_end = (sec_end + PAGE_SIZE - 1u) & ~(PAGE_SIZE - 1u);
    ULONG slack = (sec_end + 15u) & ~15u;
    if (page_end > entry->SizeOfImage || page_end <= slack ||
        page_end - slack < need_bytes)
      continue;
    ULONG_PTR va = (ULONG_PTR)image->Base + slack;
    if (!MiSystemImageFault(va))
      continue;
    ULONG64 pte = MiReadPte(MiKernelRoot(), va);
    if (!(pte & MM_PTE_VALID))
      continue;
    PUCHAR bytes = HalPhysmap(pte & MM_PTE_ADDR_MASK) + (slack & 0xFFFu);
    ULONG avail = page_end - slack;
    BOOLEAN clean = TRUE;
    for (ULONG k = 0; k < avail; k++) {
      if (bytes[k] != 0) {
        clean = FALSE;
        break;
      }
    }
    if (!clean)
      continue;
    image->SlackRva = slack;
    image->SlackLimit = page_end;
    image->SlackUsed = 0;
    return TRUE;
  }
  return FALSE;
}
#endif

#ifdef __x86_64__
static ULONG_PTR pick_driver_dispatch_va(const SYSTEM_IMAGE *image,
                                         PKLDR_DATA_TABLE_ENTRY entry,
                                         BOOLEAN is_kernel,
                                         ULONG *pdata_cursor,
                                         ULONG *text_cursor)
{
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  if (!nt)
    return 0;
  ULONG_PTR base = (ULONG_PTR)image->Base;
  ULONG ep_rva = entry->EntryPoint
                   ? (ULONG)((ULONG_PTR)entry->EntryPoint - base)
                   : 0;
  IMAGE_DATA_DIRECTORY pdata =
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
  if (pdata.VirtualAddress && pdata.Size >= 12u) {
    ULONG count = pdata.Size / 12u;
    while (*pdata_cursor < count) {
      ULONG idx = (*pdata_cursor)++;
      ULONG rf[3] = {};
      if (!read_sysimage_bytes(image, entry->SizeOfImage,
                               pdata.VirtualAddress + idx * 12u, rf,
                               sizeof(rf)))
        break;
      ULONG rva = rf[0];
      if (!rva || rva >= entry->SizeOfImage || rva == ep_rva)
        continue;
      if (is_kernel && (rva < 0x700000u || (rva >= 0x6B0000u && rva < 0x6C3000u)))
        continue;
      if (!is_exec_rva(image, rva))
        continue;
      ULONG_PTR va = base + rva;
      if (MiSystemImageCallTarget(va))
        continue;
      return va;
    }
  }
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    ULONG ch = sec[i].Characteristics;
    if ((ch & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_DISCARDABLE)) !=
        IMAGE_SCN_MEM_EXECUTE)
      continue;
    ULONG vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize
                                          : sec[i].SizeOfRawData;
    ULONG start = sec[i].VirtualAddress;
    if (is_kernel && start < 0x700000u)
      continue;
    while (*text_cursor + 16u <= vsize) {
      ULONG rva = start + *text_cursor;
      *text_cursor += 16u;
      if (rva >= entry->SizeOfImage || rva == ep_rva)
        continue;
      ULONG_PTR va = base + rva;
      if (MiSystemImageCallTarget(va))
        continue;
      return va;
    }
  }
  return 0;
}
#endif

static void install_driver_trampolines(PDRIVER_OBJECT driver,
                                       PKLDR_DATA_TABLE_ENTRY entry)
{
  if (!driver || !entry || !MiIsSystemImageRecord(entry))
    return;
  PKLDR_DATA_TABLE_ENTRY kernel = MiKernelModule();
  PKLDR_DATA_TABLE_ENTRY bk = MiBackingKernelModule();
  SYSTEM_IMAGE *image = &g_images[entry - g_records];
  if (!image->Base || !image->Headers)
    return;

  ULONG_PTR entry_base = (ULONG_PTR)entry->DllBase;
  ULONG_PTR entry_end = entry_base + entry->SizeOfImage;
  if (entry->EntryPoint && (ULONG_PTR)entry->EntryPoint >= entry_base &&
      (ULONG_PTR)entry->EntryPoint < entry_end) {
    ULONG_PTR cur_init = (ULONG_PTR)driver->DriverInit;
    if (!cur_init || cur_init < entry_base || cur_init >= entry_end) {
      PKLDR_DATA_TABLE_ENTRY init_owner =
        cur_init ? MiLookupModule(cur_init) : nullptr;
      if (!cur_init || init_owner == bk || MiIsBackingModule(init_owner))
        driver->DriverInit = (PDRIVER_INITIALIZE)entry->EntryPoint;
    }
  }

  PDRIVER_DISPATCH gen_invalid = MiKernelInvalidDeviceRequest();
  for (ULONG m = 0; m <= IRP_MJ_MAXIMUM_FUNCTION; m++) {
    if (driver->MajorFunction[m] == IopInvalidDeviceRequest &&
        gen_invalid != IopInvalidDeviceRequest) {
      driver->MajorFunction[m] = gen_invalid;
    }
  }

#ifdef __x86_64__
  PDRIVER_DISPATCH uniq[IRP_MJ_MAXIMUM_FUNCTION + 1];
  PDRIVER_DISPATCH uniq_va[IRP_MJ_MAXIMUM_FUNCTION + 1];
  ULONG uniq_count = 0;
  ULONG pdata_cursor = 0;
  ULONG text_cursor = 0;
  BOOLEAN is_kernel = (entry == kernel);
  for (ULONG m = 0; m <= IRP_MJ_MAXIMUM_FUNCTION; m++) {
    PDRIVER_DISPATCH fn = driver->MajorFunction[m];
    if (!fn || fn == IopInvalidDeviceRequest || fn == gen_invalid)
      continue;
    ULONG_PTR fn_va = (ULONG_PTR)fn;
    if (fn_va >= entry_base && fn_va < entry_end)
      continue;
    PKLDR_DATA_TABLE_ENTRY owner = MiLookupModule(fn_va);
    if (owner != kernel && owner != bk && !MiIsBackingModule(owner))
      continue;
    PDRIVER_DISPATCH mapped = nullptr;
    for (ULONG k = 0; k < uniq_count; k++) {
      if (uniq[k] == fn) {
        mapped = uniq_va[k];
        break;
      }
    }
    if (!mapped) {
      ULONG_PTR va = pick_driver_dispatch_va(image, entry, is_kernel,
                                             &pdata_cursor, &text_cursor);
      if (!va)
        continue;
      add_call_entry(va, (PVOID)fn, "IrpDispatch");
      mapped = (PDRIVER_DISPATCH)va;
      uniq[uniq_count] = fn;
      uniq_va[uniq_count] = mapped;
      uniq_count++;
    }
    driver->MajorFunction[m] = mapped;
  }
  return;
#else
  if (!kernel || entry == kernel)
    return;
  PDRIVER_DISPATCH uniq[IRP_MJ_MAXIMUM_FUNCTION + 1];
  ULONG uniq_count = 0;
  for (ULONG m = 0; m <= IRP_MJ_MAXIMUM_FUNCTION; m++) {
    PDRIVER_DISPATCH fn = driver->MajorFunction[m];
    if (!fn || fn == IopInvalidDeviceRequest || fn == gen_invalid)
      continue;
    PKLDR_DATA_TABLE_ENTRY owner = MiLookupModule((ULONG_PTR)fn);
    if (owner != kernel && owner != bk && !MiIsBackingModule(owner))
      continue;
    BOOLEAN seen = FALSE;
    for (ULONG k = 0; k < uniq_count; k++) {
      if (uniq[k] == fn) {
        seen = TRUE;
        break;
      }
    }
    if (!seen)
      uniq[uniq_count++] = fn;
  }
  if (!uniq_count)
    return;
  if (!find_code_slack(image, entry, uniq_count * 16u))
    return;
  ULONG_PTR slack_va = (ULONG_PTR)image->Base + image->SlackRva;
  ULONG64 pte = MiReadPte(MiKernelRoot(), slack_va);
  if (!(pte & MM_PTE_VALID))
    return;
  ULONG64 pa = pte & MM_PTE_ADDR_MASK;
  PUCHAR tramp = HalPhysmap(pa) + (image->SlackRva & 0xFFFu);
  ULONG cap = image->SlackLimit - image->SlackRva;
  for (ULONG m = 0; m <= IRP_MJ_MAXIMUM_FUNCTION; m++) {
    PDRIVER_DISPATCH fn = driver->MajorFunction[m];
    if (!fn || fn == IopInvalidDeviceRequest || fn == gen_invalid)
      continue;
    PKLDR_DATA_TABLE_ENTRY owner = MiLookupModule((ULONG_PTR)fn);
    if (owner != kernel && owner != bk && !MiIsBackingModule(owner))
      continue;
    ULONG64 target = (ULONG64)(ULONG_PTR)fn;
    ULONG stub_off = ~0u;
    for (ULONG off = 0; off + 16u <= image->SlackUsed; off += 16u) {
      ULONG64 existing = 0;
      memcpy(&existing, tramp + off + 8, sizeof(existing));
      if (existing == target) {
        stub_off = off;
        break;
      }
    }
    if (stub_off == ~0u) {
      if (image->SlackUsed + 16u > cap)
        break;
      stub_off = image->SlackUsed;
      PUCHAR dst = tramp + stub_off;
      ULONG insns[2] = {0x58000050u, 0xD61F0200u};
      memcpy(dst, insns, sizeof(insns));
      memcpy(dst + 8, &target, sizeof(target));
      image->SlackUsed += 16u;
    }
    driver->MajorFunction[m] =
      (PDRIVER_DISPATCH)(image->Base + image->SlackRva + stub_off);
  }
  MiMapPage(MiKernelRoot(), slack_va & ~(ULONG_PTR)(PAGE_SIZE - 1), pa,
            MM_KERNEL_RX);
  KiFlushInstructionCache();
#endif
}

static BOOLEAN is_basic_display_record(PKLDR_DATA_TABLE_ENTRY m)
{
  if (!m || !MiIsSystemImageRecord(m))
    return FALSE;
  return !_stricmp(leaf_of(g_rows[m - g_records].Path), "BasicDisplay.sys");
}

static BOOLEAN sysimage_leaf_active(PCSTR leaf)
{
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_rows); i++) {
    if (g_images[i].Entry && !_stricmp(leaf_of(g_rows[i].Path), leaf))
      return TRUE;
  }
  return FALSE;
}

static void bind_driver_to_module(PCWSTR path, PKLDR_DATA_TABLE_ENTRY entry)
{
  UNICODE_STRING n;
  RtlInitUnicodeString(&n, path);
  PDRIVER_OBJECT driver = nullptr;
  if (!NT_SUCCESS(ObReferenceObjectByName(&n, OBJ_CASE_INSENSITIVE, nullptr, 0,
                                          IoDriverObjectType, KernelMode,
                                          nullptr, (PVOID *)&driver)))
    return;
  if (!driver->DriverSection || driver->DriverSection == MiKernelModule() ||
      MiIsBackingModule(driver->DriverSection) ||
      (is_basic_display_record(driver->DriverSection) &&
       !is_basic_display_record(entry))) {
    driver->DriverStart = entry->DllBase;
    driver->DriverSize = entry->SizeOfImage;
    driver->DriverSection = entry;
  }
  if (driver->DriverSection == entry)
    install_driver_trampolines(driver, entry);
  ObDereferenceObject(driver);
}

static void bind_row_driver(PCSTR path, PKLDR_DATA_TABLE_ENTRY entry)
{
  PCSTR leaf = leaf_of(path);
  if (!_stricmp(leaf, "ntoskrnl.exe")) {
    static const PCWSTR kernel_drivers[] = {
      L"\\Driver\\PnpManager",
      L"\\Driver\\camera",
      L"\\Driver\\xinputhid",
      L"\\Driver\\HDAudBus",
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(kernel_drivers); i++)
      bind_driver_to_module(kernel_drivers[i], entry);
    return;
  }
  if (!_strnicmp(leaf, "dump_", 5))
    return;
  SIZE_T len = strlen(leaf);
  if (len <= 4 || len - 4 >= 64 || _stricmp(leaf + len - 4, ".sys"))
    return;
  SIZE_T stem = len - 4;
  WCHAR obj[96];
  static const PCWSTR prefixes[] = {L"\\Driver\\", L"\\FileSystem\\"};
  for (ULONG p = 0; p < RTL_NUMBER_OF(prefixes); p++) {
    SIZE_T plen = wcslen(prefixes[p]);
    memcpy(obj, prefixes[p], plen * sizeof(WCHAR));
    for (SIZE_T i = 0; i < stem; i++)
      obj[plen + i] = (WCHAR)(UCHAR)leaf[i];
    obj[plen + stem] = 0;
    bind_driver_to_module(obj, entry);
  }
  if (!_stricmp(leaf, "processr.sys"))
    bind_driver_to_module(L"\\Driver\\Processor", entry);
  if (!_stricmp(leaf, "BasicDisplay.sys")) {
    static const struct {
      PCWSTR Driver;
      PCSTR Leaf;
    } gpu_drivers[] = {
      {L"\\Driver\\nvlddmkm", "nvlddmkm.sys"},
      {L"\\Driver\\amdkmdag", "amdkmdag.sys"},
      {L"\\Driver\\igdkmd64", "igdkmd64.sys"},
      {L"\\Driver\\igdkmdn64", "igdkmdn64.sys"},
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(gpu_drivers); i++) {
      if (!sysimage_leaf_active(gpu_drivers[i].Leaf))
        bind_driver_to_module(gpu_drivers[i].Driver, entry);
    }
  }
}

void MiBindDriverObject(PDRIVER_OBJECT driver)
{
  if (!driver)
    return;
  PKLDR_DATA_TABLE_ENTRY found = nullptr;
  MiLockLoadedModules();
  if (driver->DriverName.Buffer && driver->DriverName.Length) {
    PLIST_ENTRY head = MiLoadedModuleList();
    for (PLIST_ENTRY l = head->Flink; l != head; l = l->Flink) {
      PKLDR_DATA_TABLE_ENTRY m =
        CONTAINING_RECORD(l, KLDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
      if (driver_name_matches_module(&driver->DriverName, &m->BaseDllName)) {
        found = m;
        break;
      }
    }
  }
  if (!found && driver->DriverInit)
    found = MiLookupModule((ULONG_PTR)driver->DriverInit);
  if (found && MiIsBackingModule(found)) {
    PKLDR_DATA_TABLE_ENTRY sh = MiShadowForBackingModule(found);
    found = sh ? sh
               : ((found == MiBackingKernelModule()) ? MiKernelModule()
                                                     : nullptr);
  }
  if (!found)
    found = MiKernelModule();
  MiUnlockLoadedModules();
  if (found) {
    driver->DriverStart = found->DllBase;
    driver->DriverSize = found->SizeOfImage;
    driver->DriverSection = found;
    if (MiIsSystemImageRecord(found)) {
      ExAcquireFastMutex(&g_sync_lock);
      install_driver_trampolines(driver, found);
      ExReleaseFastMutex(&g_sync_lock);
    }
  }
}

/* the link a record of a row goes after: the record of the closest row before it that is listed. */
static PLIST_ENTRY place_of(ULONG index)
{
  PLIST_ENTRY head = MiLoadedModuleList();
  if (!index)
    return head;
  while (index--) {
    if (g_images[index].Entry)
      return &g_images[index].Entry->InLoadOrderLinks;
  }
  return head->Blink;
}

/*
 * where the record of an image mime loaded goes in the list, called with the list locked: at the place of its row
 * with the flags and the count of the row, or at the end.
 */
PLIST_ENTRY MiPlaceLoadedModule(PKLDR_DATA_TABLE_ENTRY module)
{
  PLIST_ENTRY head = MiLoadedModuleList();
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_rows); i++) {
    if (g_images[i].Entry ||
        !leaf_is(leaf_of(g_rows[i].Path), &module->BaseDllName))
      continue;
    g_images[i].Entry = module;
    module->Flags = g_rows[i].Flags;
    module->LoadCount = g_rows[i].LoadCount;
    return i ? place_of(i) : head;
  }
  return head->Blink;
}

/* an image mime loaded leaves the list, called with the list locked. */
void MiForgetLoadedModule(PKLDR_DATA_TABLE_ENTRY module)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_images); i++)
        if (g_images[i].Entry == module)
            g_images[i].Entry = nullptr;
}

static BOOLEAN row_has_backing_image(ULONG index)
{
  PCSTR leaf = leaf_of(g_rows[index].Path);
  ULONG count = __atomic_load_n(&g_backing_image_count, __ATOMIC_ACQUIRE);
  for (ULONG b = 0; b < count; b++) {
    if (g_backing_images[b] &&
        leaf_is(leaf, &g_backing_images[b]->BaseDllName))
      return TRUE;
  }
  return FALSE;
}

void MiSyncSystemImages(void)
{
  ExAcquireFastMutex(&g_sync_lock);
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_rows); i++) {
    SYSTEM_IMAGE *image = &g_images[i];
    PKLDR_DATA_TABLE_ENTRY own = &g_records[i];
    if (g_rows[i].Object && g_rows[i].Object[0] == L'*')
      continue;
    BOOLEAN wanted = row_has_backing_image(i) ||
                     (row_vendor_allowed(g_rows[i].Path) &&
                      (!g_rows[i].Object || driver_exists(g_rows[i].Object)));
    if (wanted && !image->Tried && !image->Entry) {
      image->Tried = TRUE;
      prepare(i);
    }
    BOOLEAN added = FALSE;
    MiLockLoadedModules();
    if (wanted && !image->Entry && image->Pages) {
      InsertHeadList(place_of(i), &own->InLoadOrderLinks);
      image->Entry = own;
      added = TRUE;
    }
    else if (!wanted && image->Entry == own) {
      RemoveEntryList(&own->InLoadOrderLinks);
      image->Entry = nullptr;
    }
    PKLDR_DATA_TABLE_ENTRY active = image->Entry;
    MiUnlockLoadedModules();
    if (added && own->BaseDllName.Buffer && own->BaseDllName.Length)
      MiPiDDBCacheInsert(&own->BaseDllName, own->TimeDateStamp, STATUS_SUCCESS);
    if (active) {
      bind_row_driver(g_rows[i].Path, active);
    }
  }
  ExReleaseFastMutex(&g_sync_lock);
  MiSyncSystemGlobals();
  ExAcquireFastMutex(&g_sync_lock);
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_rows); i++) {
    if (g_images[i].Entry) {
      bind_row_driver(g_rows[i].Path, g_images[i].Entry);
    }
  }
  ExReleaseFastMutex(&g_sync_lock);
}

void MiInitializeSystemImages(void)
{
  ExInitializeFastMutex(&g_sync_lock);
  g_records = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*g_records) * RTL_NUMBER_OF(g_rows),
    KI_TAG('L', 'd', 'r', 'E'));
  MiCallEntries = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*MiCallEntries) * CALL_ENTRY_CAPACITY,
    KI_TAG('M', 'm', 'S', 'i'));
  MiCallHash = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*MiCallHash) * CALL_HASH_SLOTS,
    KI_TAG('M', 'm', 'S', 'i'));
}

BOOLEAN MiEnsureSystemImage(PCUNICODE_STRING base_name, PULONG flags_out,
                            PUSHORT load_count_out)
{
  if (!base_name || !base_name->Length)
    return FALSE;
  ULONG found = ~0u;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_rows); i++) {
    if (g_rows[i].Object && g_rows[i].Object[0] == L'*')
      continue;
    if (leaf_is(leaf_of(g_rows[i].Path), base_name)) {
      found = i;
      break;
    }
  }
  if (found == ~0u)
    return FALSE;
  ExAcquireFastMutex(&g_sync_lock);
  SYSTEM_IMAGE *image = &g_images[found];
  PKLDR_DATA_TABLE_ENTRY own = &g_records[found];
  if (!image->Tried && !image->Entry) {
    image->Tried = TRUE;
    prepare(found);
  }
  MiLockLoadedModules();
  if (!image->Entry && image->Pages) {
    InsertHeadList(place_of(found), &own->InLoadOrderLinks);
    image->Entry = own;
  }
  BOOLEAN ok = image->Entry == own && image->Pages != 0;
  MiUnlockLoadedModules();
  ExReleaseFastMutex(&g_sync_lock);
  if (ok) {
    if (flags_out)
      *flags_out = g_rows[found].Flags;
    if (load_count_out)
      *load_count_out = g_rows[found].LoadCount;
  }
  return ok;
}

static BOOLEAN is_writable_data_rva(const SYSTEM_IMAGE *image, ULONG rva,
                                    ULONG len)
{
  if (!len || !image->Headers)
    return FALSE;
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    ULONG ch = sec[i].Characteristics;
    if (!(ch & IMAGE_SCN_MEM_WRITE) || (ch & IMAGE_SCN_MEM_EXECUTE))
      continue;
    ULONG vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize
                                          : sec[i].SizeOfRawData;
    if (rva >= sec[i].VirtualAddress &&
        (ULONG64)(rva - sec[i].VirtualAddress) + len <= vsize)
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN is_exec_rva(const SYSTEM_IMAGE *image, ULONG rva)
{
  if (!image->Headers)
    return FALSE;
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    ULONG ch = sec[i].Characteristics;
    if (!(ch & IMAGE_SCN_MEM_EXECUTE) || (ch & IMAGE_SCN_MEM_DISCARDABLE))
      continue;
    ULONG vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize
                                          : sec[i].SizeOfRawData;
    if (rva >= sec[i].VirtualAddress &&
        rva - sec[i].VirtualAddress < vsize)
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN make_sysimage_range_rw(const SYSTEM_IMAGE *image,
                                      ULONG image_size, ULONG rva, ULONG len)
{
  if (!len || (ULONG64)rva + len > image_size ||
      !is_writable_data_rva(image, rva, len))
    return FALSE;
  ULONG first = rva >> PAGE_SHIFT;
  ULONG last = (rva + len - 1u) >> PAGE_SHIFT;
  for (ULONG pg = first; pg <= last; pg++) {
    ULONG_PTR va = (ULONG_PTR)image->Base + (ULONG_PTR)pg * PAGE_SIZE;
    if (!(MiReadPte(MiKernelRoot(), va) & MM_PTE_VALID) &&
        !MiSystemImageFault(va))
      return FALSE;
    ULONG64 pte = MiReadPte(MiKernelRoot(), va);
    if (!(pte & MM_PTE_VALID))
      return FALSE;
    ULONG64 rw_attrs = MM_KERNEL_RW;
#ifdef MM_PTE_GLOBAL
    rw_attrs |= MM_PTE_GLOBAL;
#endif
    MiMapPage(MiKernelRoot(), va, pte & MM_PTE_ADDR_MASK, rw_attrs);
  }
  return TRUE;
}

static BOOLEAN write_sysimage_data(const SYSTEM_IMAGE *image, ULONG image_size,
                                   ULONG rva, const void *src, ULONG len)
{
  if (!len || (ULONG64)rva + len > image_size ||
      !is_writable_data_rva(image, rva, len))
    return FALSE;
  const UCHAR *in = (const UCHAR *)src;
  ULONG done = 0;
  while (done < len) {
    ULONG cur = rva + done;
    ULONG_PTR va = (ULONG_PTR)image->Base + cur;
    if (!(MiReadPte(MiKernelRoot(), va) & MM_PTE_VALID) &&
        !MiSystemImageFault(va))
      return FALSE;
    ULONG64 pte = MiReadPte(MiKernelRoot(), va);
    if (!(pte & MM_PTE_VALID))
      return FALSE;
    ULONG off = cur & (PAGE_SIZE - 1u);
    ULONG chunk = PAGE_SIZE - off;
    if (chunk > len - done)
      chunk = len - done;
    memcpy((PUCHAR)HalPhysmap(pte & MM_PTE_ADDR_MASK) + off, in + done, chunk);
    done += chunk;
  }
  return TRUE;
}

#ifdef __x86_64__
static BOOLEAN write_sysimage_ro(const SYSTEM_IMAGE *image, ULONG image_size,
                                 ULONG rva, const void *src, ULONG len)
{
  if (!len || (ULONG64)rva + len > image_size || !image->Headers)
    return FALSE;
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
  BOOLEAN ok = FALSE;
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    ULONG ch = sec[i].Characteristics;
    if (ch & IMAGE_SCN_MEM_EXECUTE)
      continue;
    ULONG vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize
                                          : sec[i].SizeOfRawData;
    if (rva >= sec[i].VirtualAddress &&
        (ULONG64)(rva - sec[i].VirtualAddress) + len <= vsize) {
      ok = TRUE;
      break;
    }
  }
  if (!ok)
    return FALSE;
  const UCHAR *in = (const UCHAR *)src;
  ULONG done = 0;
  while (done < len) {
    ULONG cur = rva + done;
    ULONG_PTR va = (ULONG_PTR)image->Base + cur;
    if (!(MiReadPte(MiKernelRoot(), va) & MM_PTE_VALID) &&
        !MiSystemImageFault(va))
      return FALSE;
    ULONG64 pte = MiReadPte(MiKernelRoot(), va);
    if (!(pte & MM_PTE_VALID))
      return FALSE;
    ULONG off = cur & (PAGE_SIZE - 1u);
    ULONG chunk = PAGE_SIZE - off;
    if (chunk > len - done)
      chunk = len - done;
    memcpy((PUCHAR)HalPhysmap(pte & MM_PTE_ADDR_MASK) + off, in + done, chunk);
    done += chunk;
  }
  return TRUE;
}
#endif

PKLDR_DATA_TABLE_ENTRY MiEnsureKernelImage(PULONG flags_out,
                                           PUSHORT load_count_out)
{
  ExAcquireFastMutex(&g_sync_lock);
  SYSTEM_IMAGE *image = &g_images[0];
  PKLDR_DATA_TABLE_ENTRY own = &g_records[0];
  if (!image->Tried && !image->Entry) {
    image->Tried = TRUE;
    prepare(0);
  }
  if (!image->Entry && image->Pages) {
    ULONG list_rva =
      resolve_export_rva(image, own->SizeOfImage, "PsLoadedModuleList");
    ULONG res_rva =
      resolve_export_rva(image, own->SizeOfImage, "PsLoadedModuleResource");
    PLIST_ENTRY list_ptr = nullptr;
    PERESOURCE res_ptr = nullptr;
    if (list_rva &&
        make_sysimage_range_rw(image, own->SizeOfImage, list_rva,
                               sizeof(LIST_ENTRY)))
      list_ptr = (PLIST_ENTRY)(image->Base + list_rva);
    if (res_rva &&
        make_sysimage_range_rw(image, own->SizeOfImage, res_rva,
                               sizeof(ERESOURCE)))
      res_ptr = (PERESOURCE)(image->Base + res_rva);
    if (list_ptr || res_ptr)
      MiAdoptLoadedModuleList(list_ptr, res_ptr);
  }
  MiLockLoadedModules();
  if (!image->Entry && image->Pages) {
    InsertHeadList(MiLoadedModuleList(), &own->InLoadOrderLinks);
    image->Entry = own;
  }
  BOOLEAN ok = image->Entry == own && image->Pages != 0;
  MiUnlockLoadedModules();
  ExReleaseFastMutex(&g_sync_lock);
  if (!ok)
    return nullptr;
#ifdef __x86_64__
  if (own->TimeDateStamp == 0xFDA9ED74u && 0xFDA4E8u <= own->SizeOfImage) {
    PERESOURCE lock = nullptr;
    PLIST_ENTRY list = nullptr;
    PVOID avl = nullptr;
    if (make_sysimage_range_rw(image, own->SizeOfImage, 0xF8B8E0u,
                               sizeof(ERESOURCE))) {
      lock = (PERESOURCE)((PUCHAR)own->DllBase + 0xF8B8E0ull);
      memset(lock, 0, sizeof(*lock));
      ExInitializeResourceLite(lock);
    }
    if (make_sysimage_range_rw(image, own->SizeOfImage, 0xFDA078u,
                               sizeof(LIST_ENTRY))) {
      list = (PLIST_ENTRY)((PUCHAR)own->DllBase + 0xFDA078ull);
    }
    if (make_sysimage_range_rw(image, own->SizeOfImage, 0xFDA480u, 0x68u)) {
      avl = (PVOID)((PUCHAR)own->DllBase + 0xFDA480ull);
    }
    if (list && avl) {
      MiPiDDBCacheInit(lock, list, avl,
                       (PUCHAR)own->DllBase + 0x95DDF0ull,
                       (PUCHAR)own->DllBase + 0xAA4B00ull,
                       (PUCHAR)own->DllBase + 0xAB9150ull);
      if (own->BaseDllName.Buffer && own->BaseDllName.Length)
        MiPiDDBCacheInsert(&own->BaseDllName, own->TimeDateStamp,
                           STATUS_SUCCESS);
    }
    if (make_sysimage_range_rw(image, own->SizeOfImage, 0xEF5488u, 0x10u)) {
      MiAdoptUnloadedDrivers((PVOID *)((PUCHAR)own->DllBase + 0xEF5490ull),
                             (PULONG)((PUCHAR)own->DllBase + 0xEF5488ull));
    }
  }
#endif
  if (flags_out)
    *flags_out = g_rows[0].Flags;
  if (load_count_out)
    *load_count_out = g_rows[0].LoadCount;
  return own;
}

PKLDR_DATA_TABLE_ENTRY MiShadowForBackingModule(PKLDR_DATA_TABLE_ENTRY backing)
{
  if (!backing)
    return nullptr;
  if (backing == MiBackingKernelModule() && g_images[0].Entry == &g_records[0])
    return &g_records[0];
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_rows); i++) {
    if (g_images[i].Entry == &g_records[i] &&
        leaf_is(leaf_of(g_rows[i].Path), &backing->BaseDllName))
      return &g_records[i];
  }
  return nullptr;
}

static BOOLEAN read_sysimage_bytes(const SYSTEM_IMAGE *image, ULONG image_size,
                                   ULONG rva, PVOID dst, ULONG len)
{
  if (!len || (ULONG64)rva + len > image_size)
    return FALSE;
  ULONG first = rva >> PAGE_SHIFT;
  ULONG last = (rva + len - 1u) >> PAGE_SHIFT;
  for (ULONG pg = first; pg <= last; pg++) {
    ULONG_PTR va = (ULONG_PTR)image->Base + (ULONG_PTR)pg * PAGE_SIZE;
    if (!(MiReadPte(MiKernelRoot(), va) & MM_PTE_VALID) &&
        !MiSystemImageFault(va))
      return FALSE;
  }
  memcpy(dst, image->Base + rva, len);
  return TRUE;
}

static ULONG resolve_export_rva(const SYSTEM_IMAGE *image, ULONG image_size,
                                PCSTR name)
{
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  IMAGE_DATA_DIRECTORY dir =
      nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
  if (!dir.VirtualAddress || dir.Size < sizeof(IMAGE_EXPORT_DIRECTORY) ||
      (ULONG64)dir.VirtualAddress + dir.Size > image_size)
    return 0;
  IMAGE_EXPORT_DIRECTORY exp;
  if (!read_sysimage_bytes(image, image_size, dir.VirtualAddress, &exp,
                           sizeof(exp)))
    return 0;
  if (!exp.NumberOfNames || !exp.AddressOfNames ||
      !exp.AddressOfNameOrdinals || !exp.AddressOfFunctions)
    return 0;
  ULONG lo = 0;
  ULONG hi = exp.NumberOfNames;
  while (lo < hi) {
    ULONG mid = lo + (hi - lo) / 2;
    ULONG name_rva = 0;
    if (!read_sysimage_bytes(image, image_size,
                             exp.AddressOfNames + mid * sizeof(ULONG),
                             &name_rva, sizeof(name_rva)) ||
        name_rva >= image_size)
      return 0;
    CHAR buf[128];
    ULONG avail = image_size - name_rva;
    ULONG chunk = avail < sizeof(buf) - 1 ? avail : (ULONG)(sizeof(buf) - 1);
    if (!read_sysimage_bytes(image, image_size, name_rva, buf, chunk))
      return 0;
    buf[chunk] = 0;
    int cmp = strcmp(buf, name);
    if (cmp == 0) {
      USHORT ord = 0;
      ULONG fn_rva = 0;
      if (!read_sysimage_bytes(image, image_size,
                               exp.AddressOfNameOrdinals + mid * sizeof(USHORT),
                               &ord, sizeof(ord)) ||
          ord >= exp.NumberOfFunctions)
        return 0;
      if (!read_sysimage_bytes(image, image_size,
                               exp.AddressOfFunctions + ord * sizeof(ULONG),
                               &fn_rva, sizeof(fn_rva)))
        return 0;
      if (!fn_rva || fn_rva >= image_size)
        return 0;
      if (fn_rva >= dir.VirtualAddress &&
          fn_rva < dir.VirtualAddress + dir.Size)
        return 0;
      return fn_rva;
    }
    if (cmp < 0)
      lo = mid + 1;
    else
      hi = mid;
  }
  return 0;
}

static ULONG resolve_wrapper_impl_rva(const SYSTEM_IMAGE *image,
                                      ULONG image_size, ULONG export_rva)
{
  UCHAR code[32];
  ULONG avail = image_size - export_rva;
  ULONG len = avail < sizeof(code) ? avail : (ULONG)sizeof(code);
#ifdef __x86_64__
  if (len < 10 || !read_sysimage_bytes(image, image_size, export_rva, code,
                                       len))
    return 0;
  for (ULONG pos = 0; pos + 10 <= len; pos++) {
    if (code[pos] == 0xE8 && code[pos + 5] == 0x48 && code[pos + 6] == 0x83 &&
        code[pos + 7] == 0xC4 && code[pos + 9] == 0xC3) {
      LONG rel = 0;
      memcpy(&rel, code + pos + 1, sizeof(rel));
      LONG64 target = (LONG64)export_rva + (LONG64)pos + 5 + (LONG64)rel;
      if (target > 0 && (ULONG64)target < image_size)
        return (ULONG)target;
    }
  }
  for (ULONG pos = 0; pos + 6 <= len; pos++) {
    if (code[pos] == 0xE9 && (code[pos + 5] == 0xCC || code[pos + 5] == 0x90)) {
      LONG rel = 0;
      memcpy(&rel, code + pos + 1, sizeof(rel));
      LONG64 target = (LONG64)export_rva + (LONG64)pos + 5 + (LONG64)rel;
      if (target > 0 && (ULONG64)target < image_size)
        return (ULONG)target;
    }
  }
#elif defined(__aarch64__)
  len &= ~3u;
  if (len < 4 || !read_sysimage_bytes(image, image_size, export_rva, code,
                                      len))
    return 0;
  for (ULONG pos = 0; pos + 4 <= len; pos += 4) {
    ULONG insn = 0;
    memcpy(&insn, code + pos, sizeof(insn));
    if (insn == 0xD65F03C0u)
      break;
    BOOLEAN is_bl = (insn & 0xFC000000u) == 0x94000000u;
    BOOLEAN is_b = (insn & 0xFC000000u) == 0x14000000u;
    if (!is_bl && !is_b)
      continue;
    if (is_bl) {
      BOOLEAN has_ret = FALSE;
      for (ULONG tail = pos + 4; tail + 4 <= len; tail += 4) {
        ULONG t = 0;
        memcpy(&t, code + tail, sizeof(t));
        if (t == 0xD65F03C0u) {
          has_ret = TRUE;
          break;
        }
        if ((t & 0xFC000000u) == 0x94000000u)
          break;
      }
      if (!has_ret)
        continue;
    }
    LONG64 imm26 = (LONG64)(insn & 0x03FFFFFFu);
    if (imm26 & 0x02000000ll)
      imm26 -= 0x04000000ll;
    LONG64 target = (LONG64)export_rva + (LONG64)pos + (imm26 * 4);
    if (target > 0 && (ULONG64)target < image_size)
      return (ULONG)target;
  }
#else
  (void)image;
  (void)image_size;
  (void)export_rva;
  (void)code;
  (void)len;
#endif
  return 0;
}

static ULONG resolve_ordinal_rva(const SYSTEM_IMAGE *image, ULONG image_size,
                                 USHORT ordinal)
{
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  IMAGE_DATA_DIRECTORY dir =
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
  if (!dir.VirtualAddress || dir.Size < sizeof(IMAGE_EXPORT_DIRECTORY) ||
      (ULONG64)dir.VirtualAddress + dir.Size > image_size)
    return 0;
  IMAGE_EXPORT_DIRECTORY exp;
  if (!read_sysimage_bytes(image, image_size, dir.VirtualAddress, &exp,
                           sizeof(exp)))
    return 0;
  if (!exp.AddressOfFunctions || ordinal < exp.Base)
    return 0;
  ULONG idx = (ULONG)ordinal - exp.Base;
  if (idx >= exp.NumberOfFunctions)
    return 0;
  ULONG fn_rva = 0;
  if (!read_sysimage_bytes(image, image_size,
                           exp.AddressOfFunctions + idx * sizeof(ULONG),
                           &fn_rva, sizeof(fn_rva)))
    return 0;
  if (!fn_rva || fn_rva >= image_size)
    return 0;
  if (fn_rva >= dir.VirtualAddress && fn_rva < dir.VirtualAddress + dir.Size)
    return 0;
  return fn_rva;
}

static NTSTATUS NTAPI unbacked_system_image_stub(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

static ULONG call_hash_slot(ULONG_PTR pc)
{
  return (ULONG)(((pc * 0x9E3779B97F4A7C15ull) >> 49) & (CALL_HASH_SLOTS - 1u));
}

static void cache_call_entry_ex(ULONG_PTR source, ULONG_PTR target,
                                BOOLEAN overwrite)
{
  if (!source || !target || !MiCallEntries || !MiCallHash)
    return;
  ULONG64 state = KiAcquireRawLock(&g_call_lock);
  ULONG slot = call_hash_slot(source);
  for (ULONG probe = 0; probe < CALL_HASH_SLOTS; probe++) {
    ULONG idx = __atomic_load_n(&MiCallHash[slot], __ATOMIC_ACQUIRE);
    if (!idx) {
      ULONG count = __atomic_load_n(&g_call_entry_count, __ATOMIC_RELAXED);
      if (count < CALL_ENTRY_CAPACITY) {
        MiCallEntries[count].Source = source;
        MiCallEntries[count].Target = target;
        __atomic_store_n(&g_call_entry_count, count + 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&MiCallHash[slot], count + 1u, __ATOMIC_RELEASE);
      }
      break;
    }
    if (MiCallEntries[idx - 1u].Source == source) {
      ULONG_PTR cur =
        __atomic_load_n(&MiCallEntries[idx - 1u].Target, __ATOMIC_RELAXED);
      if (overwrite ||
          (cur == (ULONG_PTR)unbacked_system_image_stub &&
           target != (ULONG_PTR)unbacked_system_image_stub)) {
        __atomic_store_n(&MiCallEntries[idx - 1u].Target, target,
                         __ATOMIC_RELEASE);
      }
      break;
    }
    slot = (slot + 1u) & (CALL_HASH_SLOTS - 1u);
  }
  KiReleaseRawLock(&g_call_lock, state);
}

static void cache_call_entry_raw(ULONG_PTR source, ULONG_PTR target)
{
  cache_call_entry_ex(source, target, FALSE);
}

static void add_call_entry(ULONG_PTR source, PVOID target, PCSTR name)
{
  if (!source || !target || !MiCallEntries || !MiCallHash)
    return;
#ifdef __x86_64__
  target = KiForeignImport(target, name);
#else
  (void)name;
#endif
  cache_call_entry_ex(source, (ULONG_PTR)target, FALSE);
}

#ifdef __x86_64__
static void replace_call_entry(ULONG_PTR source, PVOID target, PCSTR name)
{
  if (!source || !target || !MiCallEntries || !MiCallHash)
    return;
  target = KiForeignImport(target, name);
  cache_call_entry_ex(source, (ULONG_PTR)target, TRUE);
}
#endif

static void add_export_call_entry(const SYSTEM_IMAGE *image, ULONG image_size,
                                  ULONG gen_rva, PVOID target, PCSTR name)
{
  add_call_entry((ULONG_PTR)image->Base + gen_rva, target, name);
#ifdef __x86_64__
  if (!is_exec_rva(image, gen_rva))
    return;
  UCHAR code[6];
  if (!read_sysimage_bytes(image, image_size, gen_rva, code, sizeof(code)))
    return;
  ULONG dst_rva = 0;
  if (code[0] == 0xE9u) {
    LONG rel = 0;
    memcpy(&rel, code + 1, sizeof(rel));
    LONG64 dst = (LONG64)gen_rva + 5 + rel;
    if (dst > 0 && dst < (LONG64)image_size)
      dst_rva = (ULONG)dst;
  }
  else if (code[0] == 0x48u && code[1] == 0xE9u) {
    LONG rel = 0;
    memcpy(&rel, code + 2, sizeof(rel));
    LONG64 dst = (LONG64)gen_rva + 6 + rel;
    if (dst > 0 && dst < (LONG64)image_size)
      dst_rva = (ULONG)dst;
  }
  else if (code[0] == 0xEBu) {
    LONG64 dst = (LONG64)gen_rva + 2 + (SCHAR)code[1];
    if (dst > 0 && dst < (LONG64)image_size)
      dst_rva = (ULONG)dst;
  }
  if (dst_rva && is_exec_rva(image, dst_rva) &&
      !MiSystemImageCallTarget((ULONG_PTR)image->Base + dst_rva)) {
    add_call_entry((ULONG_PTR)image->Base + dst_rva, target, name);
  }
#else
  (void)image_size;
#endif
}

static BOOLEAN backing_rva_is_code(PVOID base, ULONG rva)
{
  const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
  const IMAGE_NT_HEADERS64 *nt =
    (const IMAGE_NT_HEADERS64 *)((const UCHAR *)base + dos->e_lfanew);
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    ULONG sz = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize
                                       : sec[i].SizeOfRawData;
    if (rva >= sec[i].VirtualAddress && rva - sec[i].VirtualAddress < sz)
      return (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
  }
  return FALSE;
}

static void init_image_security_cookie(ULONG index)
{
  const SYSTEM_IMAGE *image = &g_images[index];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[index];
  if (!image->Pages || !image->Base || !image->Headers || !m->SizeOfImage)
    return;
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  IMAGE_DATA_DIRECTORY dir =
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG];
  if (!dir.VirtualAddress || (ULONG64)dir.VirtualAddress + 0x60u > m->SizeOfImage)
    return;
  ULONG lc_size = 0;
  ULONG64 cookie_va = 0;
  if (!read_sysimage_bytes(image, m->SizeOfImage, dir.VirtualAddress, &lc_size,
                           sizeof(lc_size)) ||
      lc_size < 0x60u ||
      !read_sysimage_bytes(image, m->SizeOfImage, dir.VirtualAddress + 0x58u,
                           &cookie_va, sizeof(cookie_va)))
    return;
  ULONG_PTR base = (ULONG_PTR)image->Base;
  if (cookie_va < base ||
      cookie_va > base + m->SizeOfImage - sizeof(ULONG64))
    return;
  ULONG cookie_rva = (ULONG)(cookie_va - base);
  ULONG64 cur = 0;
  if (!read_sysimage_bytes(image, m->SizeOfImage, cookie_rva, &cur,
                           sizeof(cur)))
    return;
  if (cur != 0 && cur != 0x00002B992DDFA232ull)
    return;
  ULONG64 cookie = MiRandom() & 0x0000FFFFFFFFFFFFull;
  if (cookie == 0 || cookie == 0x00002B992DDFA232ull)
    cookie ^= 0x0000123456789ABCull;
  if (!write_sysimage_data(image, m->SizeOfImage, cookie_rva, &cookie,
                           sizeof(cookie)))
    return;
  ULONG64 inv = ~cookie;
  static const ULONG comp_offs[2] = {8u, 16u};
  for (ULONG i = 0; i < RTL_NUMBER_OF(comp_offs); i++) {
    ULONG comp_rva = cookie_rva + comp_offs[i];
    ULONG64 comp_cur = 0;
    if ((ULONG64)comp_rva + sizeof(comp_cur) <= m->SizeOfImage &&
        read_sysimage_bytes(image, m->SizeOfImage, comp_rva, &comp_cur,
                            sizeof(comp_cur)) &&
        comp_cur == ~0x00002B992DDFA232ull) {
      write_sysimage_data(image, m->SizeOfImage, comp_rva, &inv, sizeof(inv));
      break;
    }
  }
}

static void bind_backing_image(ULONG index, PKLDR_DATA_TABLE_ENTRY backing)
{
  const SYSTEM_IMAGE *image = &g_images[index];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[index];
  if (!backing || !backing->DllBase || !image->Pages || !image->Base ||
      !m->SizeOfImage)
    return;
  if (!leaf_is(leaf_of(g_rows[index].Path), &backing->BaseDllName))
    return;
  init_image_security_cookie(index);
  const UCHAR *base = (const UCHAR *)backing->DllBase;
  const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
  const IMAGE_NT_HEADERS64 *nt =
    (const IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
  IMAGE_DATA_DIRECTORY dir =
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
  if (!dir.VirtualAddress || dir.Size < sizeof(IMAGE_EXPORT_DIRECTORY))
    return;
  const IMAGE_EXPORT_DIRECTORY *exp =
    (const IMAGE_EXPORT_DIRECTORY *)(base + dir.VirtualAddress);
  const ULONG *funcs = (const ULONG *)(base + exp->AddressOfFunctions);
  const ULONG *names = (const ULONG *)(base + exp->AddressOfNames);
  const USHORT *ords = (const USHORT *)(base + exp->AddressOfNameOrdinals);

  UCHAR named_bits[1024] = {};
  for (ULONG i = 0; i < exp->NumberOfNames; i++) {
    USHORT ord_idx = ords[i];
    if (ord_idx >= exp->NumberOfFunctions)
      continue;
    if (ord_idx < sizeof(named_bits) * 8u)
      named_bits[ord_idx >> 3] |= (UCHAR)(1u << (ord_idx & 7u));
    ULONG fn_rva = funcs[ord_idx];
    if (!fn_rva ||
        (fn_rva >= dir.VirtualAddress && fn_rva < dir.VirtualAddress + dir.Size))
      continue;
    if (!backing_rva_is_code(backing->DllBase, fn_rva))
      continue;
    const char *name = (const char *)(base + names[i]);
    ULONG gen_rva = resolve_export_rva(image, m->SizeOfImage, name);
    if (gen_rva) {
      add_export_call_entry(image, m->SizeOfImage, gen_rva,
                            (PVOID)(base + fn_rva), name);
    }
  }
  if (index != 0) {
    for (ULONG ord_idx = 0; ord_idx < exp->NumberOfFunctions; ord_idx++) {
      if (ord_idx < sizeof(named_bits) * 8u &&
          (named_bits[ord_idx >> 3] & (1u << (ord_idx & 7u))))
        continue;
      ULONG fn_rva = funcs[ord_idx];
      if (!fn_rva || (fn_rva >= dir.VirtualAddress &&
                      fn_rva < dir.VirtualAddress + dir.Size))
        continue;
      if (!backing_rva_is_code(backing->DllBase, fn_rva))
        continue;
      USHORT ordinal = (USHORT)(exp->Base + ord_idx);
      ULONG gen_rva = resolve_ordinal_rva(image, m->SizeOfImage, ordinal);
      if (gen_rva) {
        add_export_call_entry(image, m->SizeOfImage, gen_rva,
                              (PVOID)(base + fn_rva), "#");
      }
    }
  }
}

static void resolve_image_calls_group(ULONG index,
                                      const MIME_SYSIMAGE_CALL *calls,
                                      ULONG count)
{
  if (!calls || !count)
    return;
  const SYSTEM_IMAGE *image = &g_images[index];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[index];
  if (!image->Pages || !image->Base || !m->SizeOfImage)
    return;
  PCSTR leaf = leaf_of(g_rows[index].Path);
  for (ULONG i = 0; i < count; i++) {
    const MIME_SYSIMAGE_CALL *c = &calls[i];
    if (!c->Module || !c->Export || _stricmp(leaf, c->Module))
      continue;
    ULONG rva = resolve_export_rva(image, m->SizeOfImage, c->Export);
    if (!rva)
      continue;
    if (c->ExportTarget)
      add_call_entry((ULONG_PTR)image->Base + rva, c->ExportTarget, c->Export);
    if (c->ImplTarget) {
      ULONG impl_rva = resolve_wrapper_impl_rva(image, m->SizeOfImage, rva);
      if (impl_rva) {
        add_call_entry((ULONG_PTR)image->Base + impl_rva, c->ImplTarget,
                       c->Export);
      }
    }
  }
}

static void resolve_image_calls(ULONG index)
{
  for (ULONG g = 0; g < g_call_group_count; g++) {
    resolve_image_calls_group(index, g_call_groups[g].Calls,
                              g_call_groups[g].Count);
  }
  ULONG bk_count = __atomic_load_n(&g_backing_image_count, __ATOMIC_ACQUIRE);
  for (ULONG b = 0; b < bk_count; b++) {
    bind_backing_image(index, g_backing_images[b]);
  }
  sync_ci_image(index);
  sync_win32k_image(index);
  sync_win32kbase_image(index);
  sync_win32k_dispatch_slots();
}

static void bind_hal_dispatch_table(const SYSTEM_IMAGE *image, ULONG image_size,
                                    PVOID backing_base, PCSTR name,
                                    ULONG routine_count)
{
  ULONG gen_rva = resolve_export_rva(image, image_size, name);
  const ULONG64 *backing_tbl =
    (const ULONG64 *)MiFindKernelExport(backing_base, name);
  if (!gen_rva || !backing_tbl)
    return;
  for (ULONG i = 0; i < routine_count; i++) {
    ULONG64 gen_ptr = 0;
    ULONG slot_rva = gen_rva + 8u + i * sizeof(ULONG64);
    if (!read_sysimage_bytes(image, image_size, slot_rva, &gen_ptr,
                             sizeof(gen_ptr)))
      break;
    ULONG64 mime_ptr = backing_tbl[1u + i];
    if (!gen_ptr || !mime_ptr)
      continue;
    ULONG_PTR base = (ULONG_PTR)image->Base;
    if (gen_ptr < base || gen_ptr >= base + image_size)
      continue;
    if (!is_exec_rva(image, (ULONG)(gen_ptr - base)))
      continue;
    add_call_entry((ULONG_PTR)gen_ptr, (PVOID)(ULONG_PTR)mime_ptr, name);
  }
}

#ifdef __x86_64__
static NTSTATUS NTAPI gen_psp_create_thread(
  PHANDLE thread_handle, ACCESS_MASK desired_access,
  POBJECT_ATTRIBUTES object_attributes, HANDLE process_handle,
  PEPROCESS process_object, PVOID attribute_list, PCLIENT_ID client_id,
  PVOID thread_context, PVOID initial_teb, ULONG create_suspended,
  PKSTART_ROUTINE start_routine, PVOID start_context, PVOID unknown)
{
  (void)process_object;
  (void)attribute_list;
  (void)thread_context;
  (void)initial_teb;
  (void)create_suspended;
  (void)unknown;
  return PsCreateSystemThread(thread_handle, desired_access, object_attributes,
                              process_handle, client_id, start_routine,
                              start_context);
}

static void NTAPI gen_security_check_cookie(ULONG_PTR cookie)
{
  (void)cookie;
}

NTSTATUS NTAPI ObReferenceObjectByHandleWithTag(HANDLE handle,
                                                ACCESS_MASK access,
                                                POBJECT_TYPE type,
                                                KPROCESSOR_MODE mode, ULONG tag,
                                                PVOID *object, PVOID info);

static NTSTATUS NTAPI gen_obp_ref_by_handle_with_tag(
  HANDLE handle, ACCESS_MASK desired_access, POBJECT_TYPE object_type,
  KPROCESSOR_MODE access_mode, ULONG tag, PVOID *object, PVOID handle_info,
  PVOID unused)
{
  (void)unused;
  return ObReferenceObjectByHandleWithTag(handle, desired_access, object_type,
                                          access_mode, tag, object,
                                          handle_info);
}

static BOOLEAN NTAPI gen_verify_callback_flags(PVOID address, ULONG flags)
{
  (void)flags;
  return address != nullptr && (ULONG_PTR)address >= 0xFFFF800000000000ull;
}

static PVOID NTAPI gen_ex_allocate_callback(PVOID function, PVOID context)
{
  ULONG64 *block = ExAllocatePool2(POOL_FLAG_NON_PAGED, 3u * sizeof(ULONG64),
                                   KI_TAG('C', 'b', 'r', 'b'));
  if (!block)
    return nullptr;
  block[0] = 0;
  block[1] = (ULONG64)(ULONG_PTR)function;
  block[2] = (ULONG64)(ULONG_PTR)context;
  return block;
}

static BOOLEAN NTAPI gen_ex_cmpxchg_callback(ULONG_PTR *slot, PVOID new_cb,
                                             PVOID old_cb)
{
  if (!slot)
    return FALSE;
  for (;;) {
    ULONG_PTR cur = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
    if ((cur & ~(ULONG_PTR)0xFu) != ((ULONG_PTR)old_cb & ~(ULONG_PTR)0xFu))
      return FALSE;
    ULONG_PTR next =
      new_cb ? (((ULONG_PTR)new_cb & ~(ULONG_PTR)0xFu) | 0xFu) : 0u;
    if (__atomic_compare_exchange_n(slot, &cur, next, FALSE, __ATOMIC_ACQ_REL,
                                    __ATOMIC_ACQUIRE)) {
      if (new_cb)
        __atomic_add_fetch((ULONG64 *)new_cb, 0x20ull, __ATOMIC_ACQ_REL);
      ULONG_PTR kbase = (ULONG_PTR)g_images[0].Base;
      ULONG_PTR addr = (ULONG_PTR)slot;
      if (kbase && addr >= kbase + 0x0F05540u && addr < kbase + 0x0F05B40u) {
        ULONG rva = (ULONG)(addr - kbase);
        ULONG64 *blk = (ULONG64 *)(new_cb ? new_cb : old_cb);
        BOOLEAN remove = new_cb == nullptr;
        if (blk) {
          PVOID fn = (PVOID)(ULONG_PTR)blk[1];
          ULONG flags = (ULONG)blk[2];
          if (rva < 0x0F05740u)
            PspSyncProcessNotify(fn, flags, remove);
          else if (rva < 0x0F05940u)
            PspSyncThreadNotify(fn, flags, remove);
          else
            PspSyncImageNotify(fn, flags, remove);
        }
      }
      return TRUE;
    }
  }
}

static PVOID NTAPI gen_ex_ref_callback(ULONG_PTR *slot)
{
  if (!slot)
    return nullptr;
  ULONG_PTR cur = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
  return (PVOID)(cur & ~(ULONG_PTR)0xFu);
}

static void NTAPI gen_ex_deref_callback(ULONG_PTR *slot, PVOID cb)
{
  (void)slot;
  (void)cb;
}

static void NTAPI gen_notify_log_noop(PVOID a, ULONG b)
{
  (void)a;
  (void)b;
}

static PVOID NTAPI gen_etwp_acquire_logger_context(PVOID silo, ULONG id,
                                                   BOOLEAN priv)
{
  (void)silo;
  (void)id;
  (void)priv;
  return nullptr;
}

extern ULONG NTAPI HalGetBusDataByOffset(ULONG type, ULONG bus, ULONG slot,
                                         PVOID buffer, ULONG offset,
                                         ULONG length);
extern ULONG NTAPI HalSetBusDataByOffset(ULONG type, ULONG bus, ULONG slot,
                                         PVOID buffer, ULONG offset,
                                         ULONG length);

static ULONG NTAPI gen_halp_pci_config(USHORT segment, UCHAR bus, ULONG slot,
                                       PVOID buffer, ULONG offset, ULONG length,
                                       ULONG write)
{
  if (!buffer || !length)
    return 0;
  if (write) {
    return HalSetBusDataByOffset(4u, ((ULONG)segment << 8) | (ULONG)bus, slot,
                                 buffer, offset, length);
  }
  ULONG got = HalGetBusDataByOffset(4u, ((ULONG)segment << 8) | (ULONG)bus,
                                    slot, buffer, offset, length);
  if (got < length)
    memset((PUCHAR)buffer + got, 0xFF, length - got);
  return length;
}

extern ULONG NTAPI ExIsResourceAcquiredSharedLite(PERESOURCE resource);
extern void NTAPI ExConvertExclusiveToSharedLite(PERESOURCE resource);

static ERESOURCE g_pnp_engine_lock;
static ERESOURCE g_pnp_tree_lock;
static BOOLEAN g_pnp_locks_init;
static PUCHAR g_pnp_root_dn;

static BOOLEAN NTAPI gen_pp_devnode_lock_tree(ULONG op)
{
  if (!g_pnp_locks_init)
    return TRUE;
  KeEnterCriticalRegion();
  switch (op) {
  case 0:
    ExAcquireResourceSharedLite(&g_pnp_engine_lock, TRUE);
    return TRUE;
  case 1:
    ExAcquireResourceExclusiveLite(&g_pnp_tree_lock, TRUE);
    ExAcquireResourceSharedLite(&g_pnp_engine_lock, TRUE);
    return TRUE;
  case 2:
    if (!ExAcquireResourceExclusiveLite(&g_pnp_tree_lock, FALSE)) {
      KeLeaveCriticalRegion();
      return FALSE;
    }
    ExAcquireResourceSharedLite(&g_pnp_engine_lock, TRUE);
    return TRUE;
  case 3:
    ExAcquireResourceExclusiveLite(&g_pnp_tree_lock, TRUE);
    ExAcquireResourceExclusiveLite(&g_pnp_engine_lock, TRUE);
    return TRUE;
  case 4: {
    ULONG n = ExIsResourceAcquiredSharedLite(&g_pnp_engine_lock);
    for (ULONG i = 0; i < n; i++)
      ExReleaseResourceLite(&g_pnp_engine_lock);
    for (ULONG i = 0; i < n; i++)
      ExAcquireResourceExclusiveLite(&g_pnp_engine_lock, TRUE);
    return TRUE;
  }
  default:
    return TRUE;
  }
}

typedef struct {
  ULONG Count;
  ULONG Reserved;
  PDEVICE_OBJECT Objects[];
} GEN_DEVICE_RELATIONS;

static void NTAPI gen_pi_free_device_list(PVOID list_ptr)
{
  if (!list_ptr)
    return;
  GEN_DEVICE_RELATIONS *list = (GEN_DEVICE_RELATIONS *)list_ptr;
  for (ULONG i = 0; i < list->Count; i++) {
    if (list->Objects[i])
      ObDereferenceObject(list->Objects[i]);
  }
  ExFreePool(list);
}

static NTSTATUS collect_devnode_children(PUCHAR dn,
                                         GEN_DEVICE_RELATIONS **list_io,
                                         ULONG *cap_io, ULONG depth)
{
  if (!dn || depth > 32u)
    return STATUS_SUCCESS;
  for (PUCHAR cur = *(PUCHAR *)(dn + 0x08u); cur;
       cur = *(PUCHAR *)(cur + 0x00u)) {
    PDEVICE_OBJECT pdo = *(PDEVICE_OBJECT *)(cur + 0x20u);
    if (pdo) {
      GEN_DEVICE_RELATIONS *list = *list_io;
      if (!list || list->Count >= *cap_io) {
        ULONG new_cap = *cap_io + 0x100u;
        SIZE_T sz = sizeof(ULONG64) + (SIZE_T)new_cap * sizeof(PDEVICE_OBJECT);
        GEN_DEVICE_RELATIONS *grown =
          ExAllocatePool2(POOL_FLAG_PAGED, sz, KI_TAG('P', 'p', ' ', ' '));
        if (!grown)
          return STATUS_INSUFFICIENT_RESOURCES;
        if (list) {
          memcpy(grown, list,
                 sizeof(ULONG64) + (SIZE_T)list->Count * sizeof(PDEVICE_OBJECT));
          ExFreePool(list);
        }
        *list_io = grown;
        *cap_io = new_cap;
        list = grown;
      }
      ObReferenceObject(pdo);
      list->Objects[list->Count++] = pdo;
    }
    NTSTATUS st = collect_devnode_children(cur, list_io, cap_io, depth + 1u);
    if (!NT_SUCCESS(st))
      return st;
  }
  return STATUS_SUCCESS;
}

static PUCHAR alloc_gen_devnode(PDRIVER_OBJECT drv, PCWSTR inst_path,
                                PUCHAR parent);

static void ensure_pnp_root_devnode(const SYSTEM_IMAGE *image, ULONG image_size)
{
  if (g_pnp_root_dn || !image || !image->Pages || !image->Base || !image_size)
    return;
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  if (!nt || nt->FileHeader.TimeDateStamp != 0xFDA9ED74u)
    return;
  if (!IoDriverObjectType)
    return;
  PDRIVER_OBJECT pnp_drv = nullptr;
  UNICODE_STRING drv_name = RTL_CONSTANT_STRING(L"\\Driver\\PnpManager");
  if (!NT_SUCCESS(ObReferenceObjectByName(&drv_name, OBJ_CASE_INSENSITIVE,
                                          nullptr, 0, IoDriverObjectType,
                                          KernelMode, nullptr,
                                          (PVOID *)&pnp_drv))) {
    return;
  }
  write_sysimage_data(image, image_size, 0x0F8BBF8u, &pnp_drv,
                      sizeof(pnp_drv));
  PUCHAR root_dn = alloc_gen_devnode(pnp_drv, L"HTREE\\ROOT\\0", nullptr);
  if (root_dn) {
    alloc_gen_devnode(pnp_drv, L"ROOT\\ACPI_HAL\\0000", root_dn);
    PVOID dn_ptr = root_dn;
    write_sysimage_data(image, image_size, 0x0F8BC38u, &dn_ptr, sizeof(dn_ptr));
    g_pnp_root_dn = root_dn;
  }
  ObDereferenceObject(pnp_drv);
}

static NTSTATUS NTAPI gen_pi_get_device_list(PDEVICE_OBJECT device,
                                             PVOID *out_list)
{
  if (!out_list)
    return STATUS_INVALID_PARAMETER;
  if (!g_pnp_root_dn)
    ensure_pnp_root_devnode(&g_images[0], g_records[0].SizeOfImage);
  PUCHAR start_dn = nullptr;
  if (device) {
    PDEVOBJ_EXTENSION ext = (PDEVOBJ_EXTENSION)device->DeviceObjectExtension;
    start_dn = ext ? (PUCHAR)ext->DeviceNode : nullptr;
  }
  else if (g_images[0].Base) {
    start_dn = *(PUCHAR *)(g_images[0].Base + 0x0F8BC38u);
  }
  if (!start_dn) {
    *out_list = nullptr;
    return STATUS_SUCCESS;
  }
  GEN_DEVICE_RELATIONS *list = nullptr;
  ULONG cap = 0;
  if (g_pnp_locks_init) {
    KeEnterCriticalRegion();
    ExAcquireResourceSharedLite(&g_pnp_engine_lock, TRUE);
  }
  NTSTATUS st = collect_devnode_children(start_dn, &list, &cap, 0);
  if (g_pnp_locks_init) {
    ExReleaseResourceLite(&g_pnp_engine_lock);
    KeLeaveCriticalRegion();
  }
  if (!NT_SUCCESS(st)) {
    gen_pi_free_device_list(list);
    return st;
  }
  *out_list = list;
  return STATUS_SUCCESS;
}

static void NTAPI gen_pp_devnode_unlock_tree(ULONG op)
{
  if (!g_pnp_locks_init)
    return;
  switch (op) {
  case 0:
    ExReleaseResourceLite(&g_pnp_engine_lock);
    break;
  case 1:
  case 2:
  case 3:
    ExReleaseResourceLite(&g_pnp_engine_lock);
    ExReleaseResourceLite(&g_pnp_tree_lock);
    break;
  case 4:
    ExConvertExclusiveToSharedLite(&g_pnp_engine_lock);
    break;
  default:
    break;
  }
  KeLeaveCriticalRegion();
}

static PUCHAR alloc_gen_devnode(PDRIVER_OBJECT drv, PCWSTR inst_path,
                                PUCHAR parent)
{
  PUCHAR dn = ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x388u,
                              KI_TAG('D', 'n', 'o', 'd'));
  if (!dn)
    return nullptr;
  *(PULONG)(dn + 0x12Cu) = 0x308u; /* DeviceNodeStarted */
  *(PULONG)(dn + 0x18Cu) = 0x131u; /* DNF_MADEUP | DNF_ENUMERATED | DNF_IDS_QUERIED | DNF_HAS_BOOT_CONFIG */
  *(PULONG)(dn + 0x1C0u) = 0xFFFFFFFFu;
  *(PULONG)(dn + 0x1C4u) = 0xFFFFFFFFu;
  *(PULONG)(dn + 0x1C8u) = 0xFFFFFFFFu;
  *(PULONG)(dn + 0x1CCu) = 0xFFFFFFFFu;
  *(PUSHORT)(dn + 0x1D0u) = 0xFFFFu;
  *(PULONG)(dn + 0x294u) = 0xFFFFFFFEu;
  static const ULONG le_offs[] = {
    0x0B0u, 0x0C0u, 0x1D8u, 0x1E8u, 0x1F8u, 0x240u, 0x260u, 0x270u,
  };
  for (ULONG i = 0; i < RTL_NUMBER_OF(le_offs); i++)
    InitializeListHead((PLIST_ENTRY)(dn + le_offs[i]));

  SIZE_T chars = wcslen(inst_path);
  SIZE_T bytes = (chars + 1u) * sizeof(WCHAR);
  PWCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes,
                               KI_TAG('D', 'n', 'o', 'd'));
  if (buf) {
    memcpy(buf, inst_path, bytes);
    PUNICODE_STRING inst = (PUNICODE_STRING)(dn + 0x28u);
    inst->Length = (USHORT)(chars * sizeof(WCHAR));
    inst->MaximumLength = (USHORT)bytes;
    inst->Buffer = buf;
  }

  if (drv) {
    PDEVICE_OBJECT pdo = nullptr;
    if (NT_SUCCESS(IoCreateDevice(drv, 0, nullptr, FILE_DEVICE_UNKNOWN, 0,
                                  FALSE, &pdo))) {
      pdo->Flags &= ~(ULONG)DO_DEVICE_INITIALIZING;
      if (pdo->DeviceObjectExtension) {
        ((PDEVOBJ_EXTENSION)pdo->DeviceObjectExtension)->DeviceNode = dn;
      }
      *(PVOID *)(dn + 0x20u) = pdo;
    }
  }

  if (parent) {
    *(PVOID *)(dn + 0x10u) = parent;
    PUCHAR last = *(PUCHAR *)(parent + 0x18u);
    if (last)
      *(PVOID *)(last + 0x00u) = dn;
    else
      *(PVOID *)(parent + 0x08u) = dn;
    *(PVOID *)(parent + 0x18u) = dn;
  }
  return dn;
}

static void init_kernel_ssdt(const SYSTEM_IMAGE *image, ULONG image_size)
{
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  if (!nt || nt->FileHeader.TimeDateStamp != 0xFDA9ED74u)
    return;
  /* Windows 11 (TimeDateStamp 0xFDA9ED74) SSDT RVAs. */
  const ULONG tbl_rva = 0x0DADC0u;
  const ULONG limit_rva = 0x0DB564u;
  const ULONG arg_rva = 0x0DB568u;
  const ULONG ksdt_rva = 0x12018C0u;
  const ULONG shadow_rva = 0x0FC72C0u;
  const ULONG filter_rva = 0x0FC7400u;
  ULONG limit = 0;
  if (!read_sysimage_bytes(image, image_size, limit_rva, &limit, sizeof(limit)))
    return;
  ULONG nt_count = KiGetNtServiceCount();
  if (!limit || limit > nt_count ||
      tbl_rva + limit * sizeof(ULONG) > image_size ||
      arg_rva + limit > image_size) {
    return;
  }
  for (ULONG i = 0; i < limit; i++) {
    ULONG raw_rva = 0;
    UCHAR arg_bytes = 0;
    if (!read_sysimage_bytes(image, image_size, tbl_rva + i * sizeof(ULONG),
                             &raw_rva, sizeof(raw_rva)) ||
        !read_sysimage_bytes(image, image_size, arg_rva + i, &arg_bytes, 1)) {
      continue;
    }
    if (!raw_rva || raw_rva >= image_size || !is_exec_rva(image, raw_rva))
      continue;
    LONG compacted =
      (LONG)(((LONG)(raw_rva - tbl_rva) << 4) | ((arg_bytes >> 2) & 0xFu));
    write_sysimage_ro(image, image_size, tbl_rva + i * sizeof(ULONG),
                      &compacted, sizeof(compacted));
    ULONG_PTR src_va = (ULONG_PTR)image->Base + raw_rva;
    if (!MiSystemImageCallTarget(src_va)) {
      PCSTR svc_name = nullptr;
      PVOID handler = KiGetNtServiceRoutine(i, &svc_name);
      if (handler)
        add_call_entry(src_va, handler, svc_name ? svc_name : "NtService");
    }
  }
  struct {
    ULONG64 Base;
    ULONG64 Count;
    ULONG64 Limit;
    ULONG64 Number;
  } desc = {
    .Base = (ULONG64)(ULONG_PTR)(image->Base + tbl_rva),
    .Count = 0,
    .Limit = limit,
    .Number = (ULONG64)(ULONG_PTR)(image->Base + arg_rva),
  };
  write_sysimage_data(image, image_size, ksdt_rva, &desc, sizeof(desc));
  write_sysimage_data(image, image_size, shadow_rva, &desc, sizeof(desc));
  write_sysimage_data(image, image_size, filter_rva, &desc, sizeof(desc));

  /* PspSystemPartition (0xFC6EE0 -> +0x78 PsInitialSystemProcess) and
     KiActiveGroupAffinity[0] (0xFC7168) for Windows 11. */
  PUCHAR part = ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x100u,
                                KI_TAG('P', 's', 'S', 'p'));
  if (part) {
    memset(part, 0, 0x100u);
    *(PVOID *)(part + 0x78u) = PsInitialSystemProcess;
    PVOID part_ptr = part;
    write_sysimage_data(image, image_size, 0x0FC6EE0u, &part_ptr,
                        sizeof(part_ptr));
  }
  ULONG64 grp_mask = KiAllProcessors();
  write_sysimage_data(image, image_size, 0x0FC7168u, &grp_mask,
                      sizeof(grp_mask));

  /* Internal helpers reached by emulated genuine kernel routines. */
  add_call_entry((ULONG_PTR)image->Base + 0x842274u,
                 (PVOID)gen_psp_create_thread, "PspCreateThread");
  add_call_entry((ULONG_PTR)image->Base + 0x6A9380u,
                 (PVOID)gen_security_check_cookie, "__security_check_cookie");
  add_call_entry((ULONG_PTR)image->Base + 0x871CF0u,
                 (PVOID)gen_obp_ref_by_handle_with_tag,
                 "ObpReferenceObjectByHandleWithTag");
  add_call_entry((ULONG_PTR)image->Base + 0x4F6DA0u,
                 (PVOID)gen_verify_callback_flags,
                 "MmVerifyCallbackFunctionCheckFlags");
  add_call_entry((ULONG_PTR)image->Base + 0xAA50A0u,
                 (PVOID)gen_ex_allocate_callback, "ExAllocateCallBack");
  add_call_entry((ULONG_PTR)image->Base + 0x402630u,
                 (PVOID)gen_ex_cmpxchg_callback, "ExCompareExchangeCallBack");
  add_call_entry((ULONG_PTR)image->Base + 0x4027D0u,
                 (PVOID)gen_ex_ref_callback, "ExReferenceCallBackBlock");
  add_call_entry((ULONG_PTR)image->Base + 0x4029C0u,
                 (PVOID)gen_ex_deref_callback, "ExDereferenceCallBackBlock");
  add_call_entry((ULONG_PTR)image->Base + 0xAA5014u,
                 (PVOID)gen_notify_log_noop, "PspLogNotifyRoutine");
  add_call_entry((ULONG_PTR)image->Base + 0x5AFD84u, (PVOID)KdCopyDataBlock,
                 "KdCopyDataBlock");
  add_call_entry((ULONG_PTR)image->Base + 0x9194E0u,
                 (PVOID)gen_etwp_acquire_logger_context,
                 "EtwpAcquireLoggerContextByLoggerId");
  add_call_entry((ULONG_PTR)image->Base + 0x2EE9E0u,
                 (PVOID)gen_halp_pci_config, "HalpPCIConfig");
  if (!g_pnp_locks_init) {
    ExInitializeResourceLite(&g_pnp_engine_lock);
    ExInitializeResourceLite(&g_pnp_tree_lock);
    g_pnp_locks_init = TRUE;
  }
  add_call_entry((ULONG_PTR)image->Base + 0xA27B00u,
                 (PVOID)gen_pp_devnode_lock_tree, "PpDevNodeLockTree");
  add_call_entry((ULONG_PTR)image->Base + 0xA2D96Cu,
                 (PVOID)gen_pp_devnode_unlock_tree, "PpDevNodeUnlockTree");
  add_call_entry((ULONG_PTR)image->Base + 0xAC4CF0u,
                 (PVOID)gen_pi_get_device_list, "PiGetDeviceList");
  add_call_entry((ULONG_PTR)image->Base + 0xA9F190u,
                 (PVOID)gen_pi_free_device_list, "PiFreeDeviceList");
  add_call_entry((ULONG_PTR)image->Base + 0xA9F1A8u,
                 (PVOID)gen_pi_free_device_list, "PipFreeDeviceList");

  /* Initialize runtime LIST_ENTRY heads that are zero on disk. */
  static const ULONG list_rvas[] = {
    0x0EF7B40u, /* CmpCallbackListHead */
    0x0EFAAA0u, /* ExpSystemResourcesList */
    0x0F22AE0u, /* KeBugCheckCallbackListHead */
    0x0F22AF0u, /* KeBugCheckAddRemovePagesCallbackListHead */
    0x0F22B00u, /* KeBugCheckTriageDumpDataArrayListHead */
    0x0F22B10u, /* KeBugCheckReasonCallbackListHead */
    0x0F8CAD0u, /* IopFsNotifyChangeQueueHead */
    0x0F8C890u, /* IopNotifyShutdownQueueHead */
    0x0F8CCF0u, /* IopErrorLogListHead */
    0x0FC3760u, /* HalpRegisteredTimers */
  };
  for (ULONG i = 0; i < RTL_NUMBER_OF(list_rvas); i++) {
    ULONG rva = list_rvas[i];
    if (rva + sizeof(LIST_ENTRY) > image_size)
      continue;
    ULONG_PTR head_va = (ULONG_PTR)image->Base + rva;
    LIST_ENTRY empty = {(PLIST_ENTRY)head_va, (PLIST_ENTRY)head_va};
    write_sysimage_data(image, image_size, rva, &empty, sizeof(empty));
  }
}

static void NTAPI gen_rtl_zero_memory(PVOID dst, SIZE_T len)
{
  memset(dst, 0, len);
}

static void NTAPI gen_rtl_fill_memory(PVOID dst, SIZE_T len, UCHAR fill)
{
  memset(dst, fill, len);
}

static PCSTR kernel_import_host(PCSTR dll)
{
  static const struct {
    PCSTR Contract;
    PCSTR Host;
  } hosts[] = {
    {"ext-ms-win-accel-api-km-l1-1", "winaccel.sys"},
    {"ext-ms-win-core-win32k-dxgk-l1-1", "dxgkrnl.sys"},
    {"ext-ms-win-core-win32k-flipmgr-l1-1", "dxgkrnl.sys"},
    {"ext-ms-win-core-win32k-surfmgr-l1-1", "dxgkrnl.sys"},
    {"ext-ms-win-core-win32k-tokenmgr-l1-1", "dxgkrnl.sys"},
    {"ext-ms-win-fs-clfs-l1-1", "clfs.sys"},
    {"ext-ms-win-ntos-clipsp-l1-1", "clipsp.sys"},
    {"ext-ms-win-ntos-globmerger-l1-1", "globmerger.sys"},
    {"ext-ms-win-ntos-kcminitcfg-l1-1", "cmimcext.sys"},
    {"ext-ms-win-ntos-ksecurity-l1-1", "ntoskrnl.exe"},
    {"ext-ms-win-ntos-ksr-l1-1", "ntoskrnl.exe"},
    {"ext-ms-win-ntos-processparameters-l1-1", "ntoskrnl.exe"},
    {"ext-ms-win-ntos-runlevels-l1-1", "ntoskrnl.exe"},
    {"ext-ms-win-ntos-stateseparation-l1-1", "ntoskrnl.exe"},
    {"ext-ms-win-ntos-tm-l1-1", "tm.sys"},
    {"ext-ms-win-ntos-trace-l1-1", "ntoskrnl.exe"},
    {"ext-ms-win-ntos-ucode-l1-1", "ntosext.sys"},
    {"ext-ms-win-ntos-werkernel-l1-1", "werkernel.sys"},
    {"ext-ms-win-ntos-win32k-l1-1", "win32k.sys"},
  };
  if (_stricmp(dll, "kdcom.dll") == 0)
    return "kd.dll";
  if (_strnicmp(dll, "ext-ms-", 7) != 0 && _strnicmp(dll, "api-ms-", 7) != 0)
    return dll;
  SIZE_T len = strlen(dll);
  if (len > 4 && _stricmp(dll + len - 4, ".dll") == 0)
    len -= 4;
  while (len && dll[len - 1] != '-')
    len--;
  if (len)
    len--;
  for (ULONG i = 0; i < RTL_NUMBER_OF(hosts); i++) {
    if (strlen(hosts[i].Contract) == len &&
        _strnicmp(dll, hosts[i].Contract, len) == 0) {
      return hosts[i].Host;
    }
  }
  return nullptr;
}

static const SYSTEM_IMAGE *find_sysimage_by_leaf(PCSTR leaf, ULONG *size_out)
{
  if (!leaf)
    return nullptr;
  for (ULONG j = 0; j < RTL_NUMBER_OF(g_rows); j++) {
    if (g_images[j].Pages && g_images[j].Base && g_records[j].SizeOfImage &&
        _stricmp(leaf_of(g_rows[j].Path), leaf) == 0) {
      if (size_out)
        *size_out = g_records[j].SizeOfImage;
      return &g_images[j];
    }
  }
  return nullptr;
}

static void resolve_sysimage_imports(const SYSTEM_IMAGE *image,
                                     ULONG image_size, PCSTR only_host)
{
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  if (!nt)
    return;
  IMAGE_DATA_DIRECTORY imp =
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!imp.VirtualAddress || imp.Size < sizeof(IMAGE_IMPORT_DESCRIPTOR) ||
      (ULONG64)imp.VirtualAddress + imp.Size > image_size)
    return;
  ULONG resolved = 0;
  for (ULONG off = 0;
       off + sizeof(IMAGE_IMPORT_DESCRIPTOR) <= imp.Size;
       off += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
    IMAGE_IMPORT_DESCRIPTOR d;
    if (!read_sysimage_bytes(image, image_size, imp.VirtualAddress + off, &d,
                             sizeof(d)))
      break;
    if (!d.Name)
      break;
    if (d.Name >= image_size || !d.FirstThunk || d.FirstThunk >= image_size)
      continue;
    CHAR dll[96];
    ULONG navail = image_size - d.Name;
    ULONG nchunk = navail < sizeof(dll) - 1 ? navail : (ULONG)(sizeof(dll) - 1);
    if (!read_sysimage_bytes(image, image_size, d.Name, dll, nchunk))
      continue;
    dll[nchunk] = 0;
    PCSTR host = kernel_import_host(dll);
    if (!host)
      continue;
    if (only_host && _stricmp(host, only_host) != 0)
      continue;
    ULONG target_size = 0;
    const SYSTEM_IMAGE *target_img = find_sysimage_by_leaf(host, &target_size);
    PKLDR_DATA_TABLE_ENTRY loaded_mod = nullptr;
    if (!target_img) {
      loaded_mod = MiFindLoadedImage(host);
      if (!loaded_mod || !loaded_mod->DllBase || MiIsBackingModule(loaded_mod))
        continue;
    }
    ULONG oft = d.OriginalFirstThunk ? d.OriginalFirstThunk : d.FirstThunk;
    ULONG ft = d.FirstThunk;
    for (ULONG k = 0; k < 512u; k++) {
      ULONG64 thunk = 0;
      ULONG oft_rva = oft + k * sizeof(ULONG64);
      ULONG ft_rva = ft + k * sizeof(ULONG64);
      if (oft_rva + sizeof(ULONG64) > image_size ||
          ft_rva + sizeof(ULONG64) > image_size)
        break;
      if (!read_sysimage_bytes(image, image_size, oft_rva, &thunk,
                               sizeof(thunk)) ||
          !thunk)
        break;
      if (thunk & (1ULL << 63))
        continue;
      ULONG ibn_rva = (ULONG)thunk;
      if (ibn_rva + 3u > image_size)
        continue;
      CHAR sym[128];
      ULONG savail = image_size - (ibn_rva + 2u);
      ULONG schunk = savail < sizeof(sym) - 1 ? savail : (ULONG)(sizeof(sym) - 1);
      if (!read_sysimage_bytes(image, image_size, ibn_rva + 2u, sym, schunk))
        continue;
      sym[schunk] = 0;
      ULONG64 target_va = 0;
      if (target_img) {
        ULONG exp_rva = resolve_export_rva(target_img, target_size, sym);
        if (exp_rva)
          target_va = (ULONG64)(ULONG_PTR)target_img->Base + exp_rva;
      }
      else if (loaded_mod) {
        PVOID fn = MiFindKernelExport(loaded_mod->DllBase, sym);
        if (fn)
          target_va = (ULONG64)(ULONG_PTR)fn;
      }
      if (!target_va)
        continue;
      if (write_sysimage_ro(image, image_size, ft_rva, &target_va,
                            sizeof(target_va))) {
        resolved++;
      }
    }
  }
  (void)resolved;
}

static void resolve_kernel_imports(const SYSTEM_IMAGE *image, ULONG image_size)
{
  resolve_sysimage_imports(image, image_size, nullptr);
}
#endif

static const struct {
  PCSTR Name;
  ULONG Size;
} g_synced_kernel_globals[] = {
  {"KdDebuggerEnabled", sizeof(BOOLEAN)},
  {"KdDebuggerNotPresent", sizeof(BOOLEAN)},
  {"KdEnteredDebugger", sizeof(BOOLEAN)},
  {"KeNumberProcessors", sizeof(UCHAR)},
  {"Mm64BitPhysicalAddress", sizeof(BOOLEAN)},
  {"NlsMbCodePageTag", sizeof(BOOLEAN)},
  {"NlsMbOemCodePageTag", sizeof(BOOLEAN)},
  {"NlsAnsiCodePage", sizeof(USHORT)},
  {"NlsOemCodePage", sizeof(USHORT)},
  {"InitSafeBootMode", sizeof(ULONG)},
  {"NtBuildNumber", sizeof(ULONG)},
  {"PsInitialSystemProcess", sizeof(PVOID)},
  {"PsProcessType", sizeof(PVOID)},
  {"PsThreadType", sizeof(PVOID)},
  {"PsJobType", sizeof(PVOID)},
  {"PsPartitionType", sizeof(PVOID)},
  {"IoDriverObjectType", sizeof(PVOID)},
  {"IoDeviceObjectType", sizeof(PVOID)},
  {"IoFileObjectType", sizeof(PVOID)},
  {"IoCompletionObjectType", sizeof(PVOID)},
  {"CmKeyObjectType", sizeof(PVOID)},
  {"ExEventObjectType", sizeof(PVOID)},
  {"ExSemaphoreObjectType", sizeof(PVOID)},
  {"ExTimerObjectType", sizeof(PVOID)},
  {"ExDesktopObjectType", sizeof(PVOID)},
  {"ExWindowStationObjectType", sizeof(PVOID)},
  {"ExActivationObjectType", sizeof(PVOID)},
  {"ExCompositionObjectType", sizeof(PVOID)},
  {"ExCoreMessagingObjectType", sizeof(PVOID)},
  {"ExRawInputManagerObjectType", sizeof(PVOID)},
  {"LpcPortObjectType", sizeof(PVOID)},
  {"MmSectionObjectType", sizeof(PVOID)},
  {"MmBadPointer", sizeof(PVOID)},
  {"SeTokenObjectType", sizeof(PVOID)},
  {"SeExports", sizeof(PVOID)},
  {"SePublicDefaultDacl", sizeof(PVOID)},
  {"SeSystemDefaultDacl", sizeof(PVOID)},
  {"SeSystemDefaultSd", sizeof(PVOID)},
  {"TmTransactionObjectType", sizeof(PVOID)},
  {"TmTransactionManagerObjectType", sizeof(PVOID)},
  {"TmResourceManagerObjectType", sizeof(PVOID)},
  {"TmEnlistmentObjectType", sizeof(PVOID)},
  {"NlsLeadByteInfo", sizeof(PVOID)},
  {"NlsOemLeadByteInfo", sizeof(PVOID)},
  {"KiBugCheckData", 5u * sizeof(ULONG_PTR)},
};

static BOOLEAN is_synced_kernel_global(const char *name)
{
  if (!strcmp(name, "HalDispatchTable") ||
      !strcmp(name, "HalPrivateDispatchTable"))
    return g_hal_tables_bound;
  if (!strcmp(name, "MmHighestUserAddress") ||
      !strcmp(name, "MmSystemRangeStart") ||
      !strcmp(name, "MmUserProbeAddress") ||
      !strcmp(name, "FsRtlLegalAnsiCharacterArray"))
    return TRUE;
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_synced_kernel_globals); i++) {
    if (!strcmp(name, g_synced_kernel_globals[i].Name))
      return TRUE;
  }
  return FALSE;
}

static void sync_kernel_globals(void)
{
  const SYSTEM_IMAGE *image = &g_images[0];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[0];
  PKLDR_DATA_TABLE_ENTRY bk = MiBackingKernelModule();
  if (!image->Pages || !image->Base || !m->SizeOfImage || !bk || !bk->DllBase)
    return;
  {
    extern PUSHORT NlsLeadByteInfo;
    extern PUSHORT NlsOemLeadByteInfo;
    static PUSHORT g_pool_empty_lead;
    ULONG_PTR bk_lo = (ULONG_PTR)bk->DllBase;
    ULONG_PTR bk_hi = bk_lo + bk->SizeOfImage;
    if (((ULONG_PTR)NlsLeadByteInfo >= bk_lo &&
         (ULONG_PTR)NlsLeadByteInfo < bk_hi) ||
        ((ULONG_PTR)NlsOemLeadByteInfo >= bk_lo &&
         (ULONG_PTR)NlsOemLeadByteInfo < bk_hi)) {
      if (!g_pool_empty_lead) {
        g_pool_empty_lead = ExAllocatePool2(POOL_FLAG_NON_PAGED, 512,
                                            KI_TAG('N', 'l', 's', 'L'));
      }
      if (g_pool_empty_lead) {
        if ((ULONG_PTR)NlsLeadByteInfo >= bk_lo &&
            (ULONG_PTR)NlsLeadByteInfo < bk_hi)
          NlsLeadByteInfo = g_pool_empty_lead;
        if ((ULONG_PTR)NlsOemLeadByteInfo >= bk_lo &&
            (ULONG_PTR)NlsOemLeadByteInfo < bk_hi)
          NlsOemLeadByteInfo = g_pool_empty_lead;
      }
    }
  }
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_synced_kernel_globals); i++) {
    PVOID src = MiFindKernelExport(bk->DllBase, g_synced_kernel_globals[i].Name);
    if (!src)
      continue;
    ULONG gen_rva = resolve_export_rva(image, m->SizeOfImage,
                                       g_synced_kernel_globals[i].Name);
    if (!gen_rva)
      continue;
    write_sysimage_data(image, m->SizeOfImage, gen_rva, src,
                        g_synced_kernel_globals[i].Size);
  }
  /* Sync KdpDataBlockEncoded, KiWaitNever, KiWaitAlways, MmPfnDatabase,
     and encoded KdDebuggerDataBlock (0x3A0 bytes). */
#ifdef __x86_64__
  {
    const IMAGE_NT_HEADERS64 *nt = headers_of(image);
    extern BOOLEAN KdpDataBlockEncoded;
    if (nt && nt->FileHeader.TimeDateStamp == 0xFDA9ED74u &&
        KdpDataBlockEncoded) {
      const ULONG kdbg_rva = 0x0E01040u;
      const ULONG encoded_rva = 0x0E663E8u;
      const ULONG pfn_rva = 0x0FC6C78u;
      const ULONG wait_never_rva = 0x0FC6FB0u;
      const ULONG wait_always_rva = 0x0FC7290u;
      const ULONG proc_blk_rva = 0x0FC8C80u;
      const ULONG time_inc_rva = 0x0FC6BBCu;
      const ULONG ob_root_rva = 0x00F0F498u;
      const ULONG ob_type_rva = 0x00F0F490u;
      const ULONG paged_pool_rva = 0x00FC6F50u;
      const ULONG phys_blk_rva = 0x00FC6BC8u;
      ULONG64 wn = KiWaitNever;
      ULONG64 wa = KiWaitAlways;
      ULONG64 pfn_va = MiPfnDatabaseAddress();
      BOOLEAN enc = TRUE;
      ULONG time_inc = 156250u;
      SIZE_T paged_pool_size = 0x10000000u;
      write_sysimage_data(image, m->SizeOfImage, wait_never_rva, &wn,
                          sizeof(wn));
      write_sysimage_data(image, m->SizeOfImage, wait_always_rva, &wa,
                          sizeof(wa));
      write_sysimage_data(image, m->SizeOfImage, encoded_rva, &enc,
                          sizeof(enc));
      write_sysimage_data(image, m->SizeOfImage, time_inc_rva, &time_inc,
                          sizeof(time_inc));
      write_sysimage_data(image, m->SizeOfImage, paged_pool_rva,
                          &paged_pool_size, sizeof(paged_pool_size));
      if (ObRootDirectory) {
        write_sysimage_data(image, m->SizeOfImage, ob_root_rva,
                            &ObRootDirectory, sizeof(ObRootDirectory));
      }
      if (ObTypeType) {
        write_sysimage_data(image, m->SizeOfImage, ob_type_rva,
                            &ObTypeType, sizeof(ObTypeType));
      }
      {
        typedef struct {
          ULONG NumberOfRuns;
          ULONG Pad;
          ULONG_PTR NumberOfPages;
          ULONG_PTR BasePage;
          ULONG_PTR PageCount;
        } GEN_PHYS_MEM_DESC;
        static GEN_PHYS_MEM_DESC *g_gen_phys_block;
        if (!g_gen_phys_block) {
          g_gen_phys_block = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                             sizeof(*g_gen_phys_block),
                                             KI_TAG('M', 'm', 'P', 'b'));
        }
        if (g_gen_phys_block) {
          ULONG64 phys_ram =
            HalBootInfo && HalBootInfo->phys_ram_size &&
                HalBootInfo->phys_ram_size <= HalBootInfo->ram_size
              ? HalBootInfo->phys_ram_size
              : (HalBootInfo ? HalBootInfo->ram_size : 0);
          ULONG_PTR page_count = MmGetTotalPages();
          if (!page_count && phys_ram >= PAGE_SIZE)
            page_count = (ULONG_PTR)(phys_ram >> PAGE_SHIFT);
          ULONG_PTR base_page =
            HalBootInfo ? (ULONG_PTR)(HalBootInfo->ram_base >> PAGE_SHIFT) : 0;
          g_gen_phys_block->NumberOfRuns = page_count ? 1u : 0u;
          g_gen_phys_block->Pad = 0;
          g_gen_phys_block->NumberOfPages = page_count;
          g_gen_phys_block->BasePage = base_page;
          g_gen_phys_block->PageCount = page_count;
          PVOID blk_ptr = g_gen_phys_block;
          write_sysimage_data(image, m->SizeOfImage, phys_blk_rva, &blk_ptr,
                              sizeof(blk_ptr));
        }
      }
      if (KeNumberProcessors) {
        ULONG ncpu = KeNumberProcessors < MAXIMUM_PROCESSORS
                       ? KeNumberProcessors
                       : MAXIMUM_PROCESSORS;
        write_sysimage_data(image, m->SizeOfImage, proc_blk_rva,
                            KiProcessorBlock, ncpu * sizeof(PKPRCB));
      }
      if (pfn_va) {
        write_sysimage_data(image, m->SizeOfImage, pfn_rva, &pfn_va,
                            sizeof(pfn_va));
      }
      if (make_sysimage_range_rw(image, m->SizeOfImage, 0x0F05DC0u,
                                 sizeof(LIST_ENTRY))) {
        PsAdoptActiveProcessHead((PLIST_ENTRY)(image->Base + 0x0F05DC0u));
      }
      if (make_sysimage_range_rw(image, m->SizeOfImage, 0x0F46C10u,
                                 sizeof(PVOID))) {
        KeAdoptNmiCallbackHead((PVOID *)(image->Base + 0x0F46C10u));
      }
      if (make_sysimage_range_rw(image, m->SizeOfImage, 0x0F22810u,
                                 sizeof(KSPIN_LOCK)) &&
          make_sysimage_range_rw(image, m->SizeOfImage, 0x0F22AE0u,
                                 4u * sizeof(LIST_ENTRY))) {
        PKSPIN_LOCK bc_lock = (PKSPIN_LOCK)(image->Base + 0x0F22810u);
        KeAdoptBugCheckCallbackList(bc_lock,
                                    (PLIST_ENTRY)(image->Base + 0x0F22AE0u));
        KeAdoptBugCheckReasonLists(bc_lock,
                                   (PLIST_ENTRY)(image->Base + 0x0F22B10u),
                                   (PLIST_ENTRY)(image->Base + 0x0F22AF0u));
      }
      PVOID cid_table = PsWinCidTable();
      if (cid_table) {
        write_sysimage_data(image, m->SizeOfImage, 0x00FC6CE8u, &cid_table,
                            sizeof(cid_table));
      }
      if (make_sysimage_range_rw(image, m->SizeOfImage, 0x00FC6E8Cu, 1u) &&
          make_sysimage_range_rw(image, m->SizeOfImage, 0x00FC7840u,
                                 256u * sizeof(POBJECT_TYPE))) {
        ObAdoptWinTypeTable((POBJECT_TYPE *)(image->Base + 0x00FC7840u),
                            (PUCHAR)(image->Base + 0x00FC6E8Cu));
      }
      ULONG_PTR kdbg_va = (ULONG_PTR)(image->Base + kdbg_rva);
      LIST_ENTRY kdbg_head = {(PLIST_ENTRY)kdbg_va, (PLIST_ENTRY)kdbg_va};
      write_sysimage_data(image, m->SizeOfImage, 0x00F592F0u, &kdbg_head,
                          sizeof(kdbg_head));
      static BOOLEAN g_kdbg_mm_probed;
      static ULONG g_kdbg_mm_rvas[7];
      static const USHORT mm_kdbg_offs[7] = {
        0xe0u, 0xe8u, 0xf0u, 0xf8u, 0x100u, 0x110u, 0x258u,
      };
      if (!g_kdbg_mm_probed) {
        g_kdbg_mm_probed = TRUE;
        UCHAR orig_kdbg[0x3A0u];
        if (read_sysimage_bytes(image, m->SizeOfImage, kdbg_rva, orig_kdbg,
                                sizeof(orig_kdbg))) {
          ULONG owner_tag = 0;
          memcpy(&owner_tag, orig_kdbg + 0x10u, sizeof(owner_tag));
          if (owner_tag == 0x4742444Bu) {
            ULONG_PTR base_va = (ULONG_PTR)image->Base;
            for (ULONG j = 0; j < 7u; j++) {
              ULONG64 ptr = 0;
              memcpy(&ptr, orig_kdbg + mm_kdbg_offs[j], sizeof(ptr));
              if (ptr >= base_va && ptr < base_va + m->SizeOfImage) {
                g_kdbg_mm_rvas[j] = (ULONG)(ptr - base_va);
              }
              else if (image->Preferred && ptr >= image->Preferred &&
                       ptr < image->Preferred + m->SizeOfImage) {
                g_kdbg_mm_rvas[j] = (ULONG)(ptr - image->Preferred);
              }
            }
          }
        }
        KdSetGenuineMmGlobals(g_kdbg_mm_rvas);
      }
      ULONG mm_pf = 0;
      ULONG_PTR mm_lo = 0, mm_hi = 0, mm_num = 0;
      SIZE_T mm_max_np = 0, mm_peak = 0;
      ULONG64 mm_np_start = 0;
      KdQueryMmGlobals(&mm_pf, &mm_lo, &mm_hi, &mm_num, &mm_max_np,
                       &mm_np_start, &mm_peak);
      if (g_kdbg_mm_rvas[0])
        write_sysimage_data(image, m->SizeOfImage, g_kdbg_mm_rvas[0], &mm_pf,
                            sizeof(mm_pf));
      if (g_kdbg_mm_rvas[1])
        write_sysimage_data(image, m->SizeOfImage, g_kdbg_mm_rvas[1], &mm_lo,
                            sizeof(mm_lo));
      if (g_kdbg_mm_rvas[2])
        write_sysimage_data(image, m->SizeOfImage, g_kdbg_mm_rvas[2], &mm_hi,
                            sizeof(mm_hi));
      if (g_kdbg_mm_rvas[3])
        write_sysimage_data(image, m->SizeOfImage, g_kdbg_mm_rvas[3], &mm_num,
                            sizeof(mm_num));
      if (g_kdbg_mm_rvas[4])
        write_sysimage_data(image, m->SizeOfImage, g_kdbg_mm_rvas[4],
                            &mm_max_np, sizeof(mm_max_np));
      if (g_kdbg_mm_rvas[5])
        write_sysimage_data(image, m->SizeOfImage, g_kdbg_mm_rvas[5],
                            &mm_np_start, sizeof(mm_np_start));
      if (g_kdbg_mm_rvas[6])
        write_sysimage_data(image, m->SizeOfImage, g_kdbg_mm_rvas[6], &mm_peak,
                            sizeof(mm_peak));
      static BOOLEAN g_pool_tables_adopted;
      if (!g_pool_tables_adopted &&
          make_sysimage_range_rw(image, m->SizeOfImage, 0x0F8DFE0u,
                                 sizeof(PVOID)) &&
          make_sysimage_range_rw(image, m->SizeOfImage, 0x0F8CFE0u,
                                 sizeof(SIZE_T)) &&
          make_sysimage_range_rw(image, m->SizeOfImage, 0x00EFEBB8u,
                                 sizeof(PVOID))) {
        g_pool_tables_adopted = TRUE;
        ExAdoptPoolTables((PVOID *)(image->Base + 0x0F8DFE0u),
                          (SIZE_T *)(image->Base + 0x0F8CFE0u),
                          (PVOID *)(image->Base + 0x00EFEBB8u));
      }
      KdInitializeDataBlock();
      ULONG64 kdbg[0x3A0u / sizeof(ULONG64)];
      KdCopyDataBlock(kdbg);
      ULONG64 enc_va = (ULONG64)(ULONG_PTR)(image->Base + encoded_rva);
      for (ULONG i = 0; i < RTL_NUMBER_OF(kdbg); i++) {
        kdbg[i] = wn ^ __builtin_rotateright64(
          enc_va ^ __builtin_bswap64(wa ^ kdbg[i]), wn & 63u);
      }
      write_sysimage_data(image, m->SizeOfImage, kdbg_rva, kdbg, sizeof(kdbg));
      static BOOLEAN g_acpi_cache_ready;
      if (!g_acpi_cache_ready &&
          make_sysimage_range_rw(image, m->SizeOfImage, 0x0E0F680u,
                                 sizeof(LIST_ENTRY)) &&
          make_sysimage_range_rw(image, m->SizeOfImage, 0x00FC3580u,
                                 sizeof(FAST_MUTEX))) {
        ExInitializeFastMutex((PFAST_MUTEX)(image->Base + 0x00FC3580u));
        PLIST_ENTRY acpi_head = (PLIST_ENTRY)(image->Base + 0x0E0F680u);
        InitializeListHead(acpi_head);
        const UCHAR *fw_base =
          (HalBootInfo && HalBootInfo->firmware_phys)
            ? (const UCHAR *)HalPhysmap(HalBootInfo->firmware_phys)
            : nullptr;
        ULONG acpi_count = KiFirmwareAcpiCount();
        for (ULONG i = 0; i < acpi_count; i++) {
          ULONG sig = 0, sz = 0;
          const UCHAR *tbl = KiFirmwareAcpi(i, &sig, &sz);
          if (!tbl || sz < 36u || sig == 0x53434146u)
            continue;
          PUCHAR node = ExAllocatePoolWithTag(
            NonPagedPoolNx, (SIZE_T)0x18u + sz, KI_TAG('A', 'c', 'p', 'i'));
          if (!node)
            continue;
          memset(node, 0, 0x18u);
          if (fw_base && tbl >= fw_base &&
              (ULONG64)(tbl - fw_base) < HalBootInfo->firmware_size) {
            *(PULONG64)(node + 0x10u) =
              HalBootInfo->firmware_phys + (ULONG64)(tbl - fw_base);
          }
          memcpy(node + 0x18u, tbl, sz);
          InsertTailList(acpi_head, (PLIST_ENTRY)node);
        }
        g_acpi_cache_ready = TRUE;
      }
    }
    ensure_pnp_root_devnode(image, m->SizeOfImage);
  }
#endif
  if (!g_hal_tables_bound) {
    g_hal_tables_bound = TRUE;
    bind_hal_dispatch_table(image, m->SizeOfImage, bk->DllBase,
                            "HalDispatchTable", 22u);
    bind_hal_dispatch_table(image, m->SizeOfImage, bk->DllBase,
                            "HalPrivateDispatchTable", 162u);
#ifdef __x86_64__
    /* Windows 11 IopInvalidDeviceRequest: sub rsp, 0x28; mov rcx, rdx; mov [rdx+0x30], 0xC0000010. */
    static const UCHAR sig[14] = {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0xCA,
                                  0xC7, 0x42, 0x30, 0x10, 0x00, 0x00, 0xC0};
    UCHAR probe[14];
    ULONG idr_rva = 0x2B22B0u;
    if (idr_rva + 0x20u <= m->SizeOfImage &&
        read_sysimage_bytes(image, m->SizeOfImage, idr_rva, probe,
                            sizeof(probe)) &&
        memcmp(probe, sig, sizeof(sig)) == 0) {
      ULONG_PTR idr_va = (ULONG_PTR)image->Base + idr_rva;
      ULONG_PTR ret_va = idr_va + 0x13u;
      /* Pre-fault IopInvalidDeviceRequest UNWIND_INFO page for SEH/stack unwinding. */
      if (0x5BC10u < m->SizeOfImage)
        MiSystemImageFault((ULONG_PTR)image->Base + 0x5BC10u);
      add_call_entry(idr_va, (PVOID)IopInvalidDeviceRequest,
                     "IopInvalidDeviceRequest");
      cache_call_entry_raw(ret_va, (ULONG_PTR)KiDriverEntryReturn);
      g_genuine_invalid_device_req = (PDRIVER_DISPATCH)idr_va;
      g_genuine_driver_entry_ret = ret_va;
    }
    init_kernel_ssdt(image, m->SizeOfImage);
    ULONG zrva = resolve_export_rva(image, m->SizeOfImage, "RtlZeroMemory");
    if (zrva && !MiSystemImageCallTarget((ULONG_PTR)image->Base + zrva)) {
      add_export_call_entry(image, m->SizeOfImage, zrva,
                            (PVOID)gen_rtl_zero_memory, "RtlZeroMemory");
    }
    ULONG frva = resolve_export_rva(image, m->SizeOfImage, "RtlFillMemory");
    if (frva && !MiSystemImageCallTarget((ULONG_PTR)image->Base + frva)) {
      add_export_call_entry(image, m->SizeOfImage, frva,
                            (PVOID)gen_rtl_fill_memory, "RtlFillMemory");
    }
#endif
  }
#ifdef __x86_64__
  resolve_kernel_imports(image, m->SizeOfImage);
#endif
}

PDRIVER_DISPATCH MiKernelInvalidDeviceRequest(void)
{
  return g_genuine_invalid_device_req ? g_genuine_invalid_device_req
                                      : IopInvalidDeviceRequest;
}

ULONG_PTR MiKernelDriverEntryReturn(void)
{
  return g_genuine_driver_entry_ret;
}

PVOID MiKernelGenuineExport(PCSTR name)
{
  const SYSTEM_IMAGE *image = &g_images[0];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[0];
  if (!name || !image->Pages || !image->Base || !m->SizeOfImage)
    return nullptr;
  ULONG rva = resolve_export_rva(image, m->SizeOfImage, name);
  return rva ? (PVOID)(image->Base + rva) : nullptr;
}

static ULONG find_ci_options_rva(const SYSTEM_IMAGE *image, ULONG image_size)
{
#ifdef __x86_64__
  ULONG ci_init = resolve_export_rva(image, image_size, "CiInitialize");
  if (!ci_init)
    return 0;
  UCHAR code[128];
  ULONG avail = image_size - ci_init;
  ULONG len = avail < sizeof(code) ? avail : (ULONG)sizeof(code);
  if (len < 16 || !read_sysimage_bytes(image, image_size, ci_init, code, len))
    return 0;
  ULONG cip_init = 0;
  for (ULONG pos = 0; pos + 5 <= len; pos++) {
    if (code[pos] == 0xC3)
      break;
    if (code[pos] == 0xE8) {
      LONG rel = 0;
      memcpy(&rel, code + pos + 1, sizeof(rel));
      LONG64 target = (LONG64)ci_init + (LONG64)pos + 5 + (LONG64)rel;
      if (target > 0 && (ULONG64)target < image_size &&
          is_exec_rva(image, (ULONG)target))
        cip_init = (ULONG)target;
    }
  }
  if (!cip_init)
    return 0;
  avail = image_size - cip_init;
  len = avail < 96u ? avail : 96u;
  if (len < 16 || !read_sysimage_bytes(image, image_size, cip_init, code, len))
    return 0;
  for (ULONG pos = 0; pos + 6 <= len; pos++) {
    ULONG ilen = 0;
    ULONG disp_off = 0;
    if (code[pos] == 0x89 && (code[pos + 1] & 0xC7u) == 0x05u) {
      ilen = 6;
      disp_off = pos + 2;
    }
    else if ((code[pos] & 0xF0u) == 0x40u && pos + 7 <= len &&
             code[pos + 1] == 0x89 && (code[pos + 2] & 0xC7u) == 0x05u) {
      ilen = 7;
      disp_off = pos + 3;
    }
    if (!ilen)
      continue;
    LONG rel = 0;
    memcpy(&rel, code + disp_off, sizeof(rel));
    LONG64 target = (LONG64)cip_init + (LONG64)pos + (LONG64)ilen + (LONG64)rel;
    if (target > 0 && (ULONG64)target + sizeof(ULONG) <= image_size &&
        is_writable_data_rva(image, (ULONG)target, sizeof(ULONG)))
      return (ULONG)target;
  }
#else
  (void)image;
  (void)image_size;
#endif
  return 0;
}

#ifdef __x86_64__
static PVOID *g_win32k_leave_crit_direct_slot;
static ULONG g_win32k_leave_crit_table_off;
static ULONG g_win32k_leave_crit_slot_off;
static BOOLEAN g_win32k_leave_crit_has_apiset;
static ULONG g_win32k_leave_crit_iat_rva;
static BOOLEAN g_win32k_leave_crit_iat_bound;

static PVOID g_w32_low_slot0;
static PVOID *g_w32_session_slots;
static const MIME_WIN32K_SLOT_BIND *g_w32_slot_binds;
static ULONG g_w32_slot_bind_count;
static const MIME_WIN32K_EXT_BIND *g_w32_ext_binds;
static ULONG g_w32_ext_bind_count;
static void(NTAPI *g_w32_bind_genuine_slot)(ULONG group, ULONG slot,
                                            PVOID genuine, PVOID backing);
static ULONG_PTR g_gen_w32k_service_table;
static ULONG_PTR g_gen_w32k_service_table_filter;
static ULONG_PTR g_gen_w32k_argument_table;
static ULONG_PTR g_gen_w32k_argument_table_filter;
static ULONG g_gen_w32k_service_limit;
static ULONG g_gen_w32k_service_limit_filter;
static BOOLEAN g_win32k_tables_compacted;
static BOOLEAN g_win32k_stubs_bound;
static BOOLEAN g_win32k_session_probed;
static ULONG g_win32k_low_slots_rva;
static ULONG g_win32k_high_slots_rva;
static BOOLEAN g_win32k_slots_remapped;
static BOOLEAN g_win32k_ext_dxgk_bound;

static PVOID NTAPI gen_sysentry_get_service_table(void)
{
  return (PVOID)g_gen_w32k_service_table;
}

static PVOID NTAPI gen_sysentry_get_service_table_filter(void)
{
  return (PVOID)g_gen_w32k_service_table_filter;
}

static PVOID NTAPI gen_sysentry_get_argument_table(void)
{
  return (PVOID)g_gen_w32k_argument_table;
}

static PVOID NTAPI gen_sysentry_get_argument_table_filter(void)
{
  return (PVOID)g_gen_w32k_argument_table_filter;
}

static void probe_win32k_session_globals(const SYSTEM_IMAGE *image,
                                         ULONG image_size)
{
  ULONG state_rva = resolve_export_rva(image, image_size, "W32GetSessionState");
  if (!state_rva || state_rva >= image_size)
    return;
  UCHAR code[32];
  ULONG len = image_size - state_rva;
  if (len > sizeof(code))
    len = sizeof(code);
  if (!read_sysimage_bytes(image, image_size, state_rva, code, len))
    return;
  ULONG for_session_rva = 0;
  for (ULONG i = 0; i + 12u <= len; i++) {
    if (code[i] == 0xE8u && code[i + 5u] == 0x8Bu && code[i + 6u] == 0xC8u &&
        code[i + 7u] == 0xE8u) {
      LONG rel = 0;
      memcpy(&rel, code + i + 8u, sizeof(rel));
      LONG64 dst = (LONG64)state_rva + (LONG64)i + 12 + (LONG64)rel;
      if (dst > 0 && (ULONG64)dst < image_size) {
        for_session_rva = (ULONG)dst;
        break;
      }
    }
  }
  if (!for_session_rva)
    return;
  UCHAR fn[64];
  ULONG fn_len = image_size - for_session_rva;
  if (fn_len > sizeof(fn))
    fn_len = sizeof(fn);
  if (!read_sysimage_bytes(image, image_size, for_session_rva, fn, fn_len))
    return;
  for (ULONG i = 0; i + 7u <= fn_len; i++) {
    if (!g_win32k_low_slots_rva && fn[i] == 0x48u && fn[i + 1u] == 0x8Du &&
        fn[i + 2u] == 0x0Du) {
      LONG disp = 0;
      memcpy(&disp, fn + i + 3u, sizeof(disp));
      LONG64 dst = (LONG64)for_session_rva + (LONG64)i + 7 + (LONG64)disp;
      if (dst > 0 && (ULONG64)dst + sizeof(PVOID) <= image_size &&
          is_writable_data_rva(image, (ULONG)dst, sizeof(PVOID))) {
        g_win32k_low_slots_rva = (ULONG)dst;
      }
    }
    if (!g_win32k_high_slots_rva && fn[i] == 0x48u && fn[i + 1u] == 0x8Bu &&
        fn[i + 2u] == 0x05u) {
      LONG disp = 0;
      memcpy(&disp, fn + i + 3u, sizeof(disp));
      LONG64 dst = (LONG64)for_session_rva + (LONG64)i + 7 + (LONG64)disp;
      if (dst > 0 && (ULONG64)dst + sizeof(PVOID) <= image_size &&
          is_writable_data_rva(image, (ULONG)dst, sizeof(PVOID))) {
        g_win32k_high_slots_rva = (ULONG)dst;
      }
    }
  }
}

static BOOLEAN compact_win32k_table(const SYSTEM_IMAGE *image, ULONG image_size,
                                    ULONG tbl_rva, ULONG arg_rva, ULONG limit)
{
  if (!tbl_rva || !arg_rva || !limit ||
      (ULONG64)tbl_rva + (ULONG64)limit * sizeof(LONG) > image_size ||
      (ULONG64)arg_rva + limit > image_size)
    return FALSE;
  for (ULONG i = 0; i < limit; i++) {
    ULONG raw_rva = 0;
    UCHAR arg_bytes = 0;
    if (!read_sysimage_bytes(image, image_size, tbl_rva + i * sizeof(ULONG),
                             &raw_rva, sizeof(raw_rva)) ||
        !read_sysimage_bytes(image, image_size, arg_rva + i, &arg_bytes, 1))
      continue;
    if (!raw_rva || raw_rva >= image_size || !is_exec_rva(image, raw_rva))
      continue;
    LONG compacted =
      (LONG)(((LONG)(raw_rva - tbl_rva) << 4) | ((arg_bytes >> 2) & 0xFu));
    write_sysimage_ro(image, image_size, tbl_rva + i * sizeof(LONG),
                      &compacted, sizeof(compacted));
  }
  return TRUE;
}

static BOOLEAN bind_win32k_table_stubs(const SYSTEM_IMAGE *image,
                                       ULONG image_size, ULONG tbl_rva,
                                       ULONG limit, BOOLEAN filter)
{
  if (!tbl_rva || !limit || !KiGetWin32kServiceRoutine(0, filter))
    return FALSE;
  for (ULONG i = 0; i < limit; i++) {
    LONG entry = 0;
    if (!read_sysimage_bytes(image, image_size, tbl_rva + i * sizeof(LONG),
                             &entry, sizeof(entry)))
      continue;
    LONG64 stub_rva = (LONG64)tbl_rva + (LONG64)(entry >> 4);
    if (stub_rva <= 0 || (ULONG64)stub_rva >= image_size ||
        !is_exec_rva(image, (ULONG)stub_rva))
      continue;
    ULONG_PTR src_va = (ULONG_PTR)image->Base + (ULONG)stub_rva;
    if (MiSystemImageCallTarget(src_va))
      continue;
    PVOID target = KiGetWin32kServiceRoutine(i, filter);
    if (target) {
      add_call_entry(src_va, target,
                     filter ? "W32kFilterStub" : "W32kServiceStub");
    }
  }
  return TRUE;
}

static void sync_kernel_win32k_ssdt(void)
{
  if (!g_gen_w32k_service_table || !g_gen_w32k_service_limit)
    return;
  const SYSTEM_IMAGE *kimg = &g_images[0];
  const KLDR_DATA_TABLE_ENTRY *km = &g_records[0];
  if (!kimg->Pages || !kimg->Base || !kimg->Headers || !km->SizeOfImage)
    return;
  const IMAGE_NT_HEADERS64 *nt = headers_of(kimg);
  if (!nt || nt->FileHeader.TimeDateStamp != 0xFDA9ED74u)
    return;
  struct {
    ULONG64 Base;
    ULONG64 Count;
    ULONG64 Limit;
    ULONG64 Number;
  } shadow1 = {
    .Base = (ULONG64)g_gen_w32k_service_table,
    .Count = 0,
    .Limit = g_gen_w32k_service_limit,
    .Number = (ULONG64)g_gen_w32k_argument_table,
  };
  write_sysimage_data(kimg, km->SizeOfImage, 0x0FC72C0u + 0x20u, &shadow1,
                      sizeof(shadow1));
  if (g_gen_w32k_service_table_filter && g_gen_w32k_service_limit_filter) {
    struct {
      ULONG64 Base;
      ULONG64 Count;
      ULONG64 Limit;
      ULONG64 Number;
    } filter1 = {
      .Base = (ULONG64)g_gen_w32k_service_table_filter,
      .Count = 0,
      .Limit = g_gen_w32k_service_limit_filter,
      .Number = (ULONG64)g_gen_w32k_argument_table_filter,
    };
    write_sysimage_data(kimg, km->SizeOfImage, 0x0FC7400u + 0x20u, &filter1,
                        sizeof(filter1));
  }
}

static BOOLEAN parse_leave_crit_mov_disp(const UCHAR *code, ULONG len,
                                         ULONG *pos_io, ULONG *disp_out)
{
  ULONG pos = *pos_io;
  if (pos + 4u <= len && code[pos] == 0x48u && code[pos + 1u] == 0x8Bu &&
      code[pos + 2u] == 0x40u && code[pos + 3u] < 0x80u) {
    *disp_out = (ULONG)code[pos + 3u];
    *pos_io = pos + 4u;
    return TRUE;
  }
  if (pos + 7u <= len && code[pos] == 0x48u && code[pos + 1u] == 0x8Bu &&
      code[pos + 2u] == 0x80u) {
    ULONG disp = 0;
    memcpy(&disp, code + pos + 3u, sizeof(disp));
    *disp_out = disp;
    *pos_io = pos + 7u;
    return TRUE;
  }
  return FALSE;
}

static BOOLEAN find_leave_crit_direct_slot(const SYSTEM_IMAGE *image,
                                           ULONG image_size, ULONG code_rva,
                                           const UCHAR *code, ULONG len)
{
  for (ULONG i = 0; i + 10u <= len; i++) {
    if (code[i] != 0x48u || code[i + 1u] != 0x8Bu || code[i + 2u] != 0x05u)
      continue;
    if (code[i + 7u] != 0x48u || code[i + 8u] != 0x85u || code[i + 9u] != 0xC0u)
      continue;
    LONG disp = 0;
    memcpy(&disp, code + i + 3u, sizeof(disp));
    LONG64 target = (LONG64)code_rva + (LONG64)i + 7 + (LONG64)disp;
    if (target < 0 || (ULONG64)target + sizeof(PVOID) > image_size)
      continue;
    ULONG slot_rva = (ULONG)target;
    if (!is_writable_data_rva(image, slot_rva, sizeof(PVOID)))
      continue;
    __atomic_store_n(&g_win32k_leave_crit_direct_slot,
                     (PVOID *)(image->Base + slot_rva), __ATOMIC_RELEASE);
    return TRUE;
  }
  return FALSE;
}

static void resolve_win32kbase_leave_crit(const SYSTEM_IMAGE *image,
                                          ULONG image_size)
{
  ULONG fn_rva = resolve_export_rva(image, image_size, "LeaveCrit");
  if (!fn_rva)
    fn_rva = resolve_export_rva(image, image_size, "UserSessionSwitchLeaveCrit");
  if (!fn_rva || fn_rva >= image_size)
    return;
  UCHAR code[0x80];
  ULONG code_len = image_size - fn_rva;
  if (code_len > sizeof(code))
    code_len = sizeof(code);
  if (!read_sysimage_bytes(image, image_size, fn_rva, code, code_len))
    return;
  ULONG helper_rva = 0;
  for (ULONG i = 0; i + 10u <= code_len; i++) {
    if (code[i] == 0x80u && code[i + 1u] == 0xF9u && code[i + 2u] == 0x08u &&
        code[i + 3u] == 0x75u && code[i + 5u] == 0xE8u) {
      LONG rel = 0;
      memcpy(&rel, code + i + 6u, sizeof(rel));
      LONG64 target = (LONG64)fn_rva + (LONG64)i + 10 + (LONG64)rel;
      if (target > 0 && (ULONG64)target < image_size) {
        helper_rva = (ULONG)target;
        break;
      }
    }
  }
  if (!helper_rva) {
    find_leave_crit_direct_slot(image, image_size, fn_rva, code, code_len);
    return;
  }
  UCHAR h[0x40];
  ULONG h_len = image_size - helper_rva;
  if (h_len > sizeof(h))
    h_len = sizeof(h);
  if (!read_sysimage_bytes(image, image_size, helper_rva, h, h_len))
    return;
  ULONG pos = 0;
  ULONG iat_rva = 0;
  while (pos + 6u <= h_len) {
    if (pos + 7u <= h_len && h[pos] == 0x48u && h[pos + 1u] == 0xFFu &&
        h[pos + 2u] == 0x15u) {
      LONG disp = 0;
      memcpy(&disp, h + pos + 3u, sizeof(disp));
      LONG64 target = (LONG64)helper_rva + (LONG64)pos + 7 + (LONG64)disp;
      if (target > 0 && (ULONG64)target + sizeof(ULONG64) <= image_size)
        iat_rva = (ULONG)target;
      pos += 7u;
      break;
    }
    if (h[pos] == 0xFFu && h[pos + 1u] == 0x15u) {
      LONG disp = 0;
      memcpy(&disp, h + pos + 2u, sizeof(disp));
      LONG64 target = (LONG64)helper_rva + (LONG64)pos + 6 + (LONG64)disp;
      if (target > 0 && (ULONG64)target + sizeof(ULONG64) <= image_size)
        iat_rva = (ULONG)target;
      pos += 6u;
      break;
    }
    pos++;
  }
  if (iat_rva) {
    if (pos + 5u <= h_len && h[pos] == 0x0Fu && h[pos + 1u] == 0x1Fu &&
        h[pos + 2u] == 0x44u && h[pos + 3u] == 0x00u && h[pos + 4u] == 0x00u)
      pos += 5u;
    ULONG off1 = 0;
    ULONG off2 = 0;
    if (parse_leave_crit_mov_disp(h, h_len, &pos, &off1) &&
        parse_leave_crit_mov_disp(h, h_len, &pos, &off2) &&
        pos + 3u <= h_len && h[pos] == 0x48u && h[pos + 1u] == 0x85u &&
        h[pos + 2u] == 0xC0u && off1 + sizeof(PVOID) <= 0x60u &&
        off2 + sizeof(PVOID) <= 0x2000u && (off1 & 7u) == 0 &&
        (off2 & 7u) == 0) {
      g_win32k_leave_crit_table_off = off1;
      g_win32k_leave_crit_slot_off = off2;
      g_win32k_leave_crit_iat_rva = iat_rva;
      __atomic_store_n(&g_win32k_leave_crit_has_apiset, TRUE, __ATOMIC_RELEASE);
      return;
    }
  }
  find_leave_crit_direct_slot(image, image_size, helper_rva, h, h_len);
}
#endif

static void sync_win32k_image(ULONG index)
{
#ifdef __x86_64__
  const SYSTEM_IMAGE *image = &g_images[index];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[index];
  if (!image->Pages || !image->Base || !m->SizeOfImage)
    return;
  if (_stricmp(leaf_of(g_rows[index].Path), "win32k.sys") != 0)
    return;
  init_image_security_cookie(index);

  ULONG tbl_rva = resolve_export_rva(image, m->SizeOfImage, "W32pServiceTable");
  ULONG arg_rva =
    resolve_export_rva(image, m->SizeOfImage, "W32pArgumentTable");
  ULONG lim_rva = resolve_export_rva(image, m->SizeOfImage, "W32pServiceLimit");
  ULONG ftbl_rva =
    resolve_export_rva(image, m->SizeOfImage, "W32pServiceTableFilter");
  ULONG farg_rva =
    resolve_export_rva(image, m->SizeOfImage, "W32pArgumentTableFilter");
  ULONG flim_rva =
    resolve_export_rva(image, m->SizeOfImage, "W32pServiceLimitFilter");

  if (!g_win32k_tables_compacted && tbl_rva && arg_rva && lim_rva) {
    ULONG limit = 0;
    ULONG flimit = 0;
    if (read_sysimage_bytes(image, m->SizeOfImage, lim_rva, &limit,
                            sizeof(limit)) &&
        limit && limit <= 4096u &&
        compact_win32k_table(image, m->SizeOfImage, tbl_rva, arg_rva, limit)) {
      g_gen_w32k_service_table = (ULONG_PTR)image->Base + tbl_rva;
      g_gen_w32k_argument_table = (ULONG_PTR)image->Base + arg_rva;
      g_gen_w32k_service_limit = limit;
      if (ftbl_rva && farg_rva && flim_rva &&
          read_sysimage_bytes(image, m->SizeOfImage, flim_rva, &flimit,
                              sizeof(flimit)) &&
          flimit && flimit <= 4096u &&
          compact_win32k_table(image, m->SizeOfImage, ftbl_rva, farg_rva,
                               flimit)) {
        g_gen_w32k_service_table_filter = (ULONG_PTR)image->Base + ftbl_rva;
        g_gen_w32k_argument_table_filter = (ULONG_PTR)image->Base + farg_rva;
        g_gen_w32k_service_limit_filter = flimit;
      }
      g_win32k_tables_compacted = TRUE;
    }
  }

  if (g_win32k_tables_compacted) {
    ULONG fn_rva = resolve_export_rva(image, m->SizeOfImage,
                                      "SysEntryGetW32pServiceTable");
    if (fn_rva) {
      replace_call_entry((ULONG_PTR)image->Base + fn_rva,
                         (PVOID)gen_sysentry_get_service_table,
                         "SysEntryGetW32pServiceTable");
    }
    fn_rva = resolve_export_rva(image, m->SizeOfImage,
                                "SysEntryGetW32pArgumentTable");
    if (fn_rva) {
      replace_call_entry((ULONG_PTR)image->Base + fn_rva,
                         (PVOID)gen_sysentry_get_argument_table,
                         "SysEntryGetW32pArgumentTable");
    }
    if (g_gen_w32k_service_table_filter) {
      fn_rva = resolve_export_rva(image, m->SizeOfImage,
                                  "SysEntryGetW32pServiceTableFilter");
      if (fn_rva) {
        replace_call_entry((ULONG_PTR)image->Base + fn_rva,
                           (PVOID)gen_sysentry_get_service_table_filter,
                           "SysEntryGetW32pServiceTableFilter");
      }
      fn_rva = resolve_export_rva(image, m->SizeOfImage,
                                  "SysEntryGetW32pArgumentTableFilter");
      if (fn_rva) {
        replace_call_entry((ULONG_PTR)image->Base + fn_rva,
                           (PVOID)gen_sysentry_get_argument_table_filter,
                           "SysEntryGetW32pArgumentTableFilter");
      }
    }
    if (!g_win32k_stubs_bound &&
        bind_win32k_table_stubs(image, m->SizeOfImage, tbl_rva,
                                g_gen_w32k_service_limit, FALSE)) {
      if (g_gen_w32k_service_table_filter) {
        bind_win32k_table_stubs(image, m->SizeOfImage, ftbl_rva,
                                g_gen_w32k_service_limit_filter, TRUE);
      }
      g_win32k_stubs_bound = TRUE;
    }
    sync_kernel_win32k_ssdt();
  }

  if (!g_win32k_session_probed) {
    g_win32k_session_probed = TRUE;
    probe_win32k_session_globals(image, m->SizeOfImage);
  }
  if (g_win32k_low_slots_rva && g_w32_low_slot0) {
    write_sysimage_data(image, m->SizeOfImage, g_win32k_low_slots_rva,
                        &g_w32_low_slot0, sizeof(g_w32_low_slot0));
  }
  if (g_win32k_high_slots_rva && g_w32_session_slots) {
    write_sysimage_data(image, m->SizeOfImage, g_win32k_high_slots_rva,
                        &g_w32_session_slots, sizeof(g_w32_session_slots));
  }
  resolve_sysimage_imports(image, m->SizeOfImage, nullptr);
#else
  (void)index;
#endif
}

static void sync_win32k_dispatch_slots(void)
{
#ifdef __x86_64__
  if (!g_win32k_slots_remapped && g_w32_slot_binds && g_w32_slot_bind_count &&
      g_w32_bind_genuine_slot) {
    ULONG base_size = 0;
    ULONG full_size = 0;
    const SYSTEM_IMAGE *w32base =
      find_sysimage_by_leaf("win32kbase.sys", &base_size);
    const SYSTEM_IMAGE *w32full =
      find_sysimage_by_leaf("win32kfull.sys", &full_size);
    if (w32base && w32full) {
      for (ULONG i = 0; i < g_w32_slot_bind_count; i++) {
        const MIME_WIN32K_SLOT_BIND *b = &g_w32_slot_binds[i];
        if (!b->Name || !b->Routine)
          continue;
        const SYSTEM_IMAGE *owner = w32base;
        ULONG rva = resolve_export_rva(w32base, base_size, b->Name);
        if (!rva) {
          owner = w32full;
          rva = resolve_export_rva(w32full, full_size, b->Name);
        }
        if (!rva)
          continue;
        ULONG_PTR gen_va = (ULONG_PTR)owner->Base + rva;
        add_call_entry(gen_va, b->Routine, b->Name);
        g_w32_bind_genuine_slot(b->Group, b->Slot, (PVOID)gen_va, b->Routine);
      }
      g_win32k_slots_remapped = TRUE;
    }
  }

  if (!g_win32k_ext_dxgk_bound && g_w32_ext_binds && g_w32_ext_bind_count) {
    ULONG dxgk_size = 0;
    const SYSTEM_IMAGE *dxgk =
      find_sysimage_by_leaf("dxgkrnl.sys", &dxgk_size);
    if (dxgk) {
      for (ULONG i = 0; i < g_w32_ext_bind_count; i++) {
        const MIME_WIN32K_EXT_BIND *b = &g_w32_ext_binds[i];
        if (!b->Name || !b->Routine)
          continue;
        ULONG rva = resolve_export_rva(dxgk, dxgk_size, b->Name);
        if (!rva)
          continue;
        ULONG_PTR gen_va = (ULONG_PTR)dxgk->Base + rva;
        if (!MiSystemImageCallTarget(gen_va))
          add_call_entry(gen_va, b->Routine, b->Name);
      }
      g_win32k_ext_dxgk_bound = TRUE;
    }
  }
#endif
}

static void sync_win32kbase_image(ULONG index)
{
#ifdef __x86_64__
  const SYSTEM_IMAGE *image = &g_images[index];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[index];
  if (!image->Pages || !image->Base || !m->SizeOfImage)
    return;
  PCSTR leaf = leaf_of(g_rows[index].Path);
  BOOLEAN is_base = (_stricmp(leaf, "win32kbase.sys") == 0);
  if (!is_base && _stricmp(leaf, "win32kfull.sys") != 0 &&
      _stricmp(leaf, "win32kbase_rs.sys") != 0 &&
      _stricmp(leaf, "cdd.dll") != 0)
    return;
  init_image_security_cookie(index);
  resolve_sysimage_imports(image, m->SizeOfImage, "win32k.sys");
  if (!is_base)
    return;
  if (!g_win32k_leave_crit_direct_slot && !g_win32k_leave_crit_has_apiset)
    resolve_win32kbase_leave_crit(image, m->SizeOfImage);
  if (g_win32k_leave_crit_has_apiset && g_win32k_leave_crit_iat_rva &&
      !g_win32k_leave_crit_iat_bound) {
    ULONG w32_size = 0;
    const SYSTEM_IMAGE *w32 = find_sysimage_by_leaf("win32k.sys", &w32_size);
    if (w32) {
      ULONG fn_rva =
        resolve_export_rva(w32, w32_size, "W32GetWin32kBaseApiSetTable");
      if (fn_rva) {
        ULONG64 target_va = (ULONG64)(ULONG_PTR)(w32->Base + fn_rva);
        if (write_sysimage_ro(image, m->SizeOfImage,
                              g_win32k_leave_crit_iat_rva, &target_va,
                              sizeof(target_va))) {
          g_win32k_leave_crit_iat_bound = TRUE;
        }
      }
    }
  }
#else
  (void)index;
#endif
}

PVOID *NTAPI MiGetWin32kLeaveCritCallback(PVOID base_api_set_table)
{
#ifdef __x86_64__
  PVOID *direct = __atomic_load_n(&g_win32k_leave_crit_direct_slot,
                                  __ATOMIC_ACQUIRE);
  if (direct)
    return direct;
  if (__atomic_load_n(&g_win32k_leave_crit_has_apiset, __ATOMIC_ACQUIRE) &&
      base_api_set_table &&
      (ULONG_PTR)base_api_set_table > MIME_USER_ADDRESS_LIMIT) {
    PUCHAR sub = __atomic_load_n(
      (PUCHAR *)((PUCHAR)base_api_set_table + g_win32k_leave_crit_table_off),
      __ATOMIC_ACQUIRE);
    if (sub && (ULONG_PTR)sub > MIME_USER_ADDRESS_LIMIT)
      return (PVOID *)(sub + g_win32k_leave_crit_slot_off);
  }
#else
  (void)base_api_set_table;
#endif
  return nullptr;
}

static void sync_ci_image(ULONG index)
{
  const SYSTEM_IMAGE *image = &g_images[index];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[index];
  if (!image->Pages || !image->Base || !m->SizeOfImage)
    return;
  if (_stricmp(leaf_of(g_rows[index].Path), "CI.dll") != 0)
    return;
  init_image_security_cookie(index);
  if (!g_ci_options_probed) {
    g_ci_options_probed = TRUE;
    g_ci_options_rva = find_ci_options_rva(image, m->SizeOfImage);
  }
  if (!g_ci_options_rva)
    return;
  ULONG ci_opts = SeComputeCiOptions();
  write_sysimage_data(image, m->SizeOfImage, g_ci_options_rva, &ci_opts,
                      sizeof(ci_opts));
}

#ifdef __x86_64__
static void emit_abs_jmp16(PUCHAR dst, ULONG64 target)
{
  dst[0] = 0xFF;
  dst[1] = 0x25;
  dst[2] = 0;
  dst[3] = 0;
  dst[4] = 0;
  dst[5] = 0;
  memcpy(dst + 6, &target, sizeof(target));
  dst[14] = 0xCC;
  dst[15] = 0xCC;
}

static BOOLEAN arm_kernel_lstar_virt(const SYSTEM_IMAGE *image,
                                     const KLDR_DATA_TABLE_ENTRY *m,
                                     ULONG64 *lstar_out, ULONG64 *cstar_out)
{
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  if (!nt || nt->FileHeader.TimeDateStamp != 0xFDA9ED74u)
    return FALSE;

  BOOLEAN shadow = (KiKernelVaShadowFlags() & 1u) != 0;
  ULONG lstar_rva = shadow ? 0xBCB200u : 0x6C1840u;
  ULONG cstar_rva = shadow ? 0xBCAE40u : 0x6C1300u;

  static const UCHAR sig_norm[12] = {0x0F, 0x01, 0xF8, 0x65, 0x48, 0x89,
                                     0x24, 0x25, 0x10, 0x00, 0x00, 0x00};
  static const UCHAR sig_shad[12] = {0x0F, 0x01, 0xF8, 0x65, 0x48, 0x89,
                                     0x24, 0x25, 0x10, 0xB0, 0x00, 0x00};
  UCHAR probe[12] = {};
  if (lstar_rva + sizeof(probe) > m->SizeOfImage ||
      cstar_rva >= m->SizeOfImage ||
      !read_sysimage_bytes(image, m->SizeOfImage, lstar_rva, probe,
                           sizeof(probe)) ||
      memcmp(probe, shadow ? sig_shad : sig_norm, sizeof(probe)) != 0)
    return FALSE;

  extern void KiSystemCall64(void);
  extern void KiSystemCall32(void);

  ULONG64 base = (ULONG64)(ULONG_PTR)image->Base;
  ULONG64 lstar_va = base + lstar_rva;
  ULONG64 cstar_va = base + cstar_rva;
  ULONG64 lstar_page_va = lstar_va & ~(ULONG64)(PAGE_SIZE - 1u);
  ULONG64 cstar_page_va = cstar_va & ~(ULONG64)(PAGE_SIZE - 1u);
  if (!MiSystemImageFault((ULONG_PTR)lstar_page_va) ||
      !MiSystemImageFault((ULONG_PTR)cstar_page_va))
    return FALSE;

  ULONG64 lstar_pte = MiReadPte(MiKernelRoot(), (ULONG_PTR)lstar_page_va);
  ULONG64 cstar_pte = MiReadPte(MiKernelRoot(), (ULONG_PTR)cstar_page_va);
  if (!(lstar_pte & MM_PTE_VALID) || !(cstar_pte & MM_PTE_VALID))
    return FALSE;

  SIZE_T cfg_pages = BYTES_TO_PAGES(sizeof(MimeExecTrapConfig));
  ULONG64 cfg_pa = MmAllocateContiguous(cfg_pages);
  if (!cfg_pa)
    return FALSE;
  MimeExecTrapConfig *cfg = (MimeExecTrapConfig *)HalPhysmap(cfg_pa);
  memset(cfg, 0, sizeof(*cfg));
  cfg->lstar_va = lstar_va;
  cfg->lstar_target = (ULONG64)(ULONG_PTR)KiSystemCall64;
  cfg->cstar_va = cstar_va;
  cfg->cstar_target = (ULONG64)(ULONG_PTR)KiSystemCall32;
  cfg->lstar_page_gpa = lstar_pte & MM_PTE_ADDR_MASK;
  cfg->cstar_page_gpa = cstar_pte & MM_PTE_ADDR_MASK;

  ULONG64 status = HalHypercall(MIME_HC_EXEC_TRAP, cfg_pa, sizeof(*cfg), 0, 0,
                                0, 0, nullptr);
  MmFreeContiguous(cfg_pa, cfg_pages);
  if (status != MIME_HC_STATUS_OK)
    return FALSE;

  *lstar_out = lstar_va;
  *cstar_out = cstar_va;
  return TRUE;
}

/* the genuine idt, kept byte for byte, with every entry execute-trapped to mime's handler of its vector. */
static BOOLEAN arm_kernel_idt_traps(const SYSTEM_IMAGE *image,
                                    const KLDR_DATA_TABLE_ENTRY *m,
                                    PVOID *gates, ULONG64 *lstar_out,
                                    ULONG64 *cstar_out)
{
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  if (!nt || nt->FileHeader.TimeDateStamp != 0xFDA9ED74u)
    return FALSE;

  BOOLEAN shadow = (KiKernelVaShadowFlags() & 1u) != 0;
  ULONG lstar_rva = shadow ? 0xBCB200u : 0x6C1840u;
  ULONG cstar_rva = shadow ? 0xBCAE40u : 0x6C1300u;
  static const UCHAR sig_norm[12] = {0x0F, 0x01, 0xF8, 0x65, 0x48, 0x89,
                                     0x24, 0x25, 0x10, 0x00, 0x00, 0x00};
  static const UCHAR sig_shad[12] = {0x0F, 0x01, 0xF8, 0x65, 0x48, 0x89,
                                     0x24, 0x25, 0x10, 0xB0, 0x00, 0x00};
  UCHAR probe[12] = {};
  if (lstar_rva + sizeof(probe) > m->SizeOfImage ||
      cstar_rva >= m->SizeOfImage ||
      !read_sysimage_bytes(image, m->SizeOfImage, lstar_rva, probe,
                           sizeof(probe)) ||
      memcmp(probe, shadow ? sig_shad : sig_norm, sizeof(probe)) != 0)
    return FALSE;

  ULONG64 ilo = (ULONG64)(ULONG_PTR)image->Base;
  ULONG64 ihi = ilo + m->SizeOfImage;
  /* the genuine windows gates: a thunk per vector, and the table of the ones that differ. */
  const ULONG64 thunk_rva = 0xbca2c0u, table_rva = 0x1008270u, table_end = 0x1008680u;
  if (ilo + thunk_rva + 256u * 8u > ihi || ilo + table_end > ihi)
    return FALSE;
  if (!MiSystemImageFault((ULONG_PTR)(ilo + table_rva)))
    return FALSE;
  ULONG64 overrides[256] = {};
  const ULONG64 *tbl = (const ULONG64 *)(ULONG_PTR)(ilo + table_rva);
  for (; (ULONG_PTR)(tbl + 3) <= ilo + table_end; tbl += 3) {
    ULONG idx = *(const UCHAR *)tbl;
    if (!tbl[1] || idx > 255u)
      break;
    overrides[idx] = tbl[1];
  }

  extern void KiSystemCall64(void);
  extern void KiSystemCall32(void);
  extern UCHAR KiIsrBase[], KiDebugTrap[], KiNmiInterrupt[];
  extern UCHAR KiFlushIpi[], KiGenericIpi[];

  SIZE_T cfg_pages = BYTES_TO_PAGES(sizeof(MimeExecTrapConfig));
  ULONG64 cfg_pa = MmAllocateContiguous(cfg_pages);
  if (!cfg_pa)
    return FALSE;
  MimeExecTrapConfig *cfg = (MimeExecTrapConfig *)HalPhysmap(cfg_pa);
  memset(cfg, 0, sizeof(*cfg));

  ULONG_PTR vas[MIME_EXEC_TRAP_MAX_PAGES];
  ULONG page_count = 0;
  for (ULONG v = 0; v < 256u; v++) {
    ULONG64 off = overrides[v] ? overrides[v] : ilo + thunk_rva + 8u * v;
    PVOID target = KiIsrBase + v * 16;
    if (off < ilo || off >= ihi)
      off = (ULONG64)(ULONG_PTR)(KiIsrBase + v * 16);
    if (v == 1)
      target = KiDebugTrap;
    else if (v == 2)
      target = KiNmiInterrupt;
    else if (v == KI_VECTOR_FLUSH)
      target = KiFlushIpi;
    else if (v == KI_VECTOR_GENERIC)
      target = KiGenericIpi;
    gates[v] = (PVOID)(ULONG_PTR)off;
    cfg->entries[v].guest_va = off;
    cfg->entries[v].target_va = (ULONG64)(ULONG_PTR)target;
    ULONG_PTR page = (ULONG_PTR)off & ~(ULONG_PTR)(PAGE_SIZE - 1u);
    if (!MiSystemImageFault(page)) {
      MmFreeContiguous(cfg_pa, cfg_pages);
      return FALSE;
    }
    ULONG64 pte = MiReadPte(MiKernelRoot(), page);
    ULONG64 gpa = pte & MM_PTE_ADDR_MASK;
    if (!(pte & MM_PTE_VALID) || !gpa || page_count >= RTL_NUMBER_OF(vas)) {
      MmFreeContiguous(cfg_pa, cfg_pages);
      return FALSE;
    }
    BOOLEAN seen = FALSE;
    for (ULONG i = 0; i < page_count; i++)
      seen |= cfg->pages_gpa[i] == gpa;
    if (!seen) {
      /* the guest must be allowed to fetch these pages; the host trap makes them execute-only. */
      MiMapPage(MiKernelRoot(), page, gpa, MM_KERNEL_RX | MM_PTE_GLOBAL);
      vas[page_count] = page;
      cfg->pages_gpa[page_count++] = gpa;
    }
  }
  cfg->entry_count = 256u;
  ULONG64 base = (ULONG64)(ULONG_PTR)image->Base;
  ULONG64 lstar_va = base + lstar_rva;
  ULONG64 cstar_va = base + cstar_rva;
  cfg->lstar_va = lstar_va;
  cfg->lstar_target = (ULONG64)(ULONG_PTR)KiSystemCall64;
  cfg->cstar_va = cstar_va;
  cfg->cstar_target = (ULONG64)(ULONG_PTR)KiSystemCall32;
  ULONG64 extra_pages[2] = {lstar_va & ~(ULONG64)(PAGE_SIZE - 1u),
                            cstar_va & ~(ULONG64)(PAGE_SIZE - 1u)};
  for (ULONG extra = 0; extra < RTL_NUMBER_OF(extra_pages); extra++) {
    if (!MiSystemImageFault((ULONG_PTR)extra_pages[extra])) {
      MmFreeContiguous(cfg_pa, cfg_pages);
      return FALSE;
    }
    ULONG64 pte = MiReadPte(MiKernelRoot(), (ULONG_PTR)extra_pages[extra]);
    ULONG64 gpa = pte & MM_PTE_ADDR_MASK;
    if (!(pte & MM_PTE_VALID) || !gpa)
      { MmFreeContiguous(cfg_pa, cfg_pages); return FALSE; }
    if (extra == 0)
      cfg->lstar_page_gpa = gpa;
    else
      cfg->cstar_page_gpa = gpa;
  }
  cfg->page_count = page_count;
  for (ULONG i = 0; i < page_count; i++)
    MiFlushTlbPage(vas[i], 0, TRUE);

  ULONG64 status = HalHypercall(MIME_HC_EXEC_TRAP, cfg_pa, sizeof(*cfg), 0, 0,
                                0, 0, nullptr);
  MmFreeContiguous(cfg_pa, cfg_pages);
  if (status != MIME_HC_STATUS_OK)
    return FALSE;
  *lstar_out = lstar_va;
  *cstar_out = cstar_va;
  return TRUE;
}

static void install_kernel_kvas_traps(void)
{
  if (g_kernel_traps_installed)
    return;
  const SYSTEM_IMAGE *image = &g_images[0];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[0];
  if (!image->Pages || !image->Base || !image->Headers || !m->SizeOfImage)
    return;
  g_kernel_traps_installed = TRUE;
  PVOID genuine_gates[256];
  ULONG64 glstar = 0, gcstar = 0;
  if (arm_kernel_idt_traps(image, m, genuine_gates, &glstar, &gcstar)) {
    KiInstallGenuineTraps(genuine_gates, glstar, gcstar,
                          (ULONG64)(ULONG_PTR)image->Base + 0xbca2c0u, 0x801u);
    return;
  }
  const IMAGE_NT_HEADERS64 *nt = headers_of(image);
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
  ULONG slack_rva = 0;
  ULONG avail = 0;
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    if (memcmp(sec[i].Name, "KVASCODE", 8) != 0)
      continue;
    ULONG vsz = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize
                                        : sec[i].SizeOfRawData;
    ULONG start = (sec[i].VirtualAddress + vsz + 15u) & ~15u;
    ULONG end = (sec[i].VirtualAddress + vsz + PAGE_SIZE - 1u) &
                ~(PAGE_SIZE - 1u);
    if (end <= m->SizeOfImage && end > start && end - start >= 0xB00u) {
      slack_rva = start;
      avail = end - start;
    }
    break;
  }
  if (!slack_rva)
    return;
  ULONG_PTR base_va = (ULONG_PTR)image->Base + slack_rva;
  if (!MiSystemImageFault(base_va))
    return;
  ULONG64 pte = MiReadPte(MiKernelRoot(), base_va);
  if (!(pte & MM_PTE_VALID))
    return;
  ULONG64 pa = pte & MM_PTE_ADDR_MASK;
  PUCHAR out = HalPhysmap(pa) + (slack_rva & (PAGE_SIZE - 1u));
  for (ULONG i = 0; i < avail; i++) {
    if (out[i] != 0)
      return;
  }
  extern UCHAR KiTrapCommon[], KiDebugTrap[], KiNmiInterrupt[];
  extern UCHAR KiFlushIpi[], KiGenericIpi[], KiPageFaultFast[];
  extern void KiSystemCall64(void);
  extern void KiSystemCall32(void);
  emit_abs_jmp16(out + 0x00u, (ULONG64)(ULONG_PTR)KiTrapCommon);
  emit_abs_jmp16(out + 0x10u, (ULONG64)(ULONG_PTR)KiDebugTrap);
  emit_abs_jmp16(out + 0x20u, (ULONG64)(ULONG_PTR)KiNmiInterrupt);
  emit_abs_jmp16(out + 0x30u, (ULONG64)(ULONG_PTR)KiFlushIpi);
  emit_abs_jmp16(out + 0x40u, (ULONG64)(ULONG_PTR)KiGenericIpi);
  emit_abs_jmp16(out + 0x50u, (ULONG64)(ULONG_PTR)KiSystemCall64);
  emit_abs_jmp16(out + 0x60u, (ULONG64)(ULONG_PTR)KiSystemCall32);
  emit_abs_jmp16(out + 0x70u, (ULONG64)(ULONG_PTR)KiPageFaultFast);
  ULONG off = 0x80u;
  PVOID gates[256];
  for (ULONG v = 0; v < 256u; v++) {
    if (v == 1u) {
      gates[v] = (PVOID)(base_va + 0x10u);
      continue;
    }
    if (v == 2u) {
      gates[v] = (PVOID)(base_va + 0x20u);
      continue;
    }
    if (v == KI_VECTOR_FLUSH) {
      gates[v] = (PVOID)(base_va + 0x30u);
      continue;
    }
    if (v == KI_VECTOR_GENERIC) {
      gates[v] = (PVOID)(base_va + 0x40u);
      continue;
    }
    if (off + 12u > avail)
      return;
    gates[v] = (PVOID)(base_va + off);
    BOOLEAN has_err = (v == 8u || v == 10u || v == 11u || v == 12u ||
                       v == 13u || v == 14u || v == 17u || v == 21u ||
                       v == 29u || v == 30u);
    if (!has_err) {
      out[off++] = 0x6A;
      out[off++] = 0x00;
    }
    if (v < 128u) {
      out[off++] = 0x6A;
      out[off++] = (UCHAR)v;
    }
    else {
      out[off++] = 0x68;
      out[off++] = (UCHAR)v;
      out[off++] = 0;
      out[off++] = 0;
      out[off++] = 0;
    }
    out[off++] = 0xE9;
    LONG rel = -(LONG)(off + 4u);
    memcpy(out + off, &rel, sizeof(rel));
    off += 4u;
  }
  MiMapPage(MiKernelRoot(), base_va & ~(ULONG_PTR)(PAGE_SIZE - 1u), pa,
            MM_KERNEL_RX | MM_PTE_GLOBAL);
  KiFlushInstructionCache();
  ULONG64 lstar_va = (ULONG64)(base_va + 0x50u);
  ULONG64 cstar_va = (ULONG64)(base_va + 0x60u);
  arm_kernel_lstar_virt(image, m, &lstar_va, &cstar_va);
  KiInstallGenuineTraps(gates, lstar_va, cstar_va, (ULONG64)base_va,
                        (ULONG64)off);
}
#endif

void MiInstallKernelTraps(void)
{
#ifdef __x86_64__
  install_kernel_kvas_traps();
#endif
  PspNormalizeKernelThreadStarts();
#ifdef __x86_64__
  KiCanonicalizeSleepingSystemStacks();
#endif
}

PVOID MiFindGenuineKernelExport(const char *name)
{
  if (!name || !g_hal_tables_bound)
    return nullptr;
  const SYSTEM_IMAGE *image = &g_images[0];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[0];
  if (!image->Pages || !image->Base || !m->SizeOfImage)
    return nullptr;
  ULONG rva = resolve_export_rva(image, m->SizeOfImage, name);
  if (!rva || rva >= m->SizeOfImage)
    return nullptr;
  ULONG_PTR va = (ULONG_PTR)image->Base + rva;
  MiSystemImageFault(va);
  if (rva + 0x520u < m->SizeOfImage)
    MiSystemImageFault(va + 0x520u);
  return (PVOID)va;
}

static BOOLEAN is_synced_win32k_global(const char *name)
{
  static const char *const names[] = {
    "W32pServiceTable",
    "W32pServiceTableFilter",
    "W32pServiceLimit",
    "W32pServiceLimitFilter",
    "W32pArgumentTable",
    "W32pArgumentTableFilter",
    "ext_ms_win_moderncore_win32k_base_sysentry_l1_table",
    "ext_ms_win_moderncore_win32k_base_sysentry_l1_table_size",
    "gSessionApiSetHostRefCount",
    "gSessionApiSetHostRefCountLock",
  };
  for (ULONG i = 0; i < RTL_NUMBER_OF(names); i++) {
    if (!strcmp(name, names[i]))
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN is_synced_clfs_global(const char *name)
{
  return !strcmp(name, "CLFS_LSN_INVALID") || !strcmp(name, "CLFS_LSN_NULL");
}

PVOID MiResolveGenuineExport(PKLDR_DATA_TABLE_ENTRY backing_mod,
                             const char *name, PVOID backing_target)
{
  if (!name || !backing_mod || !g_hal_tables_bound)
    return nullptr;
  ULONG idx = ~0u;
  if (backing_mod == MiBackingKernelModule()) {
    idx = 0u;
  }
  else {
    for (ULONG i = 1u; i < RTL_NUMBER_OF(g_rows); i++) {
      if (g_images[i].Pages && g_images[i].Base &&
          leaf_is(leaf_of(g_rows[i].Path), &backing_mod->BaseDllName)) {
        idx = i;
        break;
      }
    }
  }
  if (idx == ~0u)
    return nullptr;
  const SYSTEM_IMAGE *image = &g_images[idx];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[idx];
  if (!image->Pages || !image->Base || !m->SizeOfImage)
    return nullptr;
  ULONG gen_rva = resolve_export_rva(image, m->SizeOfImage, name);
  if (!gen_rva || gen_rva >= m->SizeOfImage)
    return nullptr;
  ULONG_PTR gen_va = (ULONG_PTR)image->Base + gen_rva;
  if (MiSystemImageCallTarget(gen_va))
    return (PVOID)gen_va;
  if (backing_target && is_exec_rva(image, gen_rva)) {
    add_export_call_entry(image, m->SizeOfImage, gen_rva, backing_target, name);
    if (MiSystemImageCallTarget(gen_va))
      return (PVOID)gen_va;
  }
  if (idx == 0u && is_synced_kernel_global(name)) {
    MiSystemImageFault(gen_va);
    if (!strcmp(name, "HalDispatchTable") ||
        !strcmp(name, "HalPrivateDispatchTable")) {
      if (gen_rva + 0x520u < m->SizeOfImage)
        MiSystemImageFault(gen_va + 0x520u);
    }
    return (PVOID)gen_va;
  }
  if (idx != 0u && _stricmp(leaf_of(g_rows[idx].Path), "win32k.sys") == 0 &&
      is_synced_win32k_global(name)) {
    MiSystemImageFault(gen_va);
    return (PVOID)gen_va;
  }
  if (idx != 0u && _stricmp(leaf_of(g_rows[idx].Path), "CLFS.SYS") == 0 &&
      is_synced_clfs_global(name)) {
    MiSystemImageFault(gen_va);
    return (PVOID)gen_va;
  }
  return nullptr;
}

static ULONG_PTR fallback_exec_va(const SYSTEM_IMAGE *image, ULONG image_size,
                                  ULONG bk_rva)
{
  ULONG_PTR sh_base = (ULONG_PTR)image->Base;
  const IMAGE_NT_HEADERS64 *nt = image->Headers ? headers_of(image) : nullptr;
  if (nt) {
    const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    const IMAGE_SECTION_HEADER *chosen = nullptr;
    for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
      ULONG ch = sec[i].Characteristics;
      if ((ch & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_DISCARDABLE)) !=
          IMAGE_SCN_MEM_EXECUTE)
        continue;
      if (!memcmp(sec[i].Name, ".text\0\0\0", 8)) {
        chosen = &sec[i];
        break;
      }
      if (!chosen)
        chosen = &sec[i];
    }
    if (chosen) {
      ULONG va = chosen->VirtualAddress;
      ULONG sz = chosen->Misc.VirtualSize ? chosen->Misc.VirtualSize
                                          : chosen->SizeOfRawData;
      if (va < image_size) {
        if (sz > image_size - va)
          sz = image_size - va;
        if (sz > 0x200u)
          return sh_base + va + 0x100u + (bk_rva % (sz - 0x200u));
        if (sz)
          return sh_base + va + (bk_rva % sz);
      }
    }
  }
  return sh_base +
         (image->SizeOfHeaders < image_size ? image->SizeOfHeaders : 0u);
}

PVOID MiSysImageTranslateAddress(PVOID addr)
{
  if (!addr)
    return nullptr;
  ULONG_PTR orig_pc = (ULONG_PTR)addr;
  ULONG_PTR pc = orig_pc;
#ifdef __x86_64__
  PVOID stub_target = KiForeignStubTarget(pc);
  if (stub_target)
    pc = (ULONG_PTR)stub_target;
#endif

  PKLDR_DATA_TABLE_ENTRY bk = nullptr;
  ULONG shadow_idx = ~0u;
  PKLDR_DATA_TABLE_ENTRY bk_kern = MiBackingKernelModule();
  if (bk_kern && bk_kern->DllBase && bk_kern->SizeOfImage) {
    ULONG_PTR lo = (ULONG_PTR)bk_kern->DllBase;
    if (pc >= lo && pc < lo + bk_kern->SizeOfImage) {
      bk = bk_kern;
      shadow_idx = 0u;
    }
  }
  if (!bk) {
    ULONG n = __atomic_load_n(&g_backing_image_count, __ATOMIC_ACQUIRE);
    for (ULONG b = 0; b < n; b++) {
      PKLDR_DATA_TABLE_ENTRY m = g_backing_images[b];
      if (!m || !m->DllBase || !m->SizeOfImage)
        continue;
      ULONG_PTR lo = (ULONG_PTR)m->DllBase;
      if (pc >= lo && pc < lo + m->SizeOfImage) {
        bk = m;
        shadow_idx = g_backing_shadow_idx[b];
        break;
      }
    }
  }
  if (!bk || shadow_idx >= RTL_NUMBER_OF(g_rows))
    return addr;

  const SYSTEM_IMAGE *image = &g_images[shadow_idx];
  const KLDR_DATA_TABLE_ENTRY *sh = &g_records[shadow_idx];
  ULONG pages = __atomic_load_n(&image->Pages, __ATOMIC_ACQUIRE);
  if (!pages || !image->Base || !sh->SizeOfImage)
    return addr;

  ULONG_PTR bk_base = (ULONG_PTR)bk->DllBase;
  ULONG_PTR sh_base = (ULONG_PTR)image->Base;
  ULONG sh_size = sh->SizeOfImage;
  ULONG_PTR sh_end = sh_base + sh_size;

  if (MiCallEntries) {
    ULONG count = __atomic_load_n(&g_call_entry_count, __ATOMIC_ACQUIRE);
    ULONG_PTR best_src = 0;
    ULONG_PTR best_dist = ~0ull;
    ULONG_PTR unbacked = (ULONG_PTR)unbacked_system_image_stub;
    for (ULONG k = 0; k < count; k++) {
      ULONG_PTR src = MiCallEntries[k].Source;
      if (src < sh_base || src >= sh_end)
        continue;
      ULONG_PTR tgt =
        __atomic_load_n(&MiCallEntries[k].Target, __ATOMIC_ACQUIRE);
      if (tgt == unbacked)
        continue;
      if (tgt == orig_pc)
        return (PVOID)src;
      ULONG_PTR raw = tgt;
#ifdef __x86_64__
      PVOID unwrapped = KiForeignStubTarget(tgt);
      if (unwrapped)
        raw = (ULONG_PTR)unwrapped;
#endif
      if (raw == unbacked)
        continue;
      if (raw == pc)
        return (PVOID)src;
      if (raw >= bk_base && raw < pc) {
        ULONG_PTR dist = pc - raw;
        if (dist < best_dist && dist <= 0x1000u &&
            is_exec_rva(image, (ULONG)(src - sh_base))) {
          best_dist = dist;
          best_src = src;
        }
      }
    }
    if (best_src) {
      ULONG src_rva = (ULONG)(best_src - sh_base);
      if (best_dist < sh_size - src_rva &&
          is_exec_rva(image, src_rva + (ULONG)best_dist))
        return (PVOID)(best_src + best_dist);
      return (PVOID)best_src;
    }
  }

  return (PVOID)fallback_exec_va(image, sh_size, (ULONG)(pc - bk_base));
}

PVOID MiGenuineKernelThreadStart(PVOID routine, BOOLEAN idle)
{
  if (!routine)
    return routine;
  PKLDR_DATA_TABLE_ENTRY bk = MiBackingKernelModule();
  if (!bk || !bk->DllBase || !bk->SizeOfImage)
    return routine;
  ULONG_PTR addr = (ULONG_PTR)routine;
  ULONG_PTR bk_base = (ULONG_PTR)bk->DllBase;
  BOOLEAN is_backing = (addr >= bk_base && addr < bk_base + bk->SizeOfImage);
  if (!is_backing) {
    PKLDR_DATA_TABLE_ENTRY mod = MiLookupModule(addr);
    if (mod && MiIsBackingModule(mod))
      is_backing = TRUE;
  }
  if (!is_backing)
    return routine;
  const SYSTEM_IMAGE *image = &g_images[0];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[0];
  if (!image->Pages || !image->Base || !m->SizeOfImage)
    return routine;
  const IMAGE_NT_HEADERS64 *nt = image->Headers ? headers_of(image) : nullptr;
#ifdef __x86_64__
  if (nt && nt->FileHeader.TimeDateStamp == 0xFDA9ED74u) {
    static const ULONG worker_rvas[] = {
      0x47ADB0u, 0x45DE20u, 0x5900B0u, 0x5AFCB0u,
      0x582EB0u, 0x5AB760u, 0x65A3D0u,
    };
    ULONG rva = idle ? 0x65A3D0u
                     : worker_rvas[((addr >> 4) ^ (addr >> 12)) %
                                   RTL_NUMBER_OF(worker_rvas)];
    if (rva < m->SizeOfImage)
      return (PVOID)((ULONG_PTR)image->Base + rva);
  }
#else
  (void)idle;
  (void)nt;
#endif
  ULONG fallback = resolve_export_rva(image, m->SizeOfImage,
                                      "PsCreateSystemThread");
  if (fallback && fallback < m->SizeOfImage)
    return (PVOID)((ULONG_PTR)image->Base + fallback);
  return routine;
}

ULONG64 MiCanonicalizeKernelFrame(ULONG64 rip)
{
  if (!rip)
    return 0;
  return (ULONG64)(ULONG_PTR)MiSysImageTranslateAddress(
    (PVOID)(ULONG_PTR)rip);
}

BOOLEAN MiBackingCanonicalTable(ULONG64 out[7])
{
#ifdef __x86_64__
  const SYSTEM_IMAGE *image = &g_images[0];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[0];
  if (!image->Pages || !image->Base || !m->SizeOfImage)
    return FALSE;
  const IMAGE_NT_HEADERS64 *nt = image->Headers ? headers_of(image) : nullptr;
  if (!nt || nt->FileHeader.TimeDateStamp != 0xFDA9ED74u)
    return FALSE;
  static const ULONG worker_rvas[7] = {
    0x47ADB0u, 0x45DE20u, 0x5900B0u, 0x5AFCB0u,
    0x582EB0u, 0x5AB760u, 0x65A3D0u,
  };
  for (ULONG i = 0; i < 7; i++) {
    if (worker_rvas[i] >= m->SizeOfImage)
      return FALSE;
    out[i] = (ULONG64)(ULONG_PTR)image->Base + worker_rvas[i];
  }
  return TRUE;
#else
  (void)out;
  return FALSE;
#endif
}

PVOID MiBindPatchGuardDpcRoutine(ULONG index, PVOID backing_routine)
{
#ifdef __x86_64__
  const SYSTEM_IMAGE *image = &g_images[0];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[0];
  const IMAGE_NT_HEADERS64 *nt = image->Headers ? headers_of(image) : nullptr;
  if (!backing_routine || !image->Pages || !image->Base || !nt ||
      nt->FileHeader.TimeDateStamp != 0xFDA9ED74u)
    return backing_routine;

  static const struct {
    ULONG Rva;
    UCHAR SigLen;
    UCHAR Sig[12];
    PCSTR Name;
  } routines[3] = {
    {0x5D4370u, 5, {0x33, 0xC0, 0x87, 0x02, 0xC3}, "KiPgDpcRoutine0"},
    {0x5E14A0u, 12,
     {0x48, 0x83, 0xEC, 0x28, 0x4C, 0x8B, 0xC2, 0xBA, 0x01, 0x00, 0x00, 0x00},
     "KiPgDpcRoutine1"},
    {0x651C60u, 12,
     {0x48, 0x83, 0xEC, 0x28, 0x48, 0xB8, 0x20, 0x03, 0x00, 0x00, 0x80, 0xF7},
     "KiPgDpcRoutine2"},
  };
  ULONG slot = index % RTL_NUMBER_OF(routines);
  ULONG rva = routines[slot].Rva;
  UCHAR probe[12] = {};
  if (rva + routines[slot].SigLen <= m->SizeOfImage &&
      read_sysimage_bytes(image, m->SizeOfImage, rva, probe,
                          routines[slot].SigLen) &&
      memcmp(probe, routines[slot].Sig, routines[slot].SigLen) == 0) {
    ULONG_PTR va = (ULONG_PTR)image->Base + rva;
    MiSystemImageFault(va);
    add_call_entry(va, backing_routine, routines[slot].Name);
    return (PVOID)va;
  }
#else
  (void)index;
#endif
  return backing_routine;
}

PVOID MiBindKernelDpcRoutine(ULONG slot, PVOID backing_routine)
{
#ifdef __x86_64__
  const SYSTEM_IMAGE *image = &g_images[0];
  const KLDR_DATA_TABLE_ENTRY *m = &g_records[0];
  const IMAGE_NT_HEADERS64 *nt = image->Headers ? headers_of(image) : nullptr;
  if (!backing_routine || !image->Pages || !image->Base || !nt ||
      nt->FileHeader.TimeDateStamp != 0xFDA9ED74u)
    return backing_routine;

  static const struct {
    ULONG Rva;
    UCHAR Sig[12];
    PCSTR Name;
  } routines[4] = {
    {0x5E14E0u,
     {0x48, 0x83, 0xEC, 0x28, 0xBA, 0x01, 0x00, 0x00, 0x00, 0x8B, 0xC2, 0xF0},
     "ExpTimerDpcRoutine"},
    {0x461FB0u,
     {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8D, 0x8A, 0x30, 0x04, 0x00},
     "IopTimerDispatch"},
    {0x651980u,
     {0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0xCA, 0xE8, 0xC8, 0xD3, 0xDE, 0xFF},
     "CmFcpFlushDpc"},
    {0x6681A0u,
     {0x48, 0x83, 0xEC, 0x28, 0xBA, 0x01, 0x00, 0x00, 0x00, 0x33, 0xC0, 0xF0},
     "KiKernelDpc3"},
  };
  ULONG idx = slot % RTL_NUMBER_OF(routines);
  ULONG rva = routines[idx].Rva;
  UCHAR probe[12] = {};
  if (rva + sizeof(probe) <= m->SizeOfImage &&
      read_sysimage_bytes(image, m->SizeOfImage, rva, probe, sizeof(probe)) &&
      memcmp(probe, routines[idx].Sig, sizeof(probe)) == 0) {
    ULONG_PTR va = (ULONG_PTR)image->Base + rva;
    MiSystemImageFault(va);
    add_call_entry(va, backing_routine, routines[idx].Name);
    return (PVOID)va;
  }
#else
  (void)slot;
#endif
  return backing_routine;
}

void MiSyncSystemGlobals(void)
{
  ExAcquireFastMutex(&g_sync_lock);
  sync_kernel_globals();
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_rows); i++) {
    if (g_images[i].Pages) {
      sync_ci_image(i);
      sync_win32k_image(i);
      sync_win32kbase_image(i);
    }
  }
  sync_win32k_dispatch_slots();
  ExReleaseFastMutex(&g_sync_lock);
}

void MiRegisterWin32kState(const WIN32_CALLOUTS *callouts)
{
#ifdef __x86_64__
  if (!callouts)
    return;
  ExAcquireFastMutex(&g_sync_lock);
  g_w32_low_slot0 = callouts->LowSessionSlot0;
  g_w32_session_slots = callouts->SessionGlobalSlots;
  g_w32_slot_binds = callouts->SlotBinds;
  g_w32_slot_bind_count = callouts->SlotBindCount;
  g_w32_ext_binds = callouts->ExtBinds;
  g_w32_ext_bind_count = callouts->ExtBindCount;
  g_w32_bind_genuine_slot = callouts->BindGenuineSlot;
  ExReleaseFastMutex(&g_sync_lock);
  MiSyncSystemGlobals();
#else
  (void)callouts;
#endif
}

static ULONG backing_frame_hash(ULONG64 frame)
{
  return (ULONG)(((frame >> PAGE_SHIFT) * 0x9E3779B97F4A7C15ull) >> 32) &
         (BACKING_FRAME_SLOTS - 1u);
}

static void record_backing_frames(PKLDR_DATA_TABLE_ENTRY backing)
{
  if (!backing || !backing->DllBase || !backing->SizeOfImage ||
      backing == MiBackingKernelModule())
    return;
  volatile ULONG64 *frames =
    __atomic_load_n(&g_backing_frames, __ATOMIC_ACQUIRE);
  if (!frames) {
    ULONG64 *alloc = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                     BACKING_FRAME_SLOTS * sizeof(ULONG64),
                                     KI_TAG('M', 'm', 'S', 'i'));
    if (!alloc) {
      __atomic_store_n(&g_backing_frame_overflow, 1u, __ATOMIC_RELEASE);
      return;
    }
    volatile ULONG64 *expected = nullptr;
    if (__atomic_compare_exchange_n(&g_backing_frames, &expected, alloc, FALSE,
                                    __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
      frames = alloc;
    }
    else {
      ExFreePool(alloc);
      frames = expected;
    }
  }
  ULONG_PTR base = (ULONG_PTR)backing->DllBase & ~(ULONG_PTR)(PAGE_SIZE - 1);
  ULONG_PTR end = ROUND_TO_PAGES((ULONG_PTR)backing->DllBase +
                                 backing->SizeOfImage);
  for (ULONG_PTR va = base; va < end; va += PAGE_SIZE) {
    LARGE_INTEGER pa = MmGetPhysicalAddress((PVOID)va);
    ULONG64 frame = (ULONG64)pa.QuadPart & ~(ULONG64)(PAGE_SIZE - 1);
    if (!frame)
      continue;
    ULONG slot = backing_frame_hash(frame);
    BOOLEAN inserted = FALSE;
    for (ULONG probe = 0; probe < BACKING_FRAME_SLOTS; probe++) {
      ULONG idx = (slot + probe) & (BACKING_FRAME_SLOTS - 1u);
      ULONG64 seen = __atomic_load_n(&frames[idx], __ATOMIC_ACQUIRE);
      if (seen == frame) {
        inserted = TRUE;
        break;
      }
      if (!seen &&
          __atomic_compare_exchange_n(&frames[idx], &seen, frame, FALSE,
                                      __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
        inserted = TRUE;
        break;
      }
    }
    if (!inserted)
      __atomic_store_n(&g_backing_frame_overflow, 1u, __ATOMIC_RELEASE);
  }
}

BOOLEAN MiIsBackingImagePhysical(ULONG64 pa)
{
  ULONG64 frame = pa & ~(ULONG64)(PAGE_SIZE - 1);
  if (!frame)
    return FALSE;
  volatile ULONG64 *frames =
    __atomic_load_n(&g_backing_frames, __ATOMIC_ACQUIRE);
  if (frames) {
    ULONG slot = backing_frame_hash(frame);
    for (ULONG probe = 0; probe < BACKING_FRAME_SLOTS; probe++) {
      ULONG idx = (slot + probe) & (BACKING_FRAME_SLOTS - 1u);
      ULONG64 seen = __atomic_load_n(&frames[idx], __ATOMIC_ACQUIRE);
      if (!seen)
        break;
      if (seen == frame)
        return TRUE;
    }
  }
  if (!__atomic_load_n(&g_backing_frame_overflow, __ATOMIC_ACQUIRE))
    return FALSE;
  ULONG count = __atomic_load_n(&g_backing_image_count, __ATOMIC_ACQUIRE);
  for (ULONG b = 0; b < count; b++) {
    PKLDR_DATA_TABLE_ENTRY m = g_backing_images[b];
    if (!m || !m->DllBase || !m->SizeOfImage || m == MiBackingKernelModule())
      continue;
    ULONG_PTR base = (ULONG_PTR)m->DllBase & ~(ULONG_PTR)(PAGE_SIZE - 1);
    ULONG_PTR end = ROUND_TO_PAGES((ULONG_PTR)m->DllBase + m->SizeOfImage);
    for (ULONG_PTR va = base; va < end; va += PAGE_SIZE) {
      LARGE_INTEGER p = MmGetPhysicalAddress((PVOID)va);
      if (((ULONG64)p.QuadPart & ~(ULONG64)(PAGE_SIZE - 1)) == frame)
        return TRUE;
    }
  }
  return FALSE;
}

static RTL_GENERIC_COMPARE_RESULTS NTAPI piddb_compare(PRTL_AVL_TABLE table,
                                                       PVOID first,
                                                       PVOID second)
{
  (void)table;
  const PIDDB_CACHE_ENTRY *a = (const PIDDB_CACHE_ENTRY *)first;
  const PIDDB_CACHE_ENTRY *b = (const PIDDB_CACHE_ENTRY *)second;
  if (a->TimeDateStamp < b->TimeDateStamp)
    return GenericLessThan;
  if (a->TimeDateStamp > b->TimeDateStamp)
    return GenericGreaterThan;
  LONG cmp = RtlCompareUnicodeString(&a->DriverName, &b->DriverName, TRUE);
  if (cmp < 0)
    return GenericLessThan;
  if (cmp > 0)
    return GenericGreaterThan;
  return GenericEqual;
}

static PVOID NTAPI piddb_allocate(PRTL_AVL_TABLE table, ULONG bytes)
{
  (void)table;
  return ExAllocatePool2(POOL_FLAG_NON_PAGED, bytes,
                         KI_TAG('P', 'i', 'D', 'b'));
}

static void NTAPI piddb_free(PRTL_AVL_TABLE table, PVOID buffer)
{
  (void)table;
  if (buffer)
    ExFreePool(buffer);
}

void MiPiDDBCacheInit(PERESOURCE lock, PLIST_ENTRY list, PVOID avl_table,
                      PVOID cmp_fn, PVOID alloc_fn, PVOID free_fn)
{
  if (!list || !avl_table)
    return;
  BOOLEAN is_genuine = cmp_fn != nullptr;
  ULONG64 state = KiAcquireRawLock(&g_piddb_spin);
  if (g_piddb_ready && (g_piddb_genuine || !is_genuine)) {
    KiReleaseRawLock(&g_piddb_spin, state);
    return;
  }
  InitializeListHead(list);
  PRTL_AVL_TABLE tbl = (PRTL_AVL_TABLE)avl_table;
  RtlInitializeGenericTableAvl(tbl, piddb_compare, piddb_allocate, piddb_free,
                               nullptr);
  (void)lock;
  g_piddb_list = list;
  g_piddb_table = tbl;
  g_piddb_saved_cmp = cmp_fn ? cmp_fn : (PVOID)piddb_compare;
  g_piddb_saved_alloc = alloc_fn ? alloc_fn : (PVOID)piddb_allocate;
  g_piddb_saved_free = free_fn ? free_fn : (PVOID)piddb_free;
  tbl->CompareRoutine = (PRTL_AVL_COMPARE_ROUTINE)g_piddb_saved_cmp;
  tbl->AllocateRoutine = (PRTL_AVL_ALLOCATE_ROUTINE)g_piddb_saved_alloc;
  tbl->FreeRoutine = (PRTL_AVL_FREE_ROUTINE)g_piddb_saved_free;
  g_piddb_ready = TRUE;
  g_piddb_genuine = is_genuine;
  KiReleaseRawLock(&g_piddb_spin, state);
#ifdef __x86_64__
  if (cmp_fn)
    add_call_entry((ULONG_PTR)cmp_fn, (PVOID)piddb_compare,
                   "PiCompareDDBCacheEntries");
  if (alloc_fn)
    add_call_entry((ULONG_PTR)alloc_fn, (PVOID)piddb_allocate,
                   "PiAllocateGenericTableEntry");
  if (free_fn)
    add_call_entry((ULONG_PTR)free_fn, (PVOID)piddb_free,
                   "PiFreeGenericTableEntry");
#endif
}

void MiPiDDBCacheInsert(PCUNICODE_STRING driver_name, ULONG timestamp,
                        NTSTATUS status)
{
  if (!g_piddb_ready || !g_piddb_table || !g_piddb_list || !driver_name ||
      !driver_name->Buffer || !driver_name->Length)
    return;
  USHORT len = driver_name->Length;
  PWSTR name_copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, len + sizeof(WCHAR),
                                    KI_TAG('P', 'i', 'D', 'b'));
  if (!name_copy)
    return;
  memcpy(name_copy, driver_name->Buffer, len);
  name_copy[len / sizeof(WCHAR)] = 0;

  PIDDB_CACHE_ENTRY key = {};
  key.DriverName.Length = len;
  key.DriverName.MaximumLength = (USHORT)(len + sizeof(WCHAR));
  key.DriverName.Buffer = name_copy;
  key.TimeDateStamp = timestamp;
  key.LoadStatus = status;

  BOOLEAN added = FALSE;
  ULONG64 state = KiAcquireRawLock(&g_piddb_spin);
  g_piddb_table->CompareRoutine = piddb_compare;
  g_piddb_table->AllocateRoutine = piddb_allocate;
  g_piddb_table->FreeRoutine = piddb_free;
  PPIDDB_CACHE_ENTRY inserted = (PPIDDB_CACHE_ENTRY)
    RtlInsertElementGenericTableAvl(g_piddb_table, &key, sizeof(key), &added);
  if (inserted && added) {
    InitializeListHead(&inserted->List);
    InsertTailList(g_piddb_list, &inserted->List);
  }
  g_piddb_table->CompareRoutine = (PRTL_AVL_COMPARE_ROUTINE)g_piddb_saved_cmp;
  g_piddb_table->AllocateRoutine =
    (PRTL_AVL_ALLOCATE_ROUTINE)g_piddb_saved_alloc;
  g_piddb_table->FreeRoutine = (PRTL_AVL_FREE_ROUTINE)g_piddb_saved_free;
  KiReleaseRawLock(&g_piddb_spin, state);
  if (!inserted || !added)
    ExFreePool(name_copy);
}

void MiRegisterBackingImage(PKLDR_DATA_TABLE_ENTRY backing)
{
  if (!backing)
    return;
  record_backing_frames(backing);
  ExAcquireFastMutex(&g_sync_lock);
  ULONG shadow_idx = ~0u;
  if (backing == MiBackingKernelModule()) {
    shadow_idx = 0u;
  }
  else {
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_rows); i++) {
      if (leaf_is(leaf_of(g_rows[i].Path), &backing->BaseDllName)) {
        shadow_idx = i;
        break;
      }
    }
  }
  ULONG count = __atomic_load_n(&g_backing_image_count, __ATOMIC_RELAXED);
  BOOLEAN seen = FALSE;
  for (ULONG b = 0; b < count; b++) {
    if (g_backing_images[b] == backing) {
      g_backing_shadow_idx[b] = shadow_idx;
      seen = TRUE;
      break;
    }
  }
  if (!seen && count < RTL_NUMBER_OF(g_backing_images)) {
    g_backing_images[count] = backing;
    g_backing_shadow_idx[count] = shadow_idx;
    __atomic_store_n(&g_backing_image_count, count + 1u, __ATOMIC_RELEASE);
  }
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_images); i++) {
    if (g_images[i].Pages) {
      bind_backing_image(i, backing);
      sync_win32k_image(i);
      sync_win32kbase_image(i);
    }
  }
  sync_win32k_dispatch_slots();
  ExReleaseFastMutex(&g_sync_lock);
}

void MiRegisterSystemImageCalls(const MIME_SYSIMAGE_CALL *calls, ULONG count)
{
  if (!calls || !count)
    return;
  ExAcquireFastMutex(&g_sync_lock);
  if (g_call_group_count < RTL_NUMBER_OF(g_call_groups)) {
    g_call_groups[g_call_group_count].Calls = calls;
    g_call_groups[g_call_group_count].Count = count;
    g_call_group_count++;
  }
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_images); i++) {
    if (g_images[i].Pages)
      resolve_image_calls_group(i, calls, count);
  }
  ExReleaseFastMutex(&g_sync_lock);
}

ULONG_PTR MiSystemImageCallTarget(ULONG_PTR pc)
{
  if (!MiCallEntries || !MiCallHash)
    return 0;
  ULONG slot = call_hash_slot(pc);
  for (ULONG probe = 0; probe < CALL_HASH_SLOTS; probe++) {
    ULONG idx = __atomic_load_n(&MiCallHash[slot], __ATOMIC_ACQUIRE);
    if (!idx)
      return 0;
    if (MiCallEntries[idx - 1u].Source == pc) {
      return __atomic_load_n(&MiCallEntries[idx - 1u].Target,
                             __ATOMIC_ACQUIRE);
    }
    slot = (slot + 1u) & (CALL_HASH_SLOTS - 1u);
  }
  return 0;
}

ULONG_PTR MiResolveUnbackedSystemImageCall(ULONG_PTR pc, ULONG_PTR caller)
{
  for (ULONG i = 0; i < RTL_NUMBER_OF(g_images); i++) {
    const SYSTEM_IMAGE *image = &g_images[i];
    ULONG pages = __atomic_load_n(&image->Pages, __ATOMIC_ACQUIRE);
    if (!pages || pc < (ULONG_PTR)image->Base ||
        pc >= (ULONG_PTR)image->Base + (ULONG_PTR)pages * PAGE_SIZE)
      continue;
    ULONG rva = (ULONG)(pc - (ULONG_PTR)image->Base);
    if (!is_exec_rva(image, rva))
      return 0;
    ULONG_PTR stub = (ULONG_PTR)unbacked_system_image_stub;
    cache_call_entry_raw(pc, stub);
    KiLogPrintf("unimplemented system image call %s+0x%x from %p",
                leaf_of(g_rows[i].Path), rva, (PVOID)caller);
    return stub;
  }
  return 0;
}
