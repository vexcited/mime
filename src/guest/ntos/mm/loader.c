/*
 * kernel mode image loader for drivers, and the system dlls mapped into
 * every process: ntdll.dll, and xta64.dll for x86 and x64 programs.
 */
#include "../ntos.h"

/*
 * the kernel and every image loaded after it, in load order, as KLDR_DATA_TABLE_ENTRY records drivers read through
 * DriverSection. entries are only added and unlinked under the mutex, and an unlinked entry stays allocated, so a
 * reader such as the exception dispatcher walks the list without a lock at any irql.
 */
LIST_ENTRY PsLoadedModuleList = {&PsLoadedModuleList, &PsLoadedModuleList};
static LIST_ENTRY g_backing_modules = {&g_backing_modules, &g_backing_modules};
ERESOURCE PsLoadedModuleResource;
static PLIST_ENTRY g_loaded_module_list = &PsLoadedModuleList;
static PERESOURCE g_loaded_module_resource = &PsLoadedModuleResource;
static FAST_MUTEX g_modules_lock;
static PKLDR_DATA_TABLE_ENTRY g_kernel_module;
static PKLDR_DATA_TABLE_ENTRY g_backing_kernel;

PLIST_ENTRY MiLoadedModuleList(void)
{
  return g_loaded_module_list;
}

PERESOURCE MiLoadedModuleResource(void)
{
  return g_loaded_module_resource;
}

void MiAdoptLoadedModuleList(PLIST_ENTRY list_head, PERESOURCE resource)
{
  if (list_head) {
    InitializeListHead(list_head);
    g_loaded_module_list = list_head;
  }
  if (resource) {
    memset(resource, 0, sizeof(*resource));
    ExInitializeResourceLite(resource);
    g_loaded_module_resource = resource;
  }
}

#define MI_MAX_IMPORT_DEPTH 8
#define IMAGE_DLLCHARACTERISTICS_FORCE_INTEGRITY 0x0080
#define LDRP_IMAGE_INTEGRITY_FORCED 0x20u

static PIMAGE_NT_HEADERS64 image_headers(PVOID base)
{
    return (PIMAGE_NT_HEADERS64)((PUCHAR)base + ((PIMAGE_DOS_HEADER)base)->e_lfanew);
}

static PVOID find_export_in(PKLDR_DATA_TABLE_ENTRY module, const char *name, USHORT ordinal, BOOLEAN by_ordinal,
                            ULONG depth);

/* a forwarder names another module's export as "module.name" or "module.#ordinal". */
static PVOID resolve_forwarder(const char *forwarder, ULONG depth);

static PVOID find_export_raw(PVOID base, const char *name, USHORT ordinal, BOOLEAN by_ordinal, const char **forwarder)
{
    *forwarder = nullptr;
    IMAGE_DATA_DIRECTORY dir = image_headers(base)->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress)
        return nullptr;
    PIMAGE_EXPORT_DIRECTORY exp = (PIMAGE_EXPORT_DIRECTORY)((PUCHAR)base + dir.VirtualAddress);
    PULONG functions = (PULONG)((PUCHAR)base + exp->AddressOfFunctions);
    ULONG rva = 0;
    if (by_ordinal) {
        ULONG index = (ULONG)ordinal - exp->Base;
        if (index >= exp->NumberOfFunctions)
            return nullptr;
        rva = functions[index];
    } else {
        PULONG names = (PULONG)((PUCHAR)base + exp->AddressOfNames);
        PUSHORT ordinals = (PUSHORT)((PUCHAR)base + exp->AddressOfNameOrdinals);
        LONG lo = 0, hi = (LONG)exp->NumberOfNames - 1;
        while (lo <= hi) {
            LONG mid = (lo + hi) / 2;
            int c = strcmp(name, (const char *)base + names[mid]);
            if (c == 0) {
                rva = functions[ordinals[mid]];
                break;
            }
            if (c < 0)
                hi = mid - 1;
            else
                lo = mid + 1;
        }
    }
    if (!rva)
        return nullptr;
    if (rva >= dir.VirtualAddress && rva < dir.VirtualAddress + dir.Size) {
        *forwarder = (const char *)base + rva;
        return nullptr;
    }
    return (PUCHAR)base + rva;
}

static PVOID find_export(PVOID base, const char *name, USHORT ordinal, BOOLEAN by_ordinal)
{
    const char *forwarder;
    PVOID found = find_export_raw(base, name, ordinal, by_ordinal, &forwarder);
    return found ? found : forwarder ? resolve_forwarder(forwarder, 0) : nullptr;
}

static BOOLEAN ascii_equal_unicode(const char *ascii, PCUNICODE_STRING name)
{
    ULONG n = name->Length / sizeof(WCHAR), i = 0;
    for (; i < n && ascii[i]; i++)
        if (RtlUpcaseUnicodeChar((WCHAR)(UCHAR)ascii[i]) != RtlUpcaseUnicodeChar(name->Buffer[i]))
            return FALSE;
    return i == n && !ascii[i];
}

static BOOLEAN is_kernel_alias(const char *name)
{
    static const char *const aliases[] = {"ntoskrnl.exe", "ntkrnlmp.exe", "ntkrnlpa.exe", "ntkrpamp.exe", "hal.dll"};
    for (ULONG i = 0; i < RTL_NUMBER_OF(aliases); i++)
        if (!_stricmp(name, aliases[i]))
            return TRUE;
    return FALSE;
}

BOOLEAN MiIsBackingModule(PKLDR_DATA_TABLE_ENTRY module)
{
  if (!module)
    return FALSE;
  for (PLIST_ENTRY l = g_backing_modules.Flink; l != &g_backing_modules;
       l = l->Flink) {
    PKLDR_DATA_TABLE_ENTRY m =
      CONTAINING_RECORD(l, KLDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
    if (m == module)
      return TRUE;
  }
  return FALSE;
}

/* a loaded module by file name, the kernel for the names windows gives its kernel and hal. */
static PKLDR_DATA_TABLE_ENTRY module_by_name(const char *name)
{
    if (is_kernel_alias(name))
        return g_backing_kernel;
    for (PLIST_ENTRY l = g_backing_modules.Flink; l != &g_backing_modules; l = l->Flink) {
        PKLDR_DATA_TABLE_ENTRY m = CONTAINING_RECORD(l, KLDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
        if (ascii_equal_unicode(name, &m->BaseDllName))
            return m;
    }
    PLIST_ENTRY head = MiLoadedModuleList();
    for (PLIST_ENTRY l = head->Flink; l != head; l = l->Flink) {
        PKLDR_DATA_TABLE_ENTRY m = CONTAINING_RECORD(l, KLDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
        /* an image of a file of microsoft's is memory to read, nothing of it runs here. */
        if (ascii_equal_unicode(name, &m->BaseDllName) && !MiIsSystemImageRecord(m))
            return m;
    }
    return nullptr;
}

PKLDR_DATA_TABLE_ENTRY MiLookupVisibleModule(ULONG_PTR address)
{
  PLIST_ENTRY head = MiLoadedModuleList();
  for (PLIST_ENTRY l = head->Flink; l != head; l = l->Flink) {
    PKLDR_DATA_TABLE_ENTRY m =
      CONTAINING_RECORD(l, KLDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
    if (address >= (ULONG_PTR)m->DllBase &&
        address < (ULONG_PTR)m->DllBase + m->SizeOfImage) {
      return m;
    }
  }
  return nullptr;
}

PKLDR_DATA_TABLE_ENTRY MiLookupModule(ULONG_PTR address)
{
  PKLDR_DATA_TABLE_ENTRY m = MiLookupVisibleModule(address);
  if (m)
    return m;
  for (PLIST_ENTRY l = g_backing_modules.Flink; l != &g_backing_modules;
       l = l->Flink) {
    PKLDR_DATA_TABLE_ENTRY b =
      CONTAINING_RECORD(l, KLDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
    if (address >= (ULONG_PTR)b->DllBase &&
        address < (ULONG_PTR)b->DllBase + b->SizeOfImage) {
      return b;
    }
  }
  return nullptr;
}

static PVOID find_export_in(PKLDR_DATA_TABLE_ENTRY module, const char *name, USHORT ordinal, BOOLEAN by_ordinal,
                            ULONG depth)
{
    if (module == g_backing_kernel && !by_ordinal && name) {
        if (!strcmp(name, "PsLoadedModuleList"))
            return MiLoadedModuleList();
        if (!strcmp(name, "PsLoadedModuleResource"))
            return MiLoadedModuleResource();
        if (!strcmp(name, "HalDispatchTable") ||
            !strcmp(name, "HalPrivateDispatchTable")) {
          PVOID gen = MiFindGenuineKernelExport(name);
          if (gen)
            return gen;
        }
    }
    const char *forwarder;
    PVOID found = find_export_raw(module->DllBase, name, ordinal, by_ordinal, &forwarder);
    return found ? found : forwarder ? resolve_forwarder(forwarder, depth + 1) : nullptr;
}

static PVOID resolve_forwarder(const char *forwarder, ULONG depth)
{
    const char *dot = strchr(forwarder, '.');
    if (!dot || depth > MI_MAX_IMPORT_DEPTH || dot - forwarder > 60)
        return nullptr;
    char module[72];
    memcpy(module, forwarder, (SIZE_T)(dot - forwarder));
    module[dot - forwarder] = 0;
    if (!strchr(module, '.'))
        strcat(module, ".sys");
    PKLDR_DATA_TABLE_ENTRY m = module_by_name(module);
    if (!m && !strcmp(module + (dot - forwarder), ".sys")) {
        module[dot - forwarder] = 0;
        strcat(module, ".dll");
        m = module_by_name(module);
    }
    if (!m)
        return nullptr;
    if (dot[1] == '#') {
        ULONG ordinal = 0;
        for (const char *p = dot + 2; *p >= '0' && *p <= '9'; p++)
            ordinal = ordinal * 10 + (ULONG)(*p - '0');
        return find_export_in(m, nullptr, (USHORT)ordinal, TRUE, depth);
    }
    return find_export_in(m, dot + 1, 0, FALSE, depth);
}

static PKLDR_DATA_TABLE_ENTRY alloc_module_entry(PVOID base, SIZE_T size,
                                                 PVOID entry,
                                                 PCUNICODE_STRING full_name)
{
    PKLDR_DATA_TABLE_ENTRY m = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*m) + full_name->Length + sizeof(WCHAR),
                                               KI_TAG('M', 'm', 'L', 'm'));
    if (!m)
        return nullptr;
    memset(m, 0, sizeof(*m));
    PWSTR name = (PWSTR)(m + 1);
    memcpy(name, full_name->Buffer, full_name->Length);
    name[full_name->Length / sizeof(WCHAR)] = 0;
    m->FullDllName.Buffer = name;
    m->FullDllName.Length = full_name->Length;
    m->FullDllName.MaximumLength = (USHORT)(full_name->Length + sizeof(WCHAR));
    PWSTR leaf = name + full_name->Length / sizeof(WCHAR);
    while (leaf > name && leaf[-1] != L'\\')
        leaf--;
    m->BaseDllName.Buffer = leaf;
    m->BaseDllName.Length = (USHORT)(full_name->Length - (USHORT)((PUCHAR)leaf - (PUCHAR)name));
    m->BaseDllName.MaximumLength = (USHORT)(m->BaseDllName.Length + sizeof(WCHAR));
    m->DllBase = base;
    m->EntryPoint = entry;
    m->SizeOfImage = (ULONG)size;
    PIMAGE_NT_HEADERS64 nt = image_headers(base);
    IMAGE_DATA_DIRECTORY exceptions = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (exceptions.VirtualAddress) {
        m->ExceptionTable = (PUCHAR)base + exceptions.VirtualAddress;
        m->ExceptionTableSize = exceptions.Size;
    }
    m->CheckSum = nt->OptionalHeader.CheckSum;
    m->TimeDateStamp = nt->FileHeader.TimeDateStamp;
    m->SizeOfImageNotRounded = nt->OptionalHeader.SizeOfImage;
    /* the flags of a driver a service loaded. */
    m->Flags = 0x49104000;
    if (nt->OptionalHeader.DllCharacteristics &
        IMAGE_DLLCHARACTERISTICS_FORCE_INTEGRITY)
        m->Flags |= LDRP_IMAGE_INTEGRITY_FORCED;
    m->LoadCount = 1;
    return m;
}

static PKLDR_DATA_TABLE_ENTRY add_module(PVOID base, SIZE_T size, PVOID entry, PCUNICODE_STRING full_name)
{
    PKLDR_DATA_TABLE_ENTRY m = alloc_module_entry(base, size, entry, full_name);
    if (!m)
        return nullptr;
    /* the place in the list brings the flags of its row. */
    ULONG forced = m->Flags & LDRP_IMAGE_INTEGRITY_FORCED;
    ExAcquireFastMutex(&g_modules_lock);
    PLIST_ENTRY place = MiPlaceLoadedModule(m);
    m->Flags |= forced;
    InsertHeadList(place, &m->InLoadOrderLinks);
    ExReleaseFastMutex(&g_modules_lock);
    return m;
}

static PKLDR_DATA_TABLE_ENTRY add_backing_module(PVOID base, SIZE_T size,
                                                 PVOID entry,
                                                 PCUNICODE_STRING full_name,
                                                 ULONG flags, USHORT load_count)
{
    PKLDR_DATA_TABLE_ENTRY m = alloc_module_entry(base, size, entry, full_name);
    if (!m)
        return nullptr;
    if (flags)
        m->Flags = flags | (m->Flags & LDRP_IMAGE_INTEGRITY_FORCED);
    if (load_count)
        m->LoadCount = load_count;
    ExAcquireFastMutex(&g_modules_lock);
    InsertTailList(&g_backing_modules, &m->InLoadOrderLinks);
    ExReleaseFastMutex(&g_modules_lock);
    return m;
}

void MiLockLoadedModules(void)
{
    ExAcquireFastMutex(&g_modules_lock);
}

void MiUnlockLoadedModules(void)
{
    ExReleaseFastMutex(&g_modules_lock);
}

/* the kernel is the first module, as on windows, under the name windows gives it. */
void MiInitializeLoadedModules(void)
{
  ExInitializeFastMutex(&g_modules_lock);
  ExInitializeResourceLite(&PsLoadedModuleResource);
  MiInitializeSystemImages();
  PVOID base = (PVOID)HalBootInfo->kernel_virt;
  PIMAGE_NT_HEADERS64 nt = image_headers(base);
  UNICODE_STRING name =
    RTL_CONSTANT_STRING(L"\\SystemRoot\\system32\\ntoskrnl.exe");
  ULONG row_flags = 0;
  USHORT row_count = 0;
  PKLDR_DATA_TABLE_ENTRY genuine = MiEnsureKernelImage(&row_flags, &row_count);
  if (genuine) {
    g_backing_kernel = add_backing_module(
      base, nt->OptionalHeader.SizeOfImage,
      (PUCHAR)base + nt->OptionalHeader.AddressOfEntryPoint, &name, row_flags,
      row_count);
    g_kernel_module = genuine;
  }
  else {
    g_backing_kernel = add_module(
      base, nt->OptionalHeader.SizeOfImage,
      (PUCHAR)base + nt->OptionalHeader.AddressOfEntryPoint, &name);
    g_kernel_module = g_backing_kernel;
  }
  if (HalBootInfo->kernel_signed) {
    UCHAR level =
      HalBootInfo->kernel_sig_level ? HalBootInfo->kernel_sig_level : 12u;
    UCHAR type =
      HalBootInfo->kernel_sig_type ? HalBootInfo->kernel_sig_type : 1u;
    USHORT sig_info = (USHORT)(((USHORT)(type & 0x7u) << 4) | (level & 0xFu));
    if (g_kernel_module)
      g_kernel_module->SignatureInfo = sig_info;
    if (g_backing_kernel && g_backing_kernel != g_kernel_module)
      g_backing_kernel->SignatureInfo = sig_info;
  }
  if (genuine && g_backing_kernel) {
    MiRegisterBackingImage(g_backing_kernel);
    MiSyncSystemGlobals();
  }
}

PKLDR_DATA_TABLE_ENTRY MiKernelModule(void)
{
  return g_kernel_module;
}

PKLDR_DATA_TABLE_ENTRY MiBackingKernelModule(void)
{
  return g_backing_kernel;
}

/* the images loaded into the kernel, the kernel first. */
ULONG MiEnumerateSystemImages(MI_SYSTEM_IMAGE_CALLBACK callback, PVOID context)
{
    ULONG index = 0;
    PLIST_ENTRY head = MiLoadedModuleList();
    ExAcquireFastMutex(&g_modules_lock);
    for (PLIST_ENTRY l = head->Flink; l != head; l = l->Flink) {
        PKLDR_DATA_TABLE_ENTRY m = CONTAINING_RECORD(l, KLDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
        callback(context, index++, m);
    }
    ExReleaseFastMutex(&g_modules_lock);
    return index;
}

BOOLEAN MiIsCodeAddress(ULONG_PTR address)
{
  PKLDR_DATA_TABLE_ENTRY m = MiLookupModule(address);
  if (!m)
    return FALSE;
  if (!MiIsSystemImageRecord(m))
    return TRUE;
  return MiSystemImageCallTarget(address) != 0;
}

/* image name and offset in the image, which the linker maps give the function for. */
void MiDescribeCodeAddress(ULONG_PTR address, char *out, SIZE_T size)
{
    PKLDR_DATA_TABLE_ENTRY m = MiLookupModule(address);
    if (!m) {
        mime_format(out, size, "%p", (PVOID)address);
        return;
    }
    char text[64];
    ULONG n = 0;
    for (; n < m->BaseDllName.Length / sizeof(WCHAR) && n < sizeof(text) - 1; n++) {
        WCHAR c = m->BaseDllName.Buffer[n];
        text[n] = c < 0x80 ? (char)c : '?';
    }
    text[n] = 0;
    /* the kernel keeps its old short name in logs, which tools symbolize from. */
    if (m == g_kernel_module || m == g_backing_kernel)
        mime_format(out, size, "ntoskrnl+0x%llx", (ULONG64)(address - (ULONG_PTR)m->DllBase));
    else
        mime_format(out, size, "%s+0x%llx", text, (ULONG64)(address - (ULONG_PTR)m->DllBase));
}

PVOID MiFindKernelExport(PVOID image_base, const char *name)
{
    return find_export(image_base, name, 0, FALSE);
}

/* the routines of the kernel and the hal, which mime's kernel holds both of. */
PVOID NTAPI MmGetSystemRoutineAddress(PUNICODE_STRING name)
{
    char ansi[128];
    ULONG n = name ? name->Length / sizeof(WCHAR) : 0;
    if (!n || n >= sizeof(ansi))
        return nullptr;
    for (ULONG i = 0; i < n; i++)
        ansi[i] = (char)name->Buffer[i];
    ansi[n] = 0;
    if (!strcmp(ansi, "PsLoadedModuleList"))
        return MiLoadedModuleList();
    if (!strcmp(ansi, "PsLoadedModuleResource"))
        return MiLoadedModuleResource();
    if (!strcmp(ansi, "HalDispatchTable") ||
        !strcmp(ansi, "HalPrivateDispatchTable")) {
      PVOID gen = MiFindGenuineKernelExport(ansi);
      if (gen)
        return gen;
    }
    PVOID found = find_export((PVOID)HalBootInfo->kernel_virt, ansi, 0, FALSE);
#ifdef __x86_64__
    if (found && KiIsForeignCaller((ULONG_PTR)__builtin_return_address(0))) {
      PVOID gen = MiResolveGenuineExport(g_backing_kernel, ansi, found);
      found = gen ? gen : KiForeignImport(found, ansi);
    }
#endif
    return found;
}

/* an export of a loaded module, for the filter manager's FltGetRoutineAddress. */
PVOID MiFindModuleExport(const char *module, const char *name)
{
    PKLDR_DATA_TABLE_ENTRY m = module_by_name(module);
    PVOID found = m ? find_export_in(m, name, 0, FALSE, 0) : nullptr;
#ifdef __x86_64__
    if (found) {
      PVOID gen = MiResolveGenuineExport(m, name, found);
      found = gen ? gen : KiForeignImport(found, name);
    }
#endif
    return found;
}

NTSTATUS MiReadFileBytes(PFILE_OBJECT file, ULONG64 offset, PVOID buffer, ULONG length, PULONG read)
{
    return IoReadFileObject(file, buffer, length, offset, read);
}

/*
 * like the image section windows keeps for a loaded driver, its file counts as a mapped image while it is loaded, so
 * it cannot be deleted then: whoever loaded it and tries to remove it learns STATUS_CANNOT_DELETE.
 */
typedef struct LOADED_FILE {
    struct LOADED_FILE *Next;
    PKLDR_DATA_TABLE_ENTRY Module;
    ULONG Volume;
    ULONG64 FileId;
} LOADED_FILE;
static LOADED_FILE *g_loaded_files;

static void pin_file(PKLDR_DATA_TABLE_ENTRY module, ULONG volume, ULONG64 file_id)
{
    LOADED_FILE *f = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*f), KI_TAG('M', 'm', 'L', 'f'));
    if (!f)
        return;
    f->Module = module;
    f->Volume = volume;
    f->FileId = file_id;
    FsWbMapped(volume, file_id, 1);
    FsWbImageMapped(volume, file_id, 1);
    ExAcquireFastMutex(&g_modules_lock);
    f->Next = g_loaded_files;
    g_loaded_files = f;
    ExReleaseFastMutex(&g_modules_lock);
}

static void unpin_file(PKLDR_DATA_TABLE_ENTRY module)
{
    ExAcquireFastMutex(&g_modules_lock);
    LOADED_FILE *found = nullptr;
    for (LOADED_FILE **link = &g_loaded_files; *link; link = &(*link)->Next) {
        if ((*link)->Module == module) {
            found = *link;
            *link = found->Next;
            break;
        }
    }
    ExReleaseFastMutex(&g_modules_lock);
    if (found) {
        FsWbImageMapped(found->Volume, found->FileId, -1);
        FsWbMapped(found->Volume, found->FileId, -1);
        ExFreePool(found);
    }
}

/*
 * the file's identity on its volume, a volume of ~0 when it has none worth pinning, as a rom file. the file stays
 * referenced in *kept when the read worked, for the notification of the load.
 */
static NTSTATUS read_whole_file(PCUNICODE_STRING path, PUCHAR *data, ULONG *size, PULONG volume, PULONG64 file_id,
                                PFILE_OBJECT *kept)
{
    PFILE_OBJECT file;
    NTSTATUS status = IopOpenFileObject(path, FILE_READ_DATA | SYNCHRONIZE, FILE_NON_DIRECTORY_FILE, &file);
    if (!NT_SUCCESS(status))
        return status;
    if (!MimeFsLockIdentity(file, volume, file_id))
        *volume = ~0u;
    ULONG64 file_size;
    status = IoQueryFileSize(file, &file_size);
    /* a kernel image of microsoft's is never run: for the loader there is no such driver, as before the file was.
     * a dual entry (both rom->size and rom->genuine) has Mime's own kernel image in the ROM while exposing Microsoft's
     * signed file on disk through mimefs. */
    const MimeRomEntry *rom = IoGetRomFile(file);
    if (NT_SUCCESS(status) && rom && rom->genuine && !rom->size)
        status = STATUS_OBJECT_NAME_NOT_FOUND;
    if (NT_SUCCESS(status) && rom && rom->size) {
        file_size = rom->size;
    }
    /* no size of its own, past the one MiVerifyImageHeader gives an image; a protected driver may be over 100 MB. */
    if (NT_SUCCESS(status) && (file_size == 0 || file_size > 0x77000000u))
        status = STATUS_INVALID_IMAGE_FORMAT;
    if (NT_SUCCESS(status)) {
        *data = ExAllocatePool2(POOL_FLAG_NON_PAGED, file_size, KI_TAG('M', 'm', 'L', 'd'));
        if (!*data)
            status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (NT_SUCCESS(status)) {
        if (rom && rom->size) {
            memcpy(*data, HalPhysmap(HalRomPhysical(rom)), (SIZE_T)file_size);
        } else {
            ULONG got = 0;
            status = IoReadFileObject(file, *data, (ULONG)file_size, 0, &got);
            if (NT_SUCCESS(status) && got != file_size)
                status = STATUS_END_OF_FILE;
            if (!NT_SUCCESS(status))
                ExFreePool(*data);
        }
        *size = (ULONG)file_size;
    }
    if (NT_SUCCESS(status))
        *kept = file;
    else
        ObDereferenceObject(file);
    return status;
}

#define MM_PFN_HVCI_EXEC_ 0x40u
#define IMAGE_RUN_PAGES 512u

static void unlock_hvci_run(ULONG64 run_pfn, SIZE_T run_count)
{
  if (!run_count)
    return;
  VslProtectPhysicalPages(run_pfn, run_count,
                          MIME_HV_VTL_PERM_READ | MIME_HV_VTL_PERM_WRITE);
  for (SIZE_T k = 0; k < run_count; k++) {
    ULONG64 pa = (run_pfn + k) << PAGE_SHIFT;
    PMMPFN entry = MiGetPfn(pa);
    if (entry)
      entry->Flags &= ~MM_PFN_HVCI_EXEC_;
    memset(HalPhysmap(pa), 0, PAGE_SIZE);
  }
}

static NTSTATUS lock_hvci_run(ULONG64 run_pfn, SIZE_T run_count)
{
  if (!run_count)
    return STATUS_SUCCESS;
  NTSTATUS status = VslProtectPhysicalPages(
    run_pfn, run_count, MIME_HV_VTL_PERM_READ | MIME_HV_VTL_PERM_KERNEL_EXEC);
  if (!NT_SUCCESS(status))
    return status;
  for (SIZE_T k = 0; k < run_count; k++) {
    PMMPFN entry = MiGetPfn((run_pfn + k) << PAGE_SHIFT);
    if (entry)
      entry->Flags |= MM_PFN_HVCI_EXEC_;
  }
  return STATUS_SUCCESS;
}

static NTSTATUS lock_exec_pages(PUCHAR base, ULONG first_page, ULONG last_page)
{
  ULONG64 run_pfn = 0;
  SIZE_T run_count = 0;
  for (ULONG pg = first_page; pg < last_page; pg++) {
    ULONG_PTR va = (ULONG_PTR)base + (ULONG_PTR)pg * PAGE_SIZE;
    ULONG64 pte = MiReadPte(MiKernelRoot(), va);
    if (!(pte & MM_PTE_VALID))
      continue;
    ULONG64 pa = pte & MM_PTE_ADDR_MASK;
    ULONG64 pfn = pa >> PAGE_SHIFT;
    PMMPFN entry = MiGetPfn(pa);
    if (entry && (entry->Flags & MM_PFN_HVCI_EXEC_))
      continue;
    if (run_count && pfn == run_pfn + run_count) {
      run_count++;
    }
    else {
      NTSTATUS status = lock_hvci_run(run_pfn, run_count);
      if (!NT_SUCCESS(status))
        return status;
      run_pfn = pfn;
      run_count = 1;
    }
  }
  return lock_hvci_run(run_pfn, run_count);
}

/*
 * backs an image with zeroed pages. they come in physical runs, as the host
 * protects the code of an image one run at a time.
 */
static BOOLEAN map_image_pages(PUCHAR base, SIZE_T pages)
{
  SIZE_T run = IMAGE_RUN_PAGES;

  for (SIZE_T at = 0; at < pages;) {
    while (run > pages - at)
      run /= 2;

    ULONG64 pa = run > 1 ? MmAllocateContiguous(run) : MmAllocatePage();

    if (!pa) {
      if (run == 1)
        return FALSE;
      run /= 2;
      continue;
    }
    for (SIZE_T i = 0; i < run; i++) {
      if (MiMapPage(MiKernelRoot(), (ULONG_PTR)base + (at + i) * PAGE_SIZE,
                    pa + i * PAGE_SIZE, MM_KERNEL_RW))
        continue;
      for (; i < run; i++)
        MmFreePage(pa + i * PAGE_SIZE);
      return FALSE;
    }
    at += run;
  }

  return TRUE;
}

static void free_image_pages(PUCHAR base, SIZE_T pages)
{
  ULONG64 *root = MiKernelRoot();
  ULONG_PTR va = (ULONG_PTR)base;
  SIZE_T left = pages;
  while (left) {
    SIZE_T chunk = 512 - ((va >> PAGE_SHIFT) & 0x1FF);
    if (chunk > left)
      chunk = left;
    if (chunk > 64)
      chunk = 64;
    ULONG64 *pte = MiWalk(root, va, FALSE, 3);
    if (pte) {
      ULONG64 old[64];
      MiClearPtes(pte, va, chunk, 0, old);
      ULONG64 run_pfn = 0;
      SIZE_T run_count = 0;
      for (SIZE_T i = 0; i < chunk; i++) {
        if (!(old[i] & MM_PTE_VALID))
          continue;
        ULONG64 pa = old[i] & MM_PTE_ADDR_MASK;
        PMMPFN entry = MiGetPfn(pa);
        if (!entry || !(entry->Flags & MM_PFN_HVCI_EXEC_))
          continue;
        ULONG64 pfn = pa >> PAGE_SHIFT;
        if (run_count && pfn == run_pfn + run_count) {
          run_count++;
        }
        else {
          unlock_hvci_run(run_pfn, run_count);
          run_pfn = pfn;
          run_count = 1;
        }
      }
      unlock_hvci_run(run_pfn, run_count);
      for (SIZE_T i = 0; i < chunk; i++) {
        if (old[i] & MM_PTE_VALID)
          MmFreePage(old[i] & MM_PTE_ADDR_MASK);
      }
    }
    va += chunk << PAGE_SHIFT;
    left -= chunk;
  }
  MmFreeSystemVa(base, pages);
}

static NTSTATUS load_image(PCUNICODE_STRING path, ULONG depth, PKLDR_DATA_TABLE_ENTRY *out);

/*
 * the contracts of extensions that kernel images import, with the host the api set schema of windows 11 gives
 * each on a client. a contract the schema gives no host is not listed: its imports stay what the file binds them to.
 * a name is a contract up to its last number.
 */
static const struct {
  const char *Contract, *Host;
} g_extension_hosts[] = {
  {"ext-ms-win-accel-api-km-l1-1", "winaccel.sys"},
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

/*
 * the file an import names stands for: the host of a contract, and kd.dll for kdcom.dll, since the loader of windows
 * gives the kernel the debugger transport of the boot options under that name, kd.dll when there is no debugger.
 * nullptr for a contract without a host.
 */
static const char *import_host(const char *dll)
{
    if (!_stricmp(dll, "kdcom.dll"))
        return "kd.dll";
    if (_strnicmp(dll, "ext-ms-", 7) && _strnicmp(dll, "api-ms-", 7))
        return dll;
    SIZE_T length = strlen(dll);
    if (length > 4 && !_stricmp(dll + length - 4, ".dll"))
        length -= 4;
    while (length && dll[length - 1] != '-')
        length--;
    if (length)
        length--;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_extension_hosts); i++)
        if (strlen(g_extension_hosts[i].Contract) == length && !_strnicmp(dll, g_extension_hosts[i].Contract, length))
            return g_extension_hosts[i].Host;
    return nullptr;
}

/*
 * a genuine image that stands for this one keeps calls into its pages, so
 * those stay and only the record goes.
 */
static void discard_export_driver(PKLDR_DATA_TABLE_ENTRY m)
{
  BOOLEAN shadowed = FALSE;
  ExAcquireFastMutex(&g_modules_lock);
  for (PLIST_ENTRY l = g_backing_modules.Flink; l != &g_backing_modules;
       l = l->Flink) {
    if (l == &m->InLoadOrderLinks) {
      shadowed = TRUE;
      break;
    }
  }
  if (shadowed) {
    RemoveEntryList(&m->InLoadOrderLinks);
    InitializeListHead(&m->InLoadOrderLinks);
  }
  ExReleaseFastMutex(&g_modules_lock);
  if (!shadowed)
    MmUnloadSystemImage(m);
}

/* the module an import names: loaded already, or a file of System32\drivers or System32 that is loaded for it. */
static PKLDR_DATA_TABLE_ENTRY import_module(const char *dll, ULONG depth, NTSTATUS *status)
{
    *status = STATUS_SUCCESS;
    dll = import_host(dll);
    if (!dll) {
        *status = STATUS_DLL_NOT_FOUND;
        return nullptr;
    }
    PKLDR_DATA_TABLE_ENTRY m = module_by_name(dll);
    if (m)
        return m;
    if (depth >= MI_MAX_IMPORT_DEPTH || strlen(dll) > 60) {
        *status = STATUS_DLL_NOT_FOUND;
        return nullptr;
    }
    /* a library of the kernel is in System32, a driver in System32\drivers. */
    static const WCHAR *const places[] = {L"\\SystemRoot\\System32\\drivers\\", L"\\SystemRoot\\System32\\"};
    for (ULONG place = 0; place < RTL_NUMBER_OF(places); place++) {
        WCHAR path[128];
        wcscpy(path, places[place]);
        ULONG at = (ULONG)wcslen(path);
        for (ULONG i = 0; dll[i]; i++)
            path[at++] = (WCHAR)(UCHAR)dll[i];
        path[at] = 0;
        UNICODE_STRING name;
        RtlInitUnicodeString(&name, path);
        *status = load_image(&name, depth + 1, &m);
        if (*status != STATUS_OBJECT_NAME_NOT_FOUND && *status != STATUS_OBJECT_PATH_NOT_FOUND &&
            *status != STATUS_NO_SUCH_FILE)
            break;
    }
    BOOLEAN loaded = NT_SUCCESS(*status);
    if (*status == STATUS_IMAGE_ALREADY_LOADED)
        *status = m ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
    if (!NT_SUCCESS(*status)) {
        KiLogPrintf("driver import from %s: %08x", dll, *status);
        return nullptr;
    }
    /* an export driver gets its DllInitialize with its registry path, as windows calls it. */
    NTSTATUS(NTAPI * initialize)(PUNICODE_STRING) =
        (NTSTATUS(NTAPI *)(PUNICODE_STRING))find_export_in(m, "DllInitialize", 0, FALSE, 0);
    if (loaded && initialize) {
        /* MiFormDllRegistryPath of ntoskrnl: the services key and the name of the file without its extension. */
        WCHAR key[128] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\";
        ULONG at = (ULONG)wcslen(key);
        for (ULONG i = 0; dll[i] && dll[i] != '.' && at < RTL_NUMBER_OF(key) - 1; i++)
            key[at++] = (WCHAR)(UCHAR)dll[i];
        key[at] = 0;
        UNICODE_STRING registry;
        RtlInitUnicodeString(&registry, key);
        *status = initialize(&registry);
        if (!NT_SUCCESS(*status)) {
            KiLogPrintf("DllInitialize of %s failed: %08x", dll, *status);
            discard_export_driver(m);
            return nullptr;
        }
    }
    return m;
}

#ifdef __x86_64__
void KeCompactServiceTable(PLONG table, const UCHAR *arguments, ULONG count, ULONG_PTR image_base);

/* windows compacts the two service tables of win32k when it loads the image, the filter table first, and fails the load
 * of an image that does not export them. */
static NTSTATUS compact_service_tables(PUCHAR base)
{
    PLONG table = find_export(base, "W32pServiceTable", 0, FALSE);
    PULONG limit = find_export(base, "W32pServiceLimit", 0, FALSE);
    PUCHAR arguments = find_export(base, "W32pArgumentTable", 0, FALSE);
    PLONG filter = find_export(base, "W32pServiceTableFilter", 0, FALSE);
    PULONG filter_limit = find_export(base, "W32pServiceLimitFilter", 0, FALSE);
    PUCHAR filter_arguments = find_export(base, "W32pArgumentTableFilter", 0, FALSE);
    if (!table || !limit || !arguments || !filter || !filter_limit || !filter_arguments)
        return STATUS_PROCEDURE_NOT_FOUND;
    KeCompactServiceTable(filter, filter_arguments, *filter_limit, (ULONG_PTR)base);
    KeCompactServiceTable(table, arguments, *limit, (ULONG_PTR)base);
    return STATUS_SUCCESS;
}
#endif

static void init_security_cookie(PUCHAR base, ULONG image_size,
                                 const IMAGE_NT_HEADERS64 *nt)
{
  IMAGE_DATA_DIRECTORY dir =
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG];
  if (!dir.VirtualAddress || (ULONG64)dir.VirtualAddress + 0x60 > image_size)
    return;
  ULONG lc_size = 0;
  memcpy(&lc_size, base + dir.VirtualAddress, sizeof(lc_size));
  if (lc_size < 0x60)
    return;
  ULONG64 cookie_va = 0;
  memcpy(&cookie_va, base + dir.VirtualAddress + 0x58, sizeof(cookie_va));
  ULONG_PTR start = (ULONG_PTR)base;
  if (cookie_va < start || cookie_va > start + image_size - sizeof(ULONG64))
    return;
  PULONG64 slot = (PULONG64)(ULONG_PTR)cookie_va;
  if (*slot != 0 && *slot != 0x00002B992DDFA232ull)
    return;
  ULONG64 cookie = MiRandom() & 0x0000FFFFFFFFFFFFull;
  if (cookie == 0 || cookie == 0x00002B992DDFA232ull)
    cookie ^= 0x0000123456789ABCull;
  *slot = cookie;
}

static NTSTATUS load_image(PCUNICODE_STRING path, ULONG depth, PKLDR_DATA_TABLE_ENTRY *out)
{
    *out = nullptr;
    /* an image is loaded once, whatever path names it. */
    const WCHAR *leaf = path->Buffer + path->Length / sizeof(WCHAR);
    while (leaf > path->Buffer && leaf[-1] != L'\\')
        leaf--;
    UNICODE_STRING leaf_name = {(USHORT)(path->Length - (USHORT)((const UCHAR *)leaf - (const UCHAR *)path->Buffer)), 0,
                                (PWSTR)leaf};
    leaf_name.MaximumLength = leaf_name.Length;
    for (PLIST_ENTRY l = g_backing_modules.Flink; l != &g_backing_modules; l = l->Flink) {
        PKLDR_DATA_TABLE_ENTRY m = CONTAINING_RECORD(l, KLDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
        if (RtlEqualUnicodeString(&m->BaseDllName, &leaf_name, TRUE)) {
            *out = m;
            return STATUS_IMAGE_ALREADY_LOADED;
        }
    }
    BOOLEAN sysimage_present = FALSE;
    PLIST_ENTRY head = MiLoadedModuleList();
    for (PLIST_ENTRY l = head->Flink; l != head; l = l->Flink) {
        PKLDR_DATA_TABLE_ENTRY m = CONTAINING_RECORD(l, KLDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
        if (RtlEqualUnicodeString(&m->BaseDllName, &leaf_name, TRUE)) {
            if (!MiIsSystemImageRecord(m)) {
                *out = m;
                return STATUS_IMAGE_ALREADY_LOADED;
            }
            sysimage_present = TRUE;
            break;
        }
    }
    PUCHAR file;
    ULONG file_size, volume;
    ULONG64 file_id;
    PFILE_OBJECT file_object;
    NTSTATUS status = read_whole_file(path, &file, &file_size, &volume, &file_id, &file_object);
    if (!NT_SUCCESS(status))
        return status;
    const MimeRomEntry *rom_entry = file_object ? IoGetRomFile(file_object) : nullptr;
    if (sysimage_present && (!rom_entry || !rom_entry->size || !rom_entry->genuine)) {
        ExFreePool(file);
        ObDereferenceObject(file_object);
        return STATUS_IMAGE_ALREADY_LOADED;
    }
    MI_IMAGE_INFO info;
    status = MiParseImageHeaders(file, file_size, &info);
    /* like MmLoadSystemImageEx, which takes the kernel's own machine only. */
    if (NT_SUCCESS(status) && info.Machine != MIME_NATIVE_MACHINE)
        status = STATUS_INVALID_IMAGE_PROTECT;
    if (NT_SUCCESS(status) && VslIsHvciEnabled())
        status = SeCiCheckHvciCompliance(file, file_size);
    if (!NT_SUCCESS(status)) {
        ExFreePool(file);
        ObDereferenceObject(file_object);
        return status;
    }
    PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)(file + ((PIMAGE_DOS_HEADER)file)->e_lfanew);
    SIZE_T pages = BYTES_TO_PAGES(info.SizeOfImage);
    PUCHAR base = MmAllocateSystemVa(pages);
    if (!base) {
        ExFreePool(file);
        ObDereferenceObject(file_object);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!map_image_pages(base, pages)) {
        free_image_pages(base, pages);
        ExFreePool(file);
        ObDereferenceObject(file_object);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    memcpy(base, file, info.SizeOfHeaders < file_size ? info.SizeOfHeaders : file_size);
    PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nt);
    for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        ULONG vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        ULONG raw = MiImageRawSize(nt, &sec[i]);
        if ((ULONG64)sec[i].VirtualAddress + vsize > info.SizeOfImage || (ULONG64)sec[i].PointerToRawData + raw > file_size) {
            status = STATUS_INVALID_IMAGE_FORMAT;
            break;
        }
        memcpy(base + sec[i].VirtualAddress, file + sec[i].PointerToRawData, raw);
    }

    LONG64 delta = (LONG64)((ULONG_PTR)base - info.ImageBase);
    IMAGE_DATA_DIRECTORY rel = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    for (ULONG off = 0; NT_SUCCESS(status) && delta && off + 8 <= rel.Size;) {
        PIMAGE_BASE_RELOCATION block = (PIMAGE_BASE_RELOCATION)(base + rel.VirtualAddress + off);
        if (block->SizeOfBlock < 8)
            break;
        PUSHORT entries = (PUSHORT)(block + 1);
        for (ULONG i = 0; i < (block->SizeOfBlock - 8) / 2; i++) {
            if ((entries[i] >> 12) == IMAGE_REL_BASED_DIR64)
                *(PULONG64)(base + block->VirtualAddress + (entries[i] & 0xFFF)) += (ULONG64)delta;
        }
        off += block->SizeOfBlock;
    }
    /* the image's own optional header tells its new base, as the windows loader leaves it. */
    if (NT_SUCCESS(status)) {
        image_headers(base)->OptionalHeader.ImageBase = (ULONG_PTR)base;
        init_security_cookie(base, info.SizeOfImage, image_headers(base));
    }

    ULONG rom_volume;
    ULONG64 rom_id;
    BOOLEAN rom_file = file_object && MimeFsLockIdentity(file_object, &rom_volume, &rom_id) && rom_volume == ~0u;
#ifdef __x86_64__
    /* a driver that is not one of mime's rom files calls mime's code through stubs, see arch/x64/foreign.c. */
    UNICODE_STRING netio_name = RTL_CONSTANT_STRING(L"netio.sys");
    UNICODE_STRING wdfldr_name = RTL_CONSTANT_STRING(L"wdfldr.sys");
    BOOLEAN callback_bridge = RtlEqualUnicodeString(&leaf_name, &netio_name, TRUE) ||
                              RtlEqualUnicodeString(&leaf_name, &wdfldr_name, TRUE);
    BOOLEAN foreign = NT_SUCCESS(status) && (!rom_file || callback_bridge);
    if (foreign) {
        KiNoteForeignImage(base, info.SizeOfImage, rom_file);
        /* a driver of another maker walks the list from its first instruction. */
        if (!rom_file)
            MiSyncSystemImages();
    }
#endif
    UNICODE_STRING win32k_name = RTL_CONSTANT_STRING(L"win32k.sys");
    BOOLEAN is_win32k = RtlEqualUnicodeString(&leaf_name, &win32k_name, TRUE);
    IMAGE_DATA_DIRECTORY imp = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (PIMAGE_IMPORT_DESCRIPTOR d = imp.VirtualAddress ? (PIMAGE_IMPORT_DESCRIPTOR)(base + imp.VirtualAddress) : nullptr;
         NT_SUCCESS(status) && d && d->Name; d++) {
        const char *dll = (const char *)base + d->Name;
        if (is_win32k && !_strnicmp(dll, "ext-ms-win-core-win32k-", 23))
          continue;
        PKLDR_DATA_TABLE_ENTRY from = import_module(dll, depth, &status);
        if (!from)
            break;
        PIMAGE_THUNK_DATA64 names = (PIMAGE_THUNK_DATA64)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        PIMAGE_THUNK_DATA64 iat = (PIMAGE_THUNK_DATA64)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, iat++) {
            PVOID target;
            const char *name = "#";
            if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal)) {
                target = find_export_in(from, nullptr, (USHORT)IMAGE_ORDINAL64(names->u1.Ordinal), TRUE, 0);
                if (!target)
                    KiLogPrintf("unresolved driver import %s!#%u", dll, (ULONG)IMAGE_ORDINAL64(names->u1.Ordinal));
            } else {
                PIMAGE_IMPORT_BY_NAME by_name = (PIMAGE_IMPORT_BY_NAME)(base + names->u1.AddressOfData);
                target = find_export_in(from, by_name->Name, 0, FALSE, 0);
                name = by_name->Name;
                if (!target)
                    KiLogPrintf("unresolved driver import %s!%s", dll, by_name->Name);
            }
            if (!target) {
                status = STATUS_ENTRYPOINT_NOT_FOUND;
                break;
            }
#ifdef __x86_64__
            if (foreign) {
              PVOID gen = (!rom_file && name && name[0] != '#')
                            ? MiResolveGenuineExport(from, name, target)
                            : nullptr;
              target = gen ? gen : KiForeignImport(target, name);
            }
#endif
            iat->u1.Function = (ULONG64)target;
        }
    }
#ifdef __x86_64__
    /* before the sections take their protection and long before the entry runs. */
    if (NT_SUCCESS(status) && is_win32k)
        status = compact_service_tables(base);
#endif

  BOOLEAN shadowed = FALSE;
  if (NT_SUCCESS(status)) {
    BOOLEAN hvci = VslIsHvciEnabled();
    for (SIZE_T i = 0; i < BYTES_TO_PAGES(info.SizeOfHeaders); i++) {
      ULONG_PTR va = (ULONG_PTR)base + i * PAGE_SIZE;
      ULONG64 pte = MiReadPte(MiKernelRoot(), va);
      MiMapPage(MiKernelRoot(), va, pte & MM_PTE_ADDR_MASK, MM_KERNEL_RO);
    }
    USHORT nsec = nt->FileHeader.NumberOfSections;
    for (USHORT i = 0; NT_SUCCESS(status) && i < nsec; i++) {
      ULONG vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize
                                            : sec[i].SizeOfRawData;
      BOOLEAN exec = (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
      BOOLEAN writable = (sec[i].Characteristics & IMAGE_SCN_MEM_WRITE) != 0;
      BOOLEAN discard =
        (sec[i].Characteristics & IMAGE_SCN_MEM_DISCARDABLE) != 0;
      ULONG64 attrs;
      if (exec)
        attrs = (writable && (!hvci || discard)) ? MM_KERNEL_RWX : MM_KERNEL_RX;
      else
        attrs = writable ? MM_KERNEL_RW : MM_KERNEL_RO;
      ULONG first = sec[i].VirtualAddress >> PAGE_SHIFT;
      ULONG last = (ULONG)((sec[i].VirtualAddress + vsize + PAGE_SIZE - 1) >>
                           PAGE_SHIFT);
      if (last > pages)
        last = (ULONG)pages;
      for (ULONG pg = first; pg < last; pg++) {
        ULONG_PTR va = (ULONG_PTR)base + (ULONG_PTR)pg * PAGE_SIZE;
        ULONG64 pte = MiReadPte(MiKernelRoot(), va);
        MiMapPage(MiKernelRoot(), va, pte & MM_PTE_ADDR_MASK, attrs);
      }
      if (hvci && exec && !discard && last > first)
        status = lock_exec_pages(base, first, last);
    }
    KiFlushInstructionCache();
    if (NT_SUCCESS(status)) {
      ULONG row_flags = 0;
      USHORT row_count = 0;
      if (rom_file && rom_entry && rom_entry->genuine &&
          MiEnsureSystemImage(&leaf_name, &row_flags, &row_count)) {
        shadowed = TRUE;
        *out = add_backing_module(base, info.SizeOfImage, base + info.EntryPoint,
                                  path, row_flags, row_count);
      }
      else {
        *out = add_module(base, info.SizeOfImage, base + info.EntryPoint, path);
      }
      if (!*out) {
        status = STATUS_INSUFFICIENT_RESOURCES;
      }
      else if (rom_file) {
        (*out)->SignatureInfo = 0x001Cu;
      }
      else {
        UCHAR lvl = SeGetFileSigningLevel(file_object);
        if (lvl)
          (*out)->SignatureInfo = (USHORT)((1u << 4) | (lvl & 0xFu));
      }
      if (NT_SUCCESS(status) && shadowed)
        MiRegisterBackingImage(*out);
    }
  }
    if (NT_SUCCESS(status)) {
        if (volume != ~0u)
            pin_file(*out, volume, file_id);
        if (!shadowed)
            PspNotifyImage(path, nullptr, base, info.SizeOfImage, file_object);
    }
    else {
#ifdef __x86_64__
        if (foreign)
            KiForgetForeignImage(base, info.SizeOfImage);
#endif
        free_image_pages(base, pages);
    }
    ExFreePool(file);
    ObDereferenceObject(file_object);
    return status;
}

NTSTATUS MmLoadSystemImage(PCUNICODE_STRING path, PKLDR_DATA_TABLE_ENTRY *out)
{
    return load_image(path, 0, out);
}

/* an export driver of System32\drivers by its file name, loaded as for a driver that imports from it. */
NTSTATUS MmLoadExportDriver(const char *name)
{
    NTSTATUS status;
    import_module(name, 0, &status);
    return status;
}

/*
 * the sections of the kernel that are marked to be discarded go once the system has started, the fixups, the
 * resources and the guard table among them: MiFreeDriverInitialization of ntoskrnl frees them for every image
 * its loader brought, and a driver that reads one there faults.
 */
void MiFreeKernelInitialization(void)
{
  PUCHAR base = g_backing_kernel->DllBase;
  PIMAGE_NT_HEADERS64 nt = image_headers(base);
  PIMAGE_SECTION_HEADER section = IMAGE_FIRST_SECTION(nt);
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    if (!(section[i].Characteristics & IMAGE_SCN_MEM_DISCARDABLE))
      continue;
    ULONG_PTR va = (ULONG_PTR)base + section[i].VirtualAddress;
    ULONG_PTR end = (ULONG_PTR)base +
                    ROUND_TO_PAGES(section[i].VirtualAddress +
                                   section[i].Misc.VirtualSize);
    ULONG64 run_pfn = 0;
    SIZE_T run_count = 0;
    for (; va < end; va += PAGE_SIZE) {
      ULONG64 pte = MiReadPte(MiKernelRoot(), va);
      if (!(pte & MM_PTE_VALID))
        continue;
      ULONG64 pa = pte & MM_PTE_ADDR_MASK;
      MiUnmapPage(MiKernelRoot(), va, 0);
      PMMPFN entry = MiGetPfn(pa);
      if (entry && (entry->Flags & MM_PFN_HVCI_EXEC_)) {
        ULONG64 pfn = pa >> PAGE_SHIFT;
        if (run_count && pfn == run_pfn + run_count) {
          run_count++;
        }
        else {
          unlock_hvci_run(run_pfn, run_count);
          run_pfn = pfn;
          run_count = 1;
        }
      }
    }
    unlock_hvci_run(run_pfn, run_count);
  }
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    if (memcmp(section[i].Name, "CFGRO\0\0\0", 8) != 0)
      continue;
    ULONG vsize = section[i].Misc.VirtualSize ? section[i].Misc.VirtualSize
                                              : section[i].SizeOfRawData;
    ULONG_PTR va = (ULONG_PTR)base + section[i].VirtualAddress;
    ULONG_PTR end = (ULONG_PTR)base +
                    ROUND_TO_PAGES(section[i].VirtualAddress + vsize);
    for (; va < end; va += PAGE_SIZE) {
      ULONG64 pte = MiReadPte(MiKernelRoot(), va);
      if (!(pte & MM_PTE_VALID))
        continue;
      MiMapPage(MiKernelRoot(), va, pte & MM_PTE_ADDR_MASK, MM_KERNEL_RO);
    }
  }
  if (VslIsHvciEnabled()) {
    SIZE_T kpages = BYTES_TO_PAGES(g_backing_kernel->SizeOfImage);
    for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
      ULONG ch = section[i].Characteristics;
      if (!(ch & IMAGE_SCN_MEM_EXECUTE) ||
          (ch & (IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_DISCARDABLE)))
        continue;
      ULONG vsize = section[i].Misc.VirtualSize ? section[i].Misc.VirtualSize
                                                : section[i].SizeOfRawData;
      ULONG first = section[i].VirtualAddress >> PAGE_SHIFT;
      ULONG last = (ULONG)((section[i].VirtualAddress + vsize +
                            PAGE_SIZE - 1) >> PAGE_SHIFT);
      if (last > kpages)
        last = (ULONG)kpages;
      if (last > first)
        lock_exec_pages(base, first, last);
    }
  }
}

/* an image mime loaded, by its file name. */
PKLDR_DATA_TABLE_ENTRY MiFindLoadedImage(const char *name)
{
    return module_by_name(name);
}

/* whether mime has a file of its own, in the rom, at this place of System32. */
static BOOLEAN own_file(PCWSTR directory, const char *name)
{
    WCHAR path[160];
    wcscpy(path, directory);
    ULONG at = (ULONG)wcslen(path);
    for (ULONG i = 0; name[i] && at < RTL_NUMBER_OF(path) - 1; i++)
        path[at++] = (WCHAR)(UCHAR)name[i];
    const MimeRomEntry *rom = HalRomFind(path, at);
    return rom && rom->size != 0;
}

/*
 * the imports of the kernel itself. the loader of windows loads the images the kernel imports from and writes their
 * addresses into its table before the kernel runs. here the images of mime are loaded once files can be read, and
 * the table, which is read only, is written through the map of physical memory. an import whose image or routine
 * mime does not have stays as the file has it: the name, or the routine of the kernel that stands for an extension
 * that is not there.
 */
void MiBindKernelImports(void)
{
    PUCHAR base = g_backing_kernel->DllBase;
    IMAGE_DATA_DIRECTORY imports = image_headers(base)->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imports.VirtualAddress)
        return;
    for (PIMAGE_IMPORT_DESCRIPTOR d = (PIMAGE_IMPORT_DESCRIPTOR)(base + imports.VirtualAddress); d->Name; d++) {
        const char *host = import_host((const char *)base + d->Name);
        if (!host)
            continue;
        PKLDR_DATA_TABLE_ENTRY from = module_by_name(host);
        NTSTATUS status;
        if (!from && _stricmp(host, "win32k.sys") != 0 &&
            (own_file(L"\\Windows\\System32\\drivers\\", host) ||
             own_file(L"\\Windows\\System32\\", host)))
          from = import_module(host, 0, &status);
        if (!from)
            continue;
        PIMAGE_THUNK_DATA64 names = (PIMAGE_THUNK_DATA64)(base + d->OriginalFirstThunk);
        PIMAGE_THUNK_DATA64 table = (PIMAGE_THUNK_DATA64)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, table++) {
            if (IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal))
                continue;
            PIMAGE_IMPORT_BY_NAME by_name = (PIMAGE_IMPORT_BY_NAME)(base + names->u1.AddressOfData);
            PVOID target = find_export_in(from, by_name->Name, 0, FALSE, 0);
            if (target)
                *(PULONG64)HalPhysmap(HalPhysicalOf(table)) = (ULONG64)target;
        }
    }
}

/* the image's pages go, the record leaves the list and stays for readers that may still hold it. */
void MmUnloadSystemImage(PKLDR_DATA_TABLE_ENTRY m)
{
    if (!m || m == g_kernel_module || m == g_backing_kernel || MiIsSystemImageRecord(m))
        return;
    ExAcquireFastMutex(&g_modules_lock);
    RemoveEntryList(&m->InLoadOrderLinks);
    InitializeListHead(&m->InLoadOrderLinks);
    MiForgetLoadedModule(m);
    MiRememberUnloadedDriver(&m->BaseDllName, m->DllBase, m->SizeOfImage);
    ExReleaseFastMutex(&g_modules_lock);
    unpin_file(m);
#ifdef __x86_64__
    KiForgetForeignImage(m->DllBase, m->SizeOfImage);
#endif
    free_image_pages(m->DllBase, BYTES_TO_PAGES(m->SizeOfImage));
    m->DllBase = nullptr;
    m->SizeOfImage = 0;
}

/* reads an export of an image section from its prototype pages through the physmap. */
static PVOID section_export(PSECTION s, const char *name)
{
#define AT(rva) ((PUCHAR)HalPhysmap(MiSectionPage(s, (rva) >> PAGE_SHIFT)) + ((rva) & (PAGE_SIZE - 1)))
    PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)AT(0);
    PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)AT((ULONG)dos->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC
                                   ? ((PIMAGE_NT_HEADERS32)nt)->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT]
                                   : nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress)
        return nullptr;
    IMAGE_EXPORT_DIRECTORY exp;
    memcpy(&exp, AT(dir.VirtualAddress), sizeof(exp));
    for (ULONG i = 0; i < exp.NumberOfNames; i++) {
        ULONG name_rva;
        memcpy(&name_rva, AT(exp.AddressOfNames + i * 4), 4);
        /* names do not cross pages in practice; compare byte by byte to be safe. */
        ULONG k = 0;
        for (;; k++) {
            char c = (char)*AT(name_rva + k);
            if (c != name[k])
                break;
            if (!c)
                break;
        }
        if (name[k] == 0 && *AT(name_rva + k) == 0) {
            USHORT ordinal;
            ULONG func;
            memcpy(&ordinal, AT(exp.AddressOfNameOrdinals + i * 2), 2);
            memcpy(&func, AT(exp.AddressOfFunctions + ordinal * 4), 4);
            return (PVOID)(s->BasedAddress + func);
        }
    }
    return nullptr;
#undef AT
}

/*
 * ntdll keeps three tables side by side for RtlRetrieveNtUserPfn, which csrss hands to win32k on windows: the ansi
 * and the unicode window procedures, 24 each, then 18 workers. no export names them. they hold the addresses of a
 * run of stubs 16 bytes apart of which NtdllDefWindowProc_A is exported: the ansi table starts with the stub 0x80
 * before it, then itself, then the stub 0x40 before it.
 */
NTSTATUS NTAPI PsQueryNtUserPfn(ULONG64 *procedures)
{
    static ULONG64 found[MIME_NTUSER_PFN_COUNT];
    static BOOLEAN done;
    PSECTION s = PspNativeSystemDll.Section;
    if (!done && s) {
#define AT(rva) ((PUCHAR)HalPhysmap(MiSectionPage(s, (rva) >> PAGE_SHIFT)) + ((rva) & (PAGE_SIZE - 1)))
        ULONG64 def = (ULONG64)section_export(s, "NtdllDefWindowProc_A");
        ULONG size = ((PIMAGE_NT_HEADERS64)AT((ULONG)((PIMAGE_DOS_HEADER)AT(0))->e_lfanew))->OptionalHeader.SizeOfImage;
        ULONG last = size - MIME_NTUSER_PFN_COUNT * 8;
        for (ULONG rva = PAGE_SIZE; def && rva < last && !done; rva += 8) {
            if (!MiSectionPage(s, rva >> PAGE_SHIFT)) {
                rva |= PAGE_SIZE - 8;
                continue;
            }
            ULONG64 q[3];
            for (ULONG k = 0; k < 3; k++)
                q[k] = MiSectionPage(s, (rva + k * 8) >> PAGE_SHIFT) ? *(PULONG64)AT(rva + k * 8) : 0;
            /* the pages may hold the addresses of another base, which differs by whole 64 KB. */
            if (q[1] - q[0] != 0x80 || q[2] - q[0] != 0x40 || ((q[1] ^ def) & 0xffff))
                continue;
            for (ULONG k = 0; k < MIME_NTUSER_PFN_COUNT; k++)
                found[k] = *(PULONG64)AT(rva + k * 8) - q[1] + def;
            done = TRUE;
        }
#undef AT
    }
    if (!done)
        return STATUS_ENTRYPOINT_NOT_FOUND;
    memcpy(procedures, found, sizeof(found));
    return STATUS_SUCCESS;
}

/* the offset of an export of the 32-bit ntdll from its base, or 0. */
ULONG PspWow64NtdllExport(const char *name)
{
    PUCHAR at = PspWow64NtdllSection ? section_export(PspWow64NtdllSection, name) : nullptr;
    return at ? (ULONG)(at - (PUCHAR)PspWow64NtdllSection->BasedAddress) : 0;
}

PSP_SYSTEM_DLL PspNativeSystemDll;
PSP_SYSTEM_DLL PspX86SystemDll;
/* the 32-bit ntdll of wow64 programs, mapped by the kernel at their birth so that its stubs can be patched before they run. */
PSECTION PspWow64NtdllSection;
/* the x64 ntdll of x64 programs on arm64, mapped at their birth for the same reason. */
PSECTION PspX64NtdllSection;

static PSECTION guest_ntdll_section(PCWSTR name)
{
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, name);
    PFILE_OBJECT file;
    PSECTION section = nullptr;
    if (NT_SUCCESS(IopOpenFileObject(&path, FILE_READ_DATA | FILE_EXECUTE | SYNCHRONIZE, FILE_NON_DIRECTORY_FILE, &file))) {
        if (!NT_SUCCESS(MiCreateImageSection(file, &section)))
            section = nullptr;
        ObDereferenceObject(file);
    }
    return section;
}

/* creates a system dll's image section once; every process maps it at the base the section has. */
static NTSTATUS load_system_dll(PCWSTR path_string, PPSP_SYSTEM_DLL dll)
{
    UNICODE_STRING path;
    RtlInitUnicodeString(&path, path_string);
    PFILE_OBJECT file;
    NTSTATUS status = IopOpenFileObject(&path, FILE_READ_DATA | FILE_EXECUTE | SYNCHRONIZE, FILE_NON_DIRECTORY_FILE, &file);
    if (!NT_SUCCESS(status)) {
        KiLogPrintf("cannot open %wZ: %08x", &path, status);
        return status;
    }
    status = MiCreateImageSection(file, &dll->Section);
    ObDereferenceObject(file);
    if (!NT_SUCCESS(status)) {
        KiLogPrintf("invalid %wZ: %08x", &path, status);
        return status;
    }
    dll->Base = (PVOID)dll->Section->BasedAddress;
    dll->LdrInitializeThunk = section_export(dll->Section, "LdrInitializeThunk");
    dll->RtlUserThreadStart = section_export(dll->Section, "RtlUserThreadStart");
    dll->KiUserExceptionDispatcher = section_export(dll->Section, "KiUserExceptionDispatcher");
    dll->KiUserApcDispatcher = section_export(dll->Section, "KiUserApcDispatcher");
    dll->KiUserCallbackDispatcher = section_export(dll->Section, "KiUserCallbackDispatcher");
    if (!dll->LdrInitializeThunk || !dll->RtlUserThreadStart || !dll->KiUserCallbackDispatcher)
        return STATUS_ENTRYPOINT_NOT_FOUND;
    return STATUS_SUCCESS;
}

NTSTATUS PspInitializeSystemDll(void)
{
    NTSTATUS status = load_system_dll(L"\\SystemRoot\\System32\\ntdll.dll", &PspNativeSystemDll);
    if (!NT_SUCCESS(status))
        return status;
    /* x86 and x64 programs run on arm64 only when the translator is present; x64 runs x86 through wow64. */
    if (MIME_NATIVE_MACHINE != IMAGE_FILE_MACHINE_AMD64 &&
        !NT_SUCCESS(load_system_dll(L"\\SystemRoot\\System32\\xta64.dll", &PspX86SystemDll)))
        memset(&PspX86SystemDll, 0, sizeof(PspX86SystemDll));
    if (MIME_NATIVE_MACHINE == IMAGE_FILE_MACHINE_AMD64 || PspX86SystemDll.Section)
        PspWow64NtdllSection = guest_ntdll_section(L"\\SystemRoot\\SysWOW64\\ntdll.dll");
    if (MIME_NATIVE_MACHINE != IMAGE_FILE_MACHINE_AMD64 && PspX86SystemDll.Section)
        PspX64NtdllSection = guest_ntdll_section(L"\\SystemRoot\\SysX64\\ntdll.dll");
    return STATUS_SUCCESS;
}

/*
 * PS_SYSTEM_DLL_INIT_BLOCK, the export LdrSystemDllInitBlock of ntdll that the kernel fills in each process, read from
 * PspPrepareSystemDllInitBlock of ntoskrnl and measured on windows 11. the 32-bit ntdll of a wow64 process has a
 * block of the same layout.
 */
typedef struct {
    ULONG Size;
    ULONG64 SystemDllWowRelocation;
    ULONG64 SystemDllNativeRelocation;
    ULONG64 Wow64SharedInformation[16];
    ULONG RngData;
    ULONG Flags;
    ULONG64 MitigationOptionsMap[3];
    ULONG64 CfgBitMap;
    ULONG64 CfgBitMapSize;
    ULONG64 Wow64CfgBitMap;
    ULONG64 Wow64CfgBitMapSize;
    ULONG64 MitigationAuditOptionsMap[3];
    ULONG64 ScpCfgFunctions[7];
} PS_SYSTEM_DLL_INIT_BLOCK;
MIME_STATIC_ASSERT(sizeof(PS_SYSTEM_DLL_INIT_BLOCK) == 0x128, "the init block of 26300");
MIME_STATIC_ASSERT(offsetof(PS_SYSTEM_DLL_INIT_BLOCK, RngData) == 0x98, "the init block of 26300");
MIME_STATIC_ASSERT(offsetof(PS_SYSTEM_DLL_INIT_BLOCK, CfgBitMap) == 0xB8, "the init block of 26300");

/*
 * PsWowX86SharedInformation: where the 32-bit ntdll keeps what wow64.dll and the kernel call in it. the same in every
 * process, since that ntdll has one base.
 */
static void wow64_shared_information(ULONG64 info[16])
{
    static const char *const names[] = {
        "LdrInitializeThunk", "KiUserExceptionDispatcher", "KiUserApcDispatcher", "KiUserCallbackDispatcher",
        "RtlUserThreadStart", "RtlpQueryProcessDebugInformationRemote", nullptr, "LdrSystemDllInitBlock",
        "RtlpFreezeTimeBias",
    };
    memset(info, 0, 16 * sizeof(ULONG64));
    if (!PspWow64NtdllSection)
        return;
    ULONG64 base = PspWow64NtdllSection->BasedAddress;
    for (ULONG i = 0; i < RTL_NUMBER_OF(names); i++) {
        ULONG offset = names[i] ? PspWow64NtdllExport(names[i]) : 0;
        info[i] = names[i] ? (offset ? base + offset : 0) : base;
    }
}

#define STATUS_REVISION_MISMATCH ((NTSTATUS)0xC0000059L)

static NTSTATUS write_init_block(PVOID at, const PS_SYSTEM_DLL_INIT_BLOCK *block)
{
    ULONG size = 0;
    NTSTATUS status = KiCopyFromUser(&size, at, sizeof(size));
    if (!NT_SUCCESS(status))
        return status;
    if (size != sizeof(*block))
        return STATUS_REVISION_MISMATCH;
    return KiCopyToUser(at, block, sizeof(*block));
}

/*
 * like PspPrepareSystemDllInitBlock, in the address space of a new process with its system dlls mapped: the block of
 * the native ntdll, then that of the 32-bit one of a wow64 process. the control flow guard bitmaps and the secure call
 * functions stay zero, there are none here.
 */
NTSTATUS PspPrepareSystemDllInitBlocks(PEPROCESS process, PVOID ntdll32)
{
    if (MIME_NATIVE_MACHINE != IMAGE_FILE_MACHINE_AMD64)
        return STATUS_SUCCESS;
    PS_SYSTEM_DLL_INIT_BLOCK block = {};
    block.Size = sizeof(block);
    PSECTION native = PspNativeSystemDll.Section;
    block.SystemDllNativeRelocation = native->BasedAddress - native->Image.ImageBase;
    if (PspWow64NtdllSection)
        block.SystemDllWowRelocation = PspWow64NtdllSection->BasedAddress - PspWow64NtdllSection->Image.ImageBase;
    wow64_shared_information(block.Wow64SharedInformation);
    memcpy(block.MitigationOptionsMap, process->MitigationMap, sizeof(block.MitigationOptionsMap));
    block.RngData = (ULONG)MiRandom();
    PVOID at = section_export(native, "LdrSystemDllInitBlock");
    NTSTATUS status = at ? write_init_block(at, &block) : STATUS_ENTRYPOINT_NOT_FOUND;
    if (!NT_SUCCESS(status) || !ntdll32 || !PspIsWow64Process(process))
        return status;
    block.RngData = (ULONG)MiRandom();
    ULONG offset = PspWow64NtdllExport("LdrSystemDllInitBlock");
    return offset ? write_init_block((PUCHAR)ntdll32 + offset, &block) : STATUS_ENTRYPOINT_NOT_FOUND;
}

/* the system dll this machine's programs run on, or NULL. */
PPSP_SYSTEM_DLL PspSystemDllForMachine(USHORT machine)
{
    if (machine == MIME_NATIVE_MACHINE)
        return &PspNativeSystemDll;
    /* wow64: the 64-bit ntdll loads wow64.dll, which runs the 32-bit program. */
    if (MIME_NATIVE_MACHINE == IMAGE_FILE_MACHINE_AMD64 && machine == IMAGE_FILE_MACHINE_I386)
        return &PspNativeSystemDll;
    switch (machine) {
    case IMAGE_FILE_MACHINE_I386:
    case IMAGE_FILE_MACHINE_AMD64:
        return PspX86SystemDll.Section ? &PspX86SystemDll : nullptr;
    default:
        return nullptr;
    }
}
