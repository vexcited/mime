/*
 * section objects: image sections from PE files, file and pagefile backed data sections, and views.
 *
 * an image section keeps one prototype copy of the image laid out at its preferred base. views at that
 * base share the read-only pages and get private copies of writable ones. an image the system may move has
 * a base drawn for it, see select_image_base, and its views there share the pages relocated for that base.
 *
 * prototype pages are built on first touch from the file's read-only pages: the rom for system files,
 * the host window for others, see IoGetFileWindow. when the loaded page equals the file page byte for
 * byte, which mime's 4K file alignment makes common, the file page itself is used. pagefile backed
 * pages start as demand zero. images of the system files are built once and cached.
 */
#include "../ntos.h"
#include "../se/se.h"
#include <mime/ntrtlsec.h>

#ifndef STATUS_MAPPED_ALIGNMENT
#define STATUS_MAPPED_ALIGNMENT ((NTSTATUS)0xC0000220L)
#endif
#ifndef STATUS_SECTION_NOT_EXTENDED
#define STATUS_SECTION_NOT_EXTENDED ((NTSTATUS)0xC0000087L)
#endif
#ifndef SEC_IMAGE_NO_EXECUTE
#define SEC_IMAGE_NO_EXECUTE 0x11000000u
#endif
#define MI_IMAGE_NO_EXECUTE 0x2u

KI_ALMOSTRO POBJECT_TYPE MmSectionType;

static void forget_file_image(PSECTION s);
static void write_back_detach(PSECTION s);
static void release_image_base(PSECTION s);

static void bind_section_control_area(PSECTION s, PFILE_OBJECT file,
                                      BOOLEAN image)
{
  if (!s)
    return;
  if (!s->ControlArea.Segment) {
    s->Segment.ControlArea = &s->ControlArea;
    s->Segment.TotalNumberOfPtes = s->PageCount;
    s->Segment.SizeOfSegment = s->Size;
    s->Segment.BasedAddress = (PVOID)s->BasedAddress;
    InitializeListHead(&s->ControlArea.ListHead);
    s->ControlArea.NumberOfSectionReferences = 1;
    s->ControlArea.Flags = image ? 0xA0u : 0x80u;
    s->ControlArea.FilePointer = (ULONG64)(ULONG_PTR)(s->File ? s->File : file);
    s->Subsection.ControlArea = &s->ControlArea;
    s->WinControlArea = &s->ControlArea;
    s->WinSizeOfSection = s->Size;
    s->WinSectionFlags = image
                             ? ((s->Flags & SEC_IMAGE_NO_EXECUTE) ==
                                        SEC_IMAGE_NO_EXECUTE
                                    ? 0x80020u
                                    : 0x20u)
                             : 0u;
    s->WinInitialProtect = s->Protect;
    __atomic_store_n(&s->ControlArea.Segment, &s->Segment, __ATOMIC_RELEASE);
  }
  if (image && ((s->Segment.SegmentFlags >> 24) & 0x7Fu) == 0) {
    PFILE_OBJECT f = s->File ? s->File : file;
    UCHAR sig_level = 0, sig_type = 0;
    PBOOLEAN miss = s->SourcePa ? &s->SignatureMiss : nullptr;
    if (f && SeGetFileSignatureInfo(f, &sig_level, &sig_type, miss)) {
      ULONG sig_byte = (ULONG)(sig_level & 0x0Fu) |
                       ((ULONG)(sig_type & 0x07u) << 4);
      s->Segment.SegmentFlags =
          (s->Segment.SegmentFlags & 0x80FFFFFFu) | (sig_byte << 24);
    }
  }
  PSECTION_OBJECT_POINTERS sop = file ? file->SectionObjectPointer : nullptr;
  if (!sop && s->File)
    sop = s->File->SectionObjectPointer;
  if (!sop)
    return;
  PVOID *slot = image ? &sop->ImageSectionObject : &sop->DataSectionObject;
  PVOID expected = nullptr;
  if (__atomic_compare_exchange_n(slot, &expected, &s->ControlArea, FALSE,
                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    s->Sop = sop;
  }
}

static void unbind_section_control_area(PSECTION s)
{
  PSECTION_OBJECT_POINTERS sop = s->Sop;
  if (!sop)
    return;
  PVOID expected = &s->ControlArea;
  __atomic_compare_exchange_n(&sop->ImageSectionObject, &expected, nullptr,
                              FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
  expected = &s->ControlArea;
  __atomic_compare_exchange_n(&sop->DataSectionObject, &expected, nullptr,
                              FALSE, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
  s->Sop = nullptr;
}

static void unmap_system_pages(PVOID base, SIZE_T pages)
{
  ULONG64 *root = MiKernelRoot();
  ULONG_PTR va = (ULONG_PTR)base;
  SIZE_T left = pages;
  while (left) {
    SIZE_T chunk = 512 - ((va >> PAGE_SHIFT) & 0x1FF);
    if (chunk > left)
      chunk = left;
    ULONG64 *pte = MiWalk(root, va, FALSE, 3);
    if (pte)
      MiClearPtes(pte, va, chunk, 0, nullptr);
    va += chunk << PAGE_SHIFT;
    left -= chunk;
  }
  MmFreeSystemVa(base, pages);
}

static void section_delete(PVOID object)
{
    PSECTION s = object;
    forget_file_image(s);
    release_image_base(s);
    /* off the list first, so that no read of the file finds a section that is going. */
    write_back_detach(s);
    /* what a view wrote and no unmap sent to the file, as when a process ends with its views. */
    MiSectionWriteBack(s, 0, s->Size);
    if (s->PageHash)
        ExFreePool(s->PageHash);
    if (s->SystemVa) {
        SIZE_T pages = s->SystemPages ? s->SystemPages : s->PageCount;
        unmap_system_pages(s->SystemVa, pages);
        s->SystemVa = nullptr;
        s->SystemPages = 0;
    }
    if (s->Pages) {
        /* rom and window pages are not ram and have no pfn. */
        for (ULONG i = 0; i < s->PageCount && !(s->Flags & MI_SECTION_PHYSICAL); i++)
            if (s->Pages[i] && MiGetPfn(s->Pages[i]))
                MmFreePage(s->Pages[i]);
        ExFreePool(s->Pages);
    }
    if (s->RelocPages) {
        for (ULONG i = 0; i < s->PageCount; i++)
            if (s->RelocPages[i])
                MmFreePage(s->RelocPages[i]);
        ExFreePool(s->RelocPages);
    }
    if (s->RelocIndex)
        ExFreePool(s->RelocIndex);
    if (s->PageProtect)
        ExFreePool(s->PageProtect);
    MmWindowSectionDetach(s);
    IoReleaseFileWindow(s->SourceRef);
    if (s->Redirect)
        ObDereferenceObject(s->Redirect);
    if (s->ShadowBacking)
        ObDereferenceObject(s->ShadowBacking);
    if (s->ShadowMeta)
        MiFreeShadowMeta(s->ShadowMeta);
    unbind_section_control_area(s);
    if (s->File)
        ObDereferenceObject(s->File);
    if (s->FileName.Buffer)
        ExFreePool(s->FileName.Buffer);
    if (s->DeviceName.Buffer)
        ExFreePool(s->DeviceName.Buffer);
}

static NTSTATUS alloc_section(ULONG64 size, PSECTION *out)
{
    PSECTION s;
    NTSTATUS status = ObCreateObject(MmSectionType, nullptr, KernelMode, sizeof(SECTION), (PVOID *)&s);
    if (!NT_SUCCESS(status))
        return status;
    memset(s, 0, sizeof(*s));
    s->Size = size;
    s->PageCount = (ULONG)BYTES_TO_PAGES(size);
    s->Pages = ExAllocatePool2(POOL_FLAG_NON_PAGED, (s->PageCount + 1) * sizeof(ULONG64), KI_TAG('M', 'm', 'S', 'p'));
    if (!s->Pages) {
        ObDereferenceObject(s);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *out = s;
    return STATUS_SUCCESS;
}

static IMAGE_DATA_DIRECTORY image_directory(const IMAGE_NT_HEADERS64 *nt, ULONG index)
{
    if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
        const IMAGE_OPTIONAL_HEADER32 *opt = (const void *)&nt->OptionalHeader;
        return index < opt->NumberOfRvaAndSizes ? opt->DataDirectory[index] : (IMAGE_DATA_DIRECTORY){0};
    }
    return index < nt->OptionalHeader.NumberOfRvaAndSizes ? nt->OptionalHeader.DataDirectory[index] : (IMAGE_DATA_DIRECTORY){0};
}

static void load_image_page(const UCHAR *file, ULONG64 file_size, const IMAGE_NT_HEADERS64 *nt, ULONG page, PUCHAR out);

/* returns a new ram page or a page of the source. */
static ULONG64 build_page(PSECTION s, ULONG index)
{
    ULONG64 off = (ULONG64)index << PAGE_SHIFT;
    ULONG64 source_pages = ROUND_TO_PAGES(s->SourceSize); /* the rom and windows pad files with zeros. */
    if (!s->SourcePa || ((s->Flags & SEC_IMAGE) == 0 && off >= s->SourceSize))
        return MmAllocatePage();
    const UCHAR *src = HalPhysmap(s->SourcePa);
    if (!(s->Flags & SEC_IMAGE) && (s->Flags & (MI_SECTION_SHARE_SOURCE | MI_SECTION_WRITABLE_WINDOW)) &&
        off + PAGE_SIZE <= source_pages)
        return s->SourcePa + off;
    ULONG64 pa = MmAllocatePageNoZero();
    if (!pa)
        return 0;
    PUCHAR page = HalPhysmap(pa);
    if (s->Flags & SEC_IMAGE) {
        const IMAGE_NT_HEADERS64 *nt = (const void *)(src + ((const IMAGE_DOS_HEADER *)src)->e_lfanew);
        load_image_page(src, s->SourceSize, nt, index, page);
    } else {
        ULONG64 n = s->SourceSize - off < PAGE_SIZE ? s->SourceSize - off : PAGE_SIZE;
        memcpy(page, src + off, n);
        memset(page + n, 0, PAGE_SIZE - n);
    }
    return pa;
}

/* built on first use. 0 when out of memory. */
ULONG64 MiSectionPage(PSECTION s, ULONG index)
{
    PSECTION copy = __atomic_load_n(&s->Redirect, __ATOMIC_ACQUIRE);
    if (copy)
        return index < copy->PageCount ? MiSectionPage(copy, index) : 0;
    if ((s->Flags & MI_SECTION_PHYSICAL) && !s->Pages) {
      ULONG64 pa = (ULONG64)index << PAGE_SHIFT;
      return MiIsHiddenPhysical(pa) ? 0 : pa;
    }
    ULONG64 pa = __atomic_load_n(&s->Pages[index], __ATOMIC_ACQUIRE);
    if (pa)
        return pa;
    pa = build_page(s, index);
    if (!pa)
        return 0;
    ULONG64 expected = 0;
    if (!__atomic_compare_exchange_n(&s->Pages[index], &expected, pa, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        if (MiGetPfn(pa))
            MmFreePage(pa);
        pa = expected;
    }
    return pa;
}

/* a view page left for the first touch, see MmAccessFault. */
ULONG64 MiSectionSwPte(ULONG protect)
{
    return MM_SWPTE_COMMITTED | MM_SWPTE_SECTION | ((ULONG64)(protect & 0x7FF) << MM_SWPTE_PROT_SHIFT);
}

/* the rom and read-only windows are read-only to the guest, so writable views of their pages copy on write. */
ULONG64 MiSectionPteAttrs(PSECTION s, ULONG protect, ULONG64 pa, BOOLEAN shared)
{
    ULONG64 attrs = MiProtectToPte(protect, TRUE) | (shared ? MM_PTE_SW_SHARED : 0);
    /* writes to a file's writable window or physical section go straight through. */
    if (!MiGetPfn(pa) && (protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) &&
        !(s->Flags & (MI_SECTION_WRITABLE_WINDOW | MI_SECTION_PHYSICAL)))
        attrs = MI_PTE_SET_RO(attrs) | MM_PTE_SW_COW;
    if (s->ShadowBacking &&
        (protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                    PAGE_EXECUTE_WRITECOPY | PAGE_EXECUTE_READWRITE)))
        attrs = MI_PTE_SET_SHADOW_NX(attrs);
    if (s->Flags & MI_SECTION_WRITE_COMBINE)
        attrs = MI_PTE_SET_WRITE_COMBINE(attrs);
    return attrs;
}

/*
 * like Windows, a view away from the image base relocates only the pages the relocation table touches
 * and shares the rest with the file. mime does it on first touch rather than at map time, which matters
 * for images of hundreds of megabytes. pages relocated for the first view's base belong to the section
 * and are shared by views at that base. views elsewhere get private ones.
 */
#define RELOC_NO_BLOCK 0x3FFFFFFFu
#define RELOC_BLOCK_MASK 0x3FFFFFFFu
#define RELOC_HEADER 0x40000000u    /* the page holds bytes of the base the headers name. */
#define RELOC_STRADDLED 0x80000000u /* a fixup of the previous page reaches into this one. */

/* reads image bytes as the file has them, from the prototype pages. */
static BOOLEAN read_prototype(PSECTION s, ULONG64 rva, void *out, ULONG length)
{
    PUCHAR bytes = out;
    while (length) {
        ULONG64 index = rva >> PAGE_SHIFT;
        ULONG64 pa = index < s->PageCount ? MiSectionPage(s, (ULONG)index) : 0;
        if (!pa)
            return FALSE;
        ULONG in = (ULONG)(rva & (PAGE_SIZE - 1));
        ULONG n = PAGE_SIZE - in < length ? PAGE_SIZE - in : length;
        memcpy(bytes, (PUCHAR)HalPhysmap(pa) + in, n);
        bytes += n;
        rva += n;
        length -= n;
    }
    return TRUE;
}

static ULONG fixup_width(USHORT entry)
{
    ULONG type = entry >> 12;
    return type == IMAGE_REL_BASED_DIR64 ? 8 : type == IMAGE_REL_BASED_HIGHLOW ? 4 : 0;
}

/* the largest relocation block accepted: a page's worth of 16-bit entries. */
#define RELOC_BLOCK_ENTRIES 2048

/* false when the block is larger than a page's worth or runs past the table. */
static BOOLEAN read_reloc_block(PSECTION s, ULONG offset, IMAGE_BASE_RELOCATION *block, USHORT *entries, ULONG *count)
{
    if (offset + sizeof(*block) > s->RelocSize || !read_prototype(s, (ULONG64)s->RelocRva + offset, block, sizeof(*block)))
        return FALSE;
    if (block->SizeOfBlock < sizeof(*block) || offset + block->SizeOfBlock > s->RelocSize)
        return FALSE;
    ULONG n = (block->SizeOfBlock - sizeof(*block)) / 2;
    if (n > RELOC_BLOCK_ENTRIES)
        return FALSE;
    *count = n;
    return !n || read_prototype(s, (ULONG64)s->RelocRva + offset + sizeof(*block), entries, n * 2);
}

/*
 * has the host read a part of a file window before it is used with locks held:
 * the first touch of a page the host does not have waits for the disk.
 */
static void touch_window(const UCHAR *file, ULONG64 offset, ULONG64 length)
{
  ULONG64 end = offset + length;

  for (ULONG64 at = offset & ~(ULONG64)(PAGE_SIZE - 1); at < end;
       at += PAGE_SIZE) {
    UCHAR byte;

    KiCopyUnlocked(&byte, file + at, sizeof(byte));
  }
}

static void touch_relocations(PSECTION s)
{
  if (!s->SourcePa || !s->RelocSize ||
      __atomic_load_n(&s->RelocIndexState, __ATOMIC_ACQUIRE))
    return;

  const UCHAR *file = HalPhysmap(s->SourcePa);
  const IMAGE_NT_HEADERS64 *nt =
    (const void *)(file + ((const IMAGE_DOS_HEADER *)file)->e_lfanew);
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);

  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    ULONG raw = MiImageRawSize(nt, &sec[i]);

    if (s->RelocRva < sec[i].VirtualAddress ||
        s->RelocRva - sec[i].VirtualAddress >= raw)
      continue;

    ULONG in = s->RelocRva - sec[i].VirtualAddress;
    ULONG length = raw - in < s->RelocSize ? raw - in : s->RelocSize;

    touch_window(file, (ULONG64)sec[i].PointerToRawData + in, length);
    break;
  }
}

/* maps each page to its relocation block. null when the table has a layout the index cannot describe. */
static ULONG *reloc_index(PSECTION s)
{
    ULONG state = __atomic_load_n(&s->RelocIndexState, __ATOMIC_ACQUIRE);
    if (state == 1)
        return s->RelocIndex;
    if (state == 2 || s->RelocSize >= RELOC_BLOCK_MASK)
        return nullptr;
    ULONG *index = ExAllocatePool2(POOL_FLAG_NON_PAGED | POOL_FLAG_UNINITIALIZED, ((SIZE_T)s->PageCount + 1) * sizeof(ULONG),
                                   KI_TAG('M', 'm', 'R', 'x'));
    if (!index)
        return nullptr;
    for (ULONG i = 0; i <= s->PageCount; i++)
        index[i] = RELOC_NO_BLOCK;
    USHORT entries[RELOC_BLOCK_ENTRIES];
    BOOLEAN ok = TRUE;
    ULONG offset = 0;
    while (ok && offset + sizeof(IMAGE_BASE_RELOCATION) <= s->RelocSize) {
        IMAGE_BASE_RELOCATION block;
        ULONG count;
        if (!read_reloc_block(s, offset, &block, entries, &count)) {
            ok = FALSE;
            break;
        }
        ULONG page = block.VirtualAddress >> PAGE_SHIFT;
        if (page < s->PageCount) {
            if ((index[page] & RELOC_BLOCK_MASK) != RELOC_NO_BLOCK) {
                ok = FALSE; /* two blocks for one page. */
                break;
            }
            index[page] = (index[page] & RELOC_STRADDLED) | offset;
            for (ULONG i = 0; i < count; i++) {
                ULONG width = fixup_width(entries[i]);
                if (!width)
                    continue;
                ULONG64 rva = (ULONG64)block.VirtualAddress + (entries[i] & 0xFFF);
                ULONG64 end_page = (rva + width - 1) >> PAGE_SHIFT;
                if (end_page > page) {
                    if (end_page > page + 1) {
                        ok = FALSE;
                        break;
                    }
                    if (page + 1 < s->PageCount)
                        index[page + 1] |= RELOC_STRADDLED;
                }
            }
        }
        offset += block.SizeOfBlock;
    }
    if (!ok) {
        ExFreePool(index);
        __atomic_store_n(&s->RelocIndexState, 2, __ATOMIC_RELEASE);
        return nullptr;
    }
    for (ULONG b = 0; b < s->Image.BaseFieldWidth; b++)
        if (((s->Image.BaseFieldRva + b) >> PAGE_SHIFT) < s->PageCount)
            index[(s->Image.BaseFieldRva + b) >> PAGE_SHIFT] |= RELOC_HEADER;
    ULONG *first = nullptr;
    if (!__atomic_compare_exchange_n(&s->RelocIndex, &first, index, FALSE,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        ExFreePool(index);
        index = first;
    }
    __atomic_store_n(&s->RelocIndexState, 1, __ATOMIC_RELEASE);
    return index;
}

static BOOLEAN page_needs_relocation(PSECTION s, ULONG64 index)
{
    ULONG entry = s->RelocIndex[index];
    return (entry & RELOC_BLOCK_MASK) != RELOC_NO_BLOCK || (entry & (RELOC_STRADDLED | RELOC_HEADER));
}

/*
 * the base the headers name is the one the image is at: windows 11 shows the base it drew for an image there, and a
 * program finds its own image, or relocates a view it mapped itself, by that field.
 */
static void relocate_base_field(PSECTION s, ULONG page, LONG64 delta, PUCHAR out)
{
    ULONG64 base = s->Image.ImageBase + (ULONG64)delta;
    for (ULONG b = 0; b < s->Image.BaseFieldWidth; b++) {
        ULONG rva = s->Image.BaseFieldRva + b;
        if ((rva >> PAGE_SHIFT) == page)
            out[rva & (PAGE_SIZE - 1)] = (UCHAR)(base >> (8 * b));
    }
}

/*
 * applies the fixups of one block to page, held in out as a copy of the file's page. with the previous
 * page's block, only fixups that straddle into this page apply, and only their bytes in this page are written.
 */
static BOOLEAN relocate_block(PSECTION s, ULONG offset, ULONG block_page, ULONG page, LONG64 delta, PUCHAR out)
{
    (void)block_page;
    USHORT entries[RELOC_BLOCK_ENTRIES];
    IMAGE_BASE_RELOCATION block;
    ULONG count;
    if (!read_reloc_block(s, offset, &block, entries, &count))
        return FALSE;
    for (ULONG i = 0; i < count; i++) {
        ULONG width = fixup_width(entries[i]);
        if (!width)
            continue;
        ULONG64 rva = (ULONG64)block.VirtualAddress + (entries[i] & 0xFFF);
        if (rva + width > s->Size)
            continue;
        ULONG64 start_page = rva >> PAGE_SHIFT;
        ULONG64 end_page = (rva + width - 1) >> PAGE_SHIFT;
        if (start_page != page && end_page != page)
            continue;
        UCHAR bytes[8];
        if (start_page == page && end_page == page) {
            memcpy(bytes, out + (rva & (PAGE_SIZE - 1)), width);
        } else if (!read_prototype(s, rva, bytes, width)) {
            return FALSE;
        }
        ULONG64 v = 0;
        memcpy(&v, bytes, width);
        v += (ULONG64)delta;
        memcpy(bytes, &v, width);
        for (ULONG b = 0; b < width; b++)
            if (((rva + b) >> PAGE_SHIFT) == page)
                out[(rva + b) & (PAGE_SIZE - 1)] = bytes[b];
    }
    return TRUE;
}

static BOOLEAN build_relocated_page(PSECTION s, ULONG page, LONG64 delta, PUCHAR out)
{
    ULONG64 prototype = MiSectionPage(s, page);
    if (!prototype)
        return FALSE;
    memcpy(out, HalPhysmap(prototype), PAGE_SIZE);
    ULONG entry = s->RelocIndex[page];
    if ((entry & RELOC_BLOCK_MASK) != RELOC_NO_BLOCK && !relocate_block(s, entry & RELOC_BLOCK_MASK, page, page, delta, out))
        return FALSE;
    if ((entry & RELOC_STRADDLED) && page > 0) {
        ULONG before = s->RelocIndex[page - 1] & RELOC_BLOCK_MASK;
        if (before != RELOC_NO_BLOCK && !relocate_block(s, before, page - 1, page, delta, out))
            return FALSE;
    }
    if (entry & RELOC_HEADER)
        relocate_base_field(s, page, delta, out);
    return TRUE;
}

/* the relocated page the section keeps for its shared base. 0 when out of memory. */
static ULONG64 shared_relocated_page(PSECTION s, ULONG page, LONG64 delta)
{
    ULONG64 pa = __atomic_load_n(&s->RelocPages[page], __ATOMIC_ACQUIRE);
    if (pa)
        return pa;
    pa = MmAllocatePageNoZero();
    if (!pa)
        return 0;
    if (!build_relocated_page(s, page, delta, HalPhysmap(pa))) {
        MmFreePage(pa);
        return 0;
    }
    ULONG64 expected = 0;
    if (!__atomic_compare_exchange_n(&s->RelocPages[page], &expected, pa, FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        MmFreePage(pa);
        return expected;
    }
    return pa;
}

BOOLEAN MiSectionFaultPage(PMMVAD vad, ULONG_PTR page, ULONG protect, ULONG64 *pa, BOOLEAN *shared)
{
    PSECTION s = vad->Section;
    ULONG64 index = (vad->SectionOffset + (page - vad->StartVa)) >> PAGE_SHIFT;
    if (index >= s->PageCount)
        return FALSE;
    ULONG64 source = MiSectionPage(s, (ULONG)index);
    if (!source)
        return FALSE;
    /* a page the host took away faults the thread that touches it, every time. */
    if (MmWindowPageLost(s, source)) {
        MmWindowLostFault();
        return FALSE;
    }
    if ((vad->Flags & MM_VAD_RELOCATED) && page_needs_relocation(s, index)) {
        if (vad->Flags & MM_VAD_RELOCATED_SHARED) {
            source = shared_relocated_page(s, (ULONG)index, vad->RelocDelta);
            if (!source)
                return FALSE;
        } else {
            ULONG64 own = MmAllocatePageNoZero();
            if (!own)
                return FALSE;
            if (!build_relocated_page(s, (ULONG)index, vad->RelocDelta, HalPhysmap(own))) {
                MmFreePage(own);
                return FALSE;
            }
            *pa = own;
            *shared = FALSE;
            return TRUE;
        }
    }
    if ((s->Flags & SEC_IMAGE) && (protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))) {
        ULONG64 copy = MmAllocatePageNoZero();
        if (!copy)
            return FALSE;
        memcpy(HalPhysmap(copy), HalPhysmap(source), PAGE_SIZE);
        *pa = copy;
        *shared = FALSE;
        return TRUE;
    }
    *pa = source;
    *shared = TRUE;
    return TRUE;
}

ULONG64 MiSectionReadyPage(PMMVAD vad, ULONG64 index, ULONG protect)
{
    PSECTION s = vad->Section;
    if (index >= s->PageCount || ((s->Flags & SEC_IMAGE) && (protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))))
        return 0;
    PSECTION copy = __atomic_load_n(&s->Redirect, __ATOMIC_ACQUIRE);
    if (copy)
        return index < copy->PageCount ? __atomic_load_n(&copy->Pages[index], __ATOMIC_ACQUIRE) : 0;
    if ((s->Flags & MI_SECTION_PHYSICAL) && !s->Pages) {
      ULONG64 pa = (ULONG64)index << PAGE_SHIFT;
      return MiIsHiddenPhysical(pa) ? 0 : pa;
    }
    ULONG64 source = __atomic_load_n(&s->Pages[index], __ATOMIC_ACQUIRE);
    if (source && MmWindowPageLost(s, source))
        return 0;
    if (source && (vad->Flags & MM_VAD_RELOCATED) && page_needs_relocation(s, index))
        source = (vad->Flags & MM_VAD_RELOCATED_SHARED) ? __atomic_load_n(&s->RelocPages[index], __ATOMIC_ACQUIRE) : 0;
    return source;
}

/* for mappings that cannot fault, such as system space views. */
static BOOLEAN commit_all(PSECTION s)
{
    for (ULONG i = 0; i < s->PageCount; i++)
        if (!MiSectionPage(s, i))
            return FALSE;
    return TRUE;
}

static void scatter(PSECTION s, ULONG64 offset, const void *data, SIZE_T length)
{
    const UCHAR *src = data;
    while (length) {
        ULONG page = (ULONG)(offset >> PAGE_SHIFT);
        ULONG in = (ULONG)(offset & (PAGE_SIZE - 1));
        SIZE_T n = PAGE_SIZE - in < length ? PAGE_SIZE - in : length;
        if (page >= s->PageCount || !MiSectionPage(s, page))
            return;
        memcpy((PUCHAR)HalPhysmap(s->Pages[page]) + in, src, n);
        src += n;
        offset += n;
        length -= n;
    }
}

static NTSTATUS copy_file_into(PSECTION s, PFILE_OBJECT file, ULONG64 file_offset, ULONG64 section_offset,
                               ULONG64 length)
{
    const ULONG chunk = 64 * 1024;
    PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, chunk, KI_TAG('M', 'm', 'C', 'f'));
    if (!buf)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = STATUS_SUCCESS;
    while (length) {
        ULONG n = length < chunk ? (ULONG)length : chunk;
        ULONG got = 0;
        status = IoReadFileObject(file, buf, n, file_offset, &got);
        if (status == STATUS_END_OF_FILE) {
            status = STATUS_SUCCESS;
            break;
        }
        if (!NT_SUCCESS(status))
            break;
        scatter(s, section_offset, buf, got);
        if (got < n)
            break;
        file_offset += got;
        section_offset += got;
        length -= got;
    }
    ExFreePool(buf);
    return status;
}

NTSTATUS MiParseImageHeaders(const void *headers, SIZE_T length, MI_IMAGE_INFO *info)
{
    const IMAGE_DOS_HEADER *dos = headers;
    if (length < sizeof(*dos) || dos->e_magic != IMAGE_DOS_SIGNATURE)
        return STATUS_INVALID_IMAGE_NOT_MZ;
    SIZE_T nt_offset = offsetof(IMAGE_NT_HEADERS64, OptionalHeader);
    if (dos->e_lfanew < 0 || (SIZE_T)dos->e_lfanew > length || length - dos->e_lfanew < nt_offset)
        return STATUS_INVALID_IMAGE_FORMAT;
    const IMAGE_NT_HEADERS64 *nt = (const void *)((const UCHAR *)headers + dos->e_lfanew);
    /* windows answers a missing PE signature this way. */
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return STATUS_INVALID_IMAGE_PROTECT;
    BOOLEAN pe32 = nt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386;
    /*
     * MiVerifyImageHeader of ntoskrnl wants an optional header that is a multiple of 8 and reads only the
     * directories NumberOfRvaAndSizes counts, so a header may stop after the last one it has: one with 11 directories
     * is 200 bytes.
     */
    SIZE_T fixed_size = pe32 ? offsetof(IMAGE_OPTIONAL_HEADER32, DataDirectory) : offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory);
    if (nt->FileHeader.SizeOfOptionalHeader < fixed_size || (nt->FileHeader.SizeOfOptionalHeader & 7) ||
        length - dos->e_lfanew - nt_offset < nt->FileHeader.SizeOfOptionalHeader)
        return STATUS_INVALID_IMAGE_FORMAT;
    IMAGE_OPTIONAL_HEADER64 normalized;
    const IMAGE_OPTIONAL_HEADER64 *opt = &nt->OptionalHeader;
    info->OsMajor = opt->MajorOperatingSystemVersion;
    info->OsMinor = opt->MinorOperatingSystemVersion;
    info->LoaderFlags = pe32 ? ((const IMAGE_OPTIONAL_HEADER32 *)opt)->LoaderFlags : opt->LoaderFlags;
    info->CheckSum = opt->CheckSum;
    info->FileSize = 0;
    if (pe32) {
        const IMAGE_OPTIONAL_HEADER32 *o = (const void *)opt;
        if (o->Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
            return STATUS_INVALID_IMAGE_FORMAT;
        memset(&normalized, 0, sizeof(normalized));
        normalized.ImageBase = o->ImageBase;
        normalized.SizeOfImage = o->SizeOfImage;
        normalized.AddressOfEntryPoint = o->AddressOfEntryPoint;
        normalized.SizeOfHeaders = o->SizeOfHeaders;
        normalized.Subsystem = o->Subsystem;
        normalized.MajorSubsystemVersion = o->MajorSubsystemVersion;
        normalized.MinorSubsystemVersion = o->MinorSubsystemVersion;
        normalized.DllCharacteristics = o->DllCharacteristics;
        normalized.SizeOfStackReserve = o->SizeOfStackReserve;
        normalized.SizeOfStackCommit = o->SizeOfStackCommit;
        normalized.NumberOfRvaAndSizes = o->NumberOfRvaAndSizes;
        memcpy(normalized.DataDirectory, o->DataDirectory, sizeof(normalized.DataDirectory));
        opt = &normalized;
    } else if ((nt->FileHeader.Machine != IMAGE_FILE_MACHINE_ARM64 && nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) ||
               opt->Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return STATUS_INVALID_IMAGE_FORMAT;
    }
    if (opt->NumberOfRvaAndSizes > IMAGE_NUMBEROF_DIRECTORY_ENTRIES ||
        (pe32 && opt->ImageBase + opt->SizeOfImage > 0x80000000ull))
        return STATUS_INVALID_IMAGE_FORMAT;
    /* MiVerifyImageHeader: an image of up to 0x77000000 bytes. */
    if (opt->SizeOfImage == 0 || opt->SizeOfImage > 0x77000000u || opt->SizeOfHeaders > opt->SizeOfImage)
        return STATUS_INVALID_IMAGE_FORMAT;
    SIZE_T sections_end = (SIZE_T)dos->e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                          nt->FileHeader.SizeOfOptionalHeader +
                          (SIZE_T)nt->FileHeader.NumberOfSections * sizeof(IMAGE_SECTION_HEADER);
    if (sections_end > length)
        return STATUS_INVALID_IMAGE_FORMAT;
    info->ImageBase = opt->ImageBase;
    info->SizeOfImage = opt->SizeOfImage;
    info->EntryPoint = opt->AddressOfEntryPoint;
    info->SizeOfHeaders = opt->SizeOfHeaders;
    info->Machine = nt->FileHeader.Machine;
    info->Subsystem = opt->Subsystem;
    info->SubsystemMajor = opt->MajorSubsystemVersion;
    info->SubsystemMinor = opt->MinorSubsystemVersion;
    info->DllCharacteristics = opt->DllCharacteristics;
    info->Characteristics = nt->FileHeader.Characteristics;
    info->StackReserve = opt->SizeOfStackReserve;
    info->StackCommit = opt->SizeOfStackCommit;
    info->Relocatable = !(nt->FileHeader.Characteristics & IMAGE_FILE_RELOCS_STRIPPED);
    /* ntoskrnl, MiBuildImageControlArea and MiParseImageSectionHeaders: code is a size, an entry or a section. */
    info->ContainsCode = nt->OptionalHeader.SizeOfCode != 0 || opt->AddressOfEntryPoint != 0;
    const IMAGE_SECTION_HEADER *table =
        (const void *)((const UCHAR *)&nt->OptionalHeader + nt->FileHeader.SizeOfOptionalHeader);
    for (ULONG i = 0; i < nt->FileHeader.NumberOfSections; i++)
        info->ContainsCode |= (table[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
    info->BaseFieldRva = (ULONG)dos->e_lfanew + (ULONG)offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                         (pe32 ? (ULONG)offsetof(IMAGE_OPTIONAL_HEADER32, ImageBase)
                               : (ULONG)offsetof(IMAGE_OPTIONAL_HEADER64, ImageBase));
    info->BaseFieldWidth = pe32 ? 4 : 8;
    return STATUS_SUCCESS;
}

/* reads image bytes through the pages of an image section, false when a page is out of the image. */
static BOOLEAN read_image_rva(PSECTION s, ULONG rva, void *out, ULONG length)
{
    PUCHAR bytes = out;
    while (length) {
        ULONG page = rva >> PAGE_SHIFT, in = rva & (PAGE_SIZE - 1);
        ULONG n = PAGE_SIZE - in < length ? PAGE_SIZE - in : length;
        ULONG64 pa = page < s->PageCount ? MiSectionPage(s, page) : 0;
        if (!pa)
            return FALSE;
        memcpy(bytes, (const UCHAR *)HalPhysmap(pa) + in, n);
        bytes += n;
        rva += n;
        length -= n;
    }
    return TRUE;
}

#define COR_DIRECTORY 14
#define COR_FLAG_ILONLY 0x00000001
#define COR_FLAG_32BITREQUIRED 0x00000002
#define COR_FLAG_NATIVE_ENTRYPOINT 0x00000010

/*
 * a 32-bit image that holds managed code only and does not ask for 32 bits, what compilers make for any processor.
 * Windows starts such a program in a process of the processor's own width, where the runtime compiles it for that
 * width; the image header says 32 bits only because the format has no other way to write a neutral one.
 */
BOOLEAN MiImageIsPortableIl(PSECTION s)
{
    if (!(s->Flags & SEC_IMAGE) || s->Image.Machine != IMAGE_FILE_MACHINE_I386)
        return FALSE;
    IMAGE_DOS_HEADER dos;
    if (!read_image_rva(s, 0, &dos, sizeof(dos)) || dos.e_lfanew < 0 || dos.e_lfanew > 0x400)
        return FALSE;
    IMAGE_NT_HEADERS32 nt;
    if (!read_image_rva(s, (ULONG)dos.e_lfanew, &nt, sizeof(nt)) || nt.OptionalHeader.NumberOfRvaAndSizes <= COR_DIRECTORY)
        return FALSE;
    IMAGE_DATA_DIRECTORY directory = nt.OptionalHeader.DataDirectory[COR_DIRECTORY];
    if (!directory.VirtualAddress || directory.Size < 20)
        return FALSE;
    ULONG header[5];
    if (!read_image_rva(s, directory.VirtualAddress, header, sizeof(header)))
        return FALSE;
    ULONG flags = header[4];
    return (flags & COR_FLAG_ILONLY) && !(flags & (COR_FLAG_32BITREQUIRED | COR_FLAG_NATIVE_ENTRYPOINT));
}

/*
 * windows' protection of an image section by its shared, execute, read and write bits, bit 28 up: a section that names
 * none of them cannot be touched, one that only executes is execute only. measured on windows 11, on a code section
 * without the execute and read bits. a writable section is copy on write, which mime keeps as read-write here, see
 * MiMapViewOfSectionEx.
 */
static UCHAR protect_of(ULONG chars)
{
    static const UCHAR table[16] = {
        PAGE_NOACCESS,  PAGE_NOACCESS,  PAGE_EXECUTE,           PAGE_EXECUTE,
        PAGE_READONLY,  PAGE_READONLY,  PAGE_EXECUTE_READ,      PAGE_EXECUTE_READ,
        PAGE_READWRITE, PAGE_READWRITE, PAGE_EXECUTE_READWRITE, PAGE_EXECUTE_READWRITE,
        PAGE_READWRITE, PAGE_READWRITE, PAGE_EXECUTE_READWRITE, PAGE_EXECUTE_READWRITE,
    };
    return table[(chars >> 28) & 15];
}

/* a page two sections share takes what either allows. */
static UCHAR merge_protect(UCHAR a, UCHAR b)
{
    ULONG bits = 0;
    for (ULONG i = 0; i < 2; i++) {
        UCHAR p = i ? b : a;
        if (p & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE))
            bits |= IMAGE_SCN_MEM_EXECUTE;
        if (p & (PAGE_READONLY | PAGE_EXECUTE_READ | PAGE_READWRITE | PAGE_EXECUTE_READWRITE))
            bits |= IMAGE_SCN_MEM_READ;
        if (p & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))
            bits |= IMAGE_SCN_MEM_WRITE;
    }
    return protect_of(bits);
}

static NTSTATUS set_file_name(PSECTION s, PFILE_OBJECT file)
{
    if (!file->FileName.Length)
        return STATUS_SUCCESS;
    s->FileName.Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, file->FileName.Length + sizeof(WCHAR), KI_TAG('M', 'm', 'F', 'n'));
    if (!s->FileName.Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(s->FileName.Buffer, file->FileName.Buffer, file->FileName.Length);
    s->FileName.Buffer[file->FileName.Length / sizeof(WCHAR)] = 0;
    s->FileName.Length = file->FileName.Length;
    s->FileName.MaximumLength = (USHORT)(file->FileName.Length + sizeof(WCHAR));
    WCHAR device[64];
    UNICODE_STRING name;
    if (file->DeviceObject && OBJECT_TO_HEADER(file->DeviceObject)->Directory &&
        NT_SUCCESS(ObpQueryNameString(file->DeviceObject, &name, device, RTL_NUMBER_OF(device))) && name.Length) {
        s->DeviceName.Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, name.Length, KI_TAG('M', 'm', 'F', 'n'));
        if (s->DeviceName.Buffer) {
            memcpy(s->DeviceName.Buffer, name.Buffer, name.Length);
            s->DeviceName.Length = s->DeviceName.MaximumLength = name.Length;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS image_protections(PSECTION s, const IMAGE_NT_HEADERS64 *nt)
{
    s->PageProtect = ExAllocatePool2(POOL_FLAG_NON_PAGED, s->PageCount, KI_TAG('M', 'm', 'P', 'p'));
    if (!s->PageProtect)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (nt->OptionalHeader.SectionAlignment < PAGE_SIZE) {
        for (ULONG i = 0; i < s->PageCount; i++)
            s->PageProtect[i] = PAGE_EXECUTE_READWRITE;
        return STATUS_SUCCESS;
    }
    ULONG header_pages = (ULONG)BYTES_TO_PAGES(s->Image.SizeOfHeaders);
    for (ULONG i = 0; i < header_pages && i < s->PageCount; i++)
        s->PageProtect[i] = PAGE_READONLY;
    const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        ULONG vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        if ((ULONG64)sec[i].VirtualAddress + vsize > s->Image.SizeOfImage)
            return STATUS_INVALID_IMAGE_FORMAT;
        UCHAR p = protect_of(sec[i].Characteristics);
        ULONG first = sec[i].VirtualAddress >> PAGE_SHIFT;
        ULONG last = (ULONG)((sec[i].VirtualAddress + vsize + PAGE_SIZE - 1) >> PAGE_SHIFT);
        for (ULONG pg = first; pg < last && pg < s->PageCount; pg++)
            s->PageProtect[pg] = s->PageProtect[pg] ? merge_protect(s->PageProtect[pg], p) : p;
    }
    for (ULONG i = 0; i < s->PageCount; i++)
        if (!s->PageProtect[i])
            s->PageProtect[i] = PAGE_READONLY;
    return STATUS_SUCCESS;
}

/* ----------------------------------------------------------------- image bases */

/*
 * where windows 11 loads an image that lets the system choose, one marked IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE whose
 * relocations are not stripped. the base belongs to the image, not to a
 * process: it is drawn when the section is made, every process maps the image there, and the headers of the image name
 * it.
 *
 * a program goes to a 64 KiB step drawn in [0x7FF6'00000000, 0x7FF8'00000000), the same each time its file runs and
 * another after a boot. one built for a base below 4 GiB stays below it, up to 16 MiB under that base.
 *
 * a dll takes the highest free run of 64 KiB steps under a top drawn per boot in [0x7FF8'00000000, 0x7FFF'FFFE0000),
 * so dlls pack downwards from ntdll, the first of them, and are at one address in every process. one built for a
 * base below 4 GiB, or made with MI_IMAGE_BASE_BELOW_4GB, packs down from a top drawn in [0x50000000, 0x78000000)
 * instead. the steps of a dll are free
 * again when its section goes.
 *
 * a 32-bit dll packs down from 0x78000000 plus up to 16 MiB, drawn per boot, in a range of 640 MiB of its own
 * (MiInitializeRelocations of ntoskrnl), and a 32-bit program goes up to 16 MiB under its base. so a 32-bit
 * library is at one address in every process too.
 *
 * an image without code gets no base: measured on windows 11, its views go where data would and are not relocated.
 *
 * only images of an x64 machine are moved so far, the images of other machines keep the base they were built for.
 */
#define MI_IMAGE_STEP 0x10000ull
#define MI_PROGRAM_LOWEST 0x7FF600000000ull
#define MI_PROGRAM_END 0x7FF800000000ull
#define MI_DLL_LOWEST 0x7FF800000000ull
#define MI_DLL_SLOTS ((0x7FFFFFFE0000ull - MI_DLL_LOWEST) / MI_IMAGE_STEP)
#define MI_LOW_DLL_LOWEST 0x50000000ull
#define MI_LOW_DLL_SLOTS ((0x78000000ull - MI_LOW_DLL_LOWEST) / MI_IMAGE_STEP)

typedef struct {
    ULONG_PTR Lowest;
    ULONG Slots;
    ULONG Top; /* the slot dlls pack down from, drawn with the first of them. */
    ULONG64 *Taken;
} MI_DLL_RANGE;

static ULONG64 g_dll_taken[(MI_DLL_SLOTS + 63) / 64], g_low_dll_taken[(MI_LOW_DLL_SLOTS + 63) / 64],
    g_narrow_dll_taken[(MI_LOW_DLL_SLOTS + 63) / 64];
static MI_DLL_RANGE g_dll_ranges[3] = {
    {MI_DLL_LOWEST, (ULONG)MI_DLL_SLOTS, 0, g_dll_taken},
    {MI_LOW_DLL_LOWEST, (ULONG)MI_LOW_DLL_SLOTS, 0, g_low_dll_taken},
    /* the 32-bit dlls: the range is lifted by the draw of the boot when the first of them comes. */
    {0, (ULONG)MI_LOW_DLL_SLOTS, (ULONG)MI_LOW_DLL_SLOTS, g_narrow_dll_taken},
};
static FAST_MUTEX g_image_base_lock;
static ULONG64 g_image_base_seed;

/* the highest free run under the top, or else the highest one above it. */
static BOOLEAN take_dll_slots(MI_DLL_RANGE *range, ULONG count, ULONG *out)
{
    if (!range->Top)
        range->Top = (ULONG)(MiRandom() % range->Slots) + 1;
    for (ULONG pass = 0; pass < 2; pass++) {
        ULONG high = pass ? range->Slots : range->Top, low = pass ? range->Top : 0, run = 0;
        for (ULONG i = high; i > low; i--) {
            if (range->Taken[(i - 1) / 64] & (1ull << ((i - 1) % 64))) {
                run = 0;
            } else if (++run == count) {
                for (ULONG k = i - 1; k < i - 1 + count; k++)
                    range->Taken[k / 64] |= 1ull << (k % 64);
                *out = i - 1;
                return TRUE;
            }
        }
    }
    return FALSE;
}

static void release_image_base(PSECTION s)
{
    if (!s->BaseRange)
        return;
    MI_DLL_RANGE *range = &g_dll_ranges[s->BaseRange - 1];
    ExAcquireFastMutex(&g_image_base_lock);
    for (ULONG k = s->BaseSlot; k < s->BaseSlot + s->BaseSlots; k++)
        range->Taken[k / 64] &= ~(1ull << (k % 64));
    ExReleaseFastMutex(&g_image_base_lock);
    s->BaseRange = 0;
}

/*
 * what a program's base is drawn from: the boot, the name of its file and what its headers say, so that a file runs at
 * one base until the next boot and another file of the same name does not.
 */
static ULONG64 program_draw(PSECTION s)
{
    if (!s->FileName.Length)
        return MiRandom();
    ULONG64 z = g_image_base_seed ^ s->SourceSize ^ ((ULONG64)s->Image.EntryPoint << 32) ^
                ((ULONG64)s->Image.SizeOfImage << 16) ^ s->Image.DllCharacteristics;
    for (ULONG i = 0; i < s->FileName.Length / sizeof(WCHAR); i++) {
        WCHAR c = s->FileName.Buffer[i];
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        z = (z ^ c) * 0x100000001B3ull;
    }
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

static void select_image_base(PSECTION s)
{
    const MI_IMAGE_INFO *image = &s->Image;
    s->BasedAddress = image->ImageBase;
    BOOLEAN narrow = image->Machine == IMAGE_FILE_MACHINE_I386;
    if (MIME_NATIVE_MACHINE != IMAGE_FILE_MACHINE_AMD64 || (image->Machine != IMAGE_FILE_MACHINE_AMD64 && !narrow) ||
        !(image->DllCharacteristics & IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE) || !image->Relocatable ||
        !image->ContainsCode)
        return;
    ULONG64 size = (s->Size + MI_IMAGE_STEP - 1) & ~(MI_IMAGE_STEP - 1);
    BOOLEAN low = narrow || image->ImageBase < 0x100000000ull || s->BaseBelow4gb;
    if (image->Characteristics & IMAGE_FILE_DLL) {
        ULONG which = narrow ? 2 : low;
        MI_DLL_RANGE *range = &g_dll_ranges[which];
        ULONG slot = 0;
        ExAcquireFastMutex(&g_image_base_lock);
        if (!range->Lowest)
            range->Lowest = MI_LOW_DLL_LOWEST + (MiRandom() & 0xFF) * MI_IMAGE_STEP;
        BOOLEAN taken = take_dll_slots(range, (ULONG)(size / MI_IMAGE_STEP), &slot);
        ExReleaseFastMutex(&g_image_base_lock);
        if (!taken)
            return;
        s->BaseRange = which + 1;
        s->BaseSlot = slot;
        s->BaseSlots = (ULONG)(size / MI_IMAGE_STEP);
        s->BasedAddress = range->Lowest + slot * MI_IMAGE_STEP;
    } else if (low) {
        /* windows wraps a base that would leave the first 16 MiB back into them. */
        ULONG64 steps = image->ImageBase / MI_IMAGE_STEP, back = program_draw(s) & 0xFF;
        ULONG64 base = (steps > back ? steps - back : (steps - back) & 0xFF) * MI_IMAGE_STEP;
        if (base && base + size <= 0x100000000ull)
            s->BasedAddress = base;
    } else if (size < MI_PROGRAM_END - MI_PROGRAM_LOWEST) {
        ULONG64 steps = (MI_PROGRAM_END - MI_PROGRAM_LOWEST - size) / MI_IMAGE_STEP + 1;
        s->BasedAddress = MI_PROGRAM_LOWEST + (program_draw(s) % steps) * MI_IMAGE_STEP;
    }
}

/* windows fills the section up to its aligned virtual end from the file, past VirtualSize. */
ULONG MiImageRawSize(const IMAGE_NT_HEADERS64 *nt, const IMAGE_SECTION_HEADER *sec)
{
    ULONG vsize = sec->Misc.VirtualSize ? sec->Misc.VirtualSize : sec->SizeOfRawData;
    ULONG align = nt->OptionalHeader.SectionAlignment > PAGE_SIZE ? nt->OptionalHeader.SectionAlignment : PAGE_SIZE;
    ULONG64 end = ((ULONG64)vsize + align - 1) & ~(ULONG64)(align - 1);
    if (sec->VirtualAddress < nt->OptionalHeader.SizeOfImage && end > nt->OptionalHeader.SizeOfImage - sec->VirtualAddress)
        end = nt->OptionalHeader.SizeOfImage - sec->VirtualAddress;
    return sec->SizeOfRawData < end ? sec->SizeOfRawData : (ULONG)end;
}

/* lays out one page of an in-memory PE file the way the loader would. */
static void load_image_page(const UCHAR *file, ULONG64 file_size, const IMAGE_NT_HEADERS64 *nt, ULONG page, PUCHAR out)
{
    ULONG64 start = (ULONG64)page << PAGE_SHIFT, end = start + PAGE_SIZE;
    memset(out, 0, PAGE_SIZE);
    if (nt->OptionalHeader.SectionAlignment < PAGE_SIZE) {
        ULONG64 limit = nt->OptionalHeader.SizeOfImage < file_size ? nt->OptionalHeader.SizeOfImage : file_size;
        if (start < limit) {
            ULONG64 n = limit - start < PAGE_SIZE ? limit - start : PAGE_SIZE;
            memcpy(out, file + start, n);
        }
        return;
    }
    ULONG64 headers = nt->OptionalHeader.SizeOfHeaders < file_size ? nt->OptionalHeader.SizeOfHeaders : file_size;
    if (start < headers)
        memcpy(out, file + start, (headers < end ? headers : end) - start);
    const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        ULONG raw = MiImageRawSize(nt, &sec[i]);
        if (!raw || !sec[i].PointerToRawData)
            continue;
        ULONG64 lo = sec[i].VirtualAddress, hi = lo + raw;
        if (hi <= start || lo >= end)
            continue;
        ULONG64 from = lo > start ? lo : start, to = hi < end ? hi : end;
        memcpy(out + (from - start), file + sec[i].PointerToRawData + (from - lo), to - from);
    }
}

static const UCHAR g_extension_page[] = {
    0x40, 0x00, 0x00, 0x00, 0xc0, 0x00, 0x00, 0x00, 0x40, 0x01, 0x00, 0x00, 0xc0, 0x01, 0x00, 0x00,
    0x40, 0x02, 0x00, 0x00, 0xa4, 0x02, 0x00, 0x00, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f,
    0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f,
    0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x48, 0xff, 0xe0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x90,
    0x48, 0xff, 0xe0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x90,
    0xc3, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x1f, 0x00,
    0xc3, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x1f, 0x00,
    0x49, 0xbb, 0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01, 0x49, 0xff, 0xe3, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00,
    0x81, 0x39, 0x06, 0x00, 0x00, 0xc0, 0x74, 0x0a, 0x33, 0xd2, 0xb9, 0x0a, 0x00, 0x00, 0x00, 0xcd,
    0x29, 0x90, 0xb8, 0x01, 0x00, 0x00, 0x00, 0xc3, 0x19, 0x00, 0x00, 0x00, 0x80, 0x02, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x02, 0x00, 0x00, 0x98, 0x02,
};

static PSECTION g_rom_images[64];
static NTSTATUS create_copied_image(PFILE_OBJECT file, ULONG flags, PSECTION *out);

/*
 * Windows 11 appends the retpoline/import-optimization stub page at ImageBase + SizeOfImage only when the
 * x64 image's LoadConfig carries a Dynamic Value Relocation Table (DynamicValueRelocTableSection != 0 or
 * DynamicValueRelocTable != 0), not for every Guard CF image.
 */
static BOOLEAN image_has_dvrt(const UCHAR *data, ULONG64 size, const IMAGE_NT_HEADERS64 *nt)
{
    if (nt->OptionalHeader.Magic != 0x20B)
        return FALSE;
    IMAGE_DATA_DIRECTORY lc = image_directory(nt, 10 /* IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG */);
    if (!lc.VirtualAddress)
        return FALSE;
    const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    ULONG64 off = ~0ull;
    if (lc.VirtualAddress < nt->OptionalHeader.SizeOfHeaders) {
        off = lc.VirtualAddress;
    } else {
        for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
            ULONG va = sec[i].VirtualAddress;
            ULONG raw = sec[i].SizeOfRawData;
            if (lc.VirtualAddress >= va && lc.VirtualAddress - va < raw) {
                off = (ULONG64)sec[i].PointerToRawData + (lc.VirtualAddress - va);
                break;
            }
        }
    }
    if (off == ~0ull || off + 0xE6 > size)
        return FALSE;
    ULONG lc_size = 0;
    KiCopyUnlocked(&lc_size, data + off, sizeof(lc_size));
    if (lc_size < 0xE6)
        return FALSE;
    ULONG64 dvrt = 0;
    USHORT dvrt_sec = 0;
    memcpy(&dvrt, data + off + 0xC0, sizeof(dvrt));
    memcpy(&dvrt_sec, data + off + 0xE4, sizeof(dvrt_sec));
    return dvrt != 0 || dvrt_sec != 0;
}

/* built lazily from file data the guest can read in place. takes ownership of ref. */
static NTSTATUS create_source_image(PFILE_OBJECT file, ULONG64 pa, ULONG64 size, PVOID ref, ULONG flags, PSECTION *out)
{
    const UCHAR *data = HalPhysmap(pa);
    MI_IMAGE_INFO info;
    touch_window(data, 0, 1);
    NTSTATUS status = MiParseImageHeaders(data, size, &info);
    if (!NT_SUCCESS(status)) {
        IoReleaseFileWindow(ref);
        return status;
    }
    info.FileSize = size > 0xFFFFFFFFull ? 0xFFFFFFFF : (ULONG)size;
    const IMAGE_NT_HEADERS64 *nt = (const void *)(data + ((const IMAGE_DOS_HEADER *)data)->e_lfanew);
    const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    for (USHORT i = 0; NT_SUCCESS(status) && i < nt->FileHeader.NumberOfSections; i++)
        if ((ULONG64)sec[i].PointerToRawData + sec[i].SizeOfRawData > size)
            status = STATUS_INVALID_IMAGE_FORMAT;
    BOOLEAN extended = (info.DllCharacteristics & 0x4000) != 0 && image_has_dvrt(data, size, nt);
    PSECTION s = nullptr;
    if (NT_SUCCESS(status))
        status = alloc_section(info.SizeOfImage + (extended ? PAGE_SIZE : 0), &s);
    if (!NT_SUCCESS(status)) {
        IoReleaseFileWindow(ref);
        return status;
    }
    s->Flags = SEC_IMAGE;
    s->Protect = PAGE_EXECUTE_WRITECOPY;
    s->Image = info;
    s->RelocRva = image_directory(nt, IMAGE_DIRECTORY_ENTRY_BASERELOC).VirtualAddress;
    s->RelocSize = image_directory(nt, IMAGE_DIRECTORY_ENTRY_BASERELOC).Size;
    s->SourcePa = pa;
    s->SourceSize = size;
    s->SourceRef = ref;
    MmWindowSectionAttach(s);
    status = image_protections(s, nt);
    if (NT_SUCCESS(status) && extended) {
        ULONG64 page = MmAllocatePage();
        if (!page) {
            status = STATUS_INSUFFICIENT_RESOURCES;
        } else {
            memcpy(HalPhysmap(page), g_extension_page, sizeof(g_extension_page));
            ULONG at = (ULONG)(info.SizeOfImage >> PAGE_SHIFT);
            s->Pages[at] = page;
            s->PageProtect[at] = PAGE_EXECUTE_READ;
            s->ExtensionRva = info.SizeOfImage;
        }
    }
    if (NT_SUCCESS(status))
        status = set_file_name(s, file);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(s);
        return status;
    }
    s->BaseBelow4gb = (flags & MI_IMAGE_BASE_BELOW_4GB) != 0;
    select_image_base(s);
    ObReferenceObject(file);
    s->File = file;
    *out = s;
    return STATUS_SUCCESS;
}

NTSTATUS MiCreateSourceImageSection(PFILE_OBJECT file, ULONG64 pa, ULONG64 size,
                                    PVOID ref, ULONG flags, PSECTION *out)
{
  return create_source_image(file, pa, size, ref, flags, out);
}


static PSECTION g_rom_images[64];

/*
 * weak table of file image sections: a section leaves it when deleted, and
 * what is found in it comes with a reference. a section keeps its file window
 * mapped, so the same address and size mean the same bytes.
 */
static PSECTION g_file_images[1024];

static PSECTION find_file_image(ULONG64 pa, ULONG64 size)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_file_images); i++) {
        PSECTION s = g_file_images[i];
        if (s && s->SourcePa == pa && s->SourceSize == size &&
            ObReferenceObjectSafe(s))
            return s;
    }
    return nullptr;
}

/*
 * a file of the system has one image whoever opens it, as on windows, where the dll the kernel maps into a process
 * and the section of \KnownDlls are the same image at the same base. microsoft's copy of it gets a window per open,
 * so its entry names it here.
 */
static PSECTION find_rom_image(const MimeRomEntry *rom)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_file_images); i++) {
        PSECTION s = g_file_images[i];
        if (s && s->SourceRom == rom && ObReferenceObjectSafe(s))
            return s;
    }
    return nullptr;
}

static void remember_file_image(PSECTION s)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_file_images); i++) {
        if (!g_file_images[i]) {
            g_file_images[i] = s;
            s->ImageSlot = i + 1;
            return;
        }
    }
}

static void forget_file_image(PSECTION s)
{
    if (s->ImageSlot && g_file_images[s->ImageSlot - 1] == s)
        g_file_images[s->ImageSlot - 1] = nullptr;
}

NTSTATUS MiCreateImageSection(PFILE_OBJECT file, PSECTION *out)
{
    return MiCreateImageSectionEx(file, 0, out);
}

/*
 * flags are MI_IMAGE_BASE_*. a file has one image whoever opens it, so the flags of the first creation stay: on
 * windows the session manager makes the sections of \KnownDlls before anything maps those files.
 */
static NTSTATUS create_image_section_inner(PFILE_OBJECT file, ULONG flags,
                                           PSECTION *out)
{
  ULONG64 pa, size;
  PVOID ref;
  BOOLEAN no_exec = (flags & MI_IMAGE_NO_EXECUTE) != 0;
  const MimeRomEntry *rom = IoGetRomFile(file);
  ULONG index = rom ? (ULONG)(rom - HalRomEntry(0))
                    : RTL_NUMBER_OF(g_rom_images);
  PSECTION cached = nullptr;
  if (index < RTL_NUMBER_OF(g_rom_images)) {
    cached = __atomic_load_n(&g_rom_images[index], __ATOMIC_ACQUIRE);
    if (cached)
      ObReferenceObject(cached);
  }
  else if (rom) {
    cached = find_rom_image(rom);
  }
  if (cached && !no_exec) {
    *out = cached;
    return STATUS_SUCCESS;
  }
  ULONG64 cached_base = 0;
  if (cached) {
    cached_base = cached->BasedAddress;
    ObDereferenceObject(cached);
  }
  if (no_exec && rom && rom->genuine &&
      IoGetGenuineFileWindow(file, &pa, &size, &ref)) {
    NTSTATUS status = create_source_image(file, pa, size, ref, flags, out);
    if (NT_SUCCESS(status)) {
      (*out)->SystemImage = TRUE;
      (*out)->SourceRom = rom;
      (*out)->Flags = SEC_IMAGE_NO_EXECUTE;
      (*out)->Protect = PAGE_READONLY;
      if (cached_base) {
        release_image_base(*out);
        (*out)->BasedAddress = cached_base;
      }
    }
    return status;
  }
  if (!no_exec && rom && rom->size && rom->genuine && !rom->rom_exports) {
    PSECTION shadowed = nullptr;
    if (NT_SUCCESS(MiTryCreateShadowImageSection(file, rom, flags, &shadowed)) &&
        shadowed) {
      shadowed->SystemImage = TRUE;
      shadowed->SourceRom = rom;
      *out = shadowed;
      if (index < RTL_NUMBER_OF(g_rom_images)) {
        PSECTION expected = nullptr;
        ObReferenceObject(shadowed);
        if (!__atomic_compare_exchange_n(&g_rom_images[index], &expected,
                                         shadowed, FALSE, __ATOMIC_ACQ_REL,
                                         __ATOMIC_ACQUIRE))
          ObDereferenceObject(shadowed);
      }
      else {
        remember_file_image(shadowed);
      }
      return STATUS_SUCCESS;
    }
  }
  if (IoGetImageFileWindow(file, &pa, &size, &ref)) {
    /* processes running the same image share its section, and so its built and relocated pages. */
    if (!cached && index >= RTL_NUMBER_OF(g_rom_images)) {
      cached = find_file_image(pa, size);
      if (cached && !no_exec) {
        IoReleaseFileWindow(ref);
        *out = cached;
        return STATUS_SUCCESS;
      }
      if (cached) {
        cached_base = cached->BasedAddress;
        ObDereferenceObject(cached);
      }
    }
    NTSTATUS status = create_source_image(file, pa, size, ref, flags, out);
    if (NT_SUCCESS(status) && rom) {
      (*out)->SystemImage = TRUE;
      (*out)->SourceRom = rom;
    }
    if (NT_SUCCESS(status) && no_exec) {
      (*out)->Flags = SEC_IMAGE_NO_EXECUTE;
      (*out)->Protect = PAGE_READONLY;
      if (cached_base) {
        release_image_base(*out);
        (*out)->BasedAddress = cached_base;
      }
      return status;
    }
    if (NT_SUCCESS(status) && index < RTL_NUMBER_OF(g_rom_images)) {
      PSECTION expected = nullptr;
      ObReferenceObject(*out);
      if (!__atomic_compare_exchange_n(&g_rom_images[index], &expected, *out,
                                       FALSE, __ATOMIC_ACQ_REL,
                                       __ATOMIC_ACQUIRE))
        ObDereferenceObject(*out);
    }
    else if (NT_SUCCESS(status)) {
      remember_file_image(*out);
    }
    return status;
  }
  NTSTATUS status = create_copied_image(file, flags, out);
  if (NT_SUCCESS(status) && rom) {
    (*out)->SystemImage = TRUE;
    (*out)->SourceRom = rom;
    if (!no_exec && index >= RTL_NUMBER_OF(g_rom_images))
      remember_file_image(*out);
  }
  if (NT_SUCCESS(status) && no_exec) {
    (*out)->Flags = SEC_IMAGE_NO_EXECUTE;
    (*out)->Protect = PAGE_READONLY;
    if (cached_base) {
      release_image_base(*out);
      (*out)->BasedAddress = cached_base;
    }
  }
  return status;
}

static NTSTATUS create_image_section_for(PFILE_OBJECT file, ULONG protect,
                                         ULONG allocation, ULONG flags,
                                         PSECTION *out)
{
    PVOID flt_ctx = nullptr;
    BOOLEAN flt_done = FALSE;
    NTSTATUS status = FsRtlFltPreSectionSync(
        file, 1, protect ? protect : PAGE_EXECUTE,
        allocation ? allocation : SEC_IMAGE, &flt_ctx, &flt_done);
    if (flt_done && !NT_SUCCESS(status))
        return status;
    status = create_image_section_inner(file, flags, out);
    if (NT_SUCCESS(status) && out && *out)
        bind_section_control_area(*out, file, TRUE);
    if (flt_ctx)
        FsRtlFltPostSectionSync(file, status, flt_ctx);
    FsRtlFltReleaseSectionSync(file);
    return status;
}

NTSTATUS MiCreateImageSectionEx(PFILE_OBJECT file, ULONG flags, PSECTION *out)
{
    return create_image_section_for(file, PAGE_EXECUTE, SEC_IMAGE, flags, out);
}

/* for files no window covers, such as files opened for writing: the image is read into memory. */
static NTSTATUS create_copied_image(PFILE_OBJECT file, ULONG flags, PSECTION *out)
{
    PUCHAR headers = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE, KI_TAG('M', 'm', 'H', 'd'));
    if (!headers)
        return STATUS_INSUFFICIENT_RESOURCES;
    ULONG got = 0;
    NTSTATUS status = IoReadFileObject(file, headers, PAGE_SIZE, 0, &got);
    MI_IMAGE_INFO info;
    if (NT_SUCCESS(status))
        status = MiParseImageHeaders(headers, got, &info);
    if (!NT_SUCCESS(status)) {
        ExFreePool(headers);
        /* like windows, an empty file is refused as a file no section can be made of. */
        return status == STATUS_END_OF_FILE ? STATUS_INVALID_FILE_FOR_SECTION : status;
    }
    const IMAGE_NT_HEADERS64 *nt = (const void *)(headers + ((PIMAGE_DOS_HEADER)headers)->e_lfanew);
    ULONG64 file_size = 0;
    if (NT_SUCCESS(IoQueryFileSize(file, &file_size)))
        info.FileSize = file_size > 0xFFFFFFFFull ? 0xFFFFFFFF : (ULONG)file_size;
    PSECTION s;
    status = alloc_section(info.SizeOfImage, &s);
    if (!NT_SUCCESS(status)) {
        ExFreePool(headers);
        return status;
    }
    s->Flags = SEC_IMAGE;
    s->Protect = PAGE_EXECUTE_WRITECOPY;
    s->Image = info;
    s->RelocRva = image_directory(nt, IMAGE_DIRECTORY_ENTRY_BASERELOC).VirtualAddress;
    s->RelocSize = image_directory(nt, IMAGE_DIRECTORY_ENTRY_BASERELOC).Size;
    s->PageProtect = ExAllocatePool2(POOL_FLAG_NON_PAGED, s->PageCount, KI_TAG('M', 'm', 'P', 'p'));
    if (!s->PageProtect) {
        ExFreePool(headers);
        ObDereferenceObject(s);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (nt->OptionalHeader.SectionAlignment < PAGE_SIZE) {
        for (ULONG i = 0; i < s->PageCount; i++)
            s->PageProtect[i] = PAGE_EXECUTE_READWRITE;
        ULONG64 limit = file_size && file_size < info.SizeOfImage ? file_size : info.SizeOfImage;
        status = copy_file_into(s, file, 0, 0, limit);
    } else {
        for (ULONG i = 0; i < s->PageCount; i++)
            s->PageProtect[i] = 0;
        ULONG header_pages = (ULONG)BYTES_TO_PAGES(info.SizeOfHeaders);
        for (ULONG i = 0; i < header_pages && i < s->PageCount; i++)
            s->PageProtect[i] = PAGE_READONLY;

        status = copy_file_into(s, file, 0, 0, info.SizeOfHeaders < got ? info.SizeOfHeaders : got);
        const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
        for (USHORT i = 0; i < nt->FileHeader.NumberOfSections && NT_SUCCESS(status); i++) {
            ULONG vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
            ULONG raw = MiImageRawSize(nt, &sec[i]);
            if ((ULONG64)sec[i].VirtualAddress + vsize > info.SizeOfImage) {
                status = STATUS_INVALID_IMAGE_FORMAT;
                break;
            }
            if (raw && sec[i].PointerToRawData)
                status = copy_file_into(s, file, sec[i].PointerToRawData, sec[i].VirtualAddress, raw);
            UCHAR p = protect_of(sec[i].Characteristics);
            ULONG first = sec[i].VirtualAddress >> PAGE_SHIFT;
            ULONG last = (ULONG)((sec[i].VirtualAddress + vsize + PAGE_SIZE - 1) >> PAGE_SHIFT);
            for (ULONG pg = first; pg < last && pg < s->PageCount; pg++)
                s->PageProtect[pg] = s->PageProtect[pg] ? merge_protect(s->PageProtect[pg], p) : p;
        }
        for (ULONG i = 0; i < s->PageCount; i++)
            if (!s->PageProtect[i])
                s->PageProtect[i] = PAGE_READONLY;
    }
    ExFreePool(headers);
    if (NT_SUCCESS(status))
        status = set_file_name(s, file);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(s);
        return status;
    }
    s->BaseBelow4gb = (flags & MI_IMAGE_BASE_BELOW_4GB) != 0;
    select_image_base(s);
    ObReferenceObject(file);
    s->File = file;
    *out = s;
    return STATUS_SUCCESS;
}

static ULONG64 hash_page(const void *page)
{
    const ULONG64 *words = page;
    ULONG64 hash = 0x9E3779B97F4A7C15ull;
    for (ULONG i = 0; i < PAGE_SIZE / sizeof(ULONG64); i++) {
        hash = (hash ^ words[i]) * 0xFF51AFD7ED558CCDull;
        hash ^= hash >> 29;
    }
    return hash;
}

static ULONG64 hash_section_page(PSECTION s, ULONG index)
{
    static ULONG64 empty;
    ULONG64 pa = __atomic_load_n(&s->Pages[index], __ATOMIC_ACQUIRE);
    if (pa && MiGetPfn(pa))
        return hash_page(HalPhysmap(pa));
    /* a page nothing touched yet is zeros. */
    if (!empty) {
        static const UCHAR zeros[PAGE_SIZE];
        empty = hash_page(zeros);
    }
    return empty;
}

/* the sections that copy a file views write, which reads and writes of the file look through. */
static LIST_ENTRY g_write_back = {&g_write_back, &g_write_back};
volatile LONG MmWriteBackSections;
/* one write back at a time, and the thread doing it, whose own writes of the file are not looked at again. */
static FAST_MUTEX g_write_back_lock;
static PVOID g_write_back_thread;

static void write_back_attach(PSECTION s)
{
    ULONG64 state = KiAcquireDispatcherLock();
    InsertTailList(&g_write_back, &s->WriteBackLinks);
    KiReleaseDispatcherLock(state);
    __atomic_fetch_add(&MmWriteBackSections, 1, __ATOMIC_ACQ_REL);
    /* the file is a mapped one for as long: its size stays and what is written to it is not kept back. */
    FsWbMapped(s->FileVolume, s->FileId, 1);
}

static void write_back_detach(PSECTION s)
{
    if (!s->WriteBackLinks.Flink)
        return;
    ULONG64 state = KiAcquireDispatcherLock();
    RemoveEntryList(&s->WriteBackLinks);
    s->WriteBackLinks.Flink = nullptr;
    KiReleaseDispatcherLock(state);
    __atomic_fetch_sub(&MmWriteBackSections, 1, __ATOMIC_ACQ_REL);
    FsWbMapped(s->FileVolume, s->FileId, -1);
}

/*
 * where the host gives no writable window of a file, a writable section is a copy of the file, and what its views
 * write reaches the file here: when a view is flushed or unmapped, when the file is read or written, and when the
 * section goes. a page is written when it is not what the file had, known by its hash, so a write to the file itself
 * is not undone by a page nothing changed.
 */
void MiSectionWriteBack(PSECTION s, ULONG64 offset, ULONG64 length)
{
    if (!(s->Flags & MI_SECTION_WRITE_BACK) || !s->PageHash || !s->File || offset >= s->Size)
        return;
    if (length > s->Size - offset)
        length = s->Size - offset;
    ULONG first = (ULONG)(offset >> PAGE_SHIFT), last = (ULONG)((offset + length + PAGE_SIZE - 1) >> PAGE_SHIFT);
    ExAcquireFastMutex(&g_write_back_lock);
    g_write_back_thread = PsCurrentThread();
    for (ULONG i = first; i < last && i < s->PageCount; i++) {
        ULONG64 pa = __atomic_load_n(&s->Pages[i], __ATOMIC_ACQUIRE);
        if (!pa || !MiGetPfn(pa))
            continue;
        ULONG64 hash = hash_page(HalPhysmap(pa));
        if (hash == s->PageHash[i])
            continue;
        ULONG64 at = (ULONG64)i << PAGE_SHIFT;
        ULONG bytes = s->Size - at < PAGE_SIZE ? (ULONG)(s->Size - at) : PAGE_SIZE, written = 0;
        if (NT_SUCCESS(IoWriteFileObject(s->File, HalPhysmap(pa), bytes, at, &written)) && written == bytes)
            s->PageHash[i] = hash;
    }
    g_write_back_thread = nullptr;
    ExReleaseFastMutex(&g_write_back_lock);
}

/* the sections of the file, each referenced. a file has few. */
#define WRITE_BACK_BATCH 8
static ULONG sections_of_file(ULONG volume, ULONG64 file_id, PSECTION *found)
{
    ULONG count = 0;
    if (g_write_back_thread == PsCurrentThread())
        return 0;
    ULONG64 state = KiAcquireDispatcherLock();
    for (PLIST_ENTRY e = g_write_back.Flink; e != &g_write_back && count < WRITE_BACK_BATCH; e = e->Flink) {
        PSECTION s = CONTAINING_RECORD(e, SECTION, WriteBackLinks);
        if (s->FileVolume != volume || s->FileId != file_id)
            continue;
        ObReferenceObject(s);
        found[count++] = s;
    }
    KiReleaseDispatcherLock(state);
    return count;
}

/* the section that copies the file and can stand for a new one of this size, referenced. */
static PSECTION file_copy_section(PFILE_OBJECT file, ULONG64 size, ULONG allocation)
{
    ULONG volume;
    ULONG64 file_id;
    if ((allocation && allocation != SEC_COMMIT) || !__atomic_load_n(&MmWriteBackSections, __ATOMIC_ACQUIRE) ||
        !IoFileIdentity(file, &volume, &file_id))
        return nullptr;
    PSECTION found = nullptr;
    ULONG64 state = KiAcquireDispatcherLock();
    for (PLIST_ENTRY e = g_write_back.Flink; e != &g_write_back && !found; e = e->Flink) {
        PSECTION s = CONTAINING_RECORD(e, SECTION, WriteBackLinks);
        if (s->FileVolume == volume && s->FileId == file_id && size <= s->Size) {
            ObReferenceObject(s);
            found = s;
        }
    }
    KiReleaseDispatcherLock(state);
    return found;
}

void MmSyncMappedFile(ULONG volume, ULONG64 file_id, ULONG64 offset, ULONG64 length)
{
    PSECTION found[WRITE_BACK_BATCH];
    ULONG count = sections_of_file(volume, file_id, found);
    for (ULONG i = 0; i < count; i++) {
        MiSectionWriteBack(found[i], offset, length);
        ObDereferenceObject(found[i]);
    }
}

void MmMappedFileWritten(ULONG volume, ULONG64 file_id, ULONG64 offset, const void *data, ULONG64 length)
{
    PSECTION found[WRITE_BACK_BATCH];
    ULONG count = sections_of_file(volume, file_id, found);
    for (ULONG k = 0; k < count; k++) {
        PSECTION s = found[k];
        const UCHAR *source = data;
        ULONG64 at = offset, left = offset < s->Size ? length : 0;
        if (left > s->Size - at)
            left = s->Size - at;
        while (left) {
            ULONG index = (ULONG)(at >> PAGE_SHIFT), in = (ULONG)(at & (PAGE_SIZE - 1));
            ULONG n = PAGE_SIZE - in < left ? PAGE_SIZE - in : (ULONG)left;
            ULONG64 pa = index < s->PageCount ? MiSectionPage(s, index) : 0;
            if (pa && MiGetPfn(pa)) {
                PUCHAR page = HalPhysmap(pa);
                /* a page a view changed since it was last written stays one to write, whole. */
                BOOLEAN clean = hash_page(page) == s->PageHash[index];
                memcpy(page + in, source, n);
                if (clean)
                    s->PageHash[index] = hash_page(page);
            }
            source += n;
            at += n;
            left -= n;
        }
        ObDereferenceObject(s);
    }
}

/*
 * FlushViewOfFile: what the views of the range changed reaches the file. like windows, memory that is no view
 * is STATUS_NOT_MAPPED_VIEW and a view of no file is STATUS_NOT_MAPPED_DATA.
 */
NTSTATUS NTAPI NtFlushVirtualMemory(HANDLE process_handle, PVOID *base, PSIZE_T size, PIO_STATUS_BLOCK iosb)
{
    PVOID b;
    SIZE_T n;
    if (!NT_SUCCESS(KiCopyFromUser(&b, base, sizeof(b))) || !NT_SUCCESS(KiCopyFromUser(&n, size, sizeof(n))))
        return STATUS_ACCESS_VIOLATION;
    PEPROCESS process;
    NTSTATUS status = PsReferenceProcessHandle(process_handle, PROCESS_VM_OPERATION, &process);
    if (!NT_SUCCESS(status))
        return status;
    PMMADDRESS_SPACE as = &process->AddressSpace;
    ULONG_PTR start = (ULONG_PTR)b & ~(ULONG_PTR)(PAGE_SIZE - 1);
    MiLockAddressSpace(as);
    PMMVAD vad = MiFindVad(as, start);
    PSECTION section = nullptr;
    ULONG64 offset = 0;
    if (!vad || (vad->Type != MiVadImage && vad->Type != MiVadMapped) || !vad->Section) {
        status = STATUS_NOT_MAPPED_VIEW;
    } else if (vad->Type == MiVadImage || !vad->Section->File) {
        status = (NTSTATUS)0xC0000088L; /* STATUS_NOT_MAPPED_DATA. */
    } else {
        /* no size is the rest of the view, and a size past its end is refused. */
        ULONG_PTR end = n ? ROUND_TO_PAGES(start + n) : vad->EndVa;
        if (n > vad->EndVa - start) {
            status = STATUS_NOT_MAPPED_VIEW;
        } else {
            n = end - start;
            section = vad->Section;
            offset = vad->SectionOffset + (start - vad->StartVa);
            ObReferenceObject(section);
        }
    }
    MiUnlockAddressSpace(as);
    ObDereferenceObject(process);
    if (!section)
        return status;
    MiSectionWriteBack(section, offset, n);
    ObDereferenceObject(section);
    b = (PVOID)start;
    IO_STATUS_BLOCK done = {};
    KiCopyToUser(base, &b, sizeof(b));
    KiCopyToUser(size, &n, sizeof(n));
    if (iosb)
        KiCopyToUser(iosb, &done, sizeof(done));
    return STATUS_SUCCESS;
}

NTSTATUS MiCreateDataSection(PFILE_OBJECT file, ULONG64 size, ULONG protect, ULONG flags, PSECTION *out)
{
    PVOID flt_ctx = nullptr;
    if (file) {
        BOOLEAN flt_done = FALSE;
        NTSTATUS flt_st = FsRtlFltPreSectionSync(file, 1, protect, flags ? flags : SEC_COMMIT, &flt_ctx, &flt_done);
        if (flt_done && !NT_SUCCESS(flt_st))
            return flt_st;
    }
    if (file && size == 0) {
        NTSTATUS status = IoQueryFileSize(file, &size);
        if (!NT_SUCCESS(status)) {
            if (flt_ctx)
                FsRtlFltPostSectionSync(file, status, flt_ctx);
            FsRtlFltReleaseSectionSync(file);
            return status;
        }
        if (size == 0) {
            if (flt_ctx)
                FsRtlFltPostSectionSync(file, (NTSTATUS)0xC000011FL, flt_ctx);
            FsRtlFltReleaseSectionSync(file);
            return (NTSTATUS)0xC000011FL; /* STATUS_MAPPED_FILE_SIZE_ZERO. */
        }
    }
    if (size == 0) {
        if (flt_ctx)
            FsRtlFltPostSectionSync(file, STATUS_INVALID_PARAMETER_4, flt_ctx);
        if (file)
            FsRtlFltReleaseSectionSync(file);
        return STATUS_INVALID_PARAMETER_4;
    }
    PSECTION s;
    NTSTATUS status = alloc_section(size, &s);
    if (!NT_SUCCESS(status)) {
        if (flt_ctx)
            FsRtlFltPostSectionSync(file, status, flt_ctx);
        if (file)
            FsRtlFltReleaseSectionSync(file);
        return status;
    }
    s->Flags = flags ? flags : SEC_COMMIT;
    s->Protect = protect;
    if (file) {
        ULONG64 pa, file_size;
        BOOLEAN writable = (protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) != 0;
        if (writable && IoGetFileWindowEx(file, TRUE, size, &pa, &file_size, &s->SourceRef)) {
            /* views write the file's own pages, so file reads and writes see them at once. */
            s->SourcePa = pa;
            s->SourceSize = file_size;
            s->Flags |= MI_SECTION_WRITABLE_WINDOW;
            MmWindowSectionAttach(s);
        } else if (!writable && IoGetFileWindow(file, &pa, &file_size, &s->SourceRef)) {
            /* views of a read-only section share the file's pages. */
            s->SourcePa = pa;
            s->SourceSize = file_size;
            s->Flags |= MI_SECTION_SHARE_SOURCE;
            IoFileIdentity(file, &s->FileVolume, &s->FileId);
            MmWindowSectionAttach(s);
        } else {
            status = copy_file_into(s, file, 0, 0, size);
            if (NT_SUCCESS(status) && writable && file->WriteAccess) {
                s->PageHash = ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)s->PageCount * sizeof(ULONG64),
                                              KI_TAG('M', 'm', 'P', 'h'));
                if (!s->PageHash)
                    status = STATUS_INSUFFICIENT_RESOURCES;
                for (ULONG i = 0; s->PageHash && i < s->PageCount; i++)
                    s->PageHash[i] = hash_section_page(s, i);
                if (s->PageHash) {
                    s->Flags |= MI_SECTION_WRITE_BACK;
                    if (IoFileIdentity(file, &s->FileVolume, &s->FileId)) {
                        write_back_attach(s);
                        MmWindowRedirect(s->FileVolume, s->FileId, s);
                    }
                }
            }
        }
        if (NT_SUCCESS(status))
            status = set_file_name(s, file);
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(s);
            if (flt_ctx)
                FsRtlFltPostSectionSync(file, status, flt_ctx);
            FsRtlFltReleaseSectionSync(file);
            return status;
        }
        ObReferenceObject(file);
        s->File = file;
        bind_section_control_area(s, file, FALSE);
    }
    if (flt_ctx)
        FsRtlFltPostSectionSync(file, STATUS_SUCCESS, flt_ctx);
    if (file)
        FsRtlFltReleaseSectionSync(file);
    *out = s;
    return STATUS_SUCCESS;
}

/* reads image bytes from the section pages that are not contiguous in memory. */
static BOOLEAN read_image_bytes(PSECTION s, ULONG64 rva, void *out, ULONG length)
{
    PUCHAR bytes = out;
    for (ULONG i = 0; i < length; i++, rva++) {
        ULONG64 pg = rva >> PAGE_SHIFT;
        if (pg >= s->PageCount)
            return FALSE;
        ULONG64 pa = MiSectionPage(s, (ULONG)pg);
        if (!pa)
            return FALSE;
        bytes[i] = *((PUCHAR)HalPhysmap(pa) + (rva & (PAGE_SIZE - 1)));
    }
    return TRUE;
}

static void apply_relocations(PSECTION s, ULONG64 *pages, ULONG64 first_page, SIZE_T page_count, ULONG_PTR base)
{
    LONG64 delta = (LONG64)(base - s->Image.ImageBase);
    ULONG off = 0;
    /* the base the headers name, see relocate_base_field. */
    for (ULONG b = 0; b < s->Image.BaseFieldWidth; b++) {
        ULONG64 rva = (ULONG64)s->Image.BaseFieldRva + b;
        ULONG64 pg = rva >> PAGE_SHIFT;
        if (rva < s->Size && pg >= first_page && pg < first_page + page_count)
            *((PUCHAR)HalPhysmap(pages[pg - first_page]) + (rva & (PAGE_SIZE - 1))) = (UCHAR)((ULONG64)base >> (8 * b));
    }
    while (off + sizeof(IMAGE_BASE_RELOCATION) <= s->RelocSize) {
        IMAGE_BASE_RELOCATION block;
        ULONG64 rva = s->RelocRva + off;
        if (rva + sizeof(block) > s->Size || !read_image_bytes(s, rva, &block, sizeof(block)))
            return;
        if (block.SizeOfBlock < sizeof(block) || off + block.SizeOfBlock > s->RelocSize)
            return;
        for (ULONG i = sizeof(block); i + 2 <= block.SizeOfBlock; i += 2) {
            ULONG64 erva = s->RelocRva + off + i;
            USHORT entry;
            if (!read_image_bytes(s, erva, &entry, sizeof(entry)))
                return;
            ULONG type = entry >> 12;
            int width = type == IMAGE_REL_BASED_DIR64 ? 8 : type == IMAGE_REL_BASED_HIGHLOW ? 4 : 0;
            if (!width)
                continue;
            ULONG64 target = block.VirtualAddress + (entry & 0xFFF);
            if (target + width > s->Size)
                continue;
            /* a fixup may straddle two pages. */
            UCHAR bytes[8];
            if (!read_image_bytes(s, target, bytes, (ULONG)width))
                continue;
            ULONG64 v = 0;
            memcpy(&v, bytes, width);
            v += (ULONG64)delta;
            memcpy(bytes, &v, width);
            for (int b = 0; b < width; b++) {
                ULONG64 pg = (target + b) >> PAGE_SHIFT;
                if (pg >= first_page && pg < first_page + page_count)
                    *((PUCHAR)HalPhysmap(pages[pg - first_page]) + ((target + b) & (PAGE_SIZE - 1))) = bytes[b];
            }
        }
        off += block.SizeOfBlock;
    }
}

NTSTATUS MiMapViewOfSectionEx(PSECTION s, PEPROCESS process, PVOID *base, ULONG64 offset, SIZE_T *view_size,
                              ULONG protect, ULONG allocation_type, ULONG_PTR zero_bits, const MI_EXTENDED *ext)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    MI_EXTENDED none = {};
    if (!ext)
        ext = &none;
    BOOLEAN image = (s->Flags & SEC_IMAGE) != 0;
    BOOLEAN no_exec = (s->Flags & SEC_IMAGE_NO_EXECUTE) == SEC_IMAGE_NO_EXECUTE;
    BOOLEAN replace = (allocation_type & MEM_REPLACE_PLACEHOLDER) != 0;
    if (no_exec && (protect & 0xFF) != PAGE_READONLY)
      return STATUS_INVALID_PAGE_PROTECTION;
    if (replace && (image || !*base))
        return image ? STATUS_INVALID_PARAMETER : STATUS_CONFLICTING_ADDRESSES;
    if (zero_bits && !*base) {
        ULONG_PTR probe = ~0ull;
        NTSTATUS status = MiZeroBitsHighest(zero_bits, &probe);
        if (!NT_SUCCESS(status))
            return status;
    }
    if (image && (offset & 0xFFFF))
        return STATUS_MAPPED_ALIGNMENT;
    ULONG64 first_page = offset >> PAGE_SHIFT;
    if (first_page >= s->PageCount)
        return STATUS_INVALID_VIEW_SIZE;
    SIZE_T pages = s->PageCount - (ULONG)first_page;
    if (*view_size) {
        SIZE_T want = BYTES_TO_PAGES(*view_size + (offset & (PAGE_SIZE - 1)));
        if (want > pages)
            return STATUS_INVALID_VIEW_SIZE;
        pages = want;
    }
    SIZE_T bytes = pages << PAGE_SHIFT;
    if ((s->Flags & MI_SECTION_PHYSICAL) && !s->Pages &&
        MiIsHiddenPhysicalRange(first_page << PAGE_SHIFT, bytes))
      return STATUS_ACCESS_DENIED;

    /* read before the process is locked, which its page faults wait for. */
    if (image && s->Image.Relocatable && s->Image.ContainsCode &&
        s->BasedAddress != s->Image.ImageBase) {
        touch_relocations(s);
        reloc_index(s);
    }

    MiLockAddressSpace(as);
    if (!as->Root) {
        MiUnlockAddressSpace(as);
        return STATUS_PROCESS_IS_TERMINATING;
    }
    ULONG_PTR va = (ULONG_PTR)*base;
    BOOLEAN relocated = FALSE;
    ULONG_PTR shown = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PMMVAD placeholder = nullptr;
    if (image) {
        /* like windows, an image goes to a 64 KiB boundary or nowhere. */
        if (va & 0xFFFF) {
            MiUnlockAddressSpace(as);
            return STATUS_MAPPED_ALIGNMENT;
        }
        /* measured on windows 11: an image without code has no place of its own, its view goes where data would. */
        BOOLEAN anywhere = !*base && (!s->Image.ContainsCode || no_exec);
        if (!va)
            va = s->BasedAddress + (first_page << PAGE_SHIFT);
        /*
         * like windows, a view ends inside the address space of a 32-bit program unless the caller names a higher end,
         * as the loader does for the 64-bit libraries of such a program. an image based above it goes elsewhere.
         */
        ULONG_PTR highest = ext->Highest ? ext->Highest : as->AllocationLimit ? as->AllocationLimit - 1 : ~0ull;
        if (anywhere || va + bytes - 1 > highest || !MiRangeIsFree(as, va, va + bytes)) {
            if (!anywhere && *base) {
                MiUnlockAddressSpace(as);
                return STATUS_CONFLICTING_ADDRESSES;
            }
            /*
             * reuse the section's relocated base so views there can share relocated pages. or else, like windows, the
             * view goes where a search from below finds room, under 4 GiB for an image that lives there. a 32-bit
             * program keeps the search from above it had, and takes the base of another only below its own limit:
             * one that is large address aware leaves it above 2 GiB.
             */
            if (!anywhere && s->RelocBase && (!as->AllocationLimit || s->RelocBase + bytes <= as->AllocationLimit) &&
                MiRangeIsFree(as, s->RelocBase, s->RelocBase + bytes)) {
                va = s->RelocBase;
            } else {
                status = STATUS_NO_MEMORY;
                if (!anywhere && !as->AllocationLimit && s->BasedAddress < 0x100000000ull)
                    status = MiFindFreeRangeEx(as, bytes, 0x10000, 0, 0xFFFFFFFFull, FALSE, &va);
                if (!NT_SUCCESS(status))
                    status = MiFindFreeRange(as, bytes, 0x10000, as->AllocationLimit != 0, &va);
            }
        }
        /*
         * the pages are laid out for the preferred base: a view anywhere else shows them fixed for where it is.
         * measured on windows 11: not the view a program did not let move. it shows the pages of the section's base,
         * the base in the headers too, so a second view of a loaded library compares equal to it. the base of an
         * image that got none drawn is where its views went.
         */
        shown = !ext->AsSection && !no_exec && s->Image.Relocatable
                    ? va
                    : s->RelocBase ? s->RelocBase : s->BasedAddress;
        relocated = shown != s->Image.ImageBase && s->Image.ContainsCode && s->Image.Relocatable;
    } else if (replace) {
        va &= ~(ULONG_PTR)(PAGE_SIZE - 1);
        PMMVAD vad = MiFindVad(as, va);
        if (vad && (vad->Flags & MM_VAD_PLACEHOLDER) && vad->StartVa == va && vad->EndVa == va + bytes)
            placeholder = vad;
        else
            status = STATUS_CONFLICTING_ADDRESSES;
    } else if (va) {
        va &= ~(ULONG_PTR)(PAGE_SIZE - 1);
        if (!MiRangeIsFree(as, va, va + bytes))
            status = STATUS_CONFLICTING_ADDRESSES;
    } else {
        ULONG_PTR highest = ext->Highest;
        if (zero_bits) {
            ULONG_PTR limit = as->AllocationLimit ? as->AllocationLimit - 1 : 0x7FFFFFFEFFFFull;
            status = MiZeroBitsHighest(zero_bits, &limit);
            if (NT_SUCCESS(status) && (!highest || highest > limit))
                highest = limit;
        }
        if (NT_SUCCESS(status))
            status = MiFindFreeRangeEx(as, bytes, ext->Alignment, ext->Lowest, highest,
                                       (allocation_type & MEM_TOP_DOWN) != 0, &va);
    }
    if (!NT_SUCCESS(status)) {
        MiUnlockAddressSpace(as);
        return status;
    }

    PMMVAD vad = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(MMVAD), KI_TAG('M', 'm', 'V', 'd'));
    ULONG64 *private_pages = nullptr;
    /* a table the index cannot describe is relocated whole, right now, into private pages. */
    BOOLEAN lazy = vad && image && relocated && reloc_index(s) != nullptr;
    if (vad && image && relocated && !lazy)
        private_pages = ExAllocatePool2(POOL_FLAG_NON_PAGED, pages * sizeof(ULONG64), KI_TAG('M', 'm', 'R', 'p'));
    if (!vad || (image && relocated && !lazy && !private_pages)) {
        ExFreePool(vad);
        MiUnlockAddressSpace(as);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    vad->StartVa = va;
    vad->EndVa = va + bytes;
    vad->Type = image ? MiVadImage : MiVadMapped;
    vad->InitialProtect =
        image ? (no_exec ? PAGE_READONLY : PAGE_EXECUTE_WRITECOPY) : protect;
    vad->Section = s;
    vad->SectionOffset = first_page << PAGE_SHIFT;
    vad->Flags = replace ? MM_VAD_REPLACED : 0;
    if (image && !no_exec && s->ShadowBacking)
        vad->Flags |= MM_VAD_GENUINE_SHADOW;
    if (!image && ((allocation_type & SEC_NO_CHANGE) || (s->Flags & SEC_NO_CHANGE)))
        vad->Flags |= MM_VAD_NO_CHANGE;
    vad->RelocDelta = 0;
    if (lazy) {
        vad->Flags |= MM_VAD_RELOCATED;
        vad->RelocDelta = (LONG64)(shown - s->Image.ImageBase);
        if (!s->RelocBase) {
            s->RelocPages = ExAllocatePool2(POOL_FLAG_NON_PAGED, ((SIZE_T)s->PageCount + 1) * sizeof(ULONG64),
                                            KI_TAG('M', 'm', 'R', 's'));
            /* the base drawn for the image is where its views are, whichever view comes first. */
            if (s->RelocPages)
                s->RelocBase = s->BasedAddress != s->Image.ImageBase ? s->BasedAddress : va;
        }
        if (s->RelocBase == shown)
            vad->Flags |= MM_VAD_RELOCATED_SHARED;
    }
    ObReferenceObject(s);
    if (placeholder) {
        MiSwapVad(as, placeholder, vad);
        ExFreePool(placeholder);
    } else {
        status = MiInsertVad(as, vad);
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(s);
            ExFreePool(vad);
            if (private_pages)
                ExFreePool(private_pages);
            MiUnlockAddressSpace(as);
            return status;
        }
    }

    if (image && relocated && !lazy) {
        for (SIZE_T i = 0; i < pages; i++) {
            ULONG64 src = MiSectionPage(s, (ULONG)(first_page + i));
            private_pages[i] = src ? MmAllocatePageNoZero() : 0;
            if (!private_pages[i]) {
                status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            memcpy(HalPhysmap(private_pages[i]), HalPhysmap(src), PAGE_SIZE);
        }
        if (NT_SUCCESS(status))
            apply_relocations(s, private_pages, first_page, pages, shown);
    }

    /* pages the section already holds are mapped now. the rest, and writable image pages that need a private copy, on first touch. */
    for (SIZE_T i = 0; i < pages && NT_SUCCESS(status); i++) {
        ULONG_PTR pva = va + (i << PAGE_SHIFT);
        ULONG prot = !image   ? protect
                     : no_exec ? PAGE_READONLY
                               : s->PageProtect[first_page + i];
        BOOLEAN writable = (prot & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) != 0;
        /* an image page nobody wrote is copy on write, and that is what a query and a protect report for it. */
        ULONG untouched = !image || !writable ? prot : prot & PAGE_READWRITE ? PAGE_WRITECOPY : PAGE_EXECUTE_WRITECOPY;
        if (lazy) {
            ULONG64 ready = MiSectionReadyPage(vad, first_page + i, prot);
            if (ready) {
                if (!MiMapPageView(as->Root, pva, ready, MiSectionPteAttrs(s, prot, ready, TRUE)))
                    status = STATUS_INSUFFICIENT_RESOURCES;
            } else {
                ULONG64 *pte = MiWalk(as->Root, pva, TRUE, 3);
                if (!pte)
                    status = STATUS_INSUFFICIENT_RESOURCES;
                else
                    *pte = MiSectionSwPte(untouched);
            }
            continue;
        }
        ULONG64 pa = relocated ? private_pages[i]
                               : ((s->Flags & MI_SECTION_PHYSICAL) && !s->Pages)
                                     ? ((ULONG64)(first_page + i) << PAGE_SHIFT)
                                     : __atomic_load_n(&s->Pages[first_page + i], __ATOMIC_ACQUIRE);
        /* windows maps a program's view of data on first touch, which the working set of its pages tells. */
        if (!pa || (image && !relocated && writable) || (!image && ext->OnDemand)) {
            ULONG64 *pte = MiWalk(as->Root, pva, TRUE, 3);
            if (!pte)
                status = STATUS_INSUFFICIENT_RESOURCES;
            else
                *pte = MiSectionSwPte(untouched);
            continue;
        }
        ULONG64 attrs = MiSectionPteAttrs(s, prot, pa, !relocated);
        BOOLEAN mapped = relocated ? MiMapPage(as->Root, pva, pa, attrs)
                                   : MiMapPageView(as->Root, pva, pa, attrs);
        if (!mapped)
            status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (relocated && !lazy) {
        as->CommittedPages += pages;
        MiAddResident((LONG64)pages);
    }
    if (private_pages)
        ExFreePool(private_pages);
    if (!NT_SUCCESS(status)) {
        MiUnlockAddressSpace(as);
        MiUnmapViewOfSection(process, (PVOID)va);
        return status;
    }
    MiUnlockAddressSpace(as);
    *base = (PVOID)va;
    *view_size = bytes;
    if (image && !no_exec && !ext->NoNotify && PspImageNotifyRegistered())
      PspNotifyImage(&s->FileName, process, (PVOID)va, bytes, s->File);
    if (!image)
        return STATUS_SUCCESS;
    /*
     * ntoskrnl, MiMapViewOfImageSection: the view of an image with code for another processor than the program's
     * says so, wherever it is, and the loader refuses it. a 32-bit program maps the 64-bit libraries it runs on.
     */
    if (MIME_NATIVE_MACHINE == IMAGE_FILE_MACHINE_AMD64 && s->Image.ContainsCode && s->Image.Machine != process->Machine &&
        !(PspIsWow64Process(process) && s->Image.Machine == IMAGE_FILE_MACHINE_AMD64))
        return STATUS_IMAGE_MACHINE_TYPE_MISMATCH;
    if (va - (first_page << PAGE_SHIFT) == s->BasedAddress)
        return STATUS_SUCCESS;
    /*
     * measured on windows 11: a caller that lets the kernel move the image is told the view is
     * already fixed for where it is, and ntdll then leaves its relocations alone. any other caller is told to fix it.
     */
    return (allocation_type & 0x800000) && s->Image.Relocatable ? STATUS_IMAGE_AT_DIFFERENT_BASE
                                                                : STATUS_IMAGE_NOT_AT_BASE;
}

NTSTATUS MiMapViewOfSection(PSECTION s, PEPROCESS process, PVOID *base, ULONG64 offset, SIZE_T *view_size,
                            ULONG protect, ULONG allocation_type)
{
    return MiMapViewOfSectionEx(s, process, base, offset, view_size, protect, allocation_type, 0, nullptr);
}

/* with preserve the range stays reserved as a placeholder, which only works for a view made in one. */
NTSTATUS MiUnmapViewOfSectionEx(PEPROCESS process, PVOID base, ULONG flags)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    BOOLEAN preserve = (flags & UNMAP_PRESERVE_PLACEHOLDER) != 0;
    MiLockAddressSpace(as);
    PMMVAD vad = MiFindVad(as, (ULONG_PTR)base);
    if (!vad || (vad->Type != MiVadImage && vad->Type != MiVadMapped)) {
        MiUnlockAddressSpace(as);
        return STATUS_NOT_MAPPED_VIEW;
    }
    if (preserve && ((ULONG_PTR)base != vad->StartVa || !(vad->Flags & MM_VAD_REPLACED))) {
        MiUnlockAddressSpace(as);
        return STATUS_CONFLICTING_ADDRESSES;
    }
    NTSTATUS secured = MiCheckSecuredDelete(process, vad->StartVa, vad->EndVa);
    if (!NT_SUCCESS(secured)) {
        MiUnlockAddressSpace(as);
        return secured;
    }
    MiReleasePages(as, vad->StartVa, vad->EndVa);
    PSECTION section = vad->Section;
    ULONG_PTR view_start = vad->StartVa;
    BOOLEAN shadow = (vad->Flags & MM_VAD_GENUINE_SHADOW) != 0;
    ULONG64 view_offset = vad->SectionOffset, view_length = vad->EndVa - vad->StartVa;
    if (preserve) {
        vad->Section = nullptr;
        vad->SectionOffset = 0;
        vad->Type = MiVadPrivate;
        vad->InitialProtect = PAGE_NOACCESS;
        vad->Flags = MM_VAD_PLACEHOLDER;
        MiSyncVadFields(process, vad);
    } else {
        MiRemoveVad(as, vad);
    }
    MiUnlockAddressSpace(as);
    if (shadow)
        MiUserShadowUnmap(process, view_start);
    if (section) {
        MiSectionWriteBack(section, view_offset, view_length);
        ObDereferenceObject(section);
    }
    if (!preserve)
        ExFreePool(vad);
    return STATUS_SUCCESS;
}

NTSTATUS MiUnmapViewOfSection(PEPROCESS process, PVOID base)
{
    return MiUnmapViewOfSectionEx(process, base, 0);
}

/* ------------------------------------------------ kernel shared sections */

NTSTATUS NTAPI MmCreateSharedSection(SIZE_T size, PVOID *kernel_base, PVOID *section)
{
    PSECTION s;
    NTSTATUS status = MiCreateDataSection(nullptr, size, PAGE_READWRITE, SEC_COMMIT, &s);
    if (!NT_SUCCESS(status))
        return status;
    if (commit_all(s)) {
        s->SystemVa = MmMapPagesInSystem(s->Pages, s->PageCount, MM_KERNEL_RW);
        if (s->SystemVa)
            s->SystemPages = s->PageCount;
    }
    if (!s->SystemVa) {
        ObDereferenceObject(s);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    *kernel_base = s->SystemVa;
    *section = s;
    return STATUS_SUCCESS;
}

/* a section whose head alone has pages, like the heap a server shares and commits as it grows. the kernel sees the head. */
NTSTATUS NTAPI MmCreateReservedSection(SIZE_T size, SIZE_T committed, PVOID *kernel_base, PVOID *section)
{
    PSECTION s;
    NTSTATUS status = MiCreateDataSection(nullptr, size, PAGE_READWRITE, SEC_COMMIT, &s);
    if (!NT_SUCCESS(status))
        return status;
    ULONG pages = (ULONG)BYTES_TO_PAGES(committed);
    PVOID va = nullptr;
    BOOLEAN ok = pages <= s->PageCount;
    for (ULONG i = 0; ok && i < pages; i++)
        ok = MiSectionPage(s, i) != 0;
    if (ok)
        va = MmMapPagesInSystem(s->Pages, pages, MM_KERNEL_RW);
    if (!va) {
        ObDereferenceObject(s);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    s->SystemVa = va;
    s->SystemPages = pages;
    *kernel_base = va;
    *section = s;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI MmCreatePhysicalSection(ULONG64 pa, SIZE_T size, PVOID *section)
{
    PSECTION s;
    NTSTATUS status = ObCreateObject(MmSectionType, nullptr, KernelMode, sizeof(SECTION), (PVOID *)&s);
    if (!NT_SUCCESS(status))
        return status;
    memset(s, 0, sizeof(*s));
    s->Flags = SEC_COMMIT | MI_SECTION_PHYSICAL;
    if (!MiGetPfn(pa))
        s->Flags |= MI_SECTION_WRITE_COMBINE;
    s->Protect = PAGE_READWRITE;
    s->Size = size;
    s->PageCount = (ULONG)BYTES_TO_PAGES(size);
    s->Pages = ExAllocatePool2(POOL_FLAG_NON_PAGED, (s->PageCount + 1) * sizeof(ULONG64), KI_TAG('M', 'm', 'S', 'p'));
    if (!s->Pages) {
        ObDereferenceObject(s);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    for (ULONG i = 0; i < s->PageCount; i++)
        s->Pages[i] = pa + ((ULONG64)i << PAGE_SHIFT);
    *section = s;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI MmMapWritableSection(PVOID object, PEPROCESS process, PVOID *base, ULONG64 offset, SIZE_T *size)
{
    PSECTION section = object;
    if (section->Flags & SEC_IMAGE)
        return STATUS_INVALID_PARAMETER;
    if (!(section->Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return STATUS_SECTION_PROTECTION;
    if (offset & 0xffff)
        return STATUS_INVALID_PARAMETER;
    ULONG protect = section->Protect & (PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY) ? PAGE_WRITECOPY : PAGE_READWRITE;
    return MiMapViewOfSection(section, process, base, offset, size, protect, 0);
}

NTSTATUS NTAPI MmMapSharedSectionUser(PVOID section, PEPROCESS process, PVOID *user_base, BOOLEAN writable)
{
    SIZE_T size = 0;
    *user_base = nullptr;
    return MiMapViewOfSection(section, process, user_base, 0, &size, writable ? PAGE_READWRITE : PAGE_READONLY,
                              MEM_TOP_DOWN);
}

NTSTATUS NTAPI MmMapReadOnlySection(PVOID section, PEPROCESS process, PVOID *user_base)
{
    SIZE_T size = 0;
    *user_base = nullptr;
    return MiMapViewOfSection(section, process, user_base, 0, &size, PAGE_READONLY, 0);
}

typedef struct SYSTEM_VIEW {
  struct SYSTEM_VIEW *Next;
  PVOID Base;
  PSECTION Section;
  SIZE_T Pages;
  ULONG RefCount;
  BOOLEAN Owned;
} SYSTEM_VIEW;

static SYSTEM_VIEW *g_system_views;
static KSPIN_LOCK g_system_views_lock;

NTSTATUS NTAPI MmMapViewInSystemSpace(PVOID section, PVOID *base, PSIZE_T size)
{
  PSECTION s = section;
  if (!s || !base || !size)
    return STATUS_INVALID_PARAMETER;

  BOOLEAN owned = FALSE;
  PVOID mapped = nullptr;
  SIZE_T pages = 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_system_views_lock, &irql);
  for (SYSTEM_VIEW *v = g_system_views; v; v = v->Next) {
    if (v->Section == s) {
      v->RefCount++;
      *base = v->Base;
      *size = v->Pages << PAGE_SHIFT;
      KeReleaseSpinLock(&g_system_views_lock, irql);
      return STATUS_SUCCESS;
    }
  }
  mapped = s->SystemVa;
  pages = s->SystemPages ? s->SystemPages : s->PageCount;
  KeReleaseSpinLock(&g_system_views_lock, irql);

  if (!mapped) {
    if (!commit_all(s))
      return STATUS_INSUFFICIENT_RESOURCES;
    mapped = MmMapPagesInSystem(s->Pages, s->PageCount, MM_KERNEL_RW);
    if (!mapped)
      return STATUS_INSUFFICIENT_RESOURCES;
    pages = s->PageCount;
    owned = TRUE;
  }

  SYSTEM_VIEW *entry = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*entry),
                                       KI_TAG('M', 'm', 'S', 'v'));
  if (!entry) {
    if (owned)
      unmap_system_pages(mapped, pages);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  KeAcquireSpinLock(&g_system_views_lock, &irql);
  for (SYSTEM_VIEW *v = g_system_views; v; v = v->Next) {
    if (v->Section == s) {
      v->RefCount++;
      *base = v->Base;
      *size = v->Pages << PAGE_SHIFT;
      KeReleaseSpinLock(&g_system_views_lock, irql);
      ExFreePool(entry);
      if (owned)
        unmap_system_pages(mapped, pages);
      return STATUS_SUCCESS;
    }
  }
  if (owned) {
    s->SystemVa = mapped;
    s->SystemPages = (ULONG)pages;
  }
  ObReferenceObject(s);
  entry->Base = mapped;
  entry->Section = s;
  entry->Pages = pages;
  entry->RefCount = 1;
  entry->Owned = owned;
  entry->Next = g_system_views;
  g_system_views = entry;
  KeReleaseSpinLock(&g_system_views_lock, irql);

  *base = mapped;
  *size = pages << PAGE_SHIFT;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI MmUnmapViewInSystemSpace(PVOID base)
{
  if (!base)
    return (NTSTATUS)0xC0000019L;

  ULONG_PTR addr = (ULONG_PTR)base;
  SYSTEM_VIEW *drop = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_system_views_lock, &irql);
  SYSTEM_VIEW **link = &g_system_views;
  for (SYSTEM_VIEW *v = g_system_views; v; link = &v->Next, v = v->Next) {
    ULONG_PTR start = (ULONG_PTR)v->Base;
    if (addr >= start && addr - start < (v->Pages << PAGE_SHIFT)) {
      if (--v->RefCount == 0) {
        *link = v->Next;
        drop = v;
        if (drop->Owned && drop->Section->SystemVa == drop->Base) {
          drop->Section->SystemVa = nullptr;
          drop->Section->SystemPages = 0;
        }
      }
      KeReleaseSpinLock(&g_system_views_lock, irql);
      if (drop) {
        PSECTION s = drop->Section;
        if (drop->Owned)
          unmap_system_pages(drop->Base, drop->Pages);
        ObDereferenceObject(s);
        ExFreePool(drop);
      }
      return STATUS_SUCCESS;
    }
  }
  KeReleaseSpinLock(&g_system_views_lock, irql);
  return (NTSTATUS)0xC0000019L;
}

/* -------------------------------------------------------- system services */

/* the rights a protection asks of a handle, with the names of the three ways to reach the pages. */
static ACCESS_MASK protection_rights(ULONG protect, ACCESS_MASK read, ACCESS_MASK write, ACCESS_MASK execute)
{
    switch (protect & 0xFF) {
    case PAGE_READWRITE:
        return write;
    case PAGE_EXECUTE:
        return execute;
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_WRITECOPY:
        return execute | read;
    case PAGE_EXECUTE_READWRITE:
        return execute | write;
    default:
        return read;
    }
}

NTSTATUS NTAPI NtCreateSection(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                               PLARGE_INTEGER maximum_size, ULONG protect, ULONG allocation, HANDLE file_handle)
{
    LARGE_INTEGER size = {};
    if (maximum_size && !NT_SUCCESS(KiCopyFromUser(&size, maximum_size, sizeof(size))))
        return STATUS_ACCESS_VIOLATION;
    PFILE_OBJECT file = nullptr;
    NTSTATUS status;
    if (file_handle) {
        /* the file is read into the pages whatever they allow, so a section that can be written needs both. */
        ACCESS_MASK needed = protection_rights(protect, FILE_READ_DATA, FILE_READ_DATA | FILE_WRITE_DATA, FILE_EXECUTE);
        status = ObReferenceHandleFor(file_handle, needed, IoFileObjectTypeObject, KeGetPreviousMode(), &file);
        if (!NT_SUCCESS(status))
            return status;
    }
    PSECTION section;
    BOOLEAN shared = FALSE;
    if (allocation & SEC_IMAGE) {
        /* a process that refuses low label images gets no section of one. */
        if (file && (PsGetCurrentProcess()->MitigationPolicy[MIME_POLICY_IMAGE_LOAD] & MIME_IMAGE_LOAD_NO_LOW_LABEL)) {
            SD_BLOB *sd;
            if (NT_SUCCESS(ObReferenceSecurity(file, &sd)) && sd) {
                BOOLEAN low = SeSdIntegrityLevel(sd) < 0x2000;
                SeSdDereference(sd);
                if (low) {
                    ObDereferenceObject(file);
                    return STATUS_ACCESS_DENIED;
                }
            }
        }
        ULONG img_flags =
            (allocation & SEC_IMAGE_NO_EXECUTE) == SEC_IMAGE_NO_EXECUTE
                ? MI_IMAGE_NO_EXECUTE
                : 0;
        status = file ? create_image_section_for(file, protect, allocation,
                                                 img_flags, &section)
                      : STATUS_INVALID_FILE_FOR_SECTION;
    } else {
        /* like windows, the sections of a file are views of the same pages: a file views write a copy of has one. */
        section = file ? file_copy_section(file, (ULONG64)size.QuadPart, allocation) : nullptr;
        shared = section != nullptr;
        status = shared ? STATUS_SUCCESS : MiCreateDataSection(file, (ULONG64)size.QuadPart, protect, allocation, &section);
    }
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name = {};
    if (NT_SUCCESS(status)) {
        status = ObCaptureObjectAttributes(attributes, &oa, &name);
        if (!NT_SUCCESS(status))
            ObDereferenceObject(section);
    }
    /* a name belongs to one object, so a named section is one of its own. */
    if (NT_SUCCESS(status) && shared && attributes && oa.ObjectName && oa.ObjectName->Length) {
        ObDereferenceObject(section);
        shared = FALSE;
        status = MiCreateDataSection(file, (ULONG64)size.QuadPart, protect, allocation, &section);
        if (!NT_SUCCESS(status))
            KiFreeCapturedString(&name);
    }
    if (file)
        ObDereferenceObject(file);
    if (!NT_SUCCESS(status))
        return status;
    HANDLE h;
    status = shared ? ObInsertObject(section, access, 0, &h)
                    : ObInsertObjectNamed(section, attributes ? &oa : nullptr, access, KeGetPreviousMode(), &h);
    KiFreeCapturedString(&name);
    if (NT_SUCCESS(status)) {
        NTSTATUS st = ObStoreHandle(handle, h);
        if (!NT_SUCCESS(st))
            status = st;
    }
    return status;
}

NTSTATUS NTAPI ZwCreateSection(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PLARGE_INTEGER size,
                               ULONG protect, ULONG allocation, HANDLE file)
{
    PKTHREAD t = KiCurrentThread();
    KPROCESSOR_MODE old = t->PreviousMode;
    t->PreviousMode = KernelMode;
    NTSTATUS status = NtCreateSection(handle, access, attributes, size, protect, allocation, file);
    t->PreviousMode = old;
    return status;
}

NTSTATUS NTAPI NtCreateSectionEx(PHANDLE handle, ACCESS_MASK access,
                                 POBJECT_ATTRIBUTES attributes,
                                 PLARGE_INTEGER maximum_size, ULONG protect,
                                 ULONG allocation, HANDLE file_handle,
                                 PMEM_EXTENDED_PARAMETER parameters,
                                 ULONG count)
{
  MI_EXTENDED ext;
  NTSTATUS status = MiCaptureExtendedParameters(
      parameters, count, 0x3A, KeGetPreviousMode() == UserMode, &ext);
  if (!NT_SUCCESS(status))
    return status;

  if (ext.Node > 1 || (ext.Attributes & ~0x0000003Full))
    return STATUS_INVALID_PARAMETER;

  if ((allocation & SEC_LARGE_PAGES) || (ext.Attributes & 0x04)) {
    if (!SepSinglePrivilegeCheck(4 /* SE_LOCK_MEMORY_PRIVILEGE */,
                                 KeGetPreviousMode()))
      return STATUS_PRIVILEGE_NOT_HELD;
    allocation &= ~(ULONG)SEC_LARGE_PAGES;
  }

  return NtCreateSection(handle, access, attributes, maximum_size, protect,
                         allocation, file_handle);
}

NTSTATUS NTAPI NtExtendSection(HANDLE section_handle,
                               PLARGE_INTEGER new_section_size)
{
  if (!new_section_size)
    return STATUS_INVALID_PARAMETER;

  LARGE_INTEGER req;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode) {
    if (!NT_SUCCESS(KiCopyFromUser(&req, new_section_size, sizeof(req))))
      return STATUS_ACCESS_VIOLATION;
  }
  else {
    req = *new_section_size;
  }

  if (req.QuadPart <= 0)
    return STATUS_INVALID_PARAMETER;

  PSECTION section;
  NTSTATUS status = ObReferenceHandleFor(section_handle, SECTION_EXTEND_SIZE,
                                         MmSectionType, mode, &section);
  if (!NT_SUCCESS(status))
    return status;

  if (section->Flags & SEC_IMAGE) {
    ObDereferenceObject(section);
    return STATUS_SECTION_NOT_EXTENDED;
  }

  ULONG64 target = (ULONG64)req.QuadPart;
  ULONG64 aligned = (target + PAGE_SIZE - 1) & ~(ULONG64)(PAGE_SIZE - 1);
  if (aligned < target) {
    ObDereferenceObject(section);
    return STATUS_INVALID_PARAMETER;
  }

  static EX_PUSH_LOCK extend_lock;
  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&extend_lock);
  if (aligned <= section->Size) {
    req.QuadPart = (LONGLONG)section->Size;
    ExfReleasePushLockExclusive(&extend_lock);
    KeLeaveCriticalRegion();
    ObDereferenceObject(section);
    if (mode == UserMode)
      return KiCopyToUser(new_section_size, &req, sizeof(req));
    *new_section_size = req;
    return STATUS_SUCCESS;
  }

  ULONG new_pages = (ULONG)(aligned >> PAGE_SHIFT);
  if (new_pages > section->PageCount) {
    PULONG64 pages = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                     (SIZE_T)new_pages * sizeof(ULONG64),
                                     KI_TAG('M', 'm', 'S', 'p'));
    if (!pages) {
      ExfReleasePushLockExclusive(&extend_lock);
      KeLeaveCriticalRegion();
      ObDereferenceObject(section);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memset(pages, 0, (SIZE_T)new_pages * sizeof(ULONG64));
    if (section->Pages && section->PageCount) {
      memcpy(pages, section->Pages,
             (SIZE_T)section->PageCount * sizeof(ULONG64));
    }

    PULONG64 hashes = nullptr;
    if (section->PageHash) {
      hashes = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                               (SIZE_T)new_pages * sizeof(ULONG64),
                               KI_TAG('M', 'm', 'P', 'h'));
      if (!hashes) {
        ExFreePool(pages);
        ExfReleasePushLockExclusive(&extend_lock);
        KeLeaveCriticalRegion();
        ObDereferenceObject(section);
        return STATUS_INSUFFICIENT_RESOURCES;
      }
      memset(hashes, 0, (SIZE_T)new_pages * sizeof(ULONG64));
      memcpy(hashes, section->PageHash,
             (SIZE_T)section->PageCount * sizeof(ULONG64));
    }

    if (section->Pages)
      ExFreePool(section->Pages);
    section->Pages = pages;
    if (hashes) {
      ExFreePool(section->PageHash);
      section->PageHash = hashes;
    }
    section->PageCount = new_pages;
  }

  section->Size = aligned;
  section->WinSizeOfSection = aligned;
  section->Segment.SizeOfSegment = aligned;
  section->Segment.TotalNumberOfPtes = section->PageCount;
  req.QuadPart = (LONGLONG)section->Size;
  ExfReleasePushLockExclusive(&extend_lock);
  KeLeaveCriticalRegion();
  ObDereferenceObject(section);

  if (mode == UserMode)
    return KiCopyToUser(new_section_size, &req, sizeof(req));
  *new_section_size = req;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtOpenSection(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes)
{
    if (KeGetPreviousMode() == UserMode) {
        HANDLE probe;
        if (!handle || !KiIsUserRange(handle, sizeof(HANDLE)) ||
            !NT_SUCCESS(KiCopyFromUser(&probe, handle, sizeof(probe))) ||
            !NT_SUCCESS(KiCopyToUser(handle, &probe, sizeof(probe))))
            return STATUS_ACCESS_VIOLATION;
        if (!attributes)
            return STATUS_INVALID_PARAMETER;
        if ((ULONG_PTR)attributes & 3)
            return STATUS_DATATYPE_MISALIGNMENT;
        if (!KiIsUserRange(attributes, sizeof(OBJECT_ATTRIBUTES)))
            return STATUS_ACCESS_VIOLATION;
    }
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = ObCaptureObjectAttributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    if (KeGetPreviousMode() == UserMode) {
        if (oa.Length != sizeof(OBJECT_ATTRIBUTES)) {
            KiFreeCapturedString(&name);
            return STATUS_INVALID_PARAMETER;
        }
        if (!oa.ObjectName) {
            KiFreeCapturedString(&name);
            return STATUS_OBJECT_PATH_SYNTAX_BAD;
        }
    }
    BOOLEAN refused = ObRefuseOpenLink(&oa);
    HANDLE h;
    status = ObOpenObjectByName(&oa, MmSectionType, KeGetPreviousMode(), nullptr, access, nullptr, &h);
    if (NT_SUCCESS(status) && refused) {
        NtClose(h);
        status = STATUS_INVALID_PARAMETER;
    }
    if (NT_SUCCESS(status))
        status = ObStoreHandle(handle, h);
    KiFreeCapturedString(&name);
    return status;
}

/*
 * a view of a pagefile backed section asks no more than the section allows. the sections of a file are one object in
 * mime, made with the first caller's protection, so their views are left to the handle's access.
 */
static BOOLEAN view_protection_fits(PSECTION section, ULONG protect)
{
    return (section->Flags & SEC_IMAGE) || section->File || MiProtectionCompatible(section->Protect, protect);
}

NTSTATUS NTAPI NtMapViewOfSection(HANDLE section_handle, HANDLE process_handle, PVOID *base, ULONG_PTR zero_bits,
                                  SIZE_T commit_size, PLARGE_INTEGER offset, PSIZE_T view_size, SECTION_INHERIT inherit,
                                  ULONG allocation_type, ULONG protect)
{
    PVOID b;
    SIZE_T vs = 0;
    LARGE_INTEGER off = {};
    if (!NT_SUCCESS(KiCopyFromUser(&b, base, sizeof(b))) ||
        (view_size && !NT_SUCCESS(KiCopyFromUser(&vs, view_size, sizeof(vs)))) ||
        (offset && !NT_SUCCESS(KiCopyFromUser(&off, offset, sizeof(off)))))
        return STATUS_ACCESS_VIOLATION;
    PSECTION section;
    ACCESS_MASK needed = protection_rights(protect, SECTION_MAP_READ, SECTION_MAP_WRITE, SECTION_MAP_EXECUTE);
    NTSTATUS status = ObReferenceHandleFor(section_handle, needed, MmSectionType, KeGetPreviousMode(), &section);
    if (!NT_SUCCESS(status))
        return status;
    PEPROCESS process;
    status = PsReferenceProcessHandle(process_handle, PROCESS_VM_OPERATION, &process);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(section);
        return status;
    }
    /* data mapped executable counts as dynamic code. */
    if ((protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) &&
        !(section->Flags & SEC_IMAGE) && PsDynamicCodeBlocked(process))
        status = (NTSTATUS)0xC0000604L; /* STATUS_DYNAMIC_CODE_BLOCKED. */
    else if (!view_protection_fits(section, protect))
        status = STATUS_SECTION_PROTECTION;
    else {
        MI_EXTENDED ext = {.OnDemand = TRUE, .AsSection = !(allocation_type & MEM_DIFFERENT_IMAGE_BASE_OK)};
        status = MiMapViewOfSectionEx(section, process, &b, (ULONG64)off.QuadPart, &vs, protect, allocation_type,
                                      zero_bits, &ext);
    }
    if (NT_SUCCESS(status)) {
        KiCopyToUser(base, &b, sizeof(b));
        if (view_size)
            KiCopyToUser(view_size, &vs, sizeof(vs));
        if ((section->Flags & SEC_IMAGE) &&
            (section->Flags & SEC_IMAGE_NO_EXECUTE) != SEC_IMAGE_NO_EXECUTE &&
            process == PsCurrentProcess())
            DbgkMapViewOfSection(b);
    }
    ObDereferenceObject(process);
    ObDereferenceObject(section);
    return status;
}

/* Windows limits the protection by the section handle's access. mime only checks the allocation type and protection. */
NTSTATUS NTAPI NtMapViewOfSectionEx(HANDLE section_handle, HANDLE process_handle, PVOID *base, PLARGE_INTEGER offset,
                                    PSIZE_T view_size, ULONG allocation_type, ULONG protect,
                                    PMEM_EXTENDED_PARAMETER parameters, ULONG count)
{
    PVOID b;
    SIZE_T vs;
    LARGE_INTEGER off = {};
    if (!NT_SUCCESS(KiCopyFromUser(&b, base, sizeof(b))) || !NT_SUCCESS(KiCopyFromUser(&vs, view_size, sizeof(vs))) ||
        (offset && !NT_SUCCESS(KiCopyFromUser(&off, offset, sizeof(off)))))
        return STATUS_ACCESS_VIOLATION;
    if (!MiProtectionIsValid(protect & ~(ULONG)PAGE_TARGETS_INVALID))
        return STATUS_INVALID_PAGE_PROTECTION;
    if ((ULONG_PTR)b > 0x7FFFFFFEFFFFull || vs > 0x7FFFFFFF0000ull - (ULONG_PTR)b)
        return STATUS_INVALID_PARAMETER;
    PSECTION section;
    ACCESS_MASK needed = protection_rights(protect, SECTION_MAP_READ, SECTION_MAP_WRITE, SECTION_MAP_EXECUTE);
    NTSTATUS status = ObReferenceHandleFor(section_handle, needed, MmSectionType, KeGetPreviousMode(), &section);
    if (!NT_SUCCESS(status))
        return status;
    PEPROCESS process;
    status = PsReferenceProcessHandle(process_handle, PROCESS_VM_OPERATION, &process);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(section);
        return status;
    }
    MI_EXTENDED ext;
    status = MiCaptureExtendedParameters(parameters, count, 0x66, KeGetPreviousMode() == UserMode, &ext);
    ext.OnDemand = TRUE;
    if (NT_SUCCESS(status) && ((ext.Attributes & ~0x260ull) || ext.Node > 1 || (allocation_type & ~(ULONG)0x20906000)))
        status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status) && (allocation_type & MEM_REPLACE_PLACEHOLDER) &&
        (ext.Lowest || ext.Highest || ext.Alignment))
        status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status) && ext.Alignment &&
        (ext.Alignment < 0x10000 || (ext.Alignment & (ext.Alignment - 1)) || ext.Alignment >= 0x7FFFFFFF0000ull))
        status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status) && b && (ext.Lowest || ext.Highest || ext.Alignment))
        status = STATUS_INVALID_PARAMETER;
    /* the bit of MEM_ROTATE says of an image that a base other than its own is fine, which the loader always passes. */
    BOOLEAN image = (section->Flags & SEC_IMAGE) != 0;
    if (NT_SUCCESS(status) && !image && (allocation_type & MEM_ROTATE))
      status = STATUS_INVALID_PARAMETER_6;
    if (NT_SUCCESS(status) && (allocation_type & MEM_LARGE_PAGES)) {
      if (!SepSinglePrivilegeCheck(4 /* SE_LOCK_MEMORY_PRIVILEGE */,
                                   KeGetPreviousMode()))
        status = STATUS_PRIVILEGE_NOT_HELD;
      else if ((vs && (vs & 0x1FFFFFull)) ||
               (off.QuadPart && (off.QuadPart & 0x1FFFFFll)))
        status = STATUS_INVALID_PARAMETER;
      else
        allocation_type &= ~(ULONG)MEM_LARGE_PAGES;
    }
    if (NT_SUCCESS(status) && !view_protection_fits(section, protect & ~(ULONG)PAGE_TARGETS_INVALID))
        status = STATUS_SECTION_PROTECTION;
    ext.AsSection = !(allocation_type & MEM_DIFFERENT_IMAGE_BASE_OK);
    if (NT_SUCCESS(status))
        status = MiMapViewOfSectionEx(section, process, &b, (ULONG64)off.QuadPart, &vs,
                                      protect & ~(ULONG)PAGE_TARGETS_INVALID,
                                      image ? allocation_type & ~(ULONG)MEM_ROTATE : allocation_type, 0, &ext);
    if (NT_SUCCESS(status)) {
        KiCopyToUser(base, &b, sizeof(b));
        KiCopyToUser(view_size, &vs, sizeof(vs));
        if (image &&
            (section->Flags & SEC_IMAGE_NO_EXECUTE) != SEC_IMAGE_NO_EXECUTE &&
            process == PsCurrentProcess())
            DbgkMapViewOfSection(b);
    }
    ObDereferenceObject(process);
    ObDereferenceObject(section);
    return status;
}

NTSTATUS NTAPI ZwMapViewOfSection(HANDLE section, HANDLE process, PVOID *base, ULONG_PTR zero_bits, SIZE_T commit,
                                  PLARGE_INTEGER offset, PSIZE_T view_size, SECTION_INHERIT inherit, ULONG allocation,
                                  ULONG protect)
{
    PSECTION s;
    NTSTATUS status = ObReferenceHandle(section, MmSectionType, KernelMode, (PVOID *)&s, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    PEPROCESS p;
    status = ObReferenceHandle(process, PsProcessTypeObject, KernelMode, (PVOID *)&p, nullptr);
    if (NT_SUCCESS(status)) {
      SIZE_T vs = view_size ? *view_size : 0;
      MI_EXTENDED ext = {
        .OnDemand = TRUE,
        .AsSection = !(allocation & MEM_DIFFERENT_IMAGE_BASE_OK),
      };
      status = MiMapViewOfSectionEx(s, p, base,
                                    offset ? (ULONG64)offset->QuadPart : 0, &vs,
                                    protect, allocation, zero_bits, &ext);
      if (NT_SUCCESS(status) && view_size)
        *view_size = vs;
      ObDereferenceObject(p);
    }
    ObDereferenceObject(s);
    return status;
}

/* whether an image view starts at the address, which a debugger hears of when it goes. */
static BOOLEAN image_view_at(PEPROCESS process, PVOID base)
{
    PMMADDRESS_SPACE as = &process->AddressSpace;
    MiLockAddressSpace(as);
    PMMVAD vad = MiFindVad(as, (ULONG_PTR)base);
    BOOLEAN image = vad && vad->Type == MiVadImage && vad->StartVa == (ULONG_PTR)base;
    MiUnlockAddressSpace(as);
    return image;
}

NTSTATUS NTAPI NtUnmapViewOfSection(HANDLE process_handle, PVOID base)
{
    PEPROCESS process;
    NTSTATUS status = PsReferenceProcessHandle(process_handle, PROCESS_VM_OPERATION, &process);
    if (!NT_SUCCESS(status))
        return status;
    BOOLEAN told = process == PsCurrentProcess() && process->DebugPort && image_view_at(process, base);
    status = MiUnmapViewOfSection(process, base);
    if (NT_SUCCESS(status) && told)
        DbgkUnMapViewOfSection(base);
    ObDereferenceObject(process);
    return status;
}

/*
 * whether two addresses of the caller show the same file, which the loader and updaters ask to tell a library that is
 * already mapped. an address that nothing is mapped at is invalid, two addresses of one
 * allocation are the same whatever it is, memory with no file behind it conflicts, and the answer is yes only when the
 * first address is in an image of the file the second one shows.
 */
NTSTATUS NTAPI NtAreMappedFilesTheSame(PVOID first, PVOID second)
{
    PMMADDRESS_SPACE as = &PsCurrentProcess()->AddressSpace;
    NTSTATUS status;
    MiLockAddressSpace(as);
    PMMVAD a = MiFindVad(as, (ULONG_PTR)first), b = MiFindVad(as, (ULONG_PTR)second);
    if (!a || !b)
        status = STATUS_INVALID_ADDRESS;
    else if (a == b)
        status = STATUS_SUCCESS;
    else if (!a->Section || !b->Section || !a->Section->FileName.Length || !b->Section->FileName.Length)
        status = STATUS_CONFLICTING_ADDRESSES;
    else if ((a->Section->Flags & SEC_IMAGE) && RtlEqualUnicodeString(&a->Section->FileName, &b->Section->FileName, TRUE) &&
             RtlEqualUnicodeString(&a->Section->DeviceName, &b->Section->DeviceName, TRUE))
        status = STATUS_SUCCESS;
    else
        status = STATUS_NOT_SAME_DEVICE;
    MiUnlockAddressSpace(as);
    return status;
}

NTSTATUS NTAPI NtUnmapViewOfSectionEx(HANDLE process_handle, PVOID base, ULONG flags)
{
    if (flags & ~(ULONG)(UNMAP_WITH_TRANSIENT_BOOST | UNMAP_PRESERVE_PLACEHOLDER))
        return STATUS_INVALID_PARAMETER_3;
    if (KeGetPreviousMode() == UserMode && (ULONG_PTR)base > 0x7FFFFFFEFFFFull)
        return STATUS_NOT_MAPPED_VIEW;
    if ((flags & UNMAP_PRESERVE_PLACEHOLDER) && ((ULONG_PTR)base & (PAGE_SIZE - 1)))
        return STATUS_INVALID_PARAMETER_2;
    PEPROCESS process;
    NTSTATUS status = PsReferenceProcessHandle(process_handle, PROCESS_VM_OPERATION, &process);
    if (!NT_SUCCESS(status))
        return status;
    BOOLEAN told = process == PsCurrentProcess() && process->DebugPort && image_view_at(process, base);
    status = MiUnmapViewOfSectionEx(process, base, flags);
    if (NT_SUCCESS(status) && told)
        DbgkUnMapViewOfSection(base);
    ObDereferenceObject(process);
    return status;
}

NTSTATUS NTAPI ZwUnmapViewOfSection(HANDLE process, PVOID base)
{
    PEPROCESS p;
    NTSTATUS status = ObReferenceHandle(process, PsProcessTypeObject, KernelMode, (PVOID *)&p, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    status = MiUnmapViewOfSection(p, base);
    ObDereferenceObject(p);
    return status;
}

typedef struct _SECTION_BASIC_INFORMATION {
    PVOID BaseAddress;
    ULONG AllocationAttributes;
    LARGE_INTEGER MaximumSize;
} SECTION_BASIC_INFORMATION;

/* what NtQuerySection's SectionImageInformation and ProcessImageInformation tell of an image section. */
void MmGetSectionImageInformation(PSECTION s, SECTION_IMAGE_INFORMATION *image)
{
    memset(image, 0, sizeof(*image));
    image->TransferAddress = (PVOID)(s->BasedAddress + s->Image.EntryPoint);
    image->MaximumStackSize = s->Image.StackReserve;
    image->CommittedStackSize = s->Image.StackCommit;
    image->SubSystemType = s->Image.Subsystem;
    if (s->ShadowBacking) {
        if (s->ShadowBacking->Image.StackReserve > image->MaximumStackSize)
            image->MaximumStackSize = s->ShadowBacking->Image.StackReserve;
        if (s->ShadowBacking->Image.StackCommit > image->CommittedStackSize)
            image->CommittedStackSize = s->ShadowBacking->Image.StackCommit;
        image->SubSystemType = s->ShadowBacking->Image.Subsystem;
    }
    image->SubSystemMajorVersion = s->Image.SubsystemMajor;
    image->SubSystemMinorVersion = s->Image.SubsystemMinor;
    image->ImageCharacteristics = s->Image.Characteristics;
    image->DllCharacteristics = s->Image.DllCharacteristics;
    image->Machine = s->Image.Machine;
    image->ImageContainsCode = s->Image.ContainsCode;
    /* the version of the system the image asks for, the size of its file, and the flag
       of an image that is not at the base its headers name. */
    image->MajorOperatingSystemVersion = s->Image.OsMajor;
    image->MinorOperatingSystemVersion = s->Image.OsMinor;
    image->LoaderFlags = s->Image.LoaderFlags;
    image->CheckSum = s->Image.CheckSum;
    image->ImageFileSize = s->Image.FileSize;
    if (s->BasedAddress != s->Image.ImageBase)
        image->ImageFlags |= 0x4; /* ImageDynamicallyRelocated */
    if (s->BaseBelow4gb)
        image->ImageFlags |= 0x10; /* BaseBelow4gb */
}

NTSTATUS NTAPI NtQuerySection(HANDLE handle, ULONG klass, PVOID info, SIZE_T length, PSIZE_T returned)
{
    PSECTION s;
    NTSTATUS status = ObReferenceHandleFor(handle, SECTION_QUERY, MmSectionType, KeGetPreviousMode(), &s);
    if (!NT_SUCCESS(status))
        return status;
    union {
        SECTION_BASIC_INFORMATION basic;
        SECTION_IMAGE_INFORMATION image;
        ULONG_PTR pointer;
    } out;
    SIZE_T size;
    memset(&out, 0, sizeof(out));
    if (klass == 0) {
        out.basic.AllocationAttributes = s->Flags & ~(MI_SECTION_PHYSICAL | MI_SECTION_SHARE_SOURCE | MI_SECTION_WRITABLE_WINDOW |
                                                     MI_SECTION_WRITE_BACK | MI_SECTION_WRITE_COMBINE);
        /* windows names the file behind a section among its attributes, read on the sections of \KnownDlls. */
        if (s->File)
            out.basic.AllocationAttributes |= SEC_FILE;
        out.basic.MaximumSize.QuadPart = (LONGLONG)s->Size;
        size = sizeof(out.basic);
    } else if (klass == 1 && (s->Flags & SEC_IMAGE)) {
        MmGetSectionImageInformation(s, &out.image);
        size = sizeof(out.image);
    } else if (klass == 2 || klass == 3) {
        /* SectionRelocationInformation: how far the image is from the base it was built for. SectionOriginalBaseInformation: that base. */
        if (!(s->Flags & SEC_IMAGE)) {
            ObDereferenceObject(s);
            return STATUS_SECTION_NOT_IMAGE;
        }
        out.pointer = klass == 2 ? s->BasedAddress - s->Image.ImageBase : s->Image.ImageBase;
        size = sizeof(out.pointer);
    } else {
        ObDereferenceObject(s);
        return STATUS_INVALID_INFO_CLASS;
    }
    if (length < size)
        status = STATUS_INFO_LENGTH_MISMATCH;
    else
        status = KiCopyToUser(info, &out, size);
    if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
    ObDereferenceObject(s);
    return status;
}

void MiInitializePhysicalMemorySection(void)
{
    /* windows denies user mode all access with an empty dacl. */
    UCHAR acl[sizeof(ACL)];
    SECURITY_DESCRIPTOR sd;
    RtlCreateAcl((PACL)acl, sizeof(acl), 2);
    RtlCreateSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
    RtlSetDaclSecurityDescriptor(&sd, TRUE, (PACL)acl, FALSE);

    PSECTION s = nullptr;
    if (!NT_SUCCESS(ObCreateObject(MmSectionType, nullptr, KernelMode, sizeof(SECTION), (PVOID *)&s)))
        return;
    memset(s, 0, sizeof(*s));
    s->Flags = SEC_COMMIT | MI_SECTION_PHYSICAL;
    s->Protect = PAGE_READWRITE;
    s->Size = 0x1000000000ull;
    s->PageCount = (ULONG)(s->Size >> PAGE_SHIFT);
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, L"\\Device\\PhysicalMemory");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &name, OBJ_PERMANENT | OBJ_CASE_INSENSITIVE, nullptr, &sd);
    HANDLE h = nullptr;
    if (NT_SUCCESS(ObInsertObjectNamed(s, &oa, SECTION_ALL_ACCESS, KernelMode, &h)))
        ObCloseHandle(h, KernelMode);
}

void MiInitializeSections(void)
{
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = SECTION_ALL_ACCESS;
    init.DeleteProcedure = section_delete;
    ObSetGenericMapping(&init, 0x20005, 0x20002, 0x20008, 0xF001F);
    MmSectionType = ObCreateObjectType(L"Section", &init);
    ExInitializeFastMutex(&g_write_back_lock);
    ExInitializeFastMutex(&g_image_base_lock);
    g_image_base_seed = MiRandom();
}

NTSTATUS NTAPI ZwCreateSection(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes,
                               PLARGE_INTEGER maximum_size, ULONG protect, ULONG allocation, HANDLE file_handle);
NTSTATUS NTAPI ZwMapViewOfSection(HANDLE section_handle, HANDLE process_handle, PVOID *base, ULONG_PTR zero_bits,
                                  SIZE_T commit_size, PLARGE_INTEGER offset, PSIZE_T view_size, SECTION_INHERIT inherit,
                                  ULONG allocation_type, ULONG protect);

/* the section of a file object or handle as a referenced object, the services' work done through kernel handles. */
NTSTATUS NTAPI MmCreateSection(PVOID *out, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PLARGE_INTEGER size,
                               ULONG protect, ULONG allocation, HANDLE file_handle, PFILE_OBJECT file)
{
    HANDLE opened = nullptr;
    NTSTATUS status;
    if (file && !file_handle) {
        status = ObOpenObjectByPointer(file, OBJ_KERNEL_HANDLE, nullptr, 0, IoFileObjectTypeObject, KernelMode, &opened);
        if (!NT_SUCCESS(status))
            return status;
        file_handle = opened;
    }
    OBJECT_ATTRIBUTES oa;
    if (attributes) {
        oa = *attributes;
        oa.Attributes |= OBJ_KERNEL_HANDLE;
    } else {
        InitializeObjectAttributes(&oa, nullptr, OBJ_KERNEL_HANDLE, nullptr, nullptr);
    }
    HANDLE section;
    status = ZwCreateSection(&section, access, &oa, size, protect, allocation, file_handle);
    if (opened)
        ObCloseHandle(opened, KernelMode);
    if (!NT_SUCCESS(status))
        return status;
    status = ObReferenceObjectByHandle(section, 0, MmSectionType, KernelMode, out, nullptr);
    ObCloseHandle(section, KernelMode);
    return status;
}

NTSTATUS NTAPI MmMapViewOfSection(PVOID section, PEPROCESS process, PVOID *base, ULONG_PTR zero_bits, SIZE_T commit_size,
                                  PLARGE_INTEGER offset, PSIZE_T view_size, SECTION_INHERIT inherit,
                                  ULONG allocation_type, ULONG protect)
{
    HANDLE section_handle, process_handle;
    NTSTATUS status = ObOpenObjectByPointer(section, OBJ_KERNEL_HANDLE, nullptr, 0, MmSectionType, KernelMode,
                                            &section_handle);
    if (!NT_SUCCESS(status))
        return status;
    status = ObOpenObjectByPointer(process, OBJ_KERNEL_HANDLE, nullptr, 0, PsProcessTypeObject, KernelMode,
                                   &process_handle);
    if (NT_SUCCESS(status)) {
        status = ZwMapViewOfSection(section_handle, process_handle, base, zero_bits, commit_size, offset, view_size,
                                    inherit, allocation_type, protect);
        ObCloseHandle(process_handle, KernelMode);
    }
    ObCloseHandle(section_handle, KernelMode);
    return status;
}

NTSTATUS NTAPI MmCommitSessionMappedView(PVOID mapped_address, SIZE_T view_size)
{
  if (!mapped_address || !view_size)
    return STATUS_INVALID_PARAMETER;

  ULONG_PTR start = (ULONG_PTR)mapped_address;
  ULONG_PTR end = start + view_size;
  if (end < start)
    return STATUS_INVALID_PARAMETER;

  PSECTION found = nullptr;
  ULONG_PTR view_start = 0;
  ULONG_PTR view_end = 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_system_views_lock, &irql);
  for (SYSTEM_VIEW *v = g_system_views; v; v = v->Next) {
    ULONG_PTR vs = (ULONG_PTR)v->Base;
    ULONG_PTR ve = vs + (v->Pages << PAGE_SHIFT);
    if (start >= vs && start < ve) {
      found = v->Section;
      view_start = vs;
      view_end = ve;
      ObReferenceObject(found);
      break;
    }
  }
  KeReleaseSpinLock(&g_system_views_lock, irql);

  if (found) {
    if (end > view_end) {
      ObDereferenceObject(found);
      return STATUS_INVALID_PARAMETER;
    }

    ULONG first = (ULONG)((start - view_start) >> PAGE_SHIFT);
    ULONG last = (ULONG)(((end - 1) - view_start) >> PAGE_SHIFT);
    for (ULONG i = first; i <= last && i < found->PageCount; i++) {
      if (!MiSectionPage(found, i)) {
        ObDereferenceObject(found);
        return STATUS_INSUFFICIENT_RESOURCES;
      }
    }

    ObDereferenceObject(found);
    return STATUS_SUCCESS;
  }

  ULONG_PTR aligned = start & ~(ULONG_PTR)(PAGE_SIZE - 1);
  if (aligned <= 0x7FFFFFFEFFFFull)
    return STATUS_INVALID_PARAMETER;

  for (ULONG_PTR va = aligned; va < end; va += PAGE_SIZE) {
    if (!(MiReadPte(MiKernelRoot(), va) & MM_PTE_VALID))
      return STATUS_CONFLICTING_ADDRESSES;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI MmMapViewInSessionSpaceEx(PVOID section, PVOID *mapped_base,
                                         PSIZE_T view_size,
                                         PLARGE_INTEGER section_offset,
                                         PULONG64 flags)
{
  if (!section || !mapped_base || !view_size)
    return STATUS_INVALID_PARAMETER;

  PVOID view = nullptr;
  SIZE_T whole = 0;
  NTSTATUS status = MmMapViewInSystemSpace(section, &view, &whole);
  if (!NT_SUCCESS(status))
    return status;

  ULONG64 at = section_offset ? (ULONG64)section_offset->QuadPart : 0;
  if ((at & (PAGE_SIZE - 1)) || at > whole ||
      (*view_size && *view_size > whole - at)) {
    MmUnmapViewInSystemSpace(view);
    return (NTSTATUS)0xC000001FL;
  }

  *mapped_base = (PUCHAR)view + at;
  if (!*view_size)
    *view_size = whole - (SIZE_T)at;
  (void)flags;
  return STATUS_SUCCESS;
}
