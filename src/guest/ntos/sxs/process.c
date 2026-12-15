/*
 * the activation context a process starts with. on windows the program that starts another sends csrss the manifest
 * of the new one, sxs.dll there generates the data, and csrss maps it read-only in the new process and writes its
 * address in the peb before the first thread runs. mime has no csrss: the kernel generates the data when it makes
 * the process, from resource 1 of the image or the manifest beside it.
 */
#include "../ntos.h"
#include <mime/ntactctx.h>
#include "sxsk.h"

#define SXS_TAG KI_TAG('S', 'x', 's', 'K')
#define SXS_LIVE_FILES 8
#define SXS_FILE_MAXIMUM (64u * 1024 * 1024)
#define PEB32_ACTIVATION_CONTEXT_DATA 0x1F8

static FAST_MUTEX g_lock;
/* of the generation under way, which the lock makes the only one. */
static USHORT g_machine;
static PVOID g_root;
static SIZE_T g_root_size;
static NTSTATUS g_root_status;
static struct {
    const void *Data;
    SIZE_T Size;
} g_files[SXS_LIVE_FILES];

void PspSxsInitialize(void)
{
    ExInitializeFastMutex(&g_lock);
}

PVOID SxsKAlloc(SIZE_T size, ULONG flags)
{
    PVOID p = ExAllocatePool2(POOL_FLAG_NON_PAGED, size ? size : 1, SXS_TAG);
    if (p)
        memset(p, 0, size);
    return p;
}

void SxsKFree(PVOID p)
{
    if (!p)
        return;
    for (ULONG i = 0; i < SXS_LIVE_FILES; i++)
        if (g_files[i].Data == p)
            g_files[i].Data = nullptr;
    ExFreePool(p);
}

SIZE_T SxsKFileSize(const void *data)
{
    for (ULONG i = 0; i < SXS_LIVE_FILES; i++)
        if (g_files[i].Data == data)
            return g_files[i].Size;
    return 0;
}

NTSTATUS SxsKReadFile(PCWSTR path, PVOID *data, SIZE_T *size)
{
    *data = nullptr;
    *size = 0;
    static const WCHAR prefix[] = L"\\??\\";
    SIZE_T chars = wcslen(path), lead = path[0] == '\\' ? 0 : RTL_NUMBER_OF(prefix) - 1;
    if ((chars + lead + 1) * sizeof(WCHAR) > 0xFFFE)
        return STATUS_OBJECT_PATH_SYNTAX_BAD;
    PWSTR name = SxsKAlloc((chars + lead + 1) * sizeof(WCHAR), 0);
    if (!name)
        return STATUS_NO_MEMORY;
    memcpy(name, prefix, lead * sizeof(WCHAR));
    memcpy(name + lead, path, chars * sizeof(WCHAR));
    UNICODE_STRING nt = {(USHORT)((chars + lead) * sizeof(WCHAR)), (USHORT)((chars + lead + 1) * sizeof(WCHAR)), name};
    PFILE_OBJECT file;
    NTSTATUS status = IopOpenFileObject(&nt, FILE_READ_DATA | SYNCHRONIZE, FILE_NON_DIRECTORY_FILE, &file);
    SxsKFree(name);
    if (!NT_SUCCESS(status))
        return status;
    ULONG64 length = 0;
    status = IoQueryFileSize(file, &length);
    if (NT_SUCCESS(status) && (!length || length > SXS_FILE_MAXIMUM))
        status = STATUS_SXS_CANT_GEN_ACTCTX;
    ULONG slot = 0;
    while (slot < SXS_LIVE_FILES && g_files[slot].Data)
        slot++;
    if (NT_SUCCESS(status) && slot == SXS_LIVE_FILES)
        status = STATUS_INSUFFICIENT_RESOURCES;
    PVOID bytes = NT_SUCCESS(status) ? SxsKAlloc(length, 0) : nullptr;
    if (NT_SUCCESS(status) && !bytes)
        status = STATUS_NO_MEMORY;
    if (NT_SUCCESS(status)) {
        ULONG got = 0;
        status = IoReadFileObject(file, bytes, (ULONG)length, 0, &got);
        if (NT_SUCCESS(status) && got != length)
            status = STATUS_END_OF_FILE;
    }
    ObDereferenceObject(file);
    if (!NT_SUCCESS(status)) {
        if (bytes)
            ExFreePool(bytes);
        return status;
    }
    g_files[slot].Data = bytes;
    g_files[slot].Size = length;
    *data = bytes;
    *size = length;
    return STATUS_SUCCESS;
}

/* the manifest of a new process is resource 1 of its image and no other. */
NTSTATUS SxsKRootResource(ULONG_PTR name, const void **data, SIZE_T *size)
{
    if (name != 1)
        return STATUS_RESOURCE_NAME_NOT_FOUND;
    *data = g_root;
    *size = g_root_size;
    return g_root_status;
}

PCWSTR SxsKSystemDirectory(void)
{
    return g_machine == IMAGE_FILE_MACHINE_I386 ? L"C:\\Windows\\SysWOW64\\" : L"C:\\Windows\\System32\\";
}

PCWSTR SxsKProcessArch(void)
{
    return g_machine == IMAGE_FILE_MACHINE_I386 ? L"x86" : g_machine == IMAGE_FILE_MACHINE_ARM64 ? L"arm64" : L"amd64";
}

static WCHAR ascii_lower(WCHAR c)
{
  return c >= 'A' && c <= 'Z' ? (WCHAR)(c + 32) : c;
}

static BOOLEAN match_ascii_wide(const char *a, ULONG alen,
  PCWSTR w, ULONG wlen)
{
  if (alen != wlen)
    return FALSE;

  for (ULONG i = 0; i < alen; i++) {
    if (ascii_lower((WCHAR)(UCHAR)a[i]) != ascii_lower(w[i]))
      return FALSE;
  }

  return TRUE;
}

static BOOLEAN parse_ascii_version(const char *s, ULONG len, USHORT out[4])
{
  ULONG part = 0;
  ULONG val = 0;
  BOOLEAN digits = FALSE;

  for (ULONG i = 0; i <= len; i++) {
    if (i < len && s[i] >= '0' && s[i] <= '9') {
      val = val * 10 + (ULONG)(s[i] - '0');
      if (val > 0xFFFF)
        return FALSE;
      digits = TRUE;
    }
    else if ((i == len || s[i] == '.') && digits && part < 4) {
      out[part++] = (USHORT)val;
      val = 0;
      digits = FALSE;
    }
    else {
      return FALSE;
    }
  }

  return part == 4;
}

static BOOLEAN version_greater(const USHORT a[4], const USHORT b[4])
{
  for (ULONG i = 0; i < 4; i++) {
    if (a[i] != b[i])
      return a[i] > b[i];
  }

  return FALSE;
}

BOOLEAN SxsKFindWinSxS(PCWSTR name, PCWSTR token, USHORT major, PCWSTR file,
  PWSTR folder, ULONG folder_chars, USHORT version[4])
{
  if (!name || !token || !file || !folder || !folder_chars)
    return FALSE;

  static const WCHAR prefix[] = L"\\Windows\\WinSxS\\";
  ULONG prefix_len = RTL_NUMBER_OF(prefix) - 1;
  PCWSTR arch = SxsKProcessArch();
  ULONG arch_len = (ULONG)wcslen(arch);
  ULONG name_len = (ULONG)wcslen(name);
  ULONG token_len = (ULONG)wcslen(token);
  ULONG file_len = (ULONG)wcslen(file);
  ULONG head_len = arch_len + 1 + name_len + 1 + token_len + 1;

  const char *best_dir = nullptr;
  ULONG best_len = 0;
  USHORT best_ver[4] = {};

  for (ULONG i = 0;; i++) {
    const MimeRomEntry *rom = HalRomEntry(i);
    if (!rom)
      break;
    if (!mime_rom_visible(rom, HalBootInfo->rom_hardware))
      continue;

    ULONG plen = 0;
    while (plen < sizeof(rom->path) && rom->path[plen])
      plen++;
    if (plen <= prefix_len)
      continue;
    if (!match_ascii_wide(rom->path, prefix_len, prefix, prefix_len))
      continue;

    const char *dir = rom->path + prefix_len;
    ULONG rem = plen - prefix_len;
    ULONG sep = 0;
    while (sep < rem && dir[sep] != '\\')
      sep++;
    if (!sep || sep >= rem)
      continue;

    const char *leaf = dir + sep + 1;
    ULONG leaf_len = rem - sep - 1;
    if (!match_ascii_wide(leaf, leaf_len, file, file_len))
      continue;
    if (sep <= head_len)
      continue;

    ULONG pos = 0;
    if (!match_ascii_wide(dir + pos, arch_len, arch, arch_len) ||
        dir[pos + arch_len] != '_')
      continue;
    pos += arch_len + 1;

    if (!match_ascii_wide(dir + pos, name_len, name, name_len) ||
        dir[pos + name_len] != '_')
      continue;
    pos += name_len + 1;

    if (!match_ascii_wide(dir + pos, token_len, token, token_len) ||
        dir[pos + token_len] != '_')
      continue;
    pos += token_len + 1;

    ULONG vend = pos;
    while (vend < sep && dir[vend] != '_')
      vend++;

    USHORT cand[4];
    if (!parse_ascii_version(dir + pos, vend - pos, cand))
      continue;
    if (major && cand[0] != major)
      continue;

    if (!best_dir || version_greater(cand, best_ver)) {
      best_dir = dir;
      best_len = sep;
      memcpy(best_ver, cand, sizeof(best_ver));
    }
  }

  if (!best_dir || best_len >= folder_chars)
    return FALSE;

  for (ULONG i = 0; i < best_len; i++)
    folder[i] = (WCHAR)(UCHAR)best_dir[i];
  folder[best_len] = 0;
  if (version)
    memcpy(version, best_ver, sizeof(best_ver));

  return TRUE;
}

NTSTATUS SxsKDataAlloc(PVOID *base, SIZE_T *size)
{
    *base = SxsKAlloc(*size, 0);
    return *base ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

void SxsKDataFree(PVOID base)
{
    if (base)
        ExFreePool(base);
}

NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length, PULONG returned);

NTSTATUS NTAPI SxsKOpenKey(PHANDLE key, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes)
{
    return ZwOpenKey(key, access, attributes);
}

NTSTATUS NTAPI SxsKQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length, PULONG returned)
{
    return ZwQueryValueKey(key, name, klass, info, length, returned);
}

NTSTATUS NTAPI SxsKClose(HANDLE handle)
{
    return ZwClose(handle);
}

/* resource 1 of the image the process has mapped, copied out of its address space. */
static NTSTATUS fetch_root(PEPROCESS process)
{
    PVOID base = process->SectionBaseAddress;
    ULONG size = process->ImageSection->Image.SizeOfImage;
    NTSTATUS status;
    PKPROCESS saved = KiCurrentThread()->ApcStateProcess;
    KiAttachProcess(&process->Pcb);
    if (process->ImageSection->ShadowBacking && process->Peb &&
        process->Peb->ImageBaseAddress &&
        process->Peb->ImageBaseAddress != base) {
        base = process->Peb->ImageBaseAddress;
        size = process->ImageSection->ShadowBacking->Image.SizeOfImage;
    }
    SXS_IMAGE image = {base, size, FALSE};
    KJUMP_BUFFER jb;
    if (KI_TRY_USER(jb)) {
        const void *data = nullptr;
        SIZE_T size = 0;
        status = SxsKFindManifest(&image, 1, &data, &size);
        if (NT_SUCCESS(status) && (!size || size > SXS_FILE_MAXIMUM))
            status = STATUS_SXS_CANT_GEN_ACTCTX;
        if (NT_SUCCESS(status)) {
            g_root = SxsKAlloc(size, 0);
            if (g_root) {
                memcpy(g_root, data, size);
                g_root_size = size;
            } else {
                status = STATUS_NO_MEMORY;
            }
        }
        KI_END_TRY_USER(jb);
    } else {
        status = KiFaultResult();
    }
    KiAttachProcess(saved);
    return status;
}

/* the data in a section of its own, mapped read-only in the process. */
static NTSTATUS map_data(PEPROCESS process, const void *data, PVOID *base)
{
    SIZE_T size = ((const ULONG *)data)[3];
    PVOID kernel, section;
    *base = nullptr;
    NTSTATUS status = MmCreateSharedSection(size, &kernel, &section);
    if (!NT_SUCCESS(status))
        return status;
    memcpy(kernel, data, size);
    SIZE_T view = 0;
    status = MiMapViewOfSection(section, process, base, 0, &view, PAGE_READONLY, 0);
    ObDereferenceObject(section);
    return status;
}

/* the address of the data in the peb the program reads. */
static NTSTATUS install(PEPROCESS process, const void *data)
{
    PVOID base;
    NTSTATUS status = map_data(process, data, &base);
    if (!NT_SUCCESS(status))
        return status;
    PKPROCESS saved = KiCurrentThread()->ApcStateProcess;
    KiAttachProcess(&process->Pcb);
    /* a 32-bit program reads its own peb, which wow64 fills from the 64-bit one when the process starts. */
    process->Peb->ActivationContextData = base;
    if (process->Machine == IMAGE_FILE_MACHINE_I386 && process->Wow64Peb)
        *(PULONG)((PUCHAR)process->Wow64Peb + PEB32_ACTIVATION_CONTEXT_DATA) = (ULONG)(ULONG_PTR)base;
    KiAttachProcess(saved);
    return STATUS_SUCCESS;
}

/*
 * the newest system among the supportedOS elements of the manifest and its maxversiontested, kept for the answer to
 * the create process request of basesrv: kernel32 makes the switch context of the new process from them, and with
 * none GetVersionEx says 6.2. the ids are those of SbSupportedOsList of kernel32.
 */
static void read_compatibility(PEPROCESS process, const void *data)
{
    static const struct {
        GUID Id;
        USHORT Major, Minor;
    } systems[] = {
        {{0xe2011457, 0x1546, 0x43c5, {0xa5, 0xfe, 0x00, 0x8d, 0xee, 0xe3, 0xd3, 0xf0}}, 6, 0},
        {{0x35138b9a, 0x5d96, 0x4fbd, {0x8e, 0x2d, 0xa2, 0x44, 0x02, 0x25, 0xf9, 0x3a}}, 6, 1},
        {{0x4a2f28e3, 0x53b9, 0x4441, {0xba, 0x9c, 0xd6, 0x9d, 0x4a, 0x4a, 0x6e, 0x38}}, 6, 2},
        {{0x1f676c76, 0x80e1, 0x4239, {0x95, 0xbb, 0x83, 0xd0, 0xf6, 0xd0, 0xda, 0x78}}, 6, 3},
        {{0x8e0f7a12, 0xbfb3, 0x4fe8, {0xb9, 0xa5, 0x48, 0xfd, 0x50, 0xa1, 0x5a, 0x9a}}, 10, 0},
    };
    const UCHAR *base = data;
    const ULONG *header = data;
    ULONG total = header[3], toc_at = header[4];
    if (!toc_at || toc_at > total - 16)
        return;
    const ULONG *toc = (const ULONG *)(base + toc_at);
    ULONG count = toc[1], first = toc[2];
    for (ULONG i = 0; i < count && first <= total - 16 && i < (total - first) / 16; i++) {
        const ULONG *entry = (const ULONG *)(base + first + i * 16);
        if (entry[0] != ACTIVATION_CONTEXT_SECTION_COMPATIBILITY_INFO)
            continue;
        ULONG at = entry[1], length = entry[2];
        if (at > total || length > total - at || length < 8)
            return;
        ULONG elements = *(const ULONG *)(base + at);
        const COMPATIBILITY_CONTEXT_ELEMENT *e = (const COMPATIBILITY_CONTEXT_ELEMENT *)(base + at + 8);
        if (elements > (length - 8) / sizeof(*e))
            return;
        for (ULONG j = 0; j < elements; j++) {
            if (e[j].Type == ACTCTX_COMPATIBILITY_ELEMENT_TYPE_MAXVERSIONTESTED) {
                process->SxsMaxVersionTested = e[j].MaxVersionTested;
                continue;
            }
            if (e[j].Type != ACTCTX_COMPATIBILITY_ELEMENT_TYPE_OS)
                continue;
            for (ULONG k = 0; k < RTL_NUMBER_OF(systems); k++) {
                if (memcmp(&e[j].Id, &systems[k].Id, sizeof(GUID)))
                    continue;
                if (systems[k].Major > process->SxsSupportedOsMajor ||
                    (systems[k].Major == process->SxsSupportedOsMajor && systems[k].Minor > process->SxsSupportedOsMinor)) {
                    process->SxsSupportedOsMajor = systems[k].Major;
                    process->SxsSupportedOsMinor = systems[k].Minor;
                }
            }
        }
        return;
    }
}

/*
 * the run level the manifest of the program asks for, in the information of the first assembly of the roster. the
 * layouts are those of sxs.h of ntdll: the roster header counts its entries at 8 and places them at 12, an entry of
 * 24 bytes places its assembly information at 16, which is packed to four bytes and holds the run level at 100 and the ui access at 104.
 */
static void read_run_level(PEPROCESS process, const void *data)
{
    const UCHAR *base = data;
    const ULONG *header = data;
    ULONG total = header[3], roster_at = header[6];
    if (!roster_at || roster_at > total || total - roster_at < 20)
        return;
    const ULONG *roster = (const ULONG *)(base + roster_at);
    ULONG count = roster[2], first = roster[3];
    /* entry 0 is unused, the program's own assembly is entry 1. */
    if (count < 2 || first > total || (total - first) / 24 < 2)
        return;
    ULONG info_at = ((const ULONG *)(base + first + 24))[4];
    if (info_at > total || total - info_at < 108)
        return;
    const ULONG *info = (const ULONG *)(base + info_at);
    process->SxsRunLevel = info[25];
    process->SxsUiAccess = info[26];
}

static BOOLEAN no_manifest(NTSTATUS status)
{
    return status == STATUS_RESOURCE_DATA_NOT_FOUND || status == STATUS_RESOURCE_TYPE_NOT_FOUND ||
           status == STATUS_RESOURCE_NAME_NOT_FOUND || status == STATUS_RESOURCE_LANG_NOT_FOUND;
}

NTSTATUS PspSxsCreateProcessContext(PEPROCESS process, PCUNICODE_STRING image)
{
    PWSTR path = SxsKAlloc(image->Length + sizeof(WCHAR), 0);
    if (!path)
        return STATUS_NO_MEMORY;
    memcpy(path, image->Buffer, image->Length);
    ExAcquireFastMutex(&g_lock);
    g_machine = process->Machine;
    g_root = nullptr;
    g_root_size = 0;
    g_root_status = fetch_root(process);
    MIME_SXS_GENERATE request = {.Source = path, .ResourceName = (PCWSTR)1, .Module = (PVOID)1, .ApplicationConfig = TRUE};
    PVOID data = nullptr;
    NTSTATUS status = no_manifest(g_root_status) || NT_SUCCESS(g_root_status) ? SxsGenerateActivationContext(&request, &data)
                                                                              : g_root_status;
    if (g_root)
        ExFreePool(g_root);
    g_root = nullptr;
    if (no_manifest(status))
        status = STATUS_SUCCESS;
    else if (NT_SUCCESS(status) && data) {
        read_compatibility(process, data);
        read_run_level(process, data);
        status = install(process, data);
    }
    SxsKDataFree(data);
    ExReleaseFastMutex(&g_lock);
    if (!NT_SUCCESS(status))
        KiLogPrintf("sxs: no activation context for %wZ: %08x", image, status);
    ExFreePool(path);
    return status;
}

/* ------------------------------------------------------------------ CreateActCtx */

/* kernel32 refuses a manifest larger than this before it asks. */
#define SXS_STREAM_MAXIMUM 0x800000

/* a string of the message, whose characters lie in the client, with the end the generator reads to. */
static NTSTATUS capture_string(const UNICODE_STRING *string, PWSTR *out)
{
    *out = nullptr;
    if (!string->Length || !string->Buffer)
        return STATUS_SUCCESS;
    if (string->Length & 1)
        return STATUS_INVALID_PARAMETER;
    PWSTR copy = SxsKAlloc(string->Length + sizeof(WCHAR), 0);
    if (!copy)
        return STATUS_NO_MEMORY;
    NTSTATUS status = KiCopyFromUser(copy, string->Buffer, string->Length);
    if (!NT_SUCCESS(status)) {
        ExFreePool(copy);
        return status;
    }
    *out = copy;
    return STATUS_SUCCESS;
}

/* the bytes of a stream: a resource is named by its address in the client, a file by a section the client made. */
static NTSTATUS read_stream(const BASE_SXS_STREAM *stream, PVOID *bytes, SIZE_T *size)
{
    *bytes = nullptr;
    *size = 0;
    if (!stream->Size || stream->Size > SXS_STREAM_MAXIMUM)
        return STATUS_SXS_CANT_GEN_ACTCTX;
    PVOID copy = SxsKAlloc(stream->Size, 0);
    if (!copy)
        return STATUS_NO_MEMORY;
    NTSTATUS status = STATUS_INVALID_PARAMETER;
    if (stream->HandleType == BASE_SXS_HANDLE_PROCESS) {
        status = KiCopyFromUser(copy, (PVOID)(ULONG_PTR)stream->Offset, stream->Size);
    } else if (stream->HandleType == BASE_SXS_HANDLE_SECTION) {
        PEPROCESS process = PsCurrentProcess();
        PSECTION section;
        status = ObReferenceHandleFor(stream->Handle, SECTION_MAP_READ, MmSectionType, UserMode, &section);
        PVOID base = nullptr;
        SIZE_T view = 0;
        if (NT_SUCCESS(status)) {
            status = MiMapViewOfSection(section, process, &base, 0, &view, PAGE_READONLY, 0);
            ObDereferenceObject(section);
        }
        if (NT_SUCCESS(status)) {
            status = stream->Offset <= view && stream->Size <= view - stream->Offset
                         ? KiCopyFromUser(copy, (PUCHAR)base + stream->Offset, stream->Size)
                         : STATUS_INVALID_PARAMETER;
            MiUnmapViewOfSection(process, base);
        }
    }
    if (!NT_SUCCESS(status)) {
        ExFreePool(copy);
        return status;
    }
    *bytes = copy;
    *size = stream->Size;
    return STATUS_SUCCESS;
}

/* the architecture of the message is a PROCESSOR_ARCHITECTURE: 10 and 14 are the 32-bit programs of a 64-bit system. */
static USHORT machine_of(USHORT architecture, PEPROCESS process)
{
    switch (architecture) {
    case 0:
    case 10:
    case 14:
        return IMAGE_FILE_MACHINE_I386;
    case 9:
        return IMAGE_FILE_MACHINE_AMD64;
    case 12:
        return IMAGE_FILE_MACHINE_ARM64;
    default:
        return process->Machine;
    }
}

/*
 * what csrss does for CreateActCtx: kernel32 found the manifest and sends where it is, sxs.dll generates the data,
 * and csrss maps it read-only in the client and writes the address where the message says. kernel32 unmaps the view
 * when the context is released.
 */
NTSTATUS PspSxsCreateClientContext(const BASE_SXS_CREATE_ACTIVATION_CONTEXT *message)
{
    if (!(message->Flags &
          (BASE_SXS_MANIFEST_PRESENT | BASE_SXS_SYSTEM_DEFAULT_IDENTITY | BASE_SXS_TEXTUAL_IDENTITY)))
        return STATUS_SUCCESS;
    if (!(message->Flags & BASE_SXS_MANIFEST_PRESENT))
        return STATUS_SXS_CANT_GEN_ACTCTX;
    PEPROCESS process = PsCurrentProcess();
    PWSTR source = nullptr, directory = nullptr, config = nullptr;
    PVOID text = nullptr, data = nullptr, base = nullptr;
    SIZE_T size = 0;
    NTSTATUS status = capture_string(&message->Manifest.Path, &source);
    if (NT_SUCCESS(status) && !source)
        status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status))
        status = capture_string(&message->AssemblyDirectory, &directory);
    if (NT_SUCCESS(status) && (message->Flags & BASE_SXS_POLICY_PRESENT))
        status = capture_string(&message->Policy.Path, &config);
    if (NT_SUCCESS(status))
        status = read_stream(&message->Manifest, &text, &size);
    if (NT_SUCCESS(status)) {
        /* the name of the resource is its number, and all ones when it is a string. */
        MIME_SXS_GENERATE request = {.Source = source,
                                     .AssemblyDirectory = directory,
                                     .ResourceName = message->ResourceName < 0x10000 ? (PCWSTR)message->ResourceName : nullptr,
                                     .ApplicationConfig = config != nullptr,
                                     .Config = config};
        ExAcquireFastMutex(&g_lock);
        g_machine = machine_of(message->ProcessorArchitecture, process);
        status = SxsGenerateFromStream(&request, text, size, &data);
        ExReleaseFastMutex(&g_lock);
    }
    if (NT_SUCCESS(status) && message->ActivationContextData) {
        status = map_data(process, data, &base);
        if (NT_SUCCESS(status))
            status = KiCopyToUser(message->ActivationContextData, &base, sizeof(ULONG64));
        if (NT_SUCCESS(status) && message->NativeData)
            status = KiCopyToUser(message->NativeData, &base,
                                  process->Machine == IMAGE_FILE_MACHINE_I386 ? sizeof(ULONG) : sizeof(ULONG64));
        if (!NT_SUCCESS(status) && base)
            MiUnmapViewOfSection(process, base);
    }
    if (!NT_SUCCESS(status))
        KiLogPrintf("sxs: no activation context from %ls: %08x", source ? source : L"?", status);
    SxsKDataFree(data);
    if (text)
        ExFreePool(text);
    if (config)
        ExFreePool(config);
    if (directory)
        ExFreePool(directory);
    if (source)
        ExFreePool(source);
    return status;
}
