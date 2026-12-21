#include "trust_private.h"
#include <crypto/crypto.h>

#define CATADMIN_MAGIC 184
#define SHA1_SIZE 20
#define SHA256_SIZE 32

typedef struct CAT_ADMIN {
  DWORD Magic;
  GUID Subsystem;
  DWORD HashSize;
} CAT_ADMIN;

typedef struct CAT_INFO {
  WCHAR Path[MAX_PATH];
} CAT_INFO;

typedef struct CAT_ENTRY {
  ULONG64 Key;
  DWORD Catalog;
  DWORD Offset;
} CAT_ENTRY;

#define CAT_ENTRY_LIMIT 0x400000

static const GUID g_driver_action = {
  0xf750e6c3, 0x38ee, 0x11d1,
  {0x85, 0xe5, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee},
};

static const BYTE g_oid_signed[] = {
  0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 1, 7, 2,
};
static const BYTE g_oid_ctl[] = {
  0x2b, 6, 1, 4, 1, 0x82, 0x37, 0x0a, 1,
};
static const BYTE g_oid_indirect[] = {
  0x2b, 6, 1, 4, 1, 0x82, 0x37, 2, 1, 4,
};
static const BYTE g_oid_sha1[] = {0x2b, 0x0e, 3, 2, 0x1a};
static const BYTE g_oid_sha256[] = {
  0x60, 0x86, 0x48, 1, 0x65, 3, 4, 2, 1,
};

static SRWLOCK g_index_lock = SRWLOCK_INIT;
static CAT_ENTRY *g_entries;
static DWORD g_entry_count;
static WCHAR (*g_catalogs)[MAX_PATH];
static DWORD g_catalog_count;
static FILETIME g_index_stamp;
static GUID g_index_subsystem;
static BOOL g_index_ready;

static BOOL format_catroot(const GUID *sub, WCHAR out[MAX_PATH])
{
  WCHAR sys[MAX_PATH];
  DWORD n = GetSystemDirectoryW(sys, MAX_PATH);
  if (!n || n >= MAX_PATH) {
    wcscpy(sys, L"C:\\Windows\\System32");
  }
  int written = _snwprintf(
    out, MAX_PATH,
    L"%ls\\CatRoot\\{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}\\",
    sys, (unsigned)sub->Data1, (unsigned)sub->Data2, (unsigned)sub->Data3,
    (unsigned)sub->Data4[0], (unsigned)sub->Data4[1],
    (unsigned)sub->Data4[2], (unsigned)sub->Data4[3],
    (unsigned)sub->Data4[4], (unsigned)sub->Data4[5],
    (unsigned)sub->Data4[6], (unsigned)sub->Data4[7]
  );
  if (written <= 0 || written >= MAX_PATH) {
    return FALSE;
  }
  return TRUE;
}

static BOOL entry_before(const CAT_ENTRY *a, const CAT_ENTRY *b)
{
  if (a->Key != b->Key) {
    return a->Key < b->Key;
  }
  if (a->Catalog != b->Catalog) {
    return a->Catalog < b->Catalog;
  }
  return a->Offset < b->Offset;
}

static void sift(CAT_ENTRY *e, DWORD at, DWORD count)
{
  for (;;) {
    DWORD child = at * 2 + 1;
    if (child >= count) {
      return;
    }
    if (child + 1 < count && entry_before(&e[child], &e[child + 1])) {
      child++;
    }
    if (!entry_before(&e[at], &e[child])) {
      return;
    }
    CAT_ENTRY t = e[at];
    e[at] = e[child];
    e[child] = t;
    at = child;
  }
}

static void sort_entries(CAT_ENTRY *e, DWORD count)
{
  for (DWORD i = count / 2; i-- > 0;) {
    sift(e, i, count);
  }
  for (DWORD i = count; i-- > 1;) {
    CAT_ENTRY t = e[0];
    e[0] = e[i];
    e[i] = t;
    sift(e, 0, i);
  }
}

static BOOL store_stamp(PCWSTR catroot, FILETIME *stamp)
{
  WIN32_FILE_ATTRIBUTE_DATA about;
  WCHAR folder[MAX_PATH];
  SIZE_T len = wcslen(catroot);
  if (!len || len >= MAX_PATH) {
    return FALSE;
  }
  memcpy(folder, catroot, (len + 1) * sizeof(WCHAR));
  if (folder[len - 1] == L'\\') {
    folder[len - 1] = 0;
  }
  if (!GetFileAttributesExW(folder, GetFileExInfoStandard, &about)) {
    return FALSE;
  }
  *stamp = about.ftLastWriteTime;
  return TRUE;
}

static BOOL take_any(WT_BYTES *in, WT_DER *out)
{
  if (!in->size) {
    return FALSE;
  }
  return WtTake(in, in->data[0], out);
}

static void index_indirect_data(
  const BYTE *base,
  DWORD cat_idx,
  WT_BYTES indirect
)
{
  WT_DER data;
  WT_DER digest_info;
  WT_DER alg_seq;
  WT_DER alg_oid;
  WT_DER digest;
  if (!WtTake(&indirect, 0x30, &data) ||
      !WtTake(&indirect, 0x30, &digest_info)) {
    return;
  }
  if (!WtTake(&digest_info.value, 0x30, &alg_seq) ||
      !WtTake(&digest_info.value, 0x04, &digest)) {
    return;
  }
  if (!WtTake(&alg_seq.value, 0x06, &alg_oid)) {
    return;
  }
  DWORD want = 0;
  if (WtOid(alg_oid, g_oid_sha1, sizeof(g_oid_sha1))) {
    want = SHA1_SIZE;
  }
  else if (WtOid(alg_oid, g_oid_sha256, sizeof(g_oid_sha256))) {
    want = SHA256_SIZE;
  }
  else {
    return;
  }
  if (digest.value.size != want || g_entry_count >= CAT_ENTRY_LIMIT) {
    return;
  }
  CAT_ENTRY *e = &g_entries[g_entry_count++];
  memcpy(&e->Key, digest.value.data, sizeof(e->Key));
  e->Catalog = cat_idx;
  e->Offset = (DWORD)(digest.encoded.data - base);
}

static void index_catalog_ctl(
  const BYTE *bytes,
  DWORD size,
  DWORD cat_idx
)
{
  WT_BYTES root = {bytes, size};
  WT_DER ci;
  WT_DER ct;
  WT_DER sd_wrap;
  WT_DER sd;
  WT_DER ver;
  WT_DER algs;
  WT_DER eci;
  WT_DER ect;
  WT_DER ec_wrap;
  WT_DER ctl;
  if (!WtTake(&root, 0x30, &ci) ||
      !WtTake(&ci.value, 0x06, &ct) ||
      !WtOid(ct, g_oid_signed, sizeof(g_oid_signed)) ||
      !WtTake(&ci.value, 0xA0, &sd_wrap) ||
      !WtTake(&sd_wrap.value, 0x30, &sd) ||
      !WtTake(&sd.value, 0x02, &ver) ||
      !WtTake(&sd.value, 0x31, &algs) ||
      !WtTake(&sd.value, 0x30, &eci) ||
      !WtTake(&eci.value, 0x06, &ect) ||
      !WtOid(ect, g_oid_ctl, sizeof(g_oid_ctl)) ||
      !WtTake(&eci.value, 0xA0, &ec_wrap)) {
    return;
  }

  WT_BYTES ec_body = ec_wrap.value;
  if (ec_body.size && ec_body.data[0] == 0x04) {
    WT_DER oct;
    if (!WtTake(&ec_body, 0x04, &oct)) {
      return;
    }
    ec_body = oct.value;
  }
  if (!WtTake(&ec_body, 0x30, &ctl)) {
    return;
  }

  WT_BYTES p = ctl.value;
  WT_DER field;
  if (p.size && p.data[0] == 0x02) {
    if (!WtTake(&p, 0x02, &field)) {
      return;
    }
  }
  if (!WtTake(&p, 0x30, &field)) {
    return;
  }
  if (p.size && p.data[0] == 0x04) {
    if (!WtTake(&p, 0x04, &field)) {
      return;
    }
  }
  if (p.size && p.data[0] == 0x02) {
    if (!WtTake(&p, 0x02, &field)) {
      return;
    }
  }
  if (!take_any(&p, &field)) {
    return;
  }
  if (p.size && (p.data[0] == 0x17 || p.data[0] == 0x18)) {
    if (!take_any(&p, &field)) {
      return;
    }
  }
  if (!WtTake(&p, 0x30, &field)) {
    return;
  }

  WT_DER entries;
  if (!WtTake(&p, 0x30, &entries)) {
    return;
  }
  WT_BYTES subs = entries.value;
  while (subs.size && g_entry_count < CAT_ENTRY_LIMIT) {
    WT_DER sub;
    WT_DER id;
    WT_DER attrs;
    if (!WtTake(&subs, 0x30, &sub)) {
      break;
    }
    if (!WtTake(&sub.value, 0x04, &id) ||
        !WtTake(&sub.value, 0x31, &attrs)) {
      continue;
    }
    WT_BYTES attr_list = attrs.value;
    while (attr_list.size && g_entry_count < CAT_ENTRY_LIMIT) {
      WT_DER attr;
      WT_DER oid;
      WT_DER vals;
      if (!WtTake(&attr_list, 0x30, &attr)) {
        break;
      }
      if (!WtTake(&attr.value, 0x06, &oid) ||
          !WtTake(&attr.value, 0x31, &vals)) {
        continue;
      }
      if (!WtOid(oid, g_oid_indirect, sizeof(g_oid_indirect))) {
        continue;
      }
      WT_BYTES vlist = vals.value;
      while (vlist.size && g_entry_count < CAT_ENTRY_LIMIT) {
        WT_DER ind;
        if (!WtTake(&vlist, 0x30, &ind)) {
          break;
        }
        index_indirect_data(bytes, cat_idx, ind.value);
      }
    }
  }
}

static void build_index(PCWSTR catroot)
{
  if (g_entries) {
    VirtualFree(g_entries, 0, MEM_RELEASE);
  }
  if (g_catalogs) {
    VirtualFree(g_catalogs, 0, MEM_RELEASE);
  }
  g_entries = nullptr;
  g_catalogs = nullptr;
  g_entry_count = 0;
  g_catalog_count = 0;

  WCHAR pattern[MAX_PATH];
  if (_snwprintf(pattern, MAX_PATH, L"%ls*.cat", catroot) >= MAX_PATH) {
    return;
  }
  WIN32_FIND_DATAW found;
  HANDLE search = FindFirstFileW(pattern, &found);
  if (search == INVALID_HANDLE_VALUE) {
    return;
  }
  DWORD room = 0x4000;
  g_entries = VirtualAlloc(
    nullptr, (SIZE_T)CAT_ENTRY_LIMIT * sizeof(CAT_ENTRY),
    MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE
  );
  g_catalogs = VirtualAlloc(
    nullptr, (SIZE_T)room * sizeof(*g_catalogs),
    MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE
  );
  BYTE *bytes = nullptr;
  DWORD held = 0;
  do {
    if (!g_entries || !g_catalogs || g_catalog_count == room) {
      break;
    }
    WCHAR *path = g_catalogs[g_catalog_count];
    if (_snwprintf(path, MAX_PATH, L"%ls%ls", catroot, found.cFileName) >=
        MAX_PATH) {
      continue;
    }
    HANDLE file = CreateFileW(
      path, GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
      nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr
    );
    if (file == INVALID_HANDLE_VALUE) {
      continue;
    }
    DWORD size = GetFileSize(file, nullptr);
    DWORD got = 0;
    if (size != INVALID_FILE_SIZE && size > held) {
      if (bytes) {
        VirtualFree(bytes, 0, MEM_RELEASE);
      }
      held = (size + 0xFFFFFu) & ~0xFFFFFu;
      bytes = VirtualAlloc(
        nullptr, held, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE
      );
    }
    if (size != INVALID_FILE_SIZE && bytes &&
        ReadFile(file, bytes, size, &got, nullptr)) {
      index_catalog_ctl(bytes, got, g_catalog_count);
      g_catalog_count++;
    }
    CloseHandle(file);
  } while (FindNextFileW(search, &found));
  FindClose(search);
  if (bytes) {
    VirtualFree(bytes, 0, MEM_RELEASE);
  }
  if (g_entries) {
    sort_entries(g_entries, g_entry_count);
  }
}

static BOOL catalog_holds(
  DWORD catalog,
  DWORD offset,
  const BYTE *hash,
  DWORD hash_size
)
{
  BYTE there[2 + SHA256_SIZE];
  DWORD got = 0;
  HANDLE file = CreateFileW(
    g_catalogs[catalog], GENERIC_READ,
    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
    nullptr, OPEN_EXISTING, 0, nullptr
  );
  if (file == INVALID_HANDLE_VALUE) {
    return FALSE;
  }
  BOOL ok = SetFilePointer(file, (LONG)offset, nullptr, FILE_BEGIN) !=
              INVALID_SET_FILE_POINTER &&
            ReadFile(file, there, 2 + hash_size, &got, nullptr) &&
            got == 2 + hash_size && there[0] == 4 &&
            there[1] == hash_size && !memcmp(there + 2, hash, hash_size);
  CloseHandle(file);
  return ok;
}

static BOOL find_catalog(
  const GUID *subsystem,
  const BYTE *hash,
  DWORD hash_size,
  PCWSTR after,
  WCHAR path[MAX_PATH]
)
{
  if (hash_size != SHA1_SIZE && hash_size != SHA256_SIZE) {
    return FALSE;
  }
  WCHAR catroot[MAX_PATH];
  if (!format_catroot(subsystem, catroot)) {
    return FALSE;
  }
  BOOL found = FALSE;
  FILETIME stamp = {};
  AcquireSRWLockExclusive(&g_index_lock);
  BOOL same_sub = g_index_ready &&
                  !memcmp(&g_index_subsystem, subsystem, sizeof(GUID));
  if (!same_sub || !store_stamp(catroot, &stamp) || !g_entries ||
      CompareFileTime(&stamp, &g_index_stamp)) {
    build_index(catroot);
    g_index_stamp = stamp;
    g_index_subsystem = *subsystem;
    g_index_ready = TRUE;
  }
  ULONG64 key;
  memcpy(&key, hash, sizeof(key));
  DWORD low = 0;
  DWORD high = g_entry_count;
  while (low < high) {
    DWORD middle = low + (high - low) / 2;
    if (g_entries[middle].Key < key) {
      low = middle + 1;
    }
    else {
      high = middle;
    }
  }
  BOOL skipping = after != nullptr;
  DWORD last = ~0u;
  for (DWORD i = low;
       g_entries && i < g_entry_count && g_entries[i].Key == key && !found;
       i++) {
    const CAT_ENTRY *e = &g_entries[i];
    if (e->Catalog == last ||
        !catalog_holds(e->Catalog, e->Offset, hash, hash_size)) {
      continue;
    }
    last = e->Catalog;
    if (skipping) {
      if (!_wcsicmp(g_catalogs[e->Catalog], after)) {
        skipping = FALSE;
      }
      continue;
    }
    wcscpy(path, g_catalogs[e->Catalog]);
    found = TRUE;
  }
  ReleaseSRWLockExclusive(&g_index_lock);
  return found;
}

static BOOL catalogs_arrived(const GUID *subsystem)
{
  static LONG asked;
  if (memcmp(subsystem, &g_driver_action, sizeof(GUID)) != 0) {
    return FALSE;
  }
  if (InterlockedExchange(&asked, 1)) {
    return FALSE;
  }
  WCHAR catroot[MAX_PATH];
  if (!format_catroot(subsystem, catroot)) {
    return FALSE;
  }
  WCHAR build[32] = L"26300";
  DWORD bsize = sizeof(build);
  RegGetValueW(
    HKEY_LOCAL_MACHINE,
    L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
    L"CurrentBuildNumber", RRF_RT_REG_SZ, nullptr, build, &bsize
  );
  DWORD ubr = 1;
  DWORD usize = sizeof(ubr);
  RegGetValueW(
    HKEY_LOCAL_MACHINE,
    L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
    L"UBR", RRF_RT_REG_DWORD, nullptr, &ubr, &usize
  );
#if defined(__aarch64__) || defined(_M_ARM64)
  static const WCHAR arch[] = L"arm64";
#elif defined(__i386__) || defined(_M_IX86)
  static const WCHAR arch[] = L"x86";
#else
  static const WCHAR arch[] = L"amd64";
#endif
  WCHAR rollup[MAX_PATH];
  if (_snwprintf(
        rollup, MAX_PATH,
        L"%lsPackage_for_RollupFix~31bf3856ad364e35~%ls~~%ls.%u.1.0.cat",
        catroot, arch, build, (unsigned)ubr
      ) >= MAX_PATH) {
    return FALSE;
  }
  if (GetFileAttributesW(rollup) != INVALID_FILE_ATTRIBUTES) {
    return FALSE;
  }
  HANDLE file = CreateFileW(
    rollup, GENERIC_READ,
    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
    nullptr, OPEN_EXISTING, 0, nullptr
  );
  if (file == INVALID_HANDLE_VALUE) {
    return FALSE;
  }
  CloseHandle(file);
  return TRUE;
}

WINTRUSTAPI BOOL WINAPI CryptCATAdminAcquireContext2(HCATADMIN *admin, const GUID *subsystem, PCWSTR algorithm,
                                                    const void *policy, DWORD flags)
{
    if (!admin || flags || (algorithm && _wcsicmp(algorithm, L"SHA1") && _wcsicmp(algorithm, L"SHA256"))) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    CAT_ADMIN *a = LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, sizeof(*a));
    if (!a) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    a->Magic = CATADMIN_MAGIC;
    a->Subsystem = subsystem ? *subsystem : g_driver_action;
    a->HashSize = algorithm && !_wcsicmp(algorithm, L"SHA256") ? SHA256_SIZE : SHA1_SIZE;
    *admin = a;
    return TRUE;
}

WINTRUSTAPI BOOL WINAPI CryptCATAdminAcquireContext(HCATADMIN *admin, const GUID *subsystem, DWORD flags)
{
    return CryptCATAdminAcquireContext2(admin, subsystem, nullptr, nullptr, flags);
}

static BOOL valid_admin(HCATADMIN admin)
{
    return admin && ((CAT_ADMIN *)admin)->Magic == CATADMIN_MAGIC;
}

WINTRUSTAPI BOOL WINAPI CryptCATAdminReleaseContext(HCATADMIN admin, DWORD flags)
{
    if (!valid_admin(admin)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    ((CAT_ADMIN *)admin)->Magic = 0;
    LocalFree(admin);
    return TRUE;
}

static WORD word(const BYTE *p)
{
    return (WORD)(p[0] | p[1] << 8);
}

static DWORD dword(const BYTE *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (DWORD)p[3] << 24;
}

typedef struct PE_SLICE {
  DWORD Offset;
  DWORD Size;
} PE_SLICE;

static void hash_excluding(
  const MimeHashAlg *alg,
  MimeHashCtx *ctx,
  const BYTE *bytes,
  DWORD start,
  DWORD end,
  DWORD skip_start,
  DWORD skip_end
)
{
  if (start >= end) {
    return;
  }
  if (skip_start >= skip_end || skip_end <= start || skip_start >= end) {
    alg->update(ctx, bytes + start, end - start);
    return;
  }
  if (start < skip_start) {
    alg->update(ctx, bytes + start, skip_start - start);
  }
  if (skip_end < end) {
    alg->update(ctx, bytes + skip_end, end - skip_end);
  }
}

static BOOL pe_hash(
  const MimeHashAlg *alg,
  const BYTE *bytes,
  DWORD size,
  BYTE *hash
)
{
  if (size < 64 || word(bytes) != 0x5A4D) {
    return FALSE;
  }
  DWORD nt = dword(bytes + 60);
  if (nt > size - 24 || dword(bytes + nt) != 0x4550) {
    return FALSE;
  }
  DWORD sections = word(bytes + nt + 6);
  DWORD optional_size = word(bytes + nt + 20);
  DWORD optional = nt + 24;
  if (optional_size < 96 || optional > size || optional_size > size - optional) {
    return FALSE;
  }
  DWORD magic = word(bytes + optional);
  DWORD directories = magic == 0x10B ? 96 : magic == 0x20B ? 112 : 0;
  if (!directories || optional_size < directories) {
    return FALSE;
  }
  DWORD checksum = optional + 64;
  DWORD headers = dword(bytes + optional + 60);
  DWORD table = optional + optional_size;
  if (headers > size || table > headers || headers < checksum + 4 ||
      sections > (headers - table) / 40) {
    return FALSE;
  }

  DWORD rva_count = dword(bytes + optional + directories - 4);
  BOOL has_sec_dir = rva_count > 4 && optional_size >= directories + 40;
  DWORD directory = optional + directories + 32;
  DWORD cert_off = size;
  DWORD cert_size = 0;
  if (has_sec_dir) {
    if (headers < directory + 8) {
      return FALSE;
    }
    DWORD off = dword(bytes + directory);
    DWORD len = dword(bytes + directory + 4);
    if (off && len && off >= headers && off <= size && len <= size - off) {
      cert_off = off;
      cert_size = len;
    }
  }

  PE_SLICE stack_slices[96];
  PE_SLICE *slices = stack_slices;
  if (sections > RTL_NUMBER_OF(stack_slices)) {
    slices = LocalAlloc(LMEM_FIXED, (SIZE_T)sections * sizeof(PE_SLICE));
    if (!slices) {
      return FALSE;
    }
  }

  DWORD n = 0;
  for (DWORD i = 0; i < sections; i++) {
    const BYTE *sec = bytes + table + i * 40;
    DWORD raw_size = dword(sec + 16);
    DWORD raw_off = dword(sec + 20);
    if (!raw_size) {
      continue;
    }
    if (raw_off > size || raw_size > size - raw_off) {
      if (slices != stack_slices) {
        LocalFree(slices);
      }
      return FALSE;
    }
    DWORD at = n++;
    while (at && slices[at - 1].Offset > raw_off) {
      slices[at] = slices[at - 1];
      at--;
    }
    slices[at].Offset = raw_off;
    slices[at].Size = raw_size;
  }

  MimeHashCtx ctx;
  alg->init(&ctx);
  alg->update(&ctx, bytes, checksum);
  if (has_sec_dir) {
    alg->update(&ctx, bytes + checksum + 4, directory - (checksum + 4));
    alg->update(&ctx, bytes + directory + 8, headers - (directory + 8));
  }
  else {
    alg->update(&ctx, bytes + checksum + 4, headers - (checksum + 4));
  }

  DWORD cert_end = cert_off + cert_size;
  DWORD max_end = headers;
  for (DWORD i = 0; i < n; i++) {
    DWORD s_end = slices[i].Offset + slices[i].Size;
    hash_excluding(
      alg, &ctx, bytes, slices[i].Offset, s_end, cert_off, cert_end
    );
    if (s_end > max_end) {
      max_end = s_end;
    }
  }
  if (slices != stack_slices) {
    LocalFree(slices);
  }

  if (max_end < size) {
    hash_excluding(alg, &ctx, bytes, max_end, size, cert_off, cert_end);
  }
  alg->final(&ctx, hash);
  return TRUE;
}

static BOOL file_hash(const BYTE *bytes, DWORD size, BYTE *hash, DWORD hash_size)
{
  const MimeHashAlg *alg = hash_size == SHA256_SIZE ? &mime_sha256 : &mime_sha1;
  if (pe_hash(alg, bytes, size, hash)) {
    return TRUE;
  }
  mime_hash(alg, bytes, size, hash);
  return TRUE;
}

/*
 * with no buffer the size comes back, the call succeeds and the last error says the
 * buffer is too small. a buffer that is too small fails with that error and the size. a context acquired for sha256
 * hashes with it, 32 bytes, and no context or the older call hashes with sha1.
 */
static BOOL calc_hash(HANDLE file, DWORD *hash_size, BYTE *hash, DWORD flags, DWORD needed)
{
    if (flags || !file || file == INVALID_HANDLE_VALUE || !hash_size) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!hash || *hash_size < needed) {
        *hash_size = needed;
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return !hash;
    }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(file, &size))
        return FALSE;
    if (size.QuadPart > 0x7FFFFFFF) {
        SetLastError(ERROR_FILE_TOO_LARGE);
        return FALSE;
    }
    HANDLE mapping = size.QuadPart ? CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
    const BYTE *bytes = mapping ? MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0) : nullptr;
    if (size.QuadPart && !bytes) {
        DWORD error = GetLastError();
        if (mapping)
            CloseHandle(mapping);
        SetLastError(error);
        return FALSE;
    }
    BOOL ok = file_hash(bytes ? bytes : (const BYTE *)"", (DWORD)size.QuadPart, hash, needed);
    if (bytes)
        UnmapViewOfFile(bytes);
    if (mapping)
        CloseHandle(mapping);
    if (ok) {
        *hash_size = needed;
        SetLastError(ERROR_SUCCESS);
    }
    return ok;
}

WINTRUSTAPI BOOL WINAPI CryptCATAdminCalcHashFromFileHandle(HANDLE file, DWORD *hash_size, BYTE *hash, DWORD flags)
{
    return calc_hash(file, hash_size, hash, flags, SHA1_SIZE);
}

WINTRUSTAPI BOOL WINAPI CryptCATAdminCalcHashFromFileHandle2(HCATADMIN admin, HANDLE file, DWORD *hash_size,
                                                            BYTE *hash, DWORD flags)
{
    if (!valid_admin(admin)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return calc_hash(file, hash_size, hash, flags, ((CAT_ADMIN *)admin)->HashSize);
}

WINTRUSTAPI HCATINFO WINAPI CryptCATAdminEnumCatalogFromHash(HCATADMIN admin, BYTE *hash, DWORD hash_size,
                                                            DWORD flags, HCATINFO *previous)
{
    if (!valid_admin(admin) || !hash || !hash_size || flags) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    CAT_ADMIN *a = (CAT_ADMIN *)admin;
    CAT_INFO *after = previous ? *previous : nullptr;
    HCATINFO result = nullptr;
    WCHAR path[MAX_PATH];
    BOOL found = find_catalog(
      &a->Subsystem, hash, hash_size, after ? after->Path : nullptr, path
    );
    if (!found && !after && catalogs_arrived(&a->Subsystem)) {
      found = find_catalog(&a->Subsystem, hash, hash_size, nullptr, path);
    }
    DWORD error = ERROR_NOT_FOUND;
    if (found) {
        CAT_INFO *info = LocalAlloc(LMEM_FIXED, sizeof(*info));
        if (info) {
            wcscpy(info->Path, path);
            result = info;
        } else {
            error = ERROR_NOT_ENOUGH_MEMORY;
        }
    }
    if (after) {
        LocalFree(after);
        *previous = nullptr;
    }
    SetLastError(result ? ERROR_SUCCESS : error);
    return result;
}

WINTRUSTAPI BOOL WINAPI CryptCATAdminReleaseCatalogContext(HCATADMIN admin, HCATINFO info, DWORD flags)
{
    if (!valid_admin(admin) || !info) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    LocalFree(info);
    return TRUE;
}

WINTRUSTAPI BOOL WINAPI CryptCATCatalogInfoFromContext(HCATINFO info, CATALOG_INFO *catalog, DWORD flags)
{
    if (!info || !catalog) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    catalog->cbStruct = sizeof(*catalog);
    wcscpy(catalog->wszCatalogFile, ((CAT_INFO *)info)->Path);
    return TRUE;
}
