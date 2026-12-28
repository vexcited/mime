#include "../ntos.h"
#include "../../xta64/x86.h"
#include <mime/wow32.h>

#ifdef __x86_64__

#define SHADOW_TAG KI_TAG('M', 'm', 'U', 's')
#define SHADOW_VA_LOWEST  0x00007E0000000000ull
#define SHADOW_VA_HIGHEST 0x00007EFFFFFF0000ull
#define SHADOW_THUNK_PAGES 16u
#define SHADOW_THUNK_STRIDE 16u
#define SHADOW_THUNK_MAX \
  ((SHADOW_THUNK_PAGES * PAGE_SIZE) / SHADOW_THUNK_STRIDE)

#define STUB_OFF_X64_RET_TRUE 0x00u
#define STUB_OFF_X64_RET_VOID 0x10u
#define STUB_OFF_X64_RET_NOTIMPL 0x20u
#define STUB_OFF_X86_RET_TRUE 0x30u
#define STUB_OFF_X86_RET_VOID 0x40u
#define STUB_OFF_X86_RET_NOTIMPL 0x50u
#define STUB_OFF_X64_LDR_TRAMP 0x80u
#define STUB_OFF_X86_LDR_TRAMP 0x100u
#define STUB_OFF_X64_CALL3_TRAMP 0x180u
/* x86 E_NOTIMPL stubs popping 0, 4, ... STUB_X86_POP_MAX bytes of arguments. */
#define STUB_OFF_X86_POP_NOTIMPL 0x400u
#define STUB_X86_POP_STRIDE 8u
#define STUB_X86_POP_MAX 0xFCu

#define MI_SHADOW_KIND_BACKING 1u
#define MI_SHADOW_KIND_RET_TRUE 2u
#define MI_SHADOW_KIND_RET_VOID 3u
#define MI_SHADOW_KIND_FORWARDER 4u

typedef struct _MI_SHADOW_MAP_ENTRY {
  ULONG GenRva;
  ULONG BackingRva;
  UCHAR Kind;
} MI_SHADOW_MAP_ENTRY;

typedef struct _MI_SHADOW_META {
  ULONG Count;
  ULONG GenExportDirRva;
  ULONG GenExportDirSize;
  ULONG GenImageSize;
  ULONG GenTimeDateStamp;
  ULONG GenCodeStart;
  ULONG GenCodeSize;
  ULONG GenEntryRva;
  ULONG BackingCodeStart;
  ULONG BackingCodeSize;
  BOOLEAN IsWow64;
  BOOLEAN IsExe;
  char *ForwarderBlob;
  ULONG ForwarderBlobSize;
  MI_SHADOW_MAP_ENTRY *Entries;
} MI_SHADOW_META;

typedef struct _MI_SHADOW_SLOT {
  ULONG_PTR Source;
  ULONG_PTR Target;
} MI_SHADOW_SLOT;

typedef struct _MI_SHADOW_TABLE {
  ULONG Capacity;
  ULONG Count;
  MI_SHADOW_SLOT Slots[];
} MI_SHADOW_TABLE;

typedef struct _MI_SHADOW_LAZY_DLL {
  struct _MI_SHADOW_LAZY_DLL *Next;
  char DllName[64];
  BOOLEAN LoadAttempted;
} MI_SHADOW_LAZY_DLL;

typedef struct _MI_SHADOW_LAZY_SLOT {
  ULONG_PTR ThunkVa;
  ULONG_PTR IatVa;
  ULONG_PTR ResolvedTarget;
  MI_SHADOW_LAZY_DLL *Dll;
  char *SymName;
  USHORT Ordinal;
  UCHAR StartArgIndex;
  BOOLEAN ByOrdinal;
  BOOLEAN IsWow64;
  BOOLEAN Resolved;
} MI_SHADOW_LAZY_SLOT;

typedef struct _MI_SHADOW_DYN_BIND {
  ULONG GenRva;
  ULONG BackingRva;
} MI_SHADOW_DYN_BIND;

typedef struct _MI_SHADOW_MODULE {
  struct _MI_SHADOW_MODULE *Next;
  ULONG_PTR GenuineBase;
  ULONG_PTR GenuineEnd;
  ULONG_PTR BackingBase;
  ULONG_PTR BackingEnd;
  PSECTION GenuineSection;
  ULONG_PTR PdataVa;
  ULONG PdataCount;
  BOOLEAN IsWow64;
  BOOLEAN PdataRegistered;
  BOOLEAN ExeSwapPending;
  MI_SHADOW_LAZY_DLL *LazyDlls;
  MI_SHADOW_LAZY_SLOT *LazySlots;
  ULONG LazySlotCount;
  ULONG LazySlotCap;
  MI_SHADOW_DYN_BIND *DynBinds;
  ULONG DynBindCount;
  ULONG DynBindCap;
  ULONG GenPdataCursor;
  ULONG GenCodeCursor;
} MI_SHADOW_MODULE;

typedef struct _SHADOW_IMPORT_DESC {
  ULONG OriginalFirstThunk;
  ULONG TimeDateStamp;
  ULONG ForwarderChain;
  ULONG Name;
  ULONG FirstThunk;
} SHADOW_IMPORT_DESC;

typedef struct _SHADOW_EXPORT_DIR {
  ULONG Characteristics;
  ULONG TimeDateStamp;
  USHORT MajorVersion;
  USHORT MinorVersion;
  ULONG Name;
  ULONG Base;
  ULONG NumberOfFunctions;
  ULONG NumberOfNames;
  ULONG AddressOfFunctions;
  ULONG AddressOfNames;
  ULONG AddressOfNameOrdinals;
} SHADOW_EXPORT_DIR;

typedef struct _SHADOW_UNICODE_STRING32 {
  USHORT Length;
  USHORT MaximumLength;
  ULONG Buffer;
} SHADOW_UNICODE_STRING32;

typedef struct _SHADOW_LIST_ENTRY32 {
  ULONG Flink;
  ULONG Blink;
} SHADOW_LIST_ENTRY32;

static inline ULONG shadow_hash(ULONG_PTR pc, ULONG cap)
{
  return (ULONG)(((pc * 0x9E3779B97F4A7C15ull) >> 40) & (cap - 1u));
}

static BOOLEAN ascii_eq_wide(PCSTR ascii, const WCHAR *wide, ULONG wchars)
{
  ULONG i = 0;
  for (; i < wchars && ascii[i]; i++) {
    WCHAR a = (WCHAR)(UCHAR)ascii[i];
    WCHAR b = wide[i];
    if (a >= L'A' && a <= L'Z')
      a = (WCHAR)(a + 32);
    if (b >= L'A' && b <= L'Z')
      b = (WCHAR)(b + 32);
    if (a != b)
      return FALSE;
  }
  return i == wchars && !ascii[i];
}

static IMAGE_DATA_DIRECTORY pe_data_dir(const IMAGE_NT_HEADERS64 *nt, ULONG idx)
{
  if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
    const IMAGE_OPTIONAL_HEADER32 *o = (const void *)&nt->OptionalHeader;
    if (idx < o->NumberOfRvaAndSizes)
      return o->DataDirectory[idx];
    return (IMAGE_DATA_DIRECTORY){0, 0};
  }
  if (idx < nt->OptionalHeader.NumberOfRvaAndSizes)
    return nt->OptionalHeader.DataDirectory[idx];
  return (IMAGE_DATA_DIRECTORY){0, 0};
}

static ULONG pe_size_of_headers(const IMAGE_NT_HEADERS64 *nt)
{
  if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC)
    return ((const IMAGE_OPTIONAL_HEADER32 *)&nt->OptionalHeader)->SizeOfHeaders;
  return nt->OptionalHeader.SizeOfHeaders;
}

static BOOLEAN pe_rva_to_off(const UCHAR *file, ULONG64 file_size,
                             const IMAGE_NT_HEADERS64 *nt, ULONG rva,
                             ULONG len, ULONG64 *off_out)
{
  ULONG hdrs = pe_size_of_headers(nt);
  if ((ULONG64)rva + len <= hdrs && (ULONG64)rva + len <= file_size) {
    *off_out = rva;
    return TRUE;
  }
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    ULONG va = sec[i].VirtualAddress;
    ULONG raw = sec[i].SizeOfRawData;
    if (!raw || rva < va)
      continue;
    ULONG delta = rva - va;
    if ((ULONG64)delta + len <= raw) {
      ULONG64 off = (ULONG64)sec[i].PointerToRawData + delta;
      if (off + len <= file_size) {
        *off_out = off;
        return TRUE;
      }
    }
  }
  return FALSE;
}

static BOOLEAN pe_read(const UCHAR *file, ULONG64 file_size,
                       const IMAGE_NT_HEADERS64 *nt, ULONG rva,
                       void *out, ULONG len)
{
  ULONG64 off = 0;
  if (!pe_rva_to_off(file, file_size, nt, rva, len, &off))
    return FALSE;
  memcpy(out, file + off, len);
  return TRUE;
}

static BOOLEAN pe_read_cstr(const UCHAR *file, ULONG64 file_size,
                            const IMAGE_NT_HEADERS64 *nt, ULONG rva,
                            char *out, ULONG cap)
{
  ULONG64 off = 0;
  if (!cap || !pe_rva_to_off(file, file_size, nt, rva, 1, &off))
    return FALSE;
  ULONG n = 0;
  while (n + 1 < cap && off + n < file_size) {
    char c = (char)file[off + n];
    out[n] = c;
    if (!c)
      return TRUE;
    n++;
  }
  out[cap - 1] = 0;
  return FALSE;
}

static BOOLEAN pe_rva_is_exec(const IMAGE_NT_HEADERS64 *nt, ULONG rva)
{
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    ULONG vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize
                                          : sec[i].SizeOfRawData;
    if (rva >= sec[i].VirtualAddress && rva - sec[i].VirtualAddress < vsize)
      return (sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
  }
  return FALSE;
}

static BOOLEAN rom_dll_exists(PCSTR ascii_name, PCWSTR wide_name, BOOLEAN wow64)
{
  static const WCHAR sys32[] = L"\\Windows\\System32\\";
  static const WCHAR wow[] = L"\\Windows\\SysWOW64\\";
  PCWSTR prefix = wow64 ? wow : sys32;
  ULONG plen = wow64 ? (ULONG)(RTL_NUMBER_OF(wow) - 1)
                     : (ULONG)(RTL_NUMBER_OF(sys32) - 1);
  WCHAR path[160];
  memcpy(path, prefix, plen * sizeof(WCHAR));
  ULONG n = plen;
  if (wide_name) {
    for (ULONG i = 0; wide_name[i] && n + 1 < RTL_NUMBER_OF(path); i++)
      path[n++] = wide_name[i];
  }
  else if (ascii_name) {
    for (ULONG i = 0; ascii_name[i] && n + 1 < RTL_NUMBER_OF(path); i++)
      path[n++] = (WCHAR)(UCHAR)ascii_name[i];
  }
  else {
    return FALSE;
  }
  path[n] = 0;
  return HalRomFind(path, n) != nullptr;
}

static void shadow_lock_acquire(PMMADDRESS_SPACE as)
{
  PVOID self = PsCurrentThread();
  if (__atomic_load_n(&as->ShadowLockOwner, __ATOMIC_ACQUIRE) == self) {
    as->ShadowLockDepth++;
    return;
  }
  ExAcquireFastMutex(&as->ShadowLock);
  as->ShadowLockDepth = 1;
  __atomic_store_n(&as->ShadowLockOwner, self, __ATOMIC_RELEASE);
}

static void shadow_lock_release(PMMADDRESS_SPACE as)
{
  if (as->ShadowLockDepth > 1) {
    as->ShadowLockDepth--;
    return;
  }
  as->ShadowLockDepth = 0;
  __atomic_store_n(&as->ShadowLockOwner, nullptr, __ATOMIC_RELEASE);
  ExReleaseFastMutex(&as->ShadowLock);
}

static BOOLEAN has_module_extension(const char *s, ULONG len)
{
  static const char *const exts[] = {
    ".dll", ".drv", ".exe", ".sys", ".ocx", ".cpl",
  };
  for (ULONG i = 0; i < RTL_NUMBER_OF(exts); i++) {
    if (len > 4u && !_strnicmp(s + len - 4u, exts[i], 4))
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN format_forwarder_module(const char *fwd, ULONG dlen, char *out,
                                       ULONG cap, BOOLEAN *had_ext_out)
{
  BOOLEAN had_ext = has_module_extension(fwd, dlen);
  if (had_ext_out)
    *had_ext_out = had_ext;
  ULONG need = dlen + (had_ext ? 1u : 5u);
  if (!dlen || need > cap)
    return FALSE;
  memcpy(out, fwd, dlen);
  if (had_ext)
    out[dlen] = 0;
  else
    memcpy(out + dlen, ".dll", 5);
  return TRUE;
}

static void file_basename_ascii(PFILE_OBJECT file, char *out, ULONG cap)
{
  if (!cap)
    return;
  out[0] = 0;
  if (!file || !file->FileName.Buffer || !file->FileName.Length)
    return;
  ULONG chars = file->FileName.Length / sizeof(WCHAR);
  ULONG start = chars;
  while (start > 0 && file->FileName.Buffer[start - 1] != L'\\')
    start--;
  ULONG n = 0;
  for (ULONG i = start; i < chars && n + 1 < cap; i++)
    out[n++] = (char)file->FileName.Buffer[i];
  out[n] = 0;
}

static BOOLEAN pe_check_genuine_deps(PFILE_OBJECT file_obj, const UCHAR *file,
                                     ULONG64 file_size,
                                     const IMAGE_NT_HEADERS64 *nt,
                                     BOOLEAN wow64)
{
  IMAGE_DATA_DIRECTORY imp = pe_data_dir(nt, IMAGE_DIRECTORY_ENTRY_IMPORT);
  if (!imp.VirtualAddress || !imp.Size)
    return TRUE;
  char importer[96];
  file_basename_ascii(file_obj, importer, sizeof(importer));
  PCSTR imp_name = importer[0] ? importer : nullptr;
  for (ULONG off = 0; off + sizeof(SHADOW_IMPORT_DESC) <= imp.Size;
       off += sizeof(SHADOW_IMPORT_DESC)) {
    SHADOW_IMPORT_DESC d;
    if (!pe_read(file, file_size, nt, imp.VirtualAddress + off, &d,
                 sizeof(d))) {
      KiLogPrintf("uimage: fallback %wZ unreadable imports",
                  &file_obj->FileName);
      return FALSE;
    }
    if (!d.Name && !d.FirstThunk && !d.OriginalFirstThunk)
      break;
    if (!d.Name)
      continue;
    char mod[128];
    if (!pe_read_cstr(file, file_size, nt, d.Name, mod, sizeof(mod))) {
      KiLogPrintf("uimage: fallback %wZ unreadable import name",
                  &file_obj->FileName);
      return FALSE;
    }
    if (!_strnicmp(mod, "api-", 4) || !_strnicmp(mod, "ext-", 4)) {
      PCWSTR host = PspResolveApiSetHost(mod, imp_name);
      if (!host) {
        KiLogPrintf("uimage: fallback %wZ missing apiset %s",
                    &file_obj->FileName, mod);
        return FALSE;
      }
      if (!rom_dll_exists(nullptr, host, wow64)) {
        KiLogPrintf("uimage: fallback %wZ missing host %ls for %s",
                    &file_obj->FileName, host, mod);
        return FALSE;
      }
    }
    else {
      if (!rom_dll_exists(mod, nullptr, wow64)) {
        KiLogPrintf("uimage: fallback %wZ missing dep %s", &file_obj->FileName,
                    mod);
        return FALSE;
      }
    }
  }
  return TRUE;
}

static BOOLEAN pe_find_export_by_name(const UCHAR *file, ULONG64 file_size,
                                      const IMAGE_NT_HEADERS64 *nt,
                                      const SHADOW_EXPORT_DIR *exp,
                                      IMAGE_DATA_DIRECTORY dir, PCSTR target,
                                      ULONG *rva_out, BOOLEAN *fwd_out)
{
  ULONG lo = 0;
  ULONG hi = exp->NumberOfNames;
  while (lo < hi) {
    ULONG mid = lo + (hi - lo) / 2;
    ULONG name_rva = 0;
    if (!pe_read(file, file_size, nt, exp->AddressOfNames + mid * 4u,
                 &name_rva, sizeof(name_rva)))
      return FALSE;
    char name[192];
    if (!pe_read_cstr(file, file_size, nt, name_rva, name, sizeof(name)))
      return FALSE;
    int cmp = strcmp(name, target);
    if (cmp == 0) {
      USHORT ord_idx = 0;
      if (!pe_read(file, file_size, nt, exp->AddressOfNameOrdinals + mid * 2u,
                   &ord_idx, sizeof(ord_idx)) ||
          ord_idx >= exp->NumberOfFunctions)
        return FALSE;
      ULONG fn_rva = 0;
      if (!pe_read(file, file_size, nt, exp->AddressOfFunctions + ord_idx * 4u,
                   &fn_rva, sizeof(fn_rva)) ||
          !fn_rva)
        return FALSE;
      *rva_out = fn_rva;
      *fwd_out = fn_rva >= dir.VirtualAddress &&
                 fn_rva < dir.VirtualAddress + dir.Size;
      return TRUE;
    }
    if (cmp < 0)
      lo = mid + 1;
    else
      hi = mid;
  }
  return FALSE;
}

static BOOLEAN pe_find_export_by_ord(const UCHAR *file, ULONG64 file_size,
                                     const IMAGE_NT_HEADERS64 *nt,
                                     const SHADOW_EXPORT_DIR *exp,
                                     IMAGE_DATA_DIRECTORY dir, ULONG ordinal,
                                     ULONG *rva_out, BOOLEAN *fwd_out)
{
  if (ordinal < exp->Base)
    return FALSE;
  ULONG idx = ordinal - exp->Base;
  if (idx >= exp->NumberOfFunctions)
    return FALSE;
  ULONG fn_rva = 0;
  if (!pe_read(file, file_size, nt, exp->AddressOfFunctions + idx * 4u,
               &fn_rva, sizeof(fn_rva)) ||
      !fn_rva)
    return FALSE;
  *rva_out = fn_rva;
  *fwd_out = fn_rva >= dir.VirtualAddress &&
             fn_rva < dir.VirtualAddress + dir.Size;
  return TRUE;
}

typedef struct _SHADOW_META_BUILDER {
  MI_SHADOW_MAP_ENTRY *Entries;
  ULONG Count;
  ULONG Cap;
  char *FwdBlob;
  ULONG FwdSize;
  ULONG FwdCap;
} SHADOW_META_BUILDER;

static BOOLEAN builder_add(SHADOW_META_BUILDER *b, ULONG gen_rva,
                           ULONG backing_rva, UCHAR kind)
{
  if (!gen_rva)
    return TRUE;
  for (ULONG i = 0; i < b->Count; i++) {
    if (b->Entries[i].GenRva == gen_rva)
      return TRUE;
  }
  if (b->Count == b->Cap) {
    ULONG ncap = b->Cap ? b->Cap * 2u : 64u;
    MI_SHADOW_MAP_ENTRY *n = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, (SIZE_T)ncap * sizeof(*n), SHADOW_TAG);
    if (!n)
      return FALSE;
    if (b->Entries) {
      memcpy(n, b->Entries, (SIZE_T)b->Count * sizeof(*n));
      ExFreePool(b->Entries);
    }
    b->Entries = n;
    b->Cap = ncap;
  }
  b->Entries[b->Count].GenRva = gen_rva;
  b->Entries[b->Count].BackingRva = backing_rva;
  b->Entries[b->Count].Kind = kind;
  b->Count++;
  return TRUE;
}

static BOOLEAN builder_add_fwd(SHADOW_META_BUILDER *b, ULONG gen_rva,
                               PCSTR fwd_str)
{
  ULONG len = (ULONG)strlen(fwd_str) + 1u;
  if (b->FwdSize + len > b->FwdCap) {
    ULONG ncap = b->FwdCap ? b->FwdCap * 2u : 256u;
    while (ncap < b->FwdSize + len)
      ncap *= 2u;
    char *n = ExAllocatePool2(POOL_FLAG_NON_PAGED, ncap, SHADOW_TAG);
    if (!n)
      return FALSE;
    if (b->FwdBlob) {
      memcpy(n, b->FwdBlob, b->FwdSize);
      ExFreePool(b->FwdBlob);
    }
    b->FwdBlob = n;
    b->FwdCap = ncap;
  }
  ULONG off = b->FwdSize;
  memcpy(b->FwdBlob + off, fwd_str, len);
  b->FwdSize += len;
  return builder_add(b, gen_rva, off, MI_SHADOW_KIND_FORWARDER);
}

static MI_SHADOW_META *build_shadow_meta(const UCHAR *gen_data,
                                         ULONG64 gen_size,
                                         const MI_IMAGE_INFO *gen_info,
                                         const IMAGE_NT_HEADERS64 *gen_nt,
                                         const UCHAR *rom_data,
                                         ULONG64 rom_size,
                                         const MI_IMAGE_INFO *rom_info,
                                         const IMAGE_NT_HEADERS64 *rom_nt)
{
  BOOLEAN wow64 = gen_info->Machine == IMAGE_FILE_MACHINE_I386;
  SHADOW_META_BUILDER b = {};

  if (gen_info->EntryPoint) {
    BOOLEAN ok = rom_info->EntryPoint
      ? builder_add(&b, gen_info->EntryPoint, rom_info->EntryPoint,
                    MI_SHADOW_KIND_BACKING)
      : builder_add(&b, gen_info->EntryPoint, 0, MI_SHADOW_KIND_RET_TRUE);
    if (!ok)
      goto fail;
  }

  IMAGE_DATA_DIRECTORY tls_dir = pe_data_dir(gen_nt, IMAGE_DIRECTORY_ENTRY_TLS);
  if (tls_dir.VirtualAddress) {
    ULONG64 cb_va = 0;
    BOOLEAN got_cb = FALSE;
    if (wow64) {
      ULONG v32 = 0;
      got_cb = pe_read(gen_data, gen_size, gen_nt, tls_dir.VirtualAddress + 12u,
                       &v32, sizeof(v32));
      cb_va = v32;
    }
    else {
      got_cb = pe_read(gen_data, gen_size, gen_nt, tls_dir.VirtualAddress + 24u,
                       &cb_va, sizeof(cb_va));
    }
    if (got_cb && cb_va > gen_info->ImageBase &&
        cb_va - gen_info->ImageBase < gen_info->SizeOfImage) {
      ULONG arr_rva = (ULONG)(cb_va - gen_info->ImageBase);
      ULONG step = wow64 ? 4u : 8u;
      for (ULONG i = 0; i < 64u; i++) {
        ULONG64 fn_va = 0;
        if (wow64) {
          ULONG v32 = 0;
          if (!pe_read(gen_data, gen_size, gen_nt, arr_rva + i * step, &v32,
                       sizeof(v32)) ||
              !v32)
            break;
          fn_va = v32;
        }
        else {
          if (!pe_read(gen_data, gen_size, gen_nt, arr_rva + i * step, &fn_va,
                       sizeof(fn_va)) ||
              !fn_va)
            break;
        }
        if (fn_va > gen_info->ImageBase &&
            fn_va - gen_info->ImageBase < gen_info->SizeOfImage) {
          ULONG fn_rva = (ULONG)(fn_va - gen_info->ImageBase);
          if (pe_rva_is_exec(gen_nt, fn_rva) &&
              !builder_add(&b, fn_rva, 0, MI_SHADOW_KIND_RET_VOID))
            goto fail;
        }
      }
    }
  }

  IMAGE_DATA_DIRECTORY gen_edir =
    pe_data_dir(gen_nt, IMAGE_DIRECTORY_ENTRY_EXPORT);
  IMAGE_DATA_DIRECTORY rom_edir =
    pe_data_dir(rom_nt, IMAGE_DIRECTORY_ENTRY_EXPORT);
  SHADOW_EXPORT_DIR gen_exp = {};
  SHADOW_EXPORT_DIR rom_exp = {};
  if (gen_edir.VirtualAddress && gen_edir.Size >= sizeof(gen_exp) &&
      rom_edir.VirtualAddress && rom_edir.Size >= sizeof(rom_exp) &&
      pe_read(gen_data, gen_size, gen_nt, gen_edir.VirtualAddress, &gen_exp,
              sizeof(gen_exp)) &&
      pe_read(rom_data, rom_size, rom_nt, rom_edir.VirtualAddress, &rom_exp,
              sizeof(rom_exp))) {
    UCHAR named_bits[1024] = {};
    UCHAR gen_named_bits[1024] = {};
    for (ULONG i = 0; i < gen_exp.NumberOfNames; i++) {
      USHORT go = 0;
      if (pe_read(gen_data, gen_size, gen_nt,
                  gen_exp.AddressOfNameOrdinals + i * 2u, &go, sizeof(go)) &&
          go < sizeof(gen_named_bits) * 8u)
        gen_named_bits[go >> 3] |= (UCHAR)(1u << (go & 7u));
    }
    for (ULONG i = 0; i < rom_exp.NumberOfNames; i++) {
      ULONG name_rva = 0;
      USHORT ord_idx = 0;
      if (!pe_read(rom_data, rom_size, rom_nt, rom_exp.AddressOfNames + i * 4u,
                   &name_rva, sizeof(name_rva)) ||
          !pe_read(rom_data, rom_size, rom_nt,
                   rom_exp.AddressOfNameOrdinals + i * 2u, &ord_idx,
                   sizeof(ord_idx)) ||
          ord_idx >= rom_exp.NumberOfFunctions)
        continue;
      if (ord_idx < sizeof(named_bits) * 8u)
        named_bits[ord_idx >> 3] |= (UCHAR)(1u << (ord_idx & 7u));
      ULONG rom_fn = 0;
      if (!pe_read(rom_data, rom_size, rom_nt,
                   rom_exp.AddressOfFunctions + ord_idx * 4u, &rom_fn,
                   sizeof(rom_fn)) ||
          !rom_fn)
        continue;
      BOOLEAN rom_fwd = rom_fn >= rom_edir.VirtualAddress &&
                        rom_fn < rom_edir.VirtualAddress + rom_edir.Size;
      if (!rom_fwd && !pe_rva_is_exec(rom_nt, rom_fn))
        continue;
      char sym[192];
      if (!pe_read_cstr(rom_data, rom_size, rom_nt, name_rva, sym, sizeof(sym)))
        continue;
      ULONG gen_fn = 0;
      BOOLEAN gen_fwd = FALSE;
      BOOLEAN found = pe_find_export_by_name(gen_data, gen_size, gen_nt,
                                             &gen_exp, gen_edir, sym, &gen_fn,
                                             &gen_fwd);
      if (!found && wow64 && sym[0] == '_') {
        const char *at = strrchr(sym + 1, '@');
        if (at && at > sym + 1 && at[1] >= '0' && at[1] <= '9') {
          BOOLEAN digits = TRUE;
          for (const char *p = at + 1; *p; p++) {
            if (*p < '0' || *p > '9') {
              digits = FALSE;
              break;
            }
          }
          ULONG ulen = (ULONG)(at - (sym + 1));
          if (digits && ulen < sizeof(sym)) {
            char undec[192];
            memcpy(undec, sym + 1, ulen);
            undec[ulen] = 0;
            found = pe_find_export_by_name(gen_data, gen_size, gen_nt,
                                           &gen_exp, gen_edir, undec, &gen_fn,
                                           &gen_fwd);
          }
        }
      }
      if (!found) {
        ULONG ord = rom_exp.Base + ord_idx;
        if (ord >= gen_exp.Base) {
          ULONG go = ord - gen_exp.Base;
          BOOLEAN gen_has_name =
            go < sizeof(gen_named_bits) * 8u &&
            (gen_named_bits[go >> 3] & (1u << (go & 7u))) != 0;
          if (!gen_has_name) {
            found = pe_find_export_by_ord(gen_data, gen_size, gen_nt, &gen_exp,
                                          gen_edir, ord, &gen_fn, &gen_fwd);
          }
        }
      }
      if (!found || gen_fwd || !pe_rva_is_exec(gen_nt, gen_fn))
        continue;
      if (rom_fwd) {
        char fwd[192];
        if (pe_read_cstr(rom_data, rom_size, rom_nt, rom_fn, fwd,
                         sizeof(fwd)) &&
            !builder_add_fwd(&b, gen_fn, fwd))
          goto fail;
      }
      else if (!builder_add(&b, gen_fn, rom_fn, MI_SHADOW_KIND_BACKING)) {
        goto fail;
      }
    }

    for (ULONG ord_idx = 0; ord_idx < rom_exp.NumberOfFunctions; ord_idx++) {
      if (ord_idx < sizeof(named_bits) * 8u &&
          (named_bits[ord_idx >> 3] & (1u << (ord_idx & 7u))))
        continue;
      ULONG rom_fn = 0;
      if (!pe_read(rom_data, rom_size, rom_nt,
                   rom_exp.AddressOfFunctions + ord_idx * 4u, &rom_fn,
                   sizeof(rom_fn)) ||
          !rom_fn)
        continue;
      BOOLEAN rom_fwd = rom_fn >= rom_edir.VirtualAddress &&
                        rom_fn < rom_edir.VirtualAddress + rom_edir.Size;
      if (!rom_fwd && !pe_rva_is_exec(rom_nt, rom_fn))
        continue;
      ULONG gen_fn = 0;
      BOOLEAN gen_fwd = FALSE;
      if (!pe_find_export_by_ord(gen_data, gen_size, gen_nt, &gen_exp,
                                 gen_edir, rom_exp.Base + ord_idx, &gen_fn,
                                 &gen_fwd) ||
          gen_fwd || !pe_rva_is_exec(gen_nt, gen_fn))
        continue;
      if (rom_fwd) {
        char fwd[192];
        if (pe_read_cstr(rom_data, rom_size, rom_nt, rom_fn, fwd,
                         sizeof(fwd)) &&
            !builder_add_fwd(&b, gen_fn, fwd))
          goto fail;
      }
      else if (!builder_add(&b, gen_fn, rom_fn, MI_SHADOW_KIND_BACKING)) {
        goto fail;
      }
    }
  }

  ULONG gen_code_start = 0;
  ULONG gen_code_size = 0;
  const IMAGE_SECTION_HEADER *gsec = IMAGE_FIRST_SECTION(gen_nt);
  for (USHORT i = 0; i < gen_nt->FileHeader.NumberOfSections; i++) {
    if (gsec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) {
      ULONG vsize = gsec[i].Misc.VirtualSize ? gsec[i].Misc.VirtualSize
                                             : gsec[i].SizeOfRawData;
      if (vsize && gsec[i].VirtualAddress < gen_info->SizeOfImage) {
        if (gsec[i].VirtualAddress + vsize > gen_info->SizeOfImage)
          vsize = gen_info->SizeOfImage - gsec[i].VirtualAddress;
        gen_code_start = gsec[i].VirtualAddress;
        gen_code_size = vsize;
        break;
      }
    }
  }
  ULONG rom_code_start = 0;
  ULONG rom_code_size = 0;
  const IMAGE_SECTION_HEADER *rsec = IMAGE_FIRST_SECTION(rom_nt);
  for (USHORT i = 0; i < rom_nt->FileHeader.NumberOfSections; i++) {
    if (rsec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) {
      ULONG vsize = rsec[i].Misc.VirtualSize ? rsec[i].Misc.VirtualSize
                                             : rsec[i].SizeOfRawData;
      if (vsize && rsec[i].VirtualAddress < rom_info->SizeOfImage) {
        if (rsec[i].VirtualAddress + vsize > rom_info->SizeOfImage)
          vsize = rom_info->SizeOfImage - rsec[i].VirtualAddress;
        rom_code_start = rsec[i].VirtualAddress;
        rom_code_size = vsize;
        break;
      }
    }
  }

  MI_SHADOW_META *meta =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*meta), SHADOW_TAG);
  if (!meta)
    goto fail;
  meta->Count = b.Count;
  meta->GenExportDirRva = gen_edir.VirtualAddress;
  meta->GenExportDirSize = gen_edir.Size;
  meta->GenImageSize = gen_info->SizeOfImage;
  meta->GenTimeDateStamp = gen_nt->FileHeader.TimeDateStamp;
  meta->GenCodeStart = gen_code_start;
  meta->GenCodeSize = gen_code_size;
  meta->GenEntryRva = gen_info->EntryPoint;
  meta->BackingCodeStart = rom_code_start;
  meta->BackingCodeSize = rom_code_size;
  meta->IsWow64 = wow64;
  meta->IsExe = (gen_info->Characteristics & IMAGE_FILE_DLL) == 0;
  meta->ForwarderBlob = b.FwdBlob;
  meta->ForwarderBlobSize = b.FwdSize;
  meta->Entries = b.Entries;
  return meta;

fail:
  if (b.Entries)
    ExFreePool(b.Entries);
  if (b.FwdBlob)
    ExFreePool(b.FwdBlob);
  return nullptr;
}

void MiFreeShadowMeta(MI_SHADOW_META *meta)
{
  if (!meta)
    return;
  if (meta->Entries)
    ExFreePool(meta->Entries);
  if (meta->ForwarderBlob)
    ExFreePool(meta->ForwarderBlob);
  ExFreePool(meta);
}

NTSTATUS MiTryCreateShadowImageSection(PFILE_OBJECT file,
                                       const MimeRomEntry *rom, ULONG flags,
                                       PSECTION *out)
{
  *out = nullptr;
  if (!file || !rom || !rom->size || !rom->genuine)
    return STATUS_NOT_SUPPORTED;

  ULONG64 rom_pa = HalRomPhysical(rom);
  const UCHAR *rom_data = HalPhysmap(rom_pa);
  MI_IMAGE_INFO rom_info;
  if (!NT_SUCCESS(MiParseImageHeaders(rom_data, rom->size, &rom_info)))
    return STATUS_NOT_SUPPORTED;
  BOOLEAN is_dll = (rom_info.Characteristics & IMAGE_FILE_DLL) != 0;
  if (!rom_info.ContainsCode)
    return STATUS_NOT_SUPPORTED;
  if (is_dll && rom_info.Subsystem == IMAGE_SUBSYSTEM_NATIVE)
    return STATUS_NOT_SUPPORTED;
  if (rom_info.Machine != IMAGE_FILE_MACHINE_AMD64 &&
      rom_info.Machine != IMAGE_FILE_MACHINE_I386)
    return STATUS_NOT_SUPPORTED;

  ULONG64 gen_pa = 0;
  ULONG64 gen_size = 0;
  PVOID gen_ref = nullptr;
  if (!IoGetGenuineFileWindow(file, &gen_pa, &gen_size, &gen_ref))
    return STATUS_NOT_SUPPORTED;

  const UCHAR *gen_data = HalPhysmap(gen_pa);
  MI_IMAGE_INFO gen_info;
  if (!NT_SUCCESS(MiParseImageHeaders(gen_data, gen_size, &gen_info)) ||
      gen_info.Machine != rom_info.Machine ||
      ((gen_info.Characteristics & IMAGE_FILE_DLL) != 0) != is_dll ||
      !gen_info.ContainsCode) {
    IoReleaseFileWindow(gen_ref);
    return STATUS_NOT_SUPPORTED;
  }

  const IMAGE_NT_HEADERS64 *gen_nt =
    (const void *)(gen_data + ((const IMAGE_DOS_HEADER *)gen_data)->e_lfanew);
  const IMAGE_NT_HEADERS64 *rom_nt =
    (const void *)(rom_data + ((const IMAGE_DOS_HEADER *)rom_data)->e_lfanew);
  BOOLEAN wow64 = gen_info.Machine == IMAGE_FILE_MACHINE_I386;
  if (is_dll &&
      !pe_check_genuine_deps(file, gen_data, gen_size, gen_nt, wow64)) {
    IoReleaseFileWindow(gen_ref);
    return STATUS_NOT_SUPPORTED;
  }

  MI_SHADOW_META *meta = build_shadow_meta(
    gen_data, gen_size, &gen_info, gen_nt, rom_data, rom->size, &rom_info,
    rom_nt);
  if (!meta) {
    IoReleaseFileWindow(gen_ref);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  PSECTION backing = nullptr;
  NTSTATUS st =
    MiCreateSourceImageSection(file, rom_pa, rom->size, nullptr, flags, &backing);
  if (!NT_SUCCESS(st)) {
    MiFreeShadowMeta(meta);
    IoReleaseFileWindow(gen_ref);
    return st;
  }
  backing->SystemImage = TRUE;

  PSECTION gen_sec = nullptr;
  st = MiCreateSourceImageSection(file, gen_pa, gen_size, gen_ref, flags,
                                  &gen_sec);
  if (!NT_SUCCESS(st)) {
    ObDereferenceObject(backing);
    MiFreeShadowMeta(meta);
    return st;
  }

  gen_sec->ShadowBacking = backing;
  gen_sec->ShadowMeta = meta;
  *out = gen_sec;
  return STATUS_SUCCESS;
}

static ULONG_PTR shadow_table_lookup(const MI_SHADOW_TABLE *t, ULONG_PTR pc)
{
  if (!t || !t->Capacity)
    return 0;
  ULONG mask = t->Capacity - 1u;
  ULONG slot = shadow_hash(pc, t->Capacity);
  for (ULONG probe = 0; probe < t->Capacity; probe++) {
    ULONG_PTR src =
      __atomic_load_n(&t->Slots[slot].Source, __ATOMIC_ACQUIRE);
    if (!src)
      return 0;
    if (src == pc)
      return __atomic_load_n(&t->Slots[slot].Target, __ATOMIC_RELAXED);
    slot = (slot + 1u) & mask;
  }
  return 0;
}

/* caller holds MiLockAddressSpace. */
static BOOLEAN shadow_table_insert(PMMADDRESS_SPACE as, ULONG_PTR src,
                                   ULONG_PTR dst)
{
  if (!src || !dst)
    return FALSE;
  MI_SHADOW_TABLE *t = as->ShadowTable;
  if (!t || (t->Count + 1u) * 2u >= t->Capacity) {
    ULONG ncap = t ? t->Capacity * 2u : 256u;
    MI_SHADOW_TABLE *nt = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, sizeof(*nt) + (SIZE_T)ncap * sizeof(MI_SHADOW_SLOT),
      SHADOW_TAG);
    if (!nt)
      return FALSE;
    nt->Capacity = ncap;
    if (t) {
      for (ULONG i = 0; i < t->Capacity; i++) {
        ULONG_PTR os = t->Slots[i].Source;
        if (!os)
          continue;
        ULONG slot = shadow_hash(os, ncap);
        while (nt->Slots[slot].Source)
          slot = (slot + 1u) & (ncap - 1u);
        nt->Slots[slot].Target = t->Slots[i].Target;
        nt->Slots[slot].Source = os;
        nt->Count++;
      }
      ExFreePool(t);
    }
    as->ShadowTable = nt;
    t = nt;
  }
  ULONG mask = t->Capacity - 1u;
  ULONG slot = shadow_hash(src, t->Capacity);
  for (ULONG probe = 0; probe < t->Capacity; probe++) {
    ULONG_PTR cur = t->Slots[slot].Source;
    if (!cur) {
      __atomic_store_n(&t->Slots[slot].Target, dst, __ATOMIC_RELAXED);
      __atomic_store_n(&t->Slots[slot].Source, src, __ATOMIC_RELEASE);
      t->Count++;
      return TRUE;
    }
    if (cur == src) {
      __atomic_store_n(&t->Slots[slot].Target, dst, __ATOMIC_RELEASE);
      return TRUE;
    }
    slot = (slot + 1u) & mask;
  }
  return FALSE;
}

/* caller holds MiLockAddressSpace. */
static void shadow_table_remove_range(PMMADDRESS_SPACE as, ULONG_PTR start,
                                      ULONG_PTR end)
{
  MI_SHADOW_TABLE *t = as->ShadowTable;
  if (!t || !t->Count)
    return;
  MI_SHADOW_TABLE *nt = ExAllocatePool2(
    POOL_FLAG_NON_PAGED,
    sizeof(*nt) + (SIZE_T)t->Capacity * sizeof(MI_SHADOW_SLOT), SHADOW_TAG);
  if (!nt)
    return;
  nt->Capacity = t->Capacity;
  for (ULONG i = 0; i < t->Capacity; i++) {
    ULONG_PTR os = t->Slots[i].Source;
    if (!os || (os >= start && os < end))
      continue;
    ULONG slot = shadow_hash(os, nt->Capacity);
    while (nt->Slots[slot].Source)
      slot = (slot + 1u) & (nt->Capacity - 1u);
    nt->Slots[slot].Target = t->Slots[i].Target;
    nt->Slots[slot].Source = os;
    nt->Count++;
  }
  as->ShadowTable = nt;
  ExFreePool(t);
}

typedef struct _MI_SHADOW_COW_PAGE {
  struct _MI_SHADOW_COW_PAGE *Next;
  PMMADDRESS_SPACE As;
  ULONG_PTR Page;
  UCHAR Orig[PAGE_SIZE];
} MI_SHADOW_COW_PAGE;

static MI_SHADOW_COW_PAGE *g_shadow_cow;
static volatile LONG g_shadow_cow_lock;
static volatile ULONG g_shadow_cow_count;

void MiUserShadowNoteCowPage(PMMADDRESS_SPACE as, ULONG_PTR page,
                             ULONG64 orig_pa)
{
  if (!as || !orig_pa)
    return;
  page &= ~(ULONG_PTR)(PAGE_SIZE - 1);
  ULONG64 state = KiAcquireRawLock(&g_shadow_cow_lock);
  for (MI_SHADOW_COW_PAGE *e = g_shadow_cow; e; e = e->Next) {
    if (e->As == as && e->Page == page) {
      KiReleaseRawLock(&g_shadow_cow_lock, state);
      return;
    }
  }
  KiReleaseRawLock(&g_shadow_cow_lock, state);

  MI_SHADOW_COW_PAGE *cp = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*cp),
                                           SHADOW_TAG);
  if (!cp)
    return;
  cp->As = as;
  cp->Page = page;
  memcpy(cp->Orig, HalPhysmap(orig_pa), PAGE_SIZE);

  state = KiAcquireRawLock(&g_shadow_cow_lock);
  for (MI_SHADOW_COW_PAGE *e = g_shadow_cow; e; e = e->Next) {
    if (e->As == as && e->Page == page) {
      KiReleaseRawLock(&g_shadow_cow_lock, state);
      ExFreePool(cp);
      return;
    }
  }
  cp->Next = g_shadow_cow;
  g_shadow_cow = cp;
  __atomic_fetch_add(&g_shadow_cow_count, 1u, __ATOMIC_RELEASE);
  KiReleaseRawLock(&g_shadow_cow_lock, state);
}

static BOOLEAN shadow_cow_copy_window(PMMADDRESS_SPACE as, ULONG_PTR page,
                                      ULONG start_off, ULONG len, PUCHAR out)
{
  if (!__atomic_load_n(&g_shadow_cow_count, __ATOMIC_ACQUIRE))
    return FALSE;
  if (start_off + len > PAGE_SIZE)
    return FALSE;
  ULONG64 state = KiAcquireRawLock(&g_shadow_cow_lock);
  for (MI_SHADOW_COW_PAGE *e = g_shadow_cow; e; e = e->Next) {
    if (e->As == as && e->Page == page) {
      memcpy(out, e->Orig + start_off, len);
      KiReleaseRawLock(&g_shadow_cow_lock, state);
      return TRUE;
    }
  }
  KiReleaseRawLock(&g_shadow_cow_lock, state);
  return FALSE;
}

static void shadow_cow_remove_range(PMMADDRESS_SPACE as, ULONG_PTR start,
                                    ULONG_PTR end)
{
  if (!__atomic_load_n(&g_shadow_cow_count, __ATOMIC_ACQUIRE))
    return;
  MI_SHADOW_COW_PAGE *drop = nullptr;
  ULONG dropped = 0;
  ULONG64 state = KiAcquireRawLock(&g_shadow_cow_lock);
  MI_SHADOW_COW_PAGE **link = &g_shadow_cow;
  while (*link) {
    MI_SHADOW_COW_PAGE *e = *link;
    if (e->As == as && e->Page >= start && e->Page < end) {
      *link = e->Next;
      e->Next = drop;
      drop = e;
      dropped++;
    }
    else {
      link = &e->Next;
    }
  }
  if (dropped)
    __atomic_fetch_sub(&g_shadow_cow_count, dropped, __ATOMIC_RELEASE);
  KiReleaseRawLock(&g_shadow_cow_lock, state);
  while (drop) {
    MI_SHADOW_COW_PAGE *next = drop->Next;
    ExFreePool(drop);
    drop = next;
  }
}

static ULONG64 *trap_reg_slot(PKTRAP_FRAME frame, ULONG reg)
{
  switch (reg & 15u) {
    case X86_RAX: return &frame->Rax;
    case X86_RCX: return &frame->Rcx;
    case X86_RDX: return &frame->Rdx;
    case X86_RBX: return &frame->Rbx;
    case X86_RBP: return &frame->Rbp;
    case X86_RSI: return &frame->Rsi;
    case X86_RDI: return &frame->Rdi;
    case X86_R8:  return &frame->R8;
    case X86_R9:  return &frame->R9;
    case X86_R10: return &frame->R10;
    case X86_R11: return &frame->R11;
    case X86_R12: return &frame->R12;
    case X86_R13: return &frame->R13;
    case X86_R14: return &frame->R14;
    case X86_R15: return &frame->R15;
    default:      return nullptr;
  }
}

static BOOLEAN emulate_shadow_patch(PKTRAP_FRAME frame, ULONG_PTR pc,
                                    BOOLEAN wow64)
{
  for (ULONG hops = 0; hops < 2u; hops++) {
    UCHAR code[16] = {};
    ULONG have = sizeof(code);
    while (have && !NT_SUCCESS(KiCopyFromUser(code, (PVOID)pc, have)))
      have >>= 1;
    if (!have)
      return FALSE;
    if (code[0] == 0xE9u && have >= 5u) {
      LONG rel = 0;
      memcpy(&rel, code + 1, sizeof(rel));
      ULONG_PTR target = pc + 5u + (LONG_PTR)rel;
      if (wow64)
        target &= 0xFFFFFFFFull;
      frame->Rip = target;
      return TRUE;
    }
    if (code[0] == 0xEBu && have >= 2u) {
      SCHAR rel = (SCHAR)code[1];
      ULONG_PTR target = pc + 2u + (LONG_PTR)rel;
      if (wow64)
        target &= 0xFFFFFFFFull;
      if ((target & ~(ULONG_PTR)(PAGE_SIZE - 1)) ==
            (pc & ~(ULONG_PTR)(PAGE_SIZE - 1)) &&
          hops == 0u) {
        pc = target;
        continue;
      }
      frame->Rip = target;
      return TRUE;
    }
    /* the REX.W form reads the same pointer, one byte further on. */
    ULONG rex = !wow64 && code[0] == 0x48u ? 1u : 0u;
    if (have >= rex + 6u && code[rex] == 0xFFu && code[rex + 1u] == 0x25u) {
      LONG disp = 0;
      memcpy(&disp, code + rex + 2u, sizeof(disp));
      if (wow64) {
        ULONG ptr_va = (ULONG)disp;
        ULONG target32 = 0;
        if (!NT_SUCCESS(KiCopyFromUser(&target32, (PVOID)(ULONG_PTR)ptr_va,
                                       sizeof(target32))))
          return FALSE;
        frame->Rip = (ULONG_PTR)target32;
        return TRUE;
      }
      ULONG_PTR ptr_va = pc + rex + 6u + (LONG_PTR)disp;
      ULONG_PTR target = 0;
      if (!NT_SUCCESS(KiCopyFromUser(&target, (PVOID)ptr_va, sizeof(target))))
        return FALSE;
      frame->Rip = target;
      return TRUE;
    }
    if (!wow64 && have >= 12u && code[0] == 0x48u && code[1] == 0xB8u &&
        code[10] == 0xFFu && code[11] == 0xE0u) {
      ULONG64 target = 0;
      memcpy(&target, code + 2, sizeof(target));
      frame->Rax = target;
      frame->Rip = target;
      return TRUE;
    }
    if (!wow64 && have >= 13u && code[0] == 0x49u &&
        (code[1] == 0xBBu || code[1] == 0xBAu) && code[10] == 0x41u &&
        code[11] == 0xFFu &&
        ((code[1] == 0xBBu && code[12] == 0xE3u) ||
         (code[1] == 0xBAu && code[12] == 0xE2u))) {
      ULONG64 target = 0;
      memcpy(&target, code + 2, sizeof(target));
      if (code[1] == 0xBBu)
        frame->R11 = target;
      else
        frame->R10 = target;
      frame->Rip = target;
      return TRUE;
    }
    if (have >= 6u && code[0] == 0x68u && code[5] == 0xC3u) {
      ULONG target32 = 0;
      memcpy(&target32, code + 1, sizeof(target32));
      frame->Rip = (ULONG_PTR)target32;
      return TRUE;
    }
    if (!wow64 && have >= 14u && code[0] == 0x68u && code[5] == 0xC7u &&
        code[6] == 0x44u && code[7] == 0x24u && code[8] == 0x04u &&
        code[13] == 0xC3u) {
      ULONG lo = 0, hi = 0;
      memcpy(&lo, code + 1, sizeof(lo));
      memcpy(&hi, code + 9, sizeof(hi));
      frame->Rip = ((ULONG64)hi << 32) | lo;
      return TRUE;
    }
    if (code[0] == 0xC3u ||
        (have >= 3u && (code[0] == 0x31u || code[0] == 0x33u) &&
         code[1] == 0xC0u && code[2] == 0xC3u) ||
        (have >= 6u && code[0] == 0xB8u && code[5] == 0xC3u) ||
        (!wow64 && have >= 4u && code[0] == 0x48u &&
         (code[1] == 0x31u || code[1] == 0x33u) && code[2] == 0xC0u &&
         code[3] == 0xC3u) ||
        (!wow64 && have >= 11u && code[0] == 0x48u && code[1] == 0xB8u &&
         code[10] == 0xC3u)) {
      ULONG_PTR ret_va = 0;
      SIZE_T step = wow64 ? 4u : 8u;
      if (!NT_SUCCESS(KiCopyFromUser(&ret_va, (PVOID)frame->Rsp, step)))
        return FALSE;
      if (code[0] == 0x31u || code[0] == 0x33u ||
          (code[0] == 0x48u && (code[1] == 0x31u || code[1] == 0x33u))) {
        frame->Rax = 0;
      }
      else if (code[0] == 0xB8u) {
        ULONG imm = 0;
        memcpy(&imm, code + 1, sizeof(imm));
        frame->Rax = imm;
      }
      else if (code[0] == 0x48u && code[1] == 0xB8u) {
        ULONG64 imm = 0;
        memcpy(&imm, code + 2, sizeof(imm));
        frame->Rax = imm;
      }
      frame->Rsp += step;
      frame->Rip = ret_va;
      return TRUE;
    }
    break;
  }
  return FALSE;
}

static BOOLEAN unwind_shadow_prologue(PKTRAP_FRAME frame, const UCHAR *orig,
                                      ULONG len, ULONG_PTR start_va,
                                      BOOLEAN wow64)
{
  struct {
    UCHAR Kind;
    UCHAR Reg;
    ULONG64 Delta;
  } ops[16];
  ULONG nops = 0;
  ULONG at = 0;
  while (at < len) {
    UCHAR buf[16] = {};
    ULONG chunk = len - at;
    if (chunk > sizeof(buf))
      chunk = sizeof(buf);
    memcpy(buf, orig + at, chunk);
    X86Insn insn;
    if (!x86_decode(&insn, buf, start_va + at, wow64 ? 0 : 1) ||
        insn.len == 0 || at + insn.len > len)
      return FALSE;
    if (insn.map == 0 && insn.opcode >= 0x50u && insn.opcode <= 0x57u) {
      if (nops >= RTL_NUMBER_OF(ops))
        return FALSE;
      ops[nops].Kind = 1u;
      ops[nops].Reg =
        (UCHAR)((insn.opcode - 0x50u) | ((insn.rex & 1u) ? 8u : 0u));
      ops[nops].Delta = 0;
      nops++;
    }
    else if (insn.map == 0 && (insn.opcode == 0x83u || insn.opcode == 0x81u) &&
             insn.mod == 3 && insn.rm == X86_RSP &&
             (insn.reg == 5u || insn.reg == 0u)) {
      if (nops >= RTL_NUMBER_OF(ops))
        return FALSE;
      LONGLONG imm = insn.opcode == 0x83u ? (LONGLONG)(SCHAR)insn.imm
                                          : (LONGLONG)(LONG)insn.imm;
      ops[nops].Kind = 2u;
      ops[nops].Reg = 0;
      ops[nops].Delta = insn.reg == 5u ? (ULONG64)imm : (ULONG64)(-imm);
      nops++;
    }
    at += insn.len;
  }
  SIZE_T step = wow64 ? 4u : 8u;
  KTRAP_FRAME saved = *frame;
  for (ULONG i = nops; i > 0; i--) {
    if (ops[i - 1].Kind == 2u) {
      frame->Rsp += ops[i - 1].Delta;
    }
    else if (ops[i - 1].Kind == 1u) {
      ULONG64 val = 0;
      if (!NT_SUCCESS(KiCopyFromUser(&val, (PVOID)frame->Rsp, step))) {
        *frame = saved;
        return FALSE;
      }
      ULONG64 *slot = trap_reg_slot(frame, ops[i - 1].Reg);
      if (slot)
        *slot = val;
      frame->Rsp += step;
    }
  }
  return TRUE;
}

static BOOLEAN pte_allows_shadow_redirect(PMMADDRESS_SPACE as, ULONG_PTR pc,
                                          BOOLEAN *private_out,
                                          ULONG64 *pa_out)
{
  if (private_out)
    *private_out = FALSE;
  if (pa_out)
    *pa_out = 0;
  ULONG64 *pte = MiWalk(as->Root, pc & ~(ULONG_PTR)(PAGE_SIZE - 1), FALSE, 3);
  if (!pte)
    return FALSE;
  ULONG64 v = __atomic_load_n(pte, __ATOMIC_RELAXED);
  if (v & MM_PTE_VALID) {
    if ((v & MM_PTE_SW_SHADOW) == 0 || !MI_PTE_IS_USER(v))
      return FALSE;
    if (private_out)
      *private_out = (v & MM_PTE_SW_SHARED) == 0;
    if (pa_out)
      *pa_out = v & MM_PTE_ADDR_MASK;
    return TRUE;
  }
  if (!(v & MM_SWPTE_COMMITTED) || !(v & MM_SWPTE_SECTION))
    return FALSE;
  ULONG prot = (ULONG)((v & MM_SWPTE_PROT_MASK) >> MM_SWPTE_PROT_SHIFT);
  if ((prot & 0xFFu) == PAGE_NOACCESS || (prot & PAGE_GUARD))
    return FALSE;
  return (prot & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                  PAGE_EXECUTE_WRITECOPY | PAGE_EXECUTE_READWRITE)) != 0;
}

BOOLEAN KiFastUserShadowFault(PKTRAP_FRAME frame)
{
  ULONG_PTR pc = (ULONG_PTR)frame->Rip;
  if (pc != (ULONG_PTR)frame->Cr2 || pc > MIME_USER_ADDRESS_LIMIT)
    return FALSE;
  ULONG64 state = KiDisableInterrupts();
  PMMADDRESS_SPACE as =
    &((PEPROCESS)KiCurrentThread()->ApcStateProcess)->AddressSpace;
  if (!as->Root || !as->ShadowTable) {
    KiRestoreInterrupts(state);
    return FALSE;
  }
  MI_FAULT_GATE_SLOT *slot = &MiFaultGateSlots[KeGetCurrentPrcb()->Number];
  __atomic_store_n(&slot->As, as, __ATOMIC_SEQ_CST);
  if (__atomic_load_n(&as->FaultGate, __ATOMIC_ACQUIRE) & MI_GATE_WRITER) {
    __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
    KiRestoreInterrupts(state);
    return FALSE;
  }
  BOOLEAN priv = FALSE;
  ULONG_PTR target = 0;
  if (pte_allows_shadow_redirect(as, pc, &priv, nullptr) &&
      (!priv || !__atomic_load_n(&g_shadow_cow_count, __ATOMIC_ACQUIRE))) {
    target = shadow_table_lookup(as->ShadowTable, pc);
  }
  __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
  KiRestoreInterrupts(state);
  if (!target)
    return FALSE;
  frame->Rip = target;
  return TRUE;
}

static BOOLEAN alloc_hidden_region(PEPROCESS process, SIZE_T size,
                                   ULONG protect, BOOLEAN below_limit,
                                   ULONG_PTR *va_out)
{
  PVOID base = nullptr;
  SIZE_T sz = size;
  MI_EXTENDED ext = {};
  NTSTATUS st = STATUS_NO_MEMORY;
  if (!below_limit && !process->AddressSpace.AllocationLimit) {
    ext.Lowest = SHADOW_VA_LOWEST;
    ext.Highest = SHADOW_VA_HIGHEST - 1u;
    st = MiAllocateVirtualEx(process, &base, &sz,
                             MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN,
                             protect, 0, &ext);
  }
  if (!NT_SUCCESS(st)) {
    base = nullptr;
    sz = size;
    memset(&ext, 0, sizeof(ext));
    if (below_limit && process->AddressSpace.AllocationLimit)
      ext.Highest = process->AddressSpace.AllocationLimit - 1;
    st = MiAllocateVirtualEx(process, &base, &sz,
                             MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN,
                             protect, 0, &ext);
  }
  if (!NT_SUCCESS(st))
    return FALSE;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  MiLockAddressSpace(as);
  PMMVAD vad = MiFindVad(as, (ULONG_PTR)base);
  if (vad) {
    vad->Flags |= MM_VAD_SHADOW_BACKING;
    MiHideVadFromAvl(as, vad);
  }
  MiUnlockAddressSpace(as);
  *va_out = (ULONG_PTR)base;
  return TRUE;
}

static BOOLEAN ensure_shadow_stubs(PEPROCESS process)
{
  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (as->ShadowStubVa && as->ShadowThunkVa)
    return TRUE;
  BOOLEAN wow64 = PspIsWow64Process(process);
  if (!as->ShadowStubVa) {
    ULONG_PTR stub_va = 0;
    if (!alloc_hidden_region(process, PAGE_SIZE, PAGE_READWRITE, wow64,
                             &stub_va))
      return FALSE;
    static const UCHAR x64_ret_true[] = {0xB8, 0x01, 0x00, 0x00, 0x00, 0xC3};
    static const UCHAR x64_ret_void[] = {0xC3};
    static const UCHAR x64_ret_notimpl[] = {0xB8, 0x01, 0x40, 0x00, 0x80, 0xC3};
    static const UCHAR x86_ret_true[] = {
      0xB8, 0x01, 0x00, 0x00, 0x00, 0xC2, 0x0C, 0x00,
    };
    static const UCHAR x86_ret_void[] = {0xC2, 0x0C, 0x00};
    static const UCHAR x86_ret_notimpl[] = {0xB8, 0x01, 0x40, 0x00, 0x80, 0xC3};
    static const UCHAR x86_pop_notimpl[] = {
      0xB8, 0x01, 0x40, 0x00, 0x80, 0xC2, 0x00, 0x00,
    };
    static const UCHAR x64_ldr_tramp[] = {
      0x31, 0xC9, 0x31, 0xD2, 0x4C, 0x8D, 0x84, 0x24, 0xE0, 0x00, 0x00, 0x00,
      0x4C, 0x8D, 0x8C, 0x24, 0xD8, 0x00, 0x00, 0x00, 0xFF, 0x94, 0x24, 0xC0,
      0x00, 0x00, 0x00, 0x66, 0x0F, 0x6F, 0x44, 0x24, 0x60, 0x66, 0x0F, 0x6F,
      0x4C, 0x24, 0x70, 0x66, 0x0F, 0x6F, 0x94, 0x24, 0x80, 0x00, 0x00, 0x00,
      0x66, 0x0F, 0x6F, 0x9C, 0x24, 0x90, 0x00, 0x00, 0x00, 0x66, 0x0F, 0x6F,
      0xA4, 0x24, 0xA0, 0x00, 0x00, 0x00, 0x66, 0x0F, 0x6F, 0xAC, 0x24, 0xB0,
      0x00, 0x00, 0x00, 0x48, 0x8B, 0x44, 0x24, 0x20, 0x48, 0x8B, 0x4C, 0x24,
      0x28, 0x48, 0x8B, 0x54, 0x24, 0x30, 0x4C, 0x8B, 0x44, 0x24, 0x38, 0x4C,
      0x8B, 0x4C, 0x24, 0x40, 0x4C, 0x8B, 0x54, 0x24, 0x48, 0x4C, 0x8B, 0x5C,
      0x24, 0x50, 0xFF, 0x74, 0x24, 0x58, 0x9D, 0x48, 0x8B, 0xA4, 0x24, 0xD0,
      0x00, 0x00, 0x00, 0xC3,
    };
    static const UCHAR x86_ldr_tramp[] = {
      0x8D, 0x44, 0x24, 0x14, 0x50, 0x8D, 0x44, 0x24, 0x1C, 0x50, 0x6A, 0x00,
      0x6A, 0x00, 0xFF, 0x54, 0x24, 0x1C, 0x8B, 0x04, 0x24, 0x8B, 0x4C, 0x24,
      0x04, 0x8B, 0x54, 0x24, 0x08, 0x8B, 0x64, 0x24, 0x10, 0xC3,
    };
    static const UCHAR x64_call3_tramp[] = {
      0x48, 0x8B, 0x8C, 0x24, 0xE0, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x94, 0x24,
      0xE8, 0x00, 0x00, 0x00, 0x4C, 0x8B, 0x84, 0x24, 0xF0, 0x00, 0x00, 0x00,
      0xFF, 0x94, 0x24, 0xC0, 0x00, 0x00, 0x00, 0x66, 0x0F, 0x6F, 0x44, 0x24,
      0x60, 0x66, 0x0F, 0x6F, 0x4C, 0x24, 0x70, 0x66, 0x0F, 0x6F, 0x94, 0x24,
      0x80, 0x00, 0x00, 0x00, 0x66, 0x0F, 0x6F, 0x9C, 0x24, 0x90, 0x00, 0x00,
      0x00, 0x66, 0x0F, 0x6F, 0xA4, 0x24, 0xA0, 0x00, 0x00, 0x00, 0x66, 0x0F,
      0x6F, 0xAC, 0x24, 0xB0, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x44, 0x24, 0x20,
      0x48, 0x8B, 0x4C, 0x24, 0x28, 0x48, 0x8B, 0x54, 0x24, 0x30, 0x4C, 0x8B,
      0x44, 0x24, 0x38, 0x4C, 0x8B, 0x4C, 0x24, 0x40, 0x4C, 0x8B, 0x54, 0x24,
      0x48, 0x4C, 0x8B, 0x5C, 0x24, 0x50, 0xFF, 0x74, 0x24, 0x58, 0x9D, 0x48,
      0x8B, 0xA4, 0x24, 0xD0, 0x00, 0x00, 0x00, 0xC3,
    };
    UCHAR page[PAGE_SIZE];
    memset(page, 0xCC, sizeof(page));
    memcpy(page + STUB_OFF_X64_RET_TRUE, x64_ret_true, sizeof(x64_ret_true));
    memcpy(page + STUB_OFF_X64_RET_VOID, x64_ret_void, sizeof(x64_ret_void));
    memcpy(page + STUB_OFF_X64_RET_NOTIMPL, x64_ret_notimpl,
           sizeof(x64_ret_notimpl));
    memcpy(page + STUB_OFF_X86_RET_TRUE, x86_ret_true, sizeof(x86_ret_true));
    memcpy(page + STUB_OFF_X86_RET_VOID, x86_ret_void, sizeof(x86_ret_void));
    memcpy(page + STUB_OFF_X86_RET_NOTIMPL, x86_ret_notimpl,
           sizeof(x86_ret_notimpl));
    memcpy(page + STUB_OFF_X64_LDR_TRAMP, x64_ldr_tramp, sizeof(x64_ldr_tramp));
    memcpy(page + STUB_OFF_X86_LDR_TRAMP, x86_ldr_tramp, sizeof(x86_ldr_tramp));
    memcpy(page + STUB_OFF_X64_CALL3_TRAMP, x64_call3_tramp,
           sizeof(x64_call3_tramp));
    for (ULONG pop = 0; pop <= STUB_X86_POP_MAX; pop += 4u) {
      UCHAR *stub = page + STUB_OFF_X86_POP_NOTIMPL +
        pop / 4u * STUB_X86_POP_STRIDE;
      memcpy(stub, x86_pop_notimpl, sizeof(x86_pop_notimpl));
      stub[6] = (UCHAR)pop;
    }
    if (!NT_SUCCESS(KiCopyToUser((PVOID)stub_va, page, sizeof(page))))
      return FALSE;
    PVOID pb = (PVOID)stub_va;
    SIZE_T ps = PAGE_SIZE;
    ULONG old = 0;
    if (!NT_SUCCESS(MiProtectVirtual(process, &pb, &ps, PAGE_EXECUTE_READ, &old)))
      return FALSE;
    __atomic_store_n(&as->ShadowStubVa, stub_va, __ATOMIC_RELEASE);
  }
  if (!as->ShadowThunkVa) {
    ULONG_PTR thunk_va = 0;
    if (!alloc_hidden_region(process, SHADOW_THUNK_PAGES * PAGE_SIZE,
                             PAGE_READONLY, wow64, &thunk_va))
      return FALSE;
    __atomic_store_n(&as->ShadowThunkVa, thunk_va, __ATOMIC_RELEASE);
    as->ShadowThunkNext = 0;
    as->ShadowThunkCap = SHADOW_THUNK_MAX;
  }
  return TRUE;
}

static ULONG_PTR stub_va_of(PMMADDRESS_SPACE as, ULONG offset)
{
  return as->ShadowStubVa + offset;
}

static BOOLEAN read_user_cstr(ULONG_PTR va, char *out, ULONG cap)
{
  if (!cap || !va || va > MIME_USER_ADDRESS_LIMIT)
    return FALSE;
  for (ULONG i = 0; i + 1 < cap; i++) {
    char c = 0;
    if (!NT_SUCCESS(KiCopyFromUser(&c, (PVOID)(va + i), 1)))
      return FALSE;
    out[i] = c;
    if (!c)
      return TRUE;
  }
  out[cap - 1] = 0;
  return FALSE;
}

static BOOLEAN find_user_peb_module(PEPROCESS process, PCSTR dll_name,
                                    PCSTR importer, BOOLEAN wow64,
                                    ULONG_PTR *base_out, char *resolved_out,
                                    ULONG resolved_cap)
{
  *base_out = 0;
  char resolved[96];
  PCSTR target = dll_name;
  if (!_strnicmp(dll_name, "api-", 4) || !_strnicmp(dll_name, "ext-", 4)) {
    PCWSTR host = PspResolveApiSetHost(dll_name, importer);
    if (!host)
      return FALSE;
    ULONG n = 0;
    for (; host[n] && n + 1 < sizeof(resolved); n++)
      resolved[n] = (char)host[n];
    resolved[n] = 0;
    target = resolved;
  }
  if (resolved_out && resolved_cap) {
    SIZE_T n = strlen(target);
    if (n >= resolved_cap)
      n = resolved_cap - 1;
    memcpy(resolved_out, target, n);
    resolved_out[n] = 0;
  }

  if (wow64) {
    ULONG_PTR peb32 = (ULONG_PTR)process->Wow64Peb;
    if (!peb32)
      return FALSE;
    ULONG ldr = 0;
    if (!NT_SUCCESS(KiCopyFromUser(&ldr, (PVOID)(peb32 + 0x0Cu), sizeof(ldr))) ||
        !ldr)
      return FALSE;
    ULONG head = ldr + 0x0Cu;
    ULONG cur = 0;
    if (!NT_SUCCESS(KiCopyFromUser(&cur, (PVOID)(ULONG_PTR)head, sizeof(cur))))
      return FALSE;
    for (ULONG steps = 0; steps < 512u && cur && cur != head; steps++) {
      ULONG next = 0;
      ULONG base = 0;
      SHADOW_UNICODE_STRING32 bname = {};
      if (!NT_SUCCESS(KiCopyFromUser(&next, (PVOID)(ULONG_PTR)cur,
                                     sizeof(next))) ||
          !NT_SUCCESS(KiCopyFromUser(&base, (PVOID)(ULONG_PTR)(cur + 0x18u),
                                     sizeof(base))) ||
          !NT_SUCCESS(KiCopyFromUser(&bname, (PVOID)(ULONG_PTR)(cur + 0x2Cu),
                                     sizeof(bname))))
        break;
      ULONG chars = bname.Length / sizeof(WCHAR);
      if (base && chars && chars < 96u && bname.Buffer) {
        WCHAR buf[96];
        if (NT_SUCCESS(KiCopyFromUser(buf, (PVOID)(ULONG_PTR)bname.Buffer,
                                      bname.Length)) &&
            ascii_eq_wide(target, buf, chars)) {
          *base_out = base;
          return TRUE;
        }
      }
      cur = next;
    }
    return FALSE;
  }

  ULONG_PTR peb = (ULONG_PTR)process->Peb;
  if (!peb)
    return FALSE;
  ULONG_PTR ldr = 0;
  if (!NT_SUCCESS(KiCopyFromUser(&ldr, (PVOID)(peb + 0x18u), sizeof(ldr))) ||
      !ldr)
    return FALSE;
  ULONG_PTR head = ldr + 0x10u;
  ULONG_PTR cur = 0;
  if (!NT_SUCCESS(KiCopyFromUser(&cur, (PVOID)head, sizeof(cur))))
    return FALSE;
  for (ULONG steps = 0; steps < 512u && cur && cur != head; steps++) {
    ULONG_PTR next = 0;
    ULONG_PTR base = 0;
    UNICODE_STRING bname = {};
    if (!NT_SUCCESS(KiCopyFromUser(&next, (PVOID)cur, sizeof(next))) ||
        !NT_SUCCESS(KiCopyFromUser(&base, (PVOID)(cur + 0x30u), sizeof(base))) ||
        !NT_SUCCESS(KiCopyFromUser(&bname, (PVOID)(cur + 0x58u), sizeof(bname))))
      break;
    ULONG chars = bname.Length / sizeof(WCHAR);
    if (base && chars && chars < 96u && bname.Buffer) {
      WCHAR buf[96];
      if (NT_SUCCESS(KiCopyFromUser(buf, bname.Buffer, bname.Length)) &&
          ascii_eq_wide(target, buf, chars)) {
        *base_out = base;
        return TRUE;
      }
    }
    cur = next;
  }
  return FALSE;
}

static MI_SHADOW_MODULE *ensure_shadow_module(PEPROCESS process,
                                              ULONG_PTR genuine_base,
                                              ULONG_PTR genuine_end,
                                              PSECTION gen_sec);

static ULONG_PTR resolve_user_export_depth(PEPROCESS process,
                                           ULONG_PTR mod_base, PCSTR mod_name,
                                           PCSTR sym_name, USHORT ordinal,
                                           BOOLEAN by_ordinal, BOOLEAN wow64,
                                           ULONG depth, char *missing_dll_out,
                                           ULONG missing_cap);

static BOOLEAN find_forwarder_target(PEPROCESS process, const char *fwd,
                                     ULONG dlen, PCSTR importer, BOOLEAN wow64,
                                     ULONG_PTR *base_out, char *actual_out,
                                     ULONG actual_cap)
{
  char fdll[96];
  BOOLEAN had_ext = FALSE;
  if (!format_forwarder_module(fwd, dlen, fdll, sizeof(fdll), &had_ext))
    return FALSE;
  char fres[96] = {};
  if (find_user_peb_module(process, fdll, importer, wow64, base_out, fres,
                           sizeof(fres))) {
    PCSTR act = fres[0] ? fres : fdll;
    if (actual_out && actual_cap) {
      SIZE_T n = strlen(act);
      if (n >= actual_cap)
        n = actual_cap - 1;
      memcpy(actual_out, act, n);
      actual_out[n] = 0;
    }
    return TRUE;
  }
  if (!had_ext && dlen + 5u <= sizeof(fdll)) {
    char fdrv[96];
    char fdrv_res[96] = {};
    memcpy(fdrv, fwd, dlen);
    memcpy(fdrv + dlen, ".drv", 5);
    if (find_user_peb_module(process, fdrv, importer, wow64, base_out, fdrv_res,
                             sizeof(fdrv_res))) {
      PCSTR act = fdrv_res[0] ? fdrv_res : fdrv;
      if (actual_out && actual_cap) {
        SIZE_T n = strlen(act);
        if (n >= actual_cap)
          n = actual_cap - 1;
        memcpy(actual_out, act, n);
        actual_out[n] = 0;
      }
      return TRUE;
    }
    if (!rom_dll_exists(fdll, nullptr, wow64) &&
        rom_dll_exists(fdrv, nullptr, wow64)) {
      if (actual_out && actual_cap) {
        SIZE_T n = strlen(fdrv);
        if (n >= actual_cap)
          n = actual_cap - 1;
        memcpy(actual_out, fdrv, n);
        actual_out[n] = 0;
      }
      return FALSE;
    }
  }
  if (actual_out && actual_cap) {
    PCSTR miss = fres[0] ? fres : fdll;
    SIZE_T n = strlen(miss);
    if (n >= actual_cap)
      n = actual_cap - 1;
    memcpy(actual_out, miss, n);
    actual_out[n] = 0;
  }
  return FALSE;
}

static ULONG_PTR resolve_pe_export_at(PEPROCESS process, ULONG_PTR pe_base,
                                      PCSTR mod_name, PCSTR sym_name,
                                      USHORT ordinal, BOOLEAN by_ordinal,
                                      BOOLEAN wow64, BOOLEAN is_backing,
                                      ULONG depth, char *missing_dll_out,
                                      ULONG missing_cap)
{
  IMAGE_DOS_HEADER dos;
  if (!NT_SUCCESS(KiCopyFromUser(&dos, (PVOID)pe_base, sizeof(dos))) ||
      dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 ||
      dos.e_lfanew > 0x4000)
    return 0;
  IMAGE_DATA_DIRECTORY edir = {};
  if (wow64) {
    IMAGE_NT_HEADERS32 nt32;
    if (!NT_SUCCESS(KiCopyFromUser(&nt32, (PVOID)(pe_base + dos.e_lfanew),
                                   sizeof(nt32))) ||
        nt32.Signature != IMAGE_NT_SIGNATURE ||
        nt32.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
      return 0;
    if (nt32.OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_EXPORT)
      edir = nt32.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
  }
  else {
    IMAGE_NT_HEADERS64 nt64;
    if (!NT_SUCCESS(KiCopyFromUser(&nt64, (PVOID)(pe_base + dos.e_lfanew),
                                   sizeof(nt64))) ||
        nt64.Signature != IMAGE_NT_SIGNATURE ||
        nt64.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
      return 0;
    if (nt64.OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_EXPORT)
      edir = nt64.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
  }
  if (!edir.VirtualAddress || edir.Size < sizeof(SHADOW_EXPORT_DIR))
    return 0;
  SHADOW_EXPORT_DIR exp;
  if (!NT_SUCCESS(KiCopyFromUser(&exp, (PVOID)(pe_base + edir.VirtualAddress),
                                 sizeof(exp))))
    return 0;

  ULONG fn_rva = 0;
  if (by_ordinal) {
    if (ordinal < exp.Base)
      return 0;
    ULONG idx = (ULONG)ordinal - exp.Base;
    if (idx >= exp.NumberOfFunctions)
      return 0;
    if (!NT_SUCCESS(KiCopyFromUser(
          &fn_rva, (PVOID)(pe_base + exp.AddressOfFunctions + idx * 4u),
          sizeof(fn_rva))))
      return 0;
  }
  else {
    ULONG lo = 0;
    ULONG hi = exp.NumberOfNames;
    while (lo < hi) {
      ULONG mid = lo + (hi - lo) / 2;
      ULONG nrva = 0;
      if (!NT_SUCCESS(KiCopyFromUser(
            &nrva, (PVOID)(pe_base + exp.AddressOfNames + mid * 4u),
            sizeof(nrva))))
        return 0;
      char nm[192];
      if (!read_user_cstr(pe_base + nrva, nm, sizeof(nm)))
        return 0;
      int cmp = strcmp(nm, sym_name);
      if (cmp == 0) {
        USHORT oidx = 0;
        if (!NT_SUCCESS(KiCopyFromUser(
              &oidx, (PVOID)(pe_base + exp.AddressOfNameOrdinals + mid * 2u),
              sizeof(oidx))) ||
            oidx >= exp.NumberOfFunctions)
          return 0;
        if (!NT_SUCCESS(KiCopyFromUser(
              &fn_rva, (PVOID)(pe_base + exp.AddressOfFunctions + oidx * 4u),
              sizeof(fn_rva))))
          return 0;
        break;
      }
      if (cmp < 0)
        lo = mid + 1;
      else
        hi = mid;
    }
    if (!fn_rva && wow64 && is_backing) {
      SIZE_T slen = strlen(sym_name);
      for (ULONG i = 0; i < exp.NumberOfNames; i++) {
        ULONG nrva = 0;
        if (!NT_SUCCESS(KiCopyFromUser(
              &nrva, (PVOID)(pe_base + exp.AddressOfNames + i * 4u),
              sizeof(nrva))))
          break;
        char nm[192];
        if (!read_user_cstr(pe_base + nrva, nm, sizeof(nm)))
          continue;
        if (nm[0] != '_' || strncmp(nm + 1, sym_name, slen) != 0 ||
            nm[1 + slen] != '@' || nm[2 + slen] < '0' || nm[2 + slen] > '9')
          continue;
        BOOLEAN digits = TRUE;
        for (const char *p = nm + 2 + slen; *p; p++) {
          if (*p < '0' || *p > '9') {
            digits = FALSE;
            break;
          }
        }
        if (!digits)
          continue;
        USHORT oidx = 0;
        if (NT_SUCCESS(KiCopyFromUser(
              &oidx, (PVOID)(pe_base + exp.AddressOfNameOrdinals + i * 2u),
              sizeof(oidx))) &&
            oidx < exp.NumberOfFunctions) {
          KiCopyFromUser(&fn_rva,
                         (PVOID)(pe_base + exp.AddressOfFunctions + oidx * 4u),
                         sizeof(fn_rva));
        }
        break;
      }
    }
  }
  if (!fn_rva)
    return 0;

  if (fn_rva >= edir.VirtualAddress &&
      fn_rva < edir.VirtualAddress + edir.Size) {
    char fwd[192];
    if (!read_user_cstr(pe_base + fn_rva, fwd, sizeof(fwd)))
      return 0;
    char *dot = strrchr(fwd, '.');
    if (!dot || dot == fwd || !dot[1])
      return 0;
    ULONG dlen = (ULONG)(dot - fwd);
    PCSTR fsym = dot + 1;
    BOOLEAN ford = fsym[0] == '#';
    USHORT ford_val = 0;
    if (ford) {
      ULONG v = 0;
      for (PCSTR p = fsym + 1; *p >= '0' && *p <= '9'; p++)
        v = v * 10u + (ULONG)(*p - '0');
      ford_val = (USHORT)v;
    }
    ULONG_PTR fbase = 0;
    char factual[96] = {};
    if (!find_forwarder_target(process, fwd, dlen, mod_name, wow64, &fbase,
                               factual, sizeof(factual))) {
      if (missing_dll_out && missing_cap && factual[0]) {
        SIZE_T n = strlen(factual);
        if (n >= missing_cap)
          n = missing_cap - 1;
        memcpy(missing_dll_out, factual, n);
        missing_dll_out[n] = 0;
      }
      return 0;
    }
    return resolve_user_export_depth(process, fbase, factual,
                                     ford ? nullptr : fsym, ford_val, ford,
                                     wow64, depth + 1u, missing_dll_out,
                                     missing_cap);
  }

  ULONG_PTR addr = pe_base + fn_rva;
  if (is_backing)
    return addr;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  MiLockAddressSpace(as);
  ULONG_PTR direct = shadow_table_lookup(as->ShadowTable, addr);
  MiUnlockAddressSpace(as);
  return direct ? direct : addr;
}

static ULONG_PTR resolve_user_export_depth(PEPROCESS process,
                                           ULONG_PTR mod_base, PCSTR mod_name,
                                           PCSTR sym_name, USHORT ordinal,
                                           BOOLEAN by_ordinal, BOOLEAN wow64,
                                           ULONG depth, char *missing_dll_out,
                                           ULONG missing_cap)
{
  if (depth > 8u || !mod_base)
    return 0;

  /* Check shadowed backing first to break mutual forwarder loops. */
  PMMADDRESS_SPACE as = &process->AddressSpace;
  ULONG_PTR gbase = 0;
  ULONG_PTR gend = 0;
  PSECTION gsec = nullptr;
  MiLockAddressSpace(as);
  PMMVAD vad = MiFindVad(as, mod_base);
  if (vad && (vad->Flags & MM_VAD_GENUINE_SHADOW) && vad->StartVa == mod_base &&
      vad->Section && vad->Section->ShadowBacking && vad->Section->ShadowMeta &&
      !vad->Section->ShadowMeta->IsExe) {
    gbase = vad->StartVa;
    gend = vad->EndVa;
    gsec = vad->Section;
    ObReferenceObject(gsec);
  }
  MiUnlockAddressSpace(as);

  if (gsec) {
    MI_SHADOW_MODULE *bmod = ensure_shadow_module(process, gbase, gend, gsec);
    ObDereferenceObject(gsec);
    if (bmod && bmod->BackingBase) {
      char bmiss[64] = {};
      ULONG_PTR baddr = resolve_pe_export_at(
        process, bmod->BackingBase, mod_name, sym_name, ordinal, by_ordinal,
        wow64, TRUE, depth, bmiss, sizeof(bmiss));
      if (baddr)
        return baddr;
      if (bmiss[0]) {
        if (missing_dll_out && missing_cap) {
          SIZE_T n = strlen(bmiss);
          if (n >= missing_cap)
            n = missing_cap - 1;
          memcpy(missing_dll_out, bmiss, n);
          missing_dll_out[n] = 0;
        }
        return 0;
      }
    }
  }

  return resolve_pe_export_at(process, mod_base, mod_name, sym_name, ordinal,
                              by_ordinal, wow64, FALSE, depth, missing_dll_out,
                              missing_cap);
}

static BOOLEAN write_user_iat_slot(PEPROCESS process, ULONG_PTR iat_va,
                                   ULONG_PTR val, BOOLEAN wow64)
{
  SIZE_T width = wow64 ? sizeof(ULONG) : sizeof(ULONG64);
  ULONG v32 = (ULONG)val;
  ULONG64 v64 = (ULONG64)val;
  const void *src = wow64 ? (const void *)&v32 : (const void *)&v64;
  if (NT_SUCCESS(KiCopyToUser((PVOID)iat_va, src, width)))
    return TRUE;
  PVOID base = (PVOID)iat_va;
  SIZE_T sz = width;
  ULONG old = 0;
  if (!NT_SUCCESS(MiProtectVirtual(process, &base, &sz, PAGE_READWRITE, &old)))
    return FALSE;
  NTSTATUS st = KiCopyToUser((PVOID)iat_va, src, width);
  ULONG dummy = 0;
  MiProtectVirtual(process, &base, &sz, old, &dummy);
  return NT_SUCCESS(st);
}

static MI_SHADOW_LAZY_DLL *get_lazy_dll(MI_SHADOW_MODULE *mod, PCSTR dll_name)
{
  for (MI_SHADOW_LAZY_DLL *d = mod->LazyDlls; d; d = d->Next) {
    if (!_stricmp(d->DllName, dll_name))
      return d;
  }
  MI_SHADOW_LAZY_DLL *d =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*d), SHADOW_TAG);
  if (!d)
    return nullptr;
  SIZE_T n = strlen(dll_name);
  if (n >= sizeof(d->DllName))
    n = sizeof(d->DllName) - 1;
  memcpy(d->DllName, dll_name, n);
  d->DllName[n] = 0;
  d->Next = mod->LazyDlls;
  mod->LazyDlls = d;
  return d;
}

static UCHAR thread_start_arg_index(PCSTR sym_name)
{
  if (!sym_name)
    return 0;
  if (!strcmp(sym_name, "CreateThread"))
    return 3;
  if (!strcmp(sym_name, "CreateRemoteThread") ||
      !strcmp(sym_name, "CreateRemoteThreadEx"))
    return 4;
  if (!strcmp(sym_name, "NtCreateThreadEx") ||
      !strcmp(sym_name, "ZwCreateThreadEx"))
    return 5;
  if (!strcmp(sym_name, "RtlCreateUserThread"))
    return 7;
  return 0;
}

static void bind_thread_start_arg(PEPROCESS process, PKTRAP_FRAME frame,
                                  UCHAR arg_index, BOOLEAN wow64)
{
  if (!arg_index)
    return;
  if (wow64) {
    ULONG_PTR slot_va = (ULONG_PTR)(ULONG)frame->Rsp + (ULONG_PTR)arg_index * 4u;
    ULONG raw = 0;
    if (!NT_SUCCESS(KiCopyFromUser(&raw, (PVOID)slot_va, sizeof(raw))) || !raw)
      return;
    ULONG_PTR bound = MiUserShadowBindBackingTarget(process, (ULONG_PTR)raw);
    if (bound != (ULONG_PTR)raw && bound <= 0xFFFFFFFFull) {
      ULONG b32 = (ULONG)bound;
      KiCopyToUser((PVOID)slot_va, &b32, sizeof(b32));
    }
    return;
  }
  if (arg_index == 3) {
    frame->R8 = (ULONG64)MiUserShadowBindBackingTarget(process,
                                                       (ULONG_PTR)frame->R8);
    return;
  }
  if (arg_index == 4) {
    frame->R9 = (ULONG64)MiUserShadowBindBackingTarget(process,
                                                       (ULONG_PTR)frame->R9);
    return;
  }
  ULONG_PTR slot_va = (ULONG_PTR)frame->Rsp + (ULONG_PTR)arg_index * 8u;
  ULONG64 raw = 0;
  if (!NT_SUCCESS(KiCopyFromUser(&raw, (PVOID)slot_va, sizeof(raw))) || !raw)
    return;
  ULONG64 bound = (ULONG64)MiUserShadowBindBackingTarget(process,
                                                         (ULONG_PTR)raw);
  if (bound != raw)
    KiCopyToUser((PVOID)slot_va, &bound, sizeof(bound));
}

static ULONG_PTR add_lazy_slot(PMMADDRESS_SPACE as, MI_SHADOW_MODULE *mod,
                               MI_SHADOW_LAZY_DLL *dll, ULONG_PTR iat_va,
                               PCSTR sym_name, USHORT ordinal,
                               BOOLEAN by_ordinal, BOOLEAN wow64,
                               UCHAR start_arg_index, ULONG_PTR resolved_target)
{
  if (as->ShadowThunkNext >= as->ShadowThunkCap)
    return 0;
  if (mod->LazySlotCount == mod->LazySlotCap) {
    ULONG ncap = mod->LazySlotCap ? mod->LazySlotCap * 2u : 32u;
    MI_SHADOW_LAZY_SLOT *ns = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, (SIZE_T)ncap * sizeof(*ns), SHADOW_TAG);
    if (!ns)
      return 0;
    if (mod->LazySlots) {
      memcpy(ns, mod->LazySlots, (SIZE_T)mod->LazySlotCount * sizeof(*ns));
      ExFreePool(mod->LazySlots);
    }
    mod->LazySlots = ns;
    mod->LazySlotCap = ncap;
  }
  char *copy = nullptr;
  if (!by_ordinal && sym_name) {
    SIZE_T n = strlen(sym_name) + 1;
    copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, n, SHADOW_TAG);
    if (!copy)
      return 0;
    memcpy(copy, sym_name, n);
  }
  ULONG_PTR thunk =
    as->ShadowThunkVa + (ULONG_PTR)as->ShadowThunkNext * SHADOW_THUNK_STRIDE;
  as->ShadowThunkNext++;
  MI_SHADOW_LAZY_SLOT *s = &mod->LazySlots[mod->LazySlotCount++];
  s->ThunkVa = thunk;
  s->IatVa = iat_va;
  s->ResolvedTarget = resolved_target;
  s->Dll = dll;
  s->SymName = copy;
  s->Ordinal = ordinal;
  s->StartArgIndex = start_arg_index;
  s->ByOrdinal = by_ordinal;
  s->IsWow64 = wow64;
  s->Resolved = resolved_target != 0;
  return thunk;
}

static BOOLEAN snap_backing_imports(PEPROCESS process, MI_SHADOW_MODULE *mod)
{
  PMMADDRESS_SPACE as = &process->AddressSpace;
  ULONG_PTR base = mod->BackingBase;
  BOOLEAN wow64 = mod->IsWow64;
  IMAGE_DOS_HEADER dos;
  if (!NT_SUCCESS(KiCopyFromUser(&dos, (PVOID)base, sizeof(dos))) ||
      dos.e_magic != IMAGE_DOS_SIGNATURE)
    return FALSE;

  IMAGE_DATA_DIRECTORY imp = {};
  if (wow64) {
    IMAGE_NT_HEADERS32 nt32;
    if (!NT_SUCCESS(KiCopyFromUser(&nt32, (PVOID)(base + dos.e_lfanew),
                                   sizeof(nt32))))
      return FALSE;
    if (nt32.OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_IMPORT)
      imp = nt32.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  }
  else {
    IMAGE_NT_HEADERS64 nt64;
    if (!NT_SUCCESS(KiCopyFromUser(&nt64, (PVOID)(base + dos.e_lfanew),
                                   sizeof(nt64))))
      return FALSE;
    if (nt64.OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_IMPORT)
      imp = nt64.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  }
  if (!imp.VirtualAddress || !imp.Size)
    return TRUE;

  ULONG_PTR notimpl = stub_va_of(
    as, wow64 ? STUB_OFF_X86_RET_NOTIMPL : STUB_OFF_X64_RET_NOTIMPL);
  ULONG step = wow64 ? 4u : 8u;

  for (ULONG off = 0; off + sizeof(SHADOW_IMPORT_DESC) <= imp.Size;
       off += sizeof(SHADOW_IMPORT_DESC)) {
    SHADOW_IMPORT_DESC d;
    if (!NT_SUCCESS(KiCopyFromUser(&d, (PVOID)(base + imp.VirtualAddress + off),
                                   sizeof(d))))
      return FALSE;
    if (!d.Name && !d.FirstThunk && !d.OriginalFirstThunk)
      break;
    if (!d.Name || !d.FirstThunk)
      continue;
    char dll_name[96];
    if (!read_user_cstr(base + d.Name, dll_name, sizeof(dll_name)))
      return FALSE;

    ULONG_PTR dep_base = 0;
    char dep_resolved[96] = {};
    BOOLEAN loaded = find_user_peb_module(process, dll_name, nullptr, wow64,
                                          &dep_base, dep_resolved,
                                          sizeof(dep_resolved));
    PCSTR dep_actual = dep_resolved[0] ? dep_resolved : dll_name;
    MI_SHADOW_LAZY_DLL *lazy_dll =
      loaded ? nullptr : get_lazy_dll(mod, dep_actual);

    ULONG ilt_rva = d.OriginalFirstThunk ? d.OriginalFirstThunk : d.FirstThunk;
    for (ULONG i = 0; i < 4096u; i++) {
      ULONG64 thunk = 0;
      if (wow64) {
        ULONG t32 = 0;
        if (!NT_SUCCESS(KiCopyFromUser(&t32, (PVOID)(base + ilt_rva + i * step),
                                       sizeof(t32))))
          return FALSE;
        thunk = t32;
      }
      else {
        if (!NT_SUCCESS(KiCopyFromUser(
              &thunk, (PVOID)(base + ilt_rva + i * step), sizeof(thunk))))
          return FALSE;
      }
      if (!thunk)
        break;
      ULONG_PTR iat_va = base + d.FirstThunk + i * step;
      BOOLEAN by_ord =
        wow64 ? ((thunk & 0x80000000ull) != 0) : ((thunk & (1ull << 63)) != 0);
      USHORT ord = (USHORT)(thunk & 0xFFFFu);
      char sym[192] = {};
      if (!by_ord) {
        ULONG_PTR hint_va = base + (ULONG)(thunk & 0x7FFFFFFFull);
        if (!read_user_cstr(hint_va + 2u, sym, sizeof(sym)))
          return FALSE;
      }

      UCHAR start_arg = by_ord ? 0 : thread_start_arg_index(sym);
      ULONG_PTR target = 0;
      if (loaded) {
        char missing_fwd[64] = {};
        target = resolve_user_export_depth(
          process, dep_base, dep_actual, by_ord ? nullptr : sym, ord, by_ord,
          wow64, 0, missing_fwd, sizeof(missing_fwd));
        if (start_arg) {
          MI_SHADOW_LAZY_DLL *fd = get_lazy_dll(mod, dep_actual);
          if (fd) {
            target = add_lazy_slot(as, mod, fd, iat_va, sym, ord, FALSE, wow64,
                                   start_arg, target);
          }
        }
        else if (!target && missing_fwd[0]) {
          MI_SHADOW_LAZY_DLL *fd = get_lazy_dll(mod, dep_actual);
          if (fd) {
            target = add_lazy_slot(as, mod, fd, iat_va, by_ord ? nullptr : sym,
                                   ord, by_ord, wow64, 0, 0);
          }
        }
        if (!target)
          target = notimpl;
      }
      else if (lazy_dll) {
        target = add_lazy_slot(as, mod, lazy_dll, iat_va,
                               by_ord ? nullptr : sym, ord, by_ord, wow64,
                               start_arg, 0);
        if (!target)
          target = notimpl;
      }
      else {
        target = notimpl;
      }
      if (!write_user_iat_slot(process, iat_va, target, wow64))
        return FALSE;
    }
  }
  return TRUE;
}

static BOOLEAN setup_ldr_trampoline(PEPROCESS process, PKTRAP_FRAME frame,
                                    PCSTR dll_name, BOOLEAN wow64)
{
  ULONG_PTR ntdll_base = 0;
  if (!find_user_peb_module(process, "ntdll.dll", nullptr, wow64, &ntdll_base,
                            nullptr, 0))
    return FALSE;
  ULONG_PTR ldr_load = resolve_user_export_depth(
    process, ntdll_base, "ntdll.dll", "LdrLoadDll", 0, FALSE, wow64, 0,
    nullptr, 0);
  if (!ldr_load)
    return FALSE;

  WCHAR wname[64] = {};
  ULONG chars = 0;
  for (; dll_name[chars] && chars + 1 < RTL_NUMBER_OF(wname); chars++)
    wname[chars] = (WCHAR)(UCHAR)dll_name[chars];
  wname[chars] = 0;

  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (wow64) {
    ULONG orig_esp = (ULONG)frame->Rsp;
    if (orig_esp < 0x10000u)
      return FALSE;
    ULONG new_esp = (orig_esp - 0x100u) & ~0xFu;
    ULONG resume = (ULONG)frame->Rip;
    if (!NT_SUCCESS(KiCopyToUser((PVOID)(ULONG_PTR)(orig_esp - 4u), &resume,
                                 sizeof(resume))))
      return FALSE;
    UCHAR buf[0xA0] = {};
    ULONG eax = (ULONG)frame->Rax;
    ULONG ecx = (ULONG)frame->Rcx;
    ULONG edx = (ULONG)frame->Rdx;
    ULONG fn = (ULONG)ldr_load;
    ULONG ret_esp = orig_esp - 4u;
    SHADOW_UNICODE_STRING32 us = {
      (USHORT)(chars * sizeof(WCHAR)),
      (USHORT)((chars + 1u) * sizeof(WCHAR)),
      new_esp + 0x20u,
    };
    memcpy(buf + 0x00u, &eax, 4);
    memcpy(buf + 0x04u, &ecx, 4);
    memcpy(buf + 0x08u, &edx, 4);
    memcpy(buf + 0x0Cu, &fn, 4);
    memcpy(buf + 0x10u, &ret_esp, 4);
    memcpy(buf + 0x18u, &us, sizeof(us));
    memcpy(buf + 0x20u, wname, (chars + 1u) * sizeof(WCHAR));
    if (!NT_SUCCESS(KiCopyToUser((PVOID)(ULONG_PTR)new_esp, buf, sizeof(buf))))
      return FALSE;
    frame->Rsp = new_esp;
    frame->Rip = stub_va_of(as, STUB_OFF_X86_LDR_TRAMP);
    return TRUE;
  }

  ULONG64 orig_rsp = frame->Rsp;
  if (orig_rsp < 0x10000ull || orig_rsp > MIME_USER_ADDRESS_LIMIT)
    return FALSE;
  ULONG64 new_rsp = (orig_rsp - 0x180ull) & ~0xFull;
  ULONG64 resume = frame->Rip;
  if (!NT_SUCCESS(KiCopyToUser((PVOID)(orig_rsp - 8ull), &resume,
                               sizeof(resume))))
    return FALSE;

  UCHAR buf[0x170] = {};
  ULONG64 ret_rsp = orig_rsp - 8ull;
  UNICODE_STRING us = {
    (USHORT)(chars * sizeof(WCHAR)),
    (USHORT)((chars + 1u) * sizeof(WCHAR)),
    (PWSTR)(new_rsp + 0xF0ull),
  };
  memcpy(buf + 0x20u, &frame->Rax, 8);
  memcpy(buf + 0x28u, &frame->Rcx, 8);
  memcpy(buf + 0x30u, &frame->Rdx, 8);
  memcpy(buf + 0x38u, &frame->R8, 8);
  memcpy(buf + 0x40u, &frame->R9, 8);
  memcpy(buf + 0x48u, &frame->R10, 8);
  memcpy(buf + 0x50u, &frame->R11, 8);
  memcpy(buf + 0x58u, &frame->Rflags, 8);
  memcpy(buf + 0x60u, &frame->Xmm[0], 16);
  memcpy(buf + 0x70u, &frame->Xmm[1], 16);
  memcpy(buf + 0x80u, &frame->Xmm[2], 16);
  memcpy(buf + 0x90u, &frame->Xmm[3], 16);
  memcpy(buf + 0xA0u, &frame->Xmm[4], 16);
  memcpy(buf + 0xB0u, &frame->Xmm[5], 16);
  memcpy(buf + 0xC0u, &ldr_load, 8);
  memcpy(buf + 0xC8u, &resume, 8);
  memcpy(buf + 0xD0u, &ret_rsp, 8);
  memcpy(buf + 0xE0u, &us, sizeof(us));
  memcpy(buf + 0xF0u, wname, (chars + 1u) * sizeof(WCHAR));
  if (!NT_SUCCESS(KiCopyToUser((PVOID)new_rsp, buf, sizeof(buf))))
    return FALSE;
  frame->Rsp = new_rsp;
  frame->Rip = stub_va_of(as, STUB_OFF_X64_LDR_TRAMP);
  return TRUE;
}

static BOOLEAN setup_call3_trampoline(PEPROCESS process, PKTRAP_FRAME frame,
                                      ULONG_PTR fn_va, ULONG64 arg1,
                                      ULONG64 arg2, ULONG64 arg3,
                                      ULONG64 resume_va)
{
  ULONG64 orig_rsp = frame->Rsp;
  if (orig_rsp < 0x10000ull || orig_rsp > MIME_USER_ADDRESS_LIMIT)
    return FALSE;
  ULONG64 new_rsp = (orig_rsp - 0x180ull) & ~0xFull;
  if (!NT_SUCCESS(KiCopyToUser((PVOID)(orig_rsp - 8ull), &resume_va,
                               sizeof(resume_va))))
    return FALSE;

  UCHAR buf[0x100] = {};
  ULONG64 ret_rsp = orig_rsp - 8ull;
  memcpy(buf + 0x20u, &frame->Rax, 8);
  memcpy(buf + 0x28u, &frame->Rcx, 8);
  memcpy(buf + 0x30u, &frame->Rdx, 8);
  memcpy(buf + 0x38u, &frame->R8, 8);
  memcpy(buf + 0x40u, &frame->R9, 8);
  memcpy(buf + 0x48u, &frame->R10, 8);
  memcpy(buf + 0x50u, &frame->R11, 8);
  memcpy(buf + 0x58u, &frame->Rflags, 8);
  memcpy(buf + 0x60u, &frame->Xmm[0], 16);
  memcpy(buf + 0x70u, &frame->Xmm[1], 16);
  memcpy(buf + 0x80u, &frame->Xmm[2], 16);
  memcpy(buf + 0x90u, &frame->Xmm[3], 16);
  memcpy(buf + 0xA0u, &frame->Xmm[4], 16);
  memcpy(buf + 0xB0u, &frame->Xmm[5], 16);
  memcpy(buf + 0xC0u, &fn_va, 8);
  memcpy(buf + 0xC8u, &resume_va, 8);
  memcpy(buf + 0xD0u, &ret_rsp, 8);
  memcpy(buf + 0xE0u, &arg1, 8);
  memcpy(buf + 0xE8u, &arg2, 8);
  memcpy(buf + 0xF0u, &arg3, 8);
  if (!NT_SUCCESS(KiCopyToUser((PVOID)new_rsp, buf, sizeof(buf))))
    return FALSE;
  frame->Rsp = new_rsp;
  frame->Rip = stub_va_of(&process->AddressSpace, STUB_OFF_X64_CALL3_TRAMP);
  return TRUE;
}

static MI_SHADOW_MODULE *find_backing_owner(PMMADDRESS_SPACE as,
                                            ULONG_PTR target)
{
  for (MI_SHADOW_MODULE *m = as->ShadowModules; m; m = m->Next) {
    if (m->BackingBase && target >= m->BackingBase && target < m->BackingEnd)
      return m;
  }
  return nullptr;
}

static BOOLEAN try_register_backing_pdata(PEPROCESS process,
                                          PKTRAP_FRAME frame,
                                          MI_SHADOW_MODULE *mod,
                                          ULONG_PTR target)
{
  if (mod->IsWow64 || !mod->PdataVa || !mod->PdataCount || mod->PdataRegistered)
    return FALSE;
  ULONG_PTR peb = (ULONG_PTR)process->Peb;
  if (!peb)
    return FALSE;
  ULONG_PTR heap = 0;
  if (!NT_SUCCESS(KiCopyFromUser(
        &heap, (PVOID)(peb + offsetof(PEB, ProcessHeap)), sizeof(heap))) ||
      !heap)
    return FALSE;
  ULONG_PTR ntdll_base = 0;
  if (!find_user_peb_module(process, "ntdll.dll", nullptr, FALSE, &ntdll_base,
                            nullptr, 0))
    return FALSE;
  ULONG_PTR add_fn = resolve_pe_export_at(
    process, ntdll_base, "ntdll.dll", "RtlAddFunctionTable", 0, FALSE, FALSE,
    FALSE, 0, nullptr, 0);
  if (!add_fn)
    return FALSE;
  mod->PdataRegistered = TRUE;
  if (setup_call3_trampoline(process, frame, add_fn, mod->PdataVa,
                             mod->PdataCount, mod->BackingBase, target))
    return TRUE;
  mod->PdataRegistered = FALSE;
  return FALSE;
}

static BOOLEAN handle_lazy_thunk(PEPROCESS process, PKTRAP_FRAME frame,
                                 ULONG_PTR pc)
{
  PMMADDRESS_SPACE as = &process->AddressSpace;
  MI_SHADOW_MODULE *owner = nullptr;
  MI_SHADOW_LAZY_SLOT *hit = nullptr;
  for (MI_SHADOW_MODULE *m = as->ShadowModules; m && !hit; m = m->Next) {
    for (ULONG i = 0; i < m->LazySlotCount; i++) {
      if (m->LazySlots[i].ThunkVa == pc) {
        owner = m;
        hit = &m->LazySlots[i];
        break;
      }
    }
  }
  if (!hit || !hit->Dll)
    return FALSE;

  BOOLEAN wow64 = hit->IsWow64;
  ULONG_PTR notimpl = stub_va_of(
    as, wow64 ? STUB_OFF_X86_RET_NOTIMPL : STUB_OFF_X64_RET_NOTIMPL);
  if (hit->StartArgIndex && hit->ResolvedTarget) {
    bind_thread_start_arg(process, frame, hit->StartArgIndex, wow64);
    MI_SHADOW_MODULE *target_mod =
      find_backing_owner(as, hit->ResolvedTarget);
    if (!target_mod || !try_register_backing_pdata(process, frame, target_mod,
                                                   hit->ResolvedTarget))
      frame->Rip = hit->ResolvedTarget;
    return TRUE;
  }
  ULONG_PTR dep_base = 0;
  char dep_res[96] = {};
  if (!find_user_peb_module(process, hit->Dll->DllName, nullptr, wow64,
                            &dep_base, dep_res, sizeof(dep_res))) {
    if (!hit->Dll->LoadAttempted) {
      hit->Dll->LoadAttempted = TRUE;
      PCSTR load_name = dep_res[0] ? dep_res : hit->Dll->DllName;
      if (setup_ldr_trampoline(process, frame, load_name, wow64))
        return TRUE;
    }
    if (!hit->StartArgIndex)
      write_user_iat_slot(process, hit->IatVa, notimpl, wow64);
    else
      hit->ResolvedTarget = notimpl;
    hit->Resolved = TRUE;
    frame->Rip = notimpl;
    return TRUE;
  }

  PCSTR dep_actual = dep_res[0] ? dep_res : hit->Dll->DllName;
  ULONG_PTR hit_target = 0;
  for (ULONG i = 0; i < owner->LazySlotCount; i++) {
    MI_SHADOW_LAZY_SLOT *s = &owner->LazySlots[i];
    if (s->Resolved || s->Dll != hit->Dll)
      continue;
    char missing_fwd[64] = {};
    ULONG_PTR tgt = resolve_user_export_depth(
      process, dep_base, dep_actual, s->ByOrdinal ? nullptr : s->SymName,
      s->Ordinal, s->ByOrdinal, s->IsWow64, 0, missing_fwd,
      sizeof(missing_fwd));
    if (!tgt && missing_fwd[0]) {
      if (s != hit)
        continue;
      MI_SHADOW_LAZY_DLL *fd = get_lazy_dll(owner, missing_fwd);
      if (fd && !fd->LoadAttempted) {
        fd->LoadAttempted = TRUE;
        if (setup_ldr_trampoline(process, frame, missing_fwd, wow64))
          return TRUE;
      }
    }
    if (!tgt)
      tgt = notimpl;
    if (s->StartArgIndex)
      s->ResolvedTarget = tgt;
    else
      write_user_iat_slot(process, s->IatVa, tgt, s->IsWow64);
    s->Resolved = TRUE;
    if (s == hit)
      hit_target = tgt;
  }
  if (hit->StartArgIndex)
    bind_thread_start_arg(process, frame, hit->StartArgIndex, wow64);
  ULONG_PTR final_target = hit_target ? hit_target : notimpl;
  MI_SHADOW_MODULE *target_mod = find_backing_owner(as, final_target);
  if (!target_mod ||
      !try_register_backing_pdata(process, frame, target_mod, final_target))
    frame->Rip = final_target;
  return TRUE;
}

static void free_shadow_module_data(MI_SHADOW_MODULE *mod)
{
  if (!mod)
    return;
  if (mod->LazySlots) {
    for (ULONG i = 0; i < mod->LazySlotCount; i++) {
      if (mod->LazySlots[i].SymName)
        ExFreePool(mod->LazySlots[i].SymName);
    }
    ExFreePool(mod->LazySlots);
  }
  while (mod->LazyDlls) {
    MI_SHADOW_LAZY_DLL *d = mod->LazyDlls;
    mod->LazyDlls = d->Next;
    ExFreePool(d);
  }
  if (mod->DynBinds)
    ExFreePool(mod->DynBinds);
  ExFreePool(mod);
}

static void read_backing_pdata(MI_SHADOW_MODULE *mod)
{
  if (mod->IsWow64 || !mod->BackingBase)
    return;
  IMAGE_DOS_HEADER dos;
  if (!NT_SUCCESS(KiCopyFromUser(&dos, (PVOID)mod->BackingBase, sizeof(dos))) ||
      dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 ||
      dos.e_lfanew > 0x4000)
    return;
  IMAGE_NT_HEADERS64 nt64;
  ULONG_PTR nt_va = mod->BackingBase + dos.e_lfanew;
  if (!NT_SUCCESS(KiCopyFromUser(&nt64, (PVOID)nt_va, sizeof(nt64))) ||
      nt64.Signature != IMAGE_NT_SIGNATURE ||
      nt64.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
    return;
  if (nt64.OptionalHeader.NumberOfRvaAndSizes <=
      IMAGE_DIRECTORY_ENTRY_EXCEPTION)
    return;
  IMAGE_DATA_DIRECTORY exc =
    nt64.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
  if (exc.VirtualAddress && exc.Size >= 12u) {
    mod->PdataVa = mod->BackingBase + exc.VirtualAddress;
    mod->PdataCount = exc.Size / 12u;
  }
}

static void insert_meta_entries(PMMADDRESS_SPACE as, MI_SHADOW_MODULE *mod,
                                const MI_SHADOW_META *meta)
{
  ULONG_PTR ret_true = stub_va_of(
    as, meta->IsWow64 ? STUB_OFF_X86_RET_TRUE : STUB_OFF_X64_RET_TRUE);
  ULONG_PTR ret_void = stub_va_of(
    as, meta->IsWow64 ? STUB_OFF_X86_RET_VOID : STUB_OFF_X64_RET_VOID);
  for (ULONG i = 0; i < meta->Count; i++) {
    const MI_SHADOW_MAP_ENTRY *e = &meta->Entries[i];
    ULONG_PTR src = mod->GenuineBase + e->GenRva;
    ULONG_PTR dst = 0;
    if (e->Kind == MI_SHADOW_KIND_BACKING)
      dst = mod->BackingBase + e->BackingRva;
    else if (e->Kind == MI_SHADOW_KIND_RET_TRUE)
      dst = ret_true;
    else if (e->Kind == MI_SHADOW_KIND_RET_VOID)
      dst = ret_void;
    if (dst)
      shadow_table_insert(as, src, dst);
  }
}

static void bind_backing_code_relocs(PEPROCESS process, MI_SHADOW_MODULE *mod);

static MI_SHADOW_MODULE *ensure_shadow_module(PEPROCESS process,
                                              ULONG_PTR genuine_base,
                                              ULONG_PTR genuine_end,
                                              PSECTION gen_sec)
{
  PMMADDRESS_SPACE as = &process->AddressSpace;
  shadow_lock_acquire(as);
  for (MI_SHADOW_MODULE *m = as->ShadowModules; m; m = m->Next) {
    if (m->GenuineBase == genuine_base) {
      shadow_lock_release(as);
      return m;
    }
  }
  PSECTION backing_sec = gen_sec->ShadowBacking;
  MI_SHADOW_META *meta = gen_sec->ShadowMeta;
  if (!backing_sec || !meta || !ensure_shadow_stubs(process)) {
    shadow_lock_release(as);
    return nullptr;
  }

  PVOID backing_base = nullptr;
  SIZE_T view_size = 0;
  MI_EXTENDED ext = {.OnDemand = TRUE, .AsSection = FALSE, .NoNotify = TRUE};
  NTSTATUS st = STATUS_NO_MEMORY;
  if (!meta->IsWow64 && backing_sec->Image.Relocatable) {
    ULONG_PTR pref = 0;
    SIZE_T img_bytes = (SIZE_T)backing_sec->PageCount << PAGE_SHIFT;
    MiLockAddressSpace(as);
    NTSTATUS fs = MiFindFreeRangeEx(as, img_bytes, 0x10000u, SHADOW_VA_LOWEST,
                                    SHADOW_VA_HIGHEST - 1u, TRUE, &pref);
    MiUnlockAddressSpace(as);
    if (NT_SUCCESS(fs)) {
      backing_base = (PVOID)pref;
      ext.Highest = SHADOW_VA_HIGHEST - 1u;
      st = MiMapViewOfSectionEx(
        backing_sec, process, &backing_base, 0, &view_size,
        PAGE_EXECUTE_WRITECOPY, MEM_DIFFERENT_IMAGE_BASE_OK, 0, &ext);
    }
  }
  if (!NT_SUCCESS(st)) {
    backing_base = nullptr;
    view_size = 0;
    ext.Highest = meta->IsWow64 ? 0 : 0x7FFFFFFEFFFFull;
    st = MiMapViewOfSectionEx(
      backing_sec, process, &backing_base, 0, &view_size,
      PAGE_EXECUTE_WRITECOPY, MEM_DIFFERENT_IMAGE_BASE_OK, 0, &ext);
  }
  if (!NT_SUCCESS(st)) {
    shadow_lock_release(as);
    return nullptr;
  }

  MiLockAddressSpace(as);
  PMMVAD bvad = MiFindVad(as, (ULONG_PTR)backing_base);
  if (bvad) {
    bvad->Flags |= MM_VAD_SHADOW_BACKING;
    MiHideVadFromAvl(as, bvad);
  }
  MiUnlockAddressSpace(as);

  MI_SHADOW_MODULE *mod =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*mod), SHADOW_TAG);
  if (!mod) {
    MiUnmapViewOfSection(process, backing_base);
    shadow_lock_release(as);
    return nullptr;
  }
  mod->GenuineBase = genuine_base;
  mod->GenuineEnd = genuine_end;
  mod->BackingBase = (ULONG_PTR)backing_base;
  mod->BackingEnd = (ULONG_PTR)backing_base + view_size;
  mod->GenuineSection = gen_sec;
  mod->IsWow64 = meta->IsWow64;
  if (!meta->IsExe)
    read_backing_pdata(mod);

  /* Link first so recursive shadowed deps find this module. */
  MiLockAddressSpace(as);
  mod->Next = as->ShadowModules;
  as->ShadowModules = mod;
  MiUnlockAddressSpace(as);

  if (!snap_backing_imports(process, mod)) {
    MiLockAddressSpace(as);
    for (MI_SHADOW_MODULE **link = &as->ShadowModules; *link;
         link = &(*link)->Next) {
      if (*link == mod) {
        *link = mod->Next;
        break;
      }
    }
    MiUnlockAddressSpace(as);
    free_shadow_module_data(mod);
    MiUnmapViewOfSection(process, backing_base);
    shadow_lock_release(as);
    return nullptr;
  }

  MiLockAddressSpace(as);
  insert_meta_entries(as, mod, meta);
  MiUnlockAddressSpace(as);
  if (!meta->IsExe && !mod->IsWow64)
    bind_backing_code_relocs(process, mod);
  shadow_lock_release(as);
  return mod;
}

/*
 * Shadowed EXEs run LdrInitializeThunk against the backing image so genuine
 * imports never fail loader init. On the first fetch at the genuine entry
 * point, complete_shadow_exe_swap hides the backing VAD and switches PEB,
 * PEB32, and PEB->Ldr to the genuine EXE.
 */
NTSTATUS MiUserShadowPrepareExe(PEPROCESS process)
{
  PSECTION gen_sec = process->ImageSection;
  if (!gen_sec || !gen_sec->ShadowBacking || !gen_sec->ShadowMeta ||
      !gen_sec->ShadowMeta->IsExe || !process->SectionBaseAddress ||
      !process->Peb)
    return STATUS_SUCCESS;

  PMMADDRESS_SPACE as = &process->AddressSpace;
  MI_SHADOW_META *meta = gen_sec->ShadowMeta;
  if (!ensure_shadow_stubs(process))
    return STATUS_INSUFFICIENT_RESOURCES;

  PVOID backing_base = nullptr;
  SIZE_T view_size = 0;
  NTSTATUS st = STATUS_NO_MEMORY;
  if (!meta->IsWow64 && gen_sec->ShadowBacking->Image.Relocatable) {
    ULONG_PTR pref = 0;
    SIZE_T img_bytes = (SIZE_T)gen_sec->ShadowBacking->PageCount << PAGE_SHIFT;
    MiLockAddressSpace(as);
    NTSTATUS fs = MiFindFreeRangeEx(as, img_bytes, 0x10000u, SHADOW_VA_LOWEST,
                                    SHADOW_VA_HIGHEST - 1u, TRUE, &pref);
    MiUnlockAddressSpace(as);
    if (NT_SUCCESS(fs)) {
      backing_base = (PVOID)pref;
      MI_EXTENDED bext = {
        .Highest = SHADOW_VA_HIGHEST - 1u,
        .OnDemand = TRUE,
        .AsSection = FALSE,
        .NoNotify = TRUE,
      };
      st = MiMapViewOfSectionEx(
        gen_sec->ShadowBacking, process, &backing_base, 0, &view_size,
        PAGE_EXECUTE_WRITECOPY, MEM_DIFFERENT_IMAGE_BASE_OK, 0, &bext);
    }
  }
  if (!NT_SUCCESS(st)) {
    backing_base = nullptr;
    view_size = 0;
    ULONG_PTR limit;
    if (meta->IsWow64) {
      limit = as->AllocationLimit ? as->AllocationLimit - 1u : 0x7FFEFFFFull;
    }
    else {
      limit = process->NtdllBase ? (ULONG_PTR)process->NtdllBase - 1u
                                 : 0x7FF7FFFF0000ull;
    }
    MI_EXTENDED ext = {
      .Highest = limit,
      .OnDemand = TRUE,
      .AsSection = FALSE,
      .NoNotify = TRUE,
    };
    st = MiMapViewOfSectionEx(
      gen_sec->ShadowBacking, process, &backing_base, 0, &view_size,
      PAGE_EXECUTE_WRITECOPY, MEM_DIFFERENT_IMAGE_BASE_OK, 0, &ext);
  }
  if (!NT_SUCCESS(st))
    return st;

  MI_SHADOW_MODULE *mod =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*mod), SHADOW_TAG);
  if (!mod) {
    MiUnmapViewOfSection(process, backing_base);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  ULONG_PTR gbase = (ULONG_PTR)process->SectionBaseAddress;
  mod->GenuineBase = gbase;
  mod->GenuineEnd = gbase + ((SIZE_T)gen_sec->PageCount << PAGE_SHIFT);
  mod->BackingBase = (ULONG_PTR)backing_base;
  mod->BackingEnd = (ULONG_PTR)backing_base + view_size;
  mod->GenuineSection = gen_sec;
  mod->IsWow64 = meta->IsWow64;
  mod->ExeSwapPending = TRUE;

  MiLockAddressSpace(as);
  mod->Next = as->ShadowModules;
  as->ShadowModules = mod;
  MiUnlockAddressSpace(as);
  __atomic_store_n(&as->ShadowExePending, TRUE, __ATOMIC_RELEASE);

  process->Peb->ImageBaseAddress = backing_base;
  process->Peb->ImageSubsystem = gen_sec->ShadowBacking->Image.Subsystem;
  if (meta->IsWow64 && process->Wow64Peb) {
    ULONG b32 = (ULONG)(ULONG_PTR)backing_base;
    ULONG sub32 = gen_sec->ShadowBacking->Image.Subsystem;
    KiCopyToUser((PUCHAR)process->Wow64Peb + 0x08u, &b32, sizeof(b32));
    KiCopyToUser(
      (PUCHAR)process->Wow64Peb + offsetof(MIME_PEB32, ImageSubsystem), &sub32,
      sizeof(sub32));
  }
  return STATUS_SUCCESS;
}

static void complete_shadow_exe_swap(PEPROCESS process, MI_SHADOW_MODULE *mod)
{
  PMMADDRESS_SPACE as = &process->AddressSpace;
  PSECTION gen_sec = mod->GenuineSection;
  MI_SHADOW_META *meta = gen_sec->ShadowMeta;

  MiLockAddressSpace(as);
  PMMVAD bvad = MiFindVad(as, mod->BackingBase);
  if (bvad) {
    bvad->Flags |= MM_VAD_SHADOW_BACKING;
    MiHideVadFromAvl(as, bvad);
  }
  MiUnlockAddressSpace(as);

  ULONG_PTR peb = (ULONG_PTR)process->Peb;
  if (peb) {
    PVOID gen_ptr = (PVOID)mod->GenuineBase;
    ULONG gen_sub = gen_sec->Image.Subsystem;
    KiCopyToUser((PVOID)(peb + offsetof(PEB, ImageBaseAddress)), &gen_ptr,
                 sizeof(gen_ptr));
    KiCopyToUser((PVOID)(peb + offsetof(PEB, ImageSubsystem)), &gen_sub,
                 sizeof(gen_sub));
    ULONG_PTR ldr = 0;
    if (NT_SUCCESS(KiCopyFromUser(&ldr, (PVOID)(peb + 0x18u), sizeof(ldr))) &&
        ldr) {
      ULONG_PTR head = ldr + 0x10u;
      ULONG_PTR cur = 0;
      if (NT_SUCCESS(KiCopyFromUser(&cur, (PVOID)head, sizeof(cur)))) {
        for (ULONG steps = 0; steps < 64u && cur && cur != head; steps++) {
          ULONG_PTR next = 0;
          ULONG_PTR base = 0;
          if (!NT_SUCCESS(KiCopyFromUser(&next, (PVOID)cur, sizeof(next))) ||
              !NT_SUCCESS(KiCopyFromUser(
                &base, (PVOID)(cur + offsetof(LDR_DATA_TABLE_ENTRY, DllBase)),
                sizeof(base))))
            break;
          if (base == mod->BackingBase) {
            PVOID ep = (PVOID)(mod->GenuineBase + gen_sec->Image.EntryPoint);
            ULONG sz = gen_sec->Image.SizeOfImage;
            ULONG ts = meta->GenTimeDateStamp;
            ULONG_PTR ob = gen_sec->Image.ImageBase;
            KiCopyToUser(
              (PVOID)(cur + offsetof(LDR_DATA_TABLE_ENTRY, DllBase)), &gen_ptr,
              sizeof(gen_ptr));
            KiCopyToUser(
              (PVOID)(cur + offsetof(LDR_DATA_TABLE_ENTRY, EntryPoint)), &ep,
              sizeof(ep));
            KiCopyToUser(
              (PVOID)(cur + offsetof(LDR_DATA_TABLE_ENTRY, SizeOfImage)), &sz,
              sizeof(sz));
            KiCopyToUser(
              (PVOID)(cur + offsetof(LDR_DATA_TABLE_ENTRY, TimeDateStamp)), &ts,
              sizeof(ts));
            KiCopyToUser(
              (PVOID)(cur + offsetof(LDR_DATA_TABLE_ENTRY, OriginalBase)), &ob,
              sizeof(ob));
            break;
          }
          cur = next;
        }
      }
    }
  }

  if (mod->IsWow64 && process->Wow64Peb) {
    ULONG_PTR peb32 = (ULONG_PTR)process->Wow64Peb;
    ULONG gen32 = (ULONG)mod->GenuineBase;
    ULONG gen_sub32 = gen_sec->Image.Subsystem;
    KiCopyToUser((PVOID)(peb32 + 0x08u), &gen32, sizeof(gen32));
    KiCopyToUser((PVOID)(peb32 + offsetof(MIME_PEB32, ImageSubsystem)),
                 &gen_sub32, sizeof(gen_sub32));
    ULONG ldr32 = 0;
    if (NT_SUCCESS(KiCopyFromUser(&ldr32, (PVOID)(peb32 + 0x0Cu),
                                  sizeof(ldr32))) &&
        ldr32) {
      ULONG head = ldr32 + 0x0Cu;
      ULONG cur = 0;
      if (NT_SUCCESS(KiCopyFromUser(&cur, (PVOID)(ULONG_PTR)head,
                                    sizeof(cur)))) {
        for (ULONG steps = 0; steps < 64u && cur && cur != head; steps++) {
          ULONG next = 0;
          ULONG base = 0;
          if (!NT_SUCCESS(KiCopyFromUser(&next, (PVOID)(ULONG_PTR)cur,
                                         sizeof(next))) ||
              !NT_SUCCESS(KiCopyFromUser(&base, (PVOID)(ULONG_PTR)(cur + 0x18u),
                                         sizeof(base))))
            break;
          if (base == (ULONG)mod->BackingBase) {
            ULONG ep = (ULONG)(mod->GenuineBase + gen_sec->Image.EntryPoint);
            ULONG sz = gen_sec->Image.SizeOfImage;
            ULONG ts = meta->GenTimeDateStamp;
            ULONG ob = (ULONG)gen_sec->Image.ImageBase;
            KiCopyToUser((PVOID)(ULONG_PTR)(cur + 0x18u), &gen32,
                         sizeof(gen32));
            KiCopyToUser((PVOID)(ULONG_PTR)(cur + 0x1Cu), &ep, sizeof(ep));
            KiCopyToUser((PVOID)(ULONG_PTR)(cur + 0x20u), &sz, sizeof(sz));
            KiCopyToUser((PVOID)(ULONG_PTR)(cur + 0x44u), &ts, sizeof(ts));
            KiCopyToUser((PVOID)(ULONG_PTR)(cur + 0x80u), &ob, sizeof(ob));
            break;
          }
          cur = next;
        }
      }
    }
  }

  if (!mod->IsWow64)
    read_backing_pdata(mod);

  MiLockAddressSpace(as);
  insert_meta_entries(as, mod, meta);
  MiUnlockAddressSpace(as);
  mod->ExeSwapPending = FALSE;
  __atomic_store_n(&as->ShadowExePending, FALSE, __ATOMIC_RELEASE);
}

BOOLEAN MiUserShadowExePending(PEPROCESS process)
{
  if (!process)
    return FALSE;
  return __atomic_load_n(&process->AddressSpace.ShadowExePending,
                         __ATOMIC_ACQUIRE);
}

static BOOLEAN is_genuine_export_rva(ULONG_PTR genuine_base,
                                     const MI_SHADOW_META *meta, ULONG rva)
{
  if (!meta->GenExportDirRva ||
      meta->GenExportDirSize < sizeof(SHADOW_EXPORT_DIR))
    return FALSE;
  SHADOW_EXPORT_DIR exp;
  if (!NT_SUCCESS(KiCopyFromUser(
        &exp, (PVOID)(genuine_base + meta->GenExportDirRva), sizeof(exp))))
    return FALSE;
  if (!exp.AddressOfFunctions || exp.NumberOfFunctions > 8192u)
    return FALSE;
  for (ULONG i = 0; i < exp.NumberOfFunctions; i++) {
    ULONG fn_rva = 0;
    if (!NT_SUCCESS(KiCopyFromUser(
          &fn_rva, (PVOID)(genuine_base + exp.AddressOfFunctions + i * 4u),
          sizeof(fn_rva))))
      return FALSE;
    if (fn_rva == rva)
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN resolve_meta_forwarder(PEPROCESS process, PKTRAP_FRAME frame,
                                      MI_SHADOW_MODULE *mod,
                                      const MI_SHADOW_META *meta, ULONG rva)
{
  if (!meta->ForwarderBlob)
    return FALSE;
  PCSTR fwd = nullptr;
  for (ULONG i = 0; i < meta->Count; i++) {
    if (meta->Entries[i].GenRva == rva &&
        meta->Entries[i].Kind == MI_SHADOW_KIND_FORWARDER &&
        meta->Entries[i].BackingRva < meta->ForwarderBlobSize) {
      fwd = meta->ForwarderBlob + meta->Entries[i].BackingRva;
      break;
    }
  }
  if (!fwd)
    return FALSE;
  const char *dot = strrchr(fwd, '.');
  if (!dot || dot == fwd || !dot[1])
    return FALSE;
  ULONG dlen = (ULONG)(dot - fwd);
  PCSTR fsym = dot + 1;
  BOOLEAN by_ord = fsym[0] == '#';
  USHORT ord = 0;
  if (by_ord) {
    ULONG v = 0;
    for (PCSTR p = fsym + 1; *p >= '0' && *p <= '9'; p++)
      v = v * 10u + (ULONG)(*p - '0');
    ord = (USHORT)v;
  }
  ULONG_PTR pc = mod->GenuineBase + rva;
  ULONG_PTR dep_base = 0;
  char dep_actual[96] = {};
  if (!find_forwarder_target(process, fwd, dlen, nullptr, mod->IsWow64,
                             &dep_base, dep_actual, sizeof(dep_actual))) {
    if (dep_actual[0]) {
      MI_SHADOW_LAZY_DLL *ld = get_lazy_dll(mod, dep_actual);
      if (ld && !ld->LoadAttempted) {
        ld->LoadAttempted = TRUE;
        if (setup_ldr_trampoline(process, frame, dep_actual, mod->IsWow64))
          return TRUE;
      }
    }
    return FALSE;
  }
  char missing[64] = {};
  ULONG_PTR target = resolve_user_export_depth(
    process, dep_base, dep_actual, by_ord ? nullptr : fsym, ord, by_ord,
    mod->IsWow64, 0, missing, sizeof(missing));
  if (!target && missing[0]) {
    MI_SHADOW_LAZY_DLL *ld = get_lazy_dll(mod, missing);
    if (ld && !ld->LoadAttempted) {
      ld->LoadAttempted = TRUE;
      if (setup_ldr_trampoline(process, frame, missing, mod->IsWow64))
        return TRUE;
    }
    return FALSE;
  }
  if (!target)
    return FALSE;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  MiLockAddressSpace(as);
  shadow_table_insert(as, pc, target);
  MiUnlockAddressSpace(as);
  MI_SHADOW_MODULE *target_mod = find_backing_owner(as, target);
  if (!target_mod ||
      !try_register_backing_pdata(process, frame, target_mod, target))
    frame->Rip = target;
  return TRUE;
}

/*
 * the bytes of arguments an x86 function of the genuine file takes off the
 * stack, from the first ret its code reaches. jumps are followed both ways
 * from the entry, so the filters of its exception handlers, which only the
 * handler table reaches, are not taken for its own ret.
 */
static BOOLEAN x86_genuine_pop(const SECTION *sec, ULONG rva, ULONG *pop)
{
  const UCHAR *file = HalPhysmap(sec->SourcePa);
  ULONG64 size = sec->SourceSize;
  if (size < sizeof(IMAGE_DOS_HEADER))
    return FALSE;
  ULONG lfanew = (ULONG)((const IMAGE_DOS_HEADER *)file)->e_lfanew;
  if ((ULONG64)lfanew + sizeof(IMAGE_NT_HEADERS32) > size)
    return FALSE;
  const IMAGE_NT_HEADERS64 *nt = (const void *)(file + lfanew);

  ULONG blocks[64];
  ULONG queued = 0;
  blocks[queued++] = rva;
  ULONG budget = 4096u;
  for (ULONG walked = 0; walked < queued && budget; walked++) {
    ULONG at = blocks[walked];
    for (BOOLEAN ends = FALSE; !ends && budget; budget--) {
      UCHAR code[16];
      ULONG have = sizeof(code);
      while (have && !pe_read(file, size, nt, at, code, have))
        have--;
      if (!have)
        break;
      memset(code + have, 0, sizeof(code) - have);

      X86Insn insn;
      if (!x86_decode(&insn, code, at, 0) || insn.len > have)
        break;
      ULONG next = at + insn.len;
      BOOLEAN branch = x86_is_jcc(&insn);
      if (insn.map == 0) {
        switch (insn.opcode) {
          case 0xC3:
            *pop = 0;
            return TRUE;
          case 0xC2:
            *pop = (ULONG)insn.imm;
            return TRUE;
          case 0xCA:
          case 0xCB:
          case 0xCC:
          case 0xCF:
            ends = TRUE;
            break;
          case 0xE0:
          case 0xE1:
          case 0xE2:
          case 0xE3:
            branch = TRUE;
            break;
          case 0xE9:
          case 0xEB:
            branch = TRUE;
            ends = TRUE;
            break;
          case 0xFF:
            ends = insn.reg == 4 || insn.reg == 5;
            break;
          case 0x62:
          case 0xC4:
          case 0xC5:
            /* evex and vex, the decoder takes them for bound, les, lds. */
            ends = insn.mod == 3;
            break;
        }
      }
      if (branch && queued < ARRAYSIZE(blocks)) {
        ULONG target = next + (ULONG)insn.imm;
        BOOLEAN seen = FALSE;
        for (ULONG i = 0; i < queued && !seen; i++)
          seen = blocks[i] == target;
        if (!seen)
          blocks[queued++] = target;
      }
      at = next;
    }
  }
  return FALSE;
}

BOOLEAN MiUserShadowFault(PKTRAP_FRAME frame)
{
  ULONG_PTR pc = (ULONG_PTR)frame->Rip;
  if (pc != (ULONG_PTR)frame->Cr2 || pc > MIME_USER_ADDRESS_LIMIT)
    return FALSE;
  PEPROCESS process = (PEPROCESS)KiCurrentThread()->ApcStateProcess;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (!as->Root)
    return FALSE;

  MiLockAddressSpace(as);
  BOOLEAN is_thunk =
    as->ShadowThunkVa && pc >= as->ShadowThunkVa &&
    pc < as->ShadowThunkVa + (ULONG_PTR)SHADOW_THUNK_PAGES * PAGE_SIZE;
  ULONG_PTR cached = 0;
  ULONG_PTR genuine_base = 0;
  ULONG_PTR genuine_end = 0;
  PSECTION gen_sec = nullptr;
  BOOLEAN is_priv = FALSE;
  ULONG64 cur_pa = 0;
  BOOLEAN has_cow = FALSE;
  BOOLEAN patched = FALSE;
  UCHAR orig_win[48] = {};
  UCHAR cur_win[48] = {};
  ULONG win_rel = 0;
  BOOLEAN wow64 = PspIsWow64Process(process);
  if (!is_thunk && pte_allows_shadow_redirect(as, pc, &is_priv, &cur_pa)) {
    if (is_priv && cur_pa) {
      ULONG_PTR page = pc & ~(ULONG_PTR)(PAGE_SIZE - 1);
      ULONG off = (ULONG)(pc & (PAGE_SIZE - 1));
      ULONG win_start = off > 32u ? off - 32u : 0u;
      ULONG win_end = off + 16u <= PAGE_SIZE ? off + 16u : PAGE_SIZE;
      ULONG win_len = win_end - win_start;
      if (shadow_cow_copy_window(as, page, win_start, win_len, orig_win)) {
        has_cow = TRUE;
        win_rel = off - win_start;
        memcpy(cur_win, (const UCHAR *)HalPhysmap(cur_pa) + win_start, win_len);
        ULONG avail = win_end - off;
        ULONG cmp_len = avail < 5u ? avail : 5u;
        UCHAR ibuf[16] = {};
        memcpy(ibuf, cur_win + win_rel, avail);
        X86Insn insn;
        if (x86_decode(&insn, ibuf, pc, wow64 ? 0 : 1) && insn.len > 0 &&
            insn.len <= avail) {
          cmp_len = insn.len;
        }
        patched = memcmp(cur_win + win_rel, orig_win + win_rel, cmp_len) != 0;
      }
    }
    cached = shadow_table_lookup(as->ShadowTable, pc);
    if (!cached) {
      PMMVAD vad = MiFindVad(as, pc);
      if (vad && (vad->Flags & MM_VAD_GENUINE_SHADOW) && vad->Section &&
          vad->Section->ShadowBacking && vad->Section->ShadowMeta) {
        genuine_base = vad->StartVa;
        genuine_end = vad->EndVa;
        gen_sec = vad->Section;
        ObReferenceObject(gen_sec);
      }
    }
  }
  MiUnlockAddressSpace(as);

  if (patched) {
    if (emulate_shadow_patch(frame, pc, wow64)) {
      if (gen_sec)
        ObDereferenceObject(gen_sec);
      return TRUE;
    }
    if (cur_win[win_rel] != orig_win[win_rel]) {
      if (gen_sec)
        ObDereferenceObject(gen_sec);
      return FALSE;
    }
  }
  if (cached) {
    frame->Rip = cached;
    return TRUE;
  }
  if (is_thunk) {
    shadow_lock_acquire(as);
    BOOLEAN ok = handle_lazy_thunk(process, frame, pc);
    shadow_lock_release(as);
    return ok;
  }
  if (!gen_sec)
    return FALSE;

  shadow_lock_acquire(as);
  MI_SHADOW_MODULE *mod =
    ensure_shadow_module(process, genuine_base, genuine_end, gen_sec);
  if (!mod) {
    shadow_lock_release(as);
    ObDereferenceObject(gen_sec);
    return FALSE;
  }
  if (mod->ExeSwapPending)
    complete_shadow_exe_swap(process, mod);

  MiLockAddressSpace(as);
  ULONG_PTR target = shadow_table_lookup(as->ShadowTable, pc);
  MiUnlockAddressSpace(as);
  if (target) {
    if (!try_register_backing_pdata(process, frame, mod, target))
      frame->Rip = target;
    shadow_lock_release(as);
    ObDereferenceObject(gen_sec);
    return TRUE;
  }

  MI_SHADOW_META *meta = gen_sec->ShadowMeta;
  ULONG rva = (ULONG)(pc - genuine_base);
  if (resolve_meta_forwarder(process, frame, mod, meta, rva)) {
    shadow_lock_release(as);
    ObDereferenceObject(gen_sec);
    return TRUE;
  }

  if (is_genuine_export_rva(genuine_base, meta, rva)) {
    ULONG_PTR notimpl = stub_va_of(as, STUB_OFF_X64_RET_NOTIMPL);
    if (meta->IsWow64) {
      /* stdcall callees pop their arguments, a plain ret would not. */
      ULONG pop = 0;
      if (!x86_genuine_pop(gen_sec, rva, &pop) || pop > STUB_X86_POP_MAX ||
          (pop & 3u))
        pop = 0;
      notimpl = stub_va_of(as, STUB_OFF_X86_POP_NOTIMPL +
                                 pop / 4u * STUB_X86_POP_STRIDE);
    }
    MiLockAddressSpace(as);
    shadow_table_insert(as, pc, notimpl);
    MiUnlockAddressSpace(as);
    if (gen_sec->FileName.Buffer) {
      KiLogPrintf("unbacked user shadow call %wZ+0x%x", &gen_sec->FileName,
                  rva);
    }
    shadow_lock_release(as);
    ObDereferenceObject(gen_sec);
    frame->Rip = notimpl;
    return TRUE;
  }

  if (has_cow && win_rel > 0) {
    ULONG max_back = win_rel < 32u ? win_rel : 32u;
    for (ULONG k = 1u; k <= max_back; k++) {
      ULONG exp_idx = win_rel - k;
      if (memcmp(cur_win + exp_idx, orig_win + exp_idx, k) == 0)
        continue;
      ULONG_PTR exp_va = pc - k;
      if (exp_va < genuine_base)
        break;
      MiLockAddressSpace(as);
      ULONG_PTR exp_target = shadow_table_lookup(as->ShadowTable, exp_va);
      MiUnlockAddressSpace(as);
      if (exp_target) {
        if (unwind_shadow_prologue(frame, orig_win + exp_idx, k, exp_va,
                                   meta->IsWow64)) {
          if (!try_register_backing_pdata(process, frame, mod, exp_target))
            frame->Rip = exp_target;
          shadow_lock_release(as);
          ObDereferenceObject(gen_sec);
          return TRUE;
        }
        continue;
      }
      ULONG exp_rva = (ULONG)(exp_va - genuine_base);
      BOOLEAN is_fwd = FALSE;
      for (ULONG j = 0; j < meta->Count; j++) {
        if (meta->Entries[j].GenRva == exp_rva &&
            meta->Entries[j].Kind == MI_SHADOW_KIND_FORWARDER) {
          is_fwd = TRUE;
          break;
        }
      }
      if (is_fwd) {
        KTRAP_FRAME saved = *frame;
        if (unwind_shadow_prologue(frame, orig_win + exp_idx, k, exp_va,
                                   meta->IsWow64)) {
          if (resolve_meta_forwarder(process, frame, mod, meta, exp_rva)) {
            shadow_lock_release(as);
            ObDereferenceObject(gen_sec);
            return TRUE;
          }
          *frame = saved;
        }
      }
    }
  }

  shadow_lock_release(as);
  ObDereferenceObject(gen_sec);
  return FALSE;
}

void MiUserShadowUnmap(PEPROCESS process, ULONG_PTR genuine_base)
{
  PMMADDRESS_SPACE as = &process->AddressSpace;
  MI_SHADOW_MODULE *drop = nullptr;
  ULONG_PTR backing_base = 0;

  shadow_lock_acquire(as);
  MiLockAddressSpace(as);
  for (MI_SHADOW_MODULE **link = &as->ShadowModules; *link;
       link = &(*link)->Next) {
    if ((*link)->GenuineBase == genuine_base) {
      drop = *link;
      *link = drop->Next;
      backing_base = drop->BackingBase;
      shadow_table_remove_range(as, drop->GenuineBase, drop->GenuineEnd);
      shadow_cow_remove_range(as, drop->GenuineBase, drop->GenuineEnd);
      break;
    }
  }
  MiUnlockAddressSpace(as);
  shadow_lock_release(as);

  if (drop) {
    free_shadow_module_data(drop);
    if (backing_base)
      MiUnmapViewOfSection(process, (PVOID)backing_base);
  }
}

static BOOLEAN is_backing_va_unlocked(PMMADDRESS_SPACE as, ULONG_PTR va)
{
  ULONG_PTR stub = __atomic_load_n(&as->ShadowStubVa, __ATOMIC_ACQUIRE);
  if (stub && va >= stub && va < stub + PAGE_SIZE)
    return TRUE;
  ULONG_PTR thunk = __atomic_load_n(&as->ShadowThunkVa, __ATOMIC_ACQUIRE);
  if (thunk && va >= thunk &&
      va < thunk + (ULONG_PTR)SHADOW_THUNK_PAGES * PAGE_SIZE)
    return TRUE;
  for (MI_SHADOW_MODULE *m = as->ShadowModules; m; m = m->Next) {
    if (m->BackingBase && va >= m->BackingBase && va < m->BackingEnd)
      return TRUE;
  }
  return FALSE;
}

static ULONG_PTR fallback_genuine_va_unlocked(PEPROCESS process,
                                              PMMADDRESS_SPACE as)
{
  if (process->SectionBaseAddress) {
    ULONG_PTR base = (ULONG_PTR)process->SectionBaseAddress;
    ULONG ep = process->ImageSection ? process->ImageSection->Image.EntryPoint
                                     : 0;
    return base + (ep ? ep : PAGE_SIZE);
  }
  for (MI_SHADOW_MODULE *m = as->ShadowModules; m; m = m->Next) {
    if (!m->GenuineBase)
      continue;
    MI_SHADOW_META *meta =
      m->GenuineSection ? m->GenuineSection->ShadowMeta : nullptr;
    if (meta && meta->GenCodeSize)
      return m->GenuineBase + meta->GenCodeStart;
    if (meta && meta->GenEntryRva)
      return m->GenuineBase + meta->GenEntryRva;
    return m->GenuineBase;
  }
  if (process->NtdllBase)
    return (ULONG_PTR)process->NtdllBase + PAGE_SIZE;
  return 0;
}

static ULONG_PTR map_module_backing_to_genuine(const MI_SHADOW_MODULE *m,
                                               ULONG_PTR va)
{
  ULONG_PTR gbase = m->GenuineBase;
  ULONG_PTR gend = m->GenuineEnd;
  ULONG_PTR gsize = gend > gbase ? gend - gbase : 0;
  ULONG_PTR bsize = m->BackingEnd > m->BackingBase
    ? m->BackingEnd - m->BackingBase
    : 0;
  ULONG brva = (ULONG)(va - m->BackingBase);
  if (m->DynBinds && m->DynBindCount) {
    for (ULONG i = 0; i < m->DynBindCount; i++) {
      if (m->DynBinds[i].BackingRva == brva)
        return gbase + m->DynBinds[i].GenRva;
    }
  }
  MI_SHADOW_META *meta =
    m->GenuineSection ? m->GenuineSection->ShadowMeta : nullptr;

  if (meta && meta->Entries && meta->Count) {
    BOOLEAN have_prev = FALSE;
    ULONG prev_brva = 0;
    ULONG prev_grva = 0;
    for (ULONG i = 0; i < meta->Count; i++) {
      const MI_SHADOW_MAP_ENTRY *e = &meta->Entries[i];
      if (e->Kind != MI_SHADOW_KIND_BACKING)
        continue;
      if (e->BackingRva == brva)
        return gbase + e->GenRva;
      if (e->BackingRva < brva && (!have_prev || e->BackingRva > prev_brva)) {
        have_prev = TRUE;
        prev_brva = e->BackingRva;
        prev_grva = e->GenRva;
      }
    }
    if (have_prev) {
      ULONG delta = brva - prev_brva;
      if (meta->GenCodeSize && delta < 0x1000u &&
          prev_grva >= meta->GenCodeStart &&
          (ULONG64)(prev_grva - meta->GenCodeStart) + delta <
            meta->GenCodeSize) {
        return gbase + prev_grva + delta;
      }
      if (!gsize || prev_grva < gsize)
        return gbase + prev_grva;
    }
  }

  if (meta && meta->GenCodeSize) {
    ULONG off = 0;
    if (meta->BackingCodeSize && brva >= meta->BackingCodeStart &&
        brva - meta->BackingCodeStart < meta->BackingCodeSize) {
      off = (ULONG)(((ULONG64)(brva - meta->BackingCodeStart) *
                     meta->GenCodeSize) /
                    meta->BackingCodeSize);
    }
    else if (bsize) {
      off = (ULONG)(((ULONG64)brva * meta->GenCodeSize) / bsize);
    }
    if (off >= meta->GenCodeSize)
      off = meta->GenCodeSize - 1u;
    return gbase + meta->GenCodeStart + off;
  }

  if (meta && meta->GenEntryRva && (!gsize || meta->GenEntryRva < gsize))
    return gbase + meta->GenEntryRva;
  if (gsize > PAGE_SIZE)
    return gbase + PAGE_SIZE;
  return gbase;
}

static ULONG_PTR backing_to_genuine_unlocked(PEPROCESS process,
                                             PMMADDRESS_SPACE as, ULONG_PTR va)
{
  for (MI_SHADOW_MODULE *m = as->ShadowModules; m; m = m->Next) {
    if (m->BackingBase && va >= m->BackingBase && va < m->BackingEnd)
      return map_module_backing_to_genuine(m, va);
  }
  ULONG_PTR stub = __atomic_load_n(&as->ShadowStubVa, __ATOMIC_ACQUIRE);
  ULONG_PTR thunk = __atomic_load_n(&as->ShadowThunkVa, __ATOMIC_ACQUIRE);
  if ((stub && va >= stub && va < stub + PAGE_SIZE) ||
      (thunk && va >= thunk &&
       va < thunk + (ULONG_PTR)SHADOW_THUNK_PAGES * PAGE_SIZE)) {
    ULONG_PTR fb = fallback_genuine_va_unlocked(process, as);
    return fb ? fb : va;
  }
  return va;
}

static ULONG_PTR genuine_to_backing_unlocked(PMMADDRESS_SPACE as, ULONG_PTR va)
{
  ULONG_PTR direct = shadow_table_lookup(as->ShadowTable, va);
  if (direct)
    return direct;
  for (MI_SHADOW_MODULE *m = as->ShadowModules; m; m = m->Next) {
    if (!m->BackingBase || va < m->GenuineBase || va >= m->GenuineEnd)
      continue;
    MI_SHADOW_META *meta =
      m->GenuineSection ? m->GenuineSection->ShadowMeta : nullptr;
    if (!meta || !meta->Entries)
      break;
    ULONG grva = (ULONG)(va - m->GenuineBase);
    for (ULONG i = 0; i < meta->Count; i++) {
      const MI_SHADOW_MAP_ENTRY *e = &meta->Entries[i];
      if (e->Kind == MI_SHADOW_KIND_BACKING && e->GenRva == grva)
        return m->BackingBase + e->BackingRva;
    }
    break;
  }
  return va;
}

static BOOLEAN shadow_can_lock_address_space(ULONG64 saved_flags)
{
  if (!(saved_flags & 0x200u) || KeGetCurrentIrql() >= DISPATCH_LEVEL)
    return FALSE;
  return KiKernelLock[KI_LOCK_OWNER] == KeGetCurrentPrcb()->Number;
}

BOOLEAN MiUserShadowIsBackingVa(PEPROCESS process, ULONG_PTR va)
{
  if (!process || !va || va > MIME_USER_ADDRESS_LIMIT)
    return FALSE;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (!as->Root)
    return FALSE;

  ULONG64 state = KiDisableInterrupts();
  MI_FAULT_GATE_SLOT *slot = &MiFaultGateSlots[KeGetCurrentPrcb()->Number];
  __atomic_store_n(&slot->As, as, __ATOMIC_SEQ_CST);
  if (!(__atomic_load_n(&as->FaultGate, __ATOMIC_ACQUIRE) & MI_GATE_WRITER)) {
    BOOLEAN hit = is_backing_va_unlocked(as, va);
    __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
    KiRestoreInterrupts(state);
    return hit;
  }
  __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
  KiRestoreInterrupts(state);

  if (as->Lock.Owner == KiCurrentThread())
    return is_backing_va_unlocked(as, va);
  if (!shadow_can_lock_address_space(state))
    return FALSE;

  MiLockAddressSpace(as);
  BOOLEAN hit = is_backing_va_unlocked(as, va);
  MiUnlockAddressSpace(as);
  return hit;
}

ULONG_PTR MiUserShadowBackingToGenuine(PEPROCESS process, ULONG_PTR va)
{
  if (!process || !va || va > MIME_USER_ADDRESS_LIMIT)
    return va;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (!as->Root)
    return va;

  ULONG64 state = KiDisableInterrupts();
  MI_FAULT_GATE_SLOT *slot = &MiFaultGateSlots[KeGetCurrentPrcb()->Number];
  __atomic_store_n(&slot->As, as, __ATOMIC_SEQ_CST);
  if (!(__atomic_load_n(&as->FaultGate, __ATOMIC_ACQUIRE) & MI_GATE_WRITER)) {
    ULONG_PTR res = backing_to_genuine_unlocked(process, as, va);
    __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
    KiRestoreInterrupts(state);
    return res;
  }
  __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
  KiRestoreInterrupts(state);

  if (as->Lock.Owner == KiCurrentThread())
    return backing_to_genuine_unlocked(process, as, va);
  if (!shadow_can_lock_address_space(state))
    return va;

  MiLockAddressSpace(as);
  ULONG_PTR res = backing_to_genuine_unlocked(process, as, va);
  MiUnlockAddressSpace(as);
  return res;
}

ULONG_PTR MiUserShadowGenuineToBacking(PEPROCESS process, ULONG_PTR va)
{
  if (!process || !va || va > MIME_USER_ADDRESS_LIMIT)
    return va;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (!as->Root)
    return va;

  ULONG64 state = KiDisableInterrupts();
  MI_FAULT_GATE_SLOT *slot = &MiFaultGateSlots[KeGetCurrentPrcb()->Number];
  __atomic_store_n(&slot->As, as, __ATOMIC_SEQ_CST);
  if (!(__atomic_load_n(&as->FaultGate, __ATOMIC_ACQUIRE) & MI_GATE_WRITER)) {
    ULONG_PTR res = genuine_to_backing_unlocked(as, va);
    __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
    KiRestoreInterrupts(state);
    return res;
  }
  __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
  KiRestoreInterrupts(state);

  if (as->Lock.Owner == KiCurrentThread())
    return genuine_to_backing_unlocked(as, va);
  if (!shadow_can_lock_address_space(state))
    return va;

  MiLockAddressSpace(as);
  ULONG_PTR res = genuine_to_backing_unlocked(as, va);
  MiUnlockAddressSpace(as);
  return res;
}

static BOOLEAN pe_is_export_rva(const UCHAR *file, ULONG64 size,
                                const IMAGE_NT_HEADERS64 *nt, ULONG rva)
{
  IMAGE_DATA_DIRECTORY edir = pe_data_dir(nt, IMAGE_DIRECTORY_ENTRY_EXPORT);
  if (!edir.VirtualAddress || edir.Size < sizeof(SHADOW_EXPORT_DIR))
    return FALSE;
  SHADOW_EXPORT_DIR exp = {};
  if (!pe_read(file, size, nt, edir.VirtualAddress, &exp, sizeof(exp)) ||
      !exp.AddressOfFunctions || exp.NumberOfFunctions > 16384u)
    return FALSE;
  for (ULONG i = 0; i < exp.NumberOfFunctions; i++) {
    ULONG fn_rva = 0;
    if (!pe_read(file, size, nt, exp.AddressOfFunctions + i * 4u, &fn_rva,
                 sizeof(fn_rva)))
      return FALSE;
    if (fn_rva == rva)
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN pe_is_primary_pdata_begin(const UCHAR *file, ULONG64 size,
                                         const IMAGE_NT_HEADERS64 *nt,
                                         ULONG rva)
{
  IMAGE_DATA_DIRECTORY exc = pe_data_dir(nt, IMAGE_DIRECTORY_ENTRY_EXCEPTION);
  if (!exc.VirtualAddress || exc.Size < 12u)
    return FALSE;
  for (ULONG off = 0; off + 12u <= exc.Size; off += 12u) {
    ULONG rf[3];
    if (!pe_read(file, size, nt, exc.VirtualAddress + off, rf, sizeof(rf)))
      break;
    if (rf[0] == rva)
      return rf[0] < rf[1] && (rf[2] & 1u) == 0;
  }
  return FALSE;
}

static BOOLEAN meta_uses_gen_rva(const MI_SHADOW_META *meta, ULONG rva)
{
  if (!meta)
    return FALSE;
  if (rva == meta->GenEntryRva)
    return TRUE;
  for (ULONG i = 0; i < meta->Count; i++) {
    if (meta->Entries[i].GenRva == rva)
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN mod_uses_dyn_gen_rva(const MI_SHADOW_MODULE *mod, ULONG rva)
{
  for (ULONG i = 0; i < mod->DynBindCount; i++) {
    if (mod->DynBinds[i].GenRva == rva)
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN pick_genuine_slot_for_binding(PMMADDRESS_SPACE as,
                                             MI_SHADOW_MODULE *mod,
                                             ULONG *gen_rva_out)
{
  PSECTION gen_sec = mod->GenuineSection;
  const MI_SHADOW_META *meta = gen_sec ? gen_sec->ShadowMeta : nullptr;
  if (!gen_sec || !gen_sec->SourcePa || !gen_sec->SourceSize || !meta)
    return FALSE;

  const UCHAR *file = HalPhysmap(gen_sec->SourcePa);
  ULONG64 size = gen_sec->SourceSize;
  if (size < sizeof(IMAGE_DOS_HEADER))
    return FALSE;
  LONG lfanew = ((const IMAGE_DOS_HEADER *)file)->e_lfanew;
  if (lfanew < 0 || (ULONG64)lfanew + sizeof(IMAGE_NT_HEADERS32) > size)
    return FALSE;
  const IMAGE_NT_HEADERS64 *nt = (const void *)(file + lfanew);

  if (!mod->IsWow64) {
    IMAGE_DATA_DIRECTORY exc = pe_data_dir(nt, IMAGE_DIRECTORY_ENTRY_EXCEPTION);
    if (exc.VirtualAddress && exc.Size >= 12u) {
      while (mod->GenPdataCursor + 12u <= exc.Size) {
        ULONG off = mod->GenPdataCursor;
        mod->GenPdataCursor += 12u;
        ULONG rf[3];
        if (!pe_read(file, size, nt, exc.VirtualAddress + off, rf, sizeof(rf)))
          break;
        ULONG rva = rf[0];
        if (rva >= rf[1] || (rf[2] & 1u) != 0)
          continue;
        if (!pe_rva_is_exec(nt, rva))
          continue;
        if (meta_uses_gen_rva(meta, rva) || mod_uses_dyn_gen_rva(mod, rva) ||
            pe_is_export_rva(file, size, nt, rva))
          continue;
        MiLockAddressSpace(as);
        ULONG_PTR existing =
          shadow_table_lookup(as->ShadowTable, mod->GenuineBase + rva);
        MiUnlockAddressSpace(as);
        if (existing)
          continue;
        *gen_rva_out = rva;
        return TRUE;
      }
    }
  }

  ULONG end = meta->GenCodeStart + meta->GenCodeSize;
  if (mod->GenCodeCursor < meta->GenCodeStart)
    mod->GenCodeCursor = meta->GenCodeStart;
  while (mod->GenCodeCursor < end) {
    ULONG rva = mod->GenCodeCursor;
    mod->GenCodeCursor += 16u;
    if (meta_uses_gen_rva(meta, rva) || mod_uses_dyn_gen_rva(mod, rva) ||
        pe_is_export_rva(file, size, nt, rva))
      continue;
    MiLockAddressSpace(as);
    ULONG_PTR existing =
      shadow_table_lookup(as->ShadowTable, mod->GenuineBase + rva);
    MiUnlockAddressSpace(as);
    if (existing)
      continue;
    *gen_rva_out = rva;
    return TRUE;
  }
  return FALSE;
}

static ULONG_PTR bind_backing_target_locked(PEPROCESS process,
                                            MI_SHADOW_MODULE *mod,
                                            ULONG_PTR va)
{
  PMMADDRESS_SPACE as = &process->AddressSpace;
  ULONG brva = (ULONG)(va - mod->BackingBase);
  for (ULONG i = 0; i < mod->DynBindCount; i++) {
    if (mod->DynBinds[i].BackingRva == brva)
      return mod->GenuineBase + mod->DynBinds[i].GenRva;
  }

  PSECTION gen_sec = mod->GenuineSection;
  const MI_SHADOW_META *meta = gen_sec ? gen_sec->ShadowMeta : nullptr;
  if (meta && meta->Entries && gen_sec->SourcePa &&
      gen_sec->SourceSize >= sizeof(IMAGE_DOS_HEADER)) {
    const UCHAR *file = HalPhysmap(gen_sec->SourcePa);
    ULONG64 size = gen_sec->SourceSize;
    LONG lfanew = ((const IMAGE_DOS_HEADER *)file)->e_lfanew;
    const IMAGE_NT_HEADERS64 *nt =
      (lfanew >= 0 && (ULONG64)lfanew + sizeof(IMAGE_NT_HEADERS32) <= size)
        ? (const void *)(file + lfanew)
        : nullptr;
    for (ULONG i = 0; i < meta->Count; i++) {
      const MI_SHADOW_MAP_ENTRY *e = &meta->Entries[i];
      if (e->Kind == MI_SHADOW_KIND_BACKING && e->BackingRva == brva) {
        if (mod->IsWow64 || !nt ||
            pe_is_primary_pdata_begin(file, size, nt, e->GenRva)) {
          return mod->GenuineBase + e->GenRva;
        }
      }
    }
  }

  ULONG gen_rva = 0;
  if (!pick_genuine_slot_for_binding(as, mod, &gen_rva))
    return va;

  MI_SHADOW_DYN_BIND *new_arr = nullptr;
  ULONG new_cap = mod->DynBindCap;
  if (mod->DynBindCount == mod->DynBindCap) {
    new_cap = mod->DynBindCap ? mod->DynBindCap * 2u : 32u;
    new_arr = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, (SIZE_T)new_cap * sizeof(*new_arr), SHADOW_TAG);
    if (!new_arr)
      return va;
  }

  ULONG_PTR gen_va = mod->GenuineBase + gen_rva;
  MiLockAddressSpace(as);
  if (new_arr) {
    if (mod->DynBinds) {
      memcpy(new_arr, mod->DynBinds,
             (SIZE_T)mod->DynBindCount * sizeof(*new_arr));
      ExFreePool(mod->DynBinds);
    }
    mod->DynBinds = new_arr;
    mod->DynBindCap = new_cap;
  }
  mod->DynBinds[mod->DynBindCount].GenRva = gen_rva;
  mod->DynBinds[mod->DynBindCount].BackingRva = brva;
  mod->DynBindCount++;
  BOOLEAN ok = shadow_table_insert(as, gen_va, va);
  if (!ok)
    mod->DynBindCount--;
  MiUnlockAddressSpace(as);
  return ok ? gen_va : va;
}

static BOOLEAN rva_in_data_dir(ULONG rva, IMAGE_DATA_DIRECTORY dir)
{
  return dir.VirtualAddress && dir.Size && rva >= dir.VirtualAddress &&
         rva - dir.VirtualAddress < dir.Size;
}

static BOOLEAN pe_rva_is_data_sec(const IMAGE_NT_HEADERS64 *nt, ULONG rva)
{
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
  for (USHORT i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    ULONG vsize = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize
                                          : sec[i].SizeOfRawData;
    if (rva >= sec[i].VirtualAddress && rva - sec[i].VirtualAddress < vsize) {
      return (sec[i].Characteristics &
              (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_DISCARDABLE)) == 0;
    }
  }
  return FALSE;
}

static void bind_backing_code_relocs(PEPROCESS process, MI_SHADOW_MODULE *mod)
{
  PSECTION gen_sec = mod->GenuineSection;
  PSECTION backing_sec = gen_sec ? gen_sec->ShadowBacking : nullptr;
  if (!backing_sec || !backing_sec->SourcePa ||
      backing_sec->SourceSize < sizeof(IMAGE_DOS_HEADER))
    return;

  const UCHAR *file = HalPhysmap(backing_sec->SourcePa);
  ULONG64 size = backing_sec->SourceSize;
  LONG lfanew = ((const IMAGE_DOS_HEADER *)file)->e_lfanew;
  if (lfanew < 0 || (ULONG64)lfanew + sizeof(IMAGE_NT_HEADERS64) > size)
    return;
  const IMAGE_NT_HEADERS64 *nt = (const void *)(file + lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE ||
      nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
    return;

  IMAGE_DATA_DIRECTORY rel = pe_data_dir(nt, IMAGE_DIRECTORY_ENTRY_BASERELOC);
  if (!rel.VirtualAddress || rel.Size < 8u)
    return;

  IMAGE_DATA_DIRECTORY d_iat = pe_data_dir(nt, IMAGE_DIRECTORY_ENTRY_IAT);
  IMAGE_DATA_DIRECTORY d_imp = pe_data_dir(nt, IMAGE_DIRECTORY_ENTRY_IMPORT);
  IMAGE_DATA_DIRECTORY d_tls = pe_data_dir(nt, IMAGE_DIRECTORY_ENTRY_TLS);
  IMAGE_DATA_DIRECTORY d_cfg = pe_data_dir(nt, IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG);
  IMAGE_DATA_DIRECTORY d_exc = pe_data_dir(nt, IMAGE_DIRECTORY_ENTRY_EXCEPTION);
  IMAGE_DATA_DIRECTORY d_rsrc = pe_data_dir(nt, IMAGE_DIRECTORY_ENTRY_RESOURCE);

  ULONG_PTR cur_page = 0;
  ULONG cur_old_prot = 0;
  BOOLEAN cur_unprot = FALSE;

  ULONG pos = 0;
  while (pos + 8u <= rel.Size) {
    ULONG hdr[2];
    if (!pe_read(file, size, nt, rel.VirtualAddress + pos, hdr, sizeof(hdr)))
      break;
    ULONG page_rva = hdr[0];
    ULONG bsz = hdr[1];
    if (bsz < 8u || pos + bsz > rel.Size)
      break;
    ULONG count = (bsz - 8u) / 2u;
    for (ULONG i = 0; i < count; i++) {
      USHORT entry = 0;
      if (!pe_read(file, size, nt, rel.VirtualAddress + pos + 8u + i * 2u,
                   &entry, sizeof(entry)))
        break;
      if ((entry >> 12) != 10u)
        continue;
      ULONG loc_rva = page_rva + (entry & 0xFFFu);
      if (loc_rva + 8u > mod->BackingEnd - mod->BackingBase)
        continue;
      if (!pe_rva_is_data_sec(nt, loc_rva))
        continue;
      if (rva_in_data_dir(loc_rva, d_iat) || rva_in_data_dir(loc_rva, d_imp) ||
          rva_in_data_dir(loc_rva, d_tls) || rva_in_data_dir(loc_rva, d_cfg) ||
          rva_in_data_dir(loc_rva, d_exc) || rva_in_data_dir(loc_rva, d_rsrc) ||
          rva_in_data_dir(loc_rva, rel))
        continue;

      ULONG_PTR loc_va = mod->BackingBase + loc_rva;
      ULONG64 val = 0;
      if (!NT_SUCCESS(KiCopyFromUser(&val, (PVOID)loc_va, sizeof(val))))
        continue;
      if (val < mod->BackingBase || val >= mod->BackingEnd)
        continue;
      ULONG trva = (ULONG)(val - mod->BackingBase);
      if (!pe_rva_is_exec(nt, trva))
        continue;

      ULONG64 gen_va = (ULONG64)bind_backing_target_locked(process, mod,
                                                           (ULONG_PTR)val);
      if (gen_va == val)
        continue;

      ULONG_PTR page = loc_va & ~(ULONG_PTR)(PAGE_SIZE - 1);
      if (NT_SUCCESS(KiCopyToUser((PVOID)loc_va, &gen_va, sizeof(gen_va))))
        continue;
      if (cur_unprot && cur_page != page) {
        PVOID pb = (PVOID)cur_page;
        SIZE_T psz = PAGE_SIZE;
        ULONG dummy = 0;
        MiProtectVirtual(process, &pb, &psz, cur_old_prot, &dummy);
        cur_unprot = FALSE;
      }
      if (!cur_unprot) {
        PVOID pb = (PVOID)page;
        SIZE_T psz = PAGE_SIZE;
        if (!NT_SUCCESS(
              MiProtectVirtual(process, &pb, &psz, PAGE_READWRITE, &cur_old_prot)))
          continue;
        cur_page = page;
        cur_unprot = TRUE;
      }
      KiCopyToUser((PVOID)loc_va, &gen_va, sizeof(gen_va));
    }
    pos += bsz;
  }

  if (cur_unprot) {
    PVOID pb = (PVOID)cur_page;
    SIZE_T psz = PAGE_SIZE;
    ULONG dummy = 0;
    MiProtectVirtual(process, &pb, &psz, cur_old_prot, &dummy);
  }
}

ULONG_PTR MiUserShadowBindBackingTarget(PEPROCESS process, ULONG_PTR va)
{
  if (!process || process->SystemProcess || !va || va > MIME_USER_ADDRESS_LIMIT)
    return va;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (!as->Root || !as->ShadowModules)
    return va;

  shadow_lock_acquire(as);
  MI_SHADOW_MODULE *mod = find_backing_owner(as, va);
  ULONG_PTR res = mod ? bind_backing_target_locked(process, mod, va) : va;
  shadow_lock_release(as);
  return res;
}

BOOLEAN MiUserShadowInstrumentR10Fast(PEPROCESS process, ULONG64 rip,
                                      ULONG64 *r10_out)
{
  *r10_out = rip;
  if (!process || !rip || rip > MIME_USER_ADDRESS_LIMIT)
    return TRUE;
  PMMADDRESS_SPACE as = &process->AddressSpace;
  if (!as->Root)
    return TRUE;

  ULONG64 state = KiDisableInterrupts();
  MI_FAULT_GATE_SLOT *slot = &MiFaultGateSlots[KeGetCurrentPrcb()->Number];
  __atomic_store_n(&slot->As, as, __ATOMIC_SEQ_CST);
  if (__atomic_load_n(&as->FaultGate, __ATOMIC_ACQUIRE) & MI_GATE_WRITER) {
    __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
    KiRestoreInterrupts(state);
    return FALSE;
  }
  ULONG_PTR gen = backing_to_genuine_unlocked(process, as, (ULONG_PTR)rip);
  if (gen && gen != (ULONG_PTR)rip &&
      genuine_to_backing_unlocked(as, gen) == (ULONG_PTR)rip)
    *r10_out = (ULONG64)gen;
  __atomic_store_n(&slot->As, nullptr, __ATOMIC_RELEASE);
  KiRestoreInterrupts(state);
  return TRUE;
}

void MiUserShadowDestroyAddressSpace(PMMADDRESS_SPACE as)
{
  shadow_cow_remove_range(as, 0, ~(ULONG_PTR)0);
  if (as->ShadowTable) {
    ExFreePool(as->ShadowTable);
    as->ShadowTable = nullptr;
  }
  while (as->ShadowModules) {
    MI_SHADOW_MODULE *m = as->ShadowModules;
    as->ShadowModules = m->Next;
    free_shadow_module_data(m);
  }
  as->ShadowStubVa = 0;
  as->ShadowThunkVa = 0;
  as->ShadowThunkNext = 0;
  as->ShadowThunkCap = 0;
  as->ShadowExePending = FALSE;
}

#else

void MiFreeShadowMeta(struct _MI_SHADOW_META *meta)
{
  (void)meta;
}

NTSTATUS MiTryCreateShadowImageSection(PFILE_OBJECT file,
                                       const MimeRomEntry *rom, ULONG flags,
                                       PSECTION *out)
{
  (void)file;
  (void)rom;
  (void)flags;
  *out = nullptr;
  return STATUS_NOT_SUPPORTED;
}

void MiUserShadowNoteCowPage(PMMADDRESS_SPACE as, ULONG_PTR page,
                             ULONG64 orig_pa)
{
  (void)as;
  (void)page;
  (void)orig_pa;
}

BOOLEAN KiFastUserShadowFault(PKTRAP_FRAME frame)
{
  (void)frame;
  return FALSE;
}

BOOLEAN MiUserShadowFault(PKTRAP_FRAME frame)
{
  (void)frame;
  return FALSE;
}

void MiUserShadowUnmap(PEPROCESS process, ULONG_PTR genuine_base)
{
  (void)process;
  (void)genuine_base;
}

void MiUserShadowDestroyAddressSpace(PMMADDRESS_SPACE as)
{
  (void)as;
}

NTSTATUS MiUserShadowPrepareExe(PEPROCESS process)
{
  (void)process;
  return STATUS_SUCCESS;
}

BOOLEAN MiUserShadowExePending(PEPROCESS process)
{
  (void)process;
  return FALSE;
}

BOOLEAN MiUserShadowIsBackingVa(PEPROCESS process, ULONG_PTR va)
{
  (void)process;
  (void)va;
  return FALSE;
}

ULONG_PTR MiUserShadowBackingToGenuine(PEPROCESS process, ULONG_PTR va)
{
  (void)process;
  return va;
}

ULONG_PTR MiUserShadowGenuineToBacking(PEPROCESS process, ULONG_PTR va)
{
  (void)process;
  return va;
}

ULONG_PTR MiUserShadowBindBackingTarget(PEPROCESS process, ULONG_PTR va)
{
  (void)process;
  return va;
}

BOOLEAN MiUserShadowInstrumentR10Fast(PEPROCESS process, ULONG64 rip,
                                      ULONG64 *r10_out)
{
  (void)process;
  *r10_out = rip;
  return TRUE;
}

#endif
