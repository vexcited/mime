/*
 * reading regf hive files: key nodes, subkey index lists and values. cells
 * are read on demand, the file cache keeps the hot parts in memory.
 */
#include "cm.h"

#define HBIN_START 0x1000u
#define HBIN_HEADER_SIZE 0x20u
#define BIG_DATA_SEGMENT 16344u
#define LH_MAX_ENTRIES 1012u
#define MAX_HIVE_DEPTH 512u
#define MAX_HIVE_SIZE (256u << 20)

static ULONG regf_checksum(const UCHAR *base)
{
  ULONG sum = 0;

  for (ULONG i = 0; i < 127u; i++) {
    ULONG word;
    memcpy(&word, base + i * 4u, 4);
    sum ^= word;
  }

  if (sum == 0xFFFFFFFFu)
    return 0xFFFFFFFEu;

  if (sum == 0)
    return 1u;

  return sum;
}

static NTSTATUS read_bytes(CM_HIVE *hive, ULONG64 offset, PVOID buffer, ULONG length)
{
    if (offset + length > hive->Size)
        return STATUS_REGISTRY_CORRUPT;
    if (!length)
        return STATUS_SUCCESS;
    if (hive->Image) {
        memcpy(buffer, hive->Image + offset, length);
        return STATUS_SUCCESS;
    }
    ULONG got = 0;
    NTSTATUS status = IoReadFileObject(hive->File, buffer, length, offset, &got);
    return NT_SUCCESS(status) && got == length ? STATUS_SUCCESS : STATUS_REGISTRY_CORRUPT;
}

/* offset is inside the cell data, checked against the cell size. */
static NTSTATUS read_cell(CM_HIVE *hive, ULONG cell, ULONG offset, PVOID buffer, ULONG length)
{
    if (cell & 7)
        return STATUS_REGISTRY_CORRUPT;
    LONG size;
    NTSTATUS status = read_bytes(hive, HBIN_START + (ULONG64)cell, &size, sizeof(size));
    if (!NT_SUCCESS(status))
        return status;
    if (size >= 0 || (ULONG64)offset + length > (ULONG64)(-(LONG64)size) - 4)
        return STATUS_REGISTRY_CORRUPT;
    return read_bytes(hive, HBIN_START + (ULONG64)cell + 4 + offset, buffer, length);
}

NTSTATUS CmpOpenHive(PCWSTR path, CM_HIVE **out)
{
    UNICODE_STRING us;
    RtlInitUnicodeString(&us, path);
    PFILE_OBJECT file;
    NTSTATUS status = IopOpenFileObject(&us, FILE_READ_DATA | SYNCHRONIZE, FILE_NON_DIRECTORY_FILE, &file);
    if (!NT_SUCCESS(status))
        return status;
    CM_HIVE *hive = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*hive), KI_TAG('C', 'm', 'H', 'v'));
    if (!hive) {
        ObDereferenceObject(file);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    hive->File = file;
    /* the ROM maps its files, the cells are then read in place. */
    const MimeRomEntry *rom = IoGetRomFile(file);
    if (rom)
        hive->Image = HalPhysmap(HalRomPhysical(rom));
    status = IoQueryFileSize(file, &hive->Size);
    UCHAR base[0x30];
    if (NT_SUCCESS(status))
        status = read_bytes(hive, 0, base, sizeof(base));
    if (NT_SUCCESS(status) && memcmp(base, "regf", 4) != 0)
        status = STATUS_REGISTRY_CORRUPT;
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(file);
        ExFreePool(hive);
        return status;
    }
    memcpy(&hive->Minor, base + 0x18, 4);
    memcpy(&hive->RootCell, base + 0x24, 4);
    *out = hive;
    return STATUS_SUCCESS;
}

NTSTATUS CmpOpenHiveFromFile(PFILE_OBJECT file, CM_HIVE **out)
{
  if (!file || !out)
    return STATUS_INVALID_PARAMETER;

  CM_HIVE *hive = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*hive),
                                  KI_TAG('C', 'm', 'H', 'v'));
  if (!hive)
    return STATUS_INSUFFICIENT_RESOURCES;

  memset(hive, 0, sizeof(*hive));
  ObReferenceObject(file);
  hive->File = file;

  const MimeRomEntry *rom = IoGetRomFile(file);
  if (rom)
    hive->Image = HalPhysmap(HalRomPhysical(rom));

  NTSTATUS status = IoQueryFileSize(file, &hive->Size);
  if (NT_SUCCESS(status) && hive->Size < HBIN_START + HBIN_HEADER_SIZE)
    status = STATUS_NOT_REGISTRY_FILE;

  UCHAR base[0x200];
  if (NT_SUCCESS(status))
    status = read_bytes(hive, 0, base, sizeof(base));

  if (NT_SUCCESS(status)) {
    ULONG major = 0;
    ULONG stored_sum = 0;
    ULONG bins_size = 0;
    UCHAR hbin_sig[4] = {};

    memcpy(&major, base + 0x14, 4);
    memcpy(&hive->Minor, base + 0x18, 4);
    memcpy(&hive->RootCell, base + 0x24, 4);
    memcpy(&bins_size, base + 0x28, 4);
    memcpy(&stored_sum, base + 0x1FC, 4);

    if (memcmp(base, "regf", 4) != 0 || major != 1u ||
        stored_sum != regf_checksum(base) || (hive->RootCell & 7u) != 0 ||
        (ULONG64)HBIN_START + hive->RootCell + 4u > hive->Size ||
        bins_size == 0 || (ULONG64)HBIN_START + bins_size > hive->Size) {
      status = STATUS_REGISTRY_CORRUPT;
    }
    else {
      status = read_bytes(hive, HBIN_START, hbin_sig, 4);
      if (NT_SUCCESS(status) && memcmp(hbin_sig, "hbin", 4) != 0)
        status = STATUS_REGISTRY_CORRUPT;
    }
  }

  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(file);
    ExFreePool(hive);
    return status;
  }

  *out = hive;
  return STATUS_SUCCESS;
}

void CmpCloseHive(CM_HIVE *hive)
{
  if (!hive)
    return;

  if (hive->File)
    ObDereferenceObject(hive->File);

  ExFreePool(hive);
}

static void decode_name(const UCHAR *raw, USHORT bytes, BOOLEAN ascii, PWCHAR out, PUSHORT chars)
{
    if (ascii) {
        if (bytes > 255)
            bytes = 255;
        for (USHORT i = 0; i < bytes; i++)
            out[i] = raw[i]; /* latin-1 */
        *chars = bytes;
    } else {
        if (bytes > 510)
            bytes = 510;
        memcpy(out, raw, bytes);
        *chars = bytes / sizeof(WCHAR);
    }
}

NTSTATUS CmpReadKey(CM_HIVE *hive, ULONG cell, CM_HIVE_KEY *key)
{
    UCHAR nk[0x4C + 512];
    NTSTATUS status = read_cell(hive, cell, 0, nk, 0x4C);
    if (!NT_SUCCESS(status))
        return status;
    if (nk[0] != 'n' || nk[1] != 'k')
        return STATUS_REGISTRY_CORRUPT;
    USHORT name_bytes;
    memcpy(&key->Flags, nk + 2, 2);
    memcpy(&key->LastWrite, nk + 4, 8);
    memcpy(&key->SubKeyCount, nk + 0x14, 4);
    memcpy(&key->SubKeyList, nk + 0x1C, 4);
    memcpy(&key->ValueCount, nk + 0x24, 4);
    memcpy(&key->ValueList, nk + 0x28, 4);
    memcpy(&name_bytes, nk + 0x48, 2);
    if (name_bytes > 512)
        return STATUS_REGISTRY_CORRUPT;
    status = read_cell(hive, cell, 0x4C, nk + 0x4C, name_bytes);
    if (!NT_SUCCESS(status))
        return status;
    decode_name(nk + 0x4C, name_bytes, (key->Flags & CM_HIVE_NAME_ASCII) != 0, key->Name, &key->NameLength);
    return STATUS_SUCCESS;
}

/* a security cell: signature, two links, count of nodes sharing it, size, then the descriptor. */
NTSTATUS CmpReadSecurity(CM_HIVE *hive, ULONG cell, SD_BLOB **out)
{
    ULONG security;
    NTSTATUS status = read_cell(hive, cell, 0x2C, &security, 4);
    if (!NT_SUCCESS(status))
        return status;
    UCHAR head[0x14];
    if (security == 0xFFFFFFFF)
        return STATUS_NOT_FOUND;
    status = read_cell(hive, security, 0, head, sizeof(head));
    if (!NT_SUCCESS(status))
        return status;
    ULONG size;
    memcpy(&size, head + 0x10, 4);
    if (head[0] != 's' || head[1] != 'k' || size < 20 || size > SD_MAX_LENGTH)
        return STATUS_REGISTRY_CORRUPT;
    PUCHAR bytes = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, KI_TAG('C', 'm', 'S', 'k'));
    if (!bytes)
        return STATUS_INSUFFICIENT_RESOURCES;
    status = read_cell(hive, security, sizeof(head), bytes, size);
    if (NT_SUCCESS(status))
        status = SeSdFromBytes(bytes, size, out) == STATUS_SUCCESS ? STATUS_SUCCESS : STATUS_REGISTRY_CORRUPT;
    ExFreePool(bytes);
    return status;
}

/* walks an lf, lh, li or ri index list. */
static NTSTATUS walk_list(CM_HIVE *hive, ULONG cell, int depth, NTSTATUS (*fn)(PVOID, ULONG), PVOID ctx)
{
    UCHAR header[4];
    NTSTATUS status = read_cell(hive, cell, 0, header, 4);
    if (!NT_SUCCESS(status))
        return status;
    USHORT count;
    memcpy(&count, header + 2, 2);
    BOOLEAN pairs = header[1] == 'f' || header[1] == 'h';
    BOOLEAN valid = header[0] == 'l' ? (pairs || header[1] == 'i') : (header[0] == 'r' && header[1] == 'i' && depth == 0);
    if (!valid)
        return STATUS_REGISTRY_CORRUPT;
    ULONG stride = pairs ? 8 : 4;
    ULONG *entries = ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)count * stride + 8, KI_TAG('C', 'm', 'L', 's'));
    if (!entries)
        return STATUS_INSUFFICIENT_RESOURCES;
    status = read_cell(hive, cell, 4, entries, count * stride);
    for (ULONG i = 0; i < count && NT_SUCCESS(status); i++) {
        ULONG target = entries[i * (stride / 4)];
        status = header[0] == 'r' ? walk_list(hive, target, depth + 1, fn, ctx) : fn(ctx, target);
    }
    ExFreePool(entries);
    return status;
}

NTSTATUS CmpForEachSubKey(CM_HIVE *hive, const CM_HIVE_KEY *key, NTSTATUS (*fn)(PVOID ctx, ULONG cell), PVOID ctx)
{
    if (!key->SubKeyCount || key->SubKeyList == 0xFFFFFFFF)
        return STATUS_SUCCESS;
    return walk_list(hive, key->SubKeyList, 0, fn, ctx);
}

static NTSTATUS read_data(CM_HIVE *hive, ULONG cell, ULONG length, PUCHAR out)
{
    if (hive->Minor < 4 || length <= BIG_DATA_SEGMENT)
        return read_cell(hive, cell, 0, out, length);
    UCHAR db[8];
    NTSTATUS status = read_cell(hive, cell, 0, db, 8);
    if (!NT_SUCCESS(status))
        return status;
    if (db[0] != 'd' || db[1] != 'b')
        return read_cell(hive, cell, 0, out, length);
    USHORT segments;
    ULONG list;
    memcpy(&segments, db + 2, 2);
    memcpy(&list, db + 4, 4);
    ULONG done = 0;
    for (USHORT i = 0; i < segments && done < length && NT_SUCCESS(status); i++) {
        ULONG segment;
        status = read_cell(hive, list, i * 4, &segment, 4);
        ULONG n = length - done < BIG_DATA_SEGMENT ? length - done : BIG_DATA_SEGMENT;
        if (NT_SUCCESS(status))
            status = read_cell(hive, segment, 0, out + done, n);
        done += n;
    }
    return NT_SUCCESS(status) && done == length ? STATUS_SUCCESS : STATUS_REGISTRY_CORRUPT;
}

NTSTATUS CmpReadValue(CM_HIVE *hive, const CM_HIVE_KEY *key, ULONG index, PWCHAR name, PUSHORT name_chars,
                      PULONG type, PUCHAR *data, PULONG data_length)
{
    *data = nullptr;
    ULONG vk_cell;
    NTSTATUS status = read_cell(hive, key->ValueList, index * 4, &vk_cell, 4);
    UCHAR vk[0x14 + 512];
    if (NT_SUCCESS(status))
        status = read_cell(hive, vk_cell, 0, vk, 0x14);
    if (!NT_SUCCESS(status))
        return status;
    if (vk[0] != 'v' || vk[1] != 'k')
        return STATUS_REGISTRY_CORRUPT;
    USHORT name_bytes, flags;
    ULONG size, offset;
    memcpy(&name_bytes, vk + 2, 2);
    memcpy(&size, vk + 4, 4);
    memcpy(&offset, vk + 8, 4);
    memcpy(type, vk + 0xC, 4);
    memcpy(&flags, vk + 0x10, 2);
    if (name_bytes > 512)
        return STATUS_REGISTRY_CORRUPT;
    status = read_cell(hive, vk_cell, 0x14, vk + 0x14, name_bytes);
    if (!NT_SUCCESS(status))
        return status;
    decode_name(vk + 0x14, name_bytes, (flags & 1) != 0, name, name_chars);

    BOOLEAN inline_data = (size & 0x80000000u) != 0;
    ULONG length = size & 0x7FFFFFFFu;
    if (inline_data && length > 4)
        return STATUS_REGISTRY_CORRUPT;
    if (length > (64u << 20))
        return STATUS_REGISTRY_CORRUPT;
    PUCHAR buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, length ? length : 1, KI_TAG('C', 'm', 'V', 'd'));
    if (!buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (inline_data)
        memcpy(buffer, &offset, length);
    else if (length)
        status = read_data(hive, offset, length, buffer);
    if (!NT_SUCCESS(status)) {
        ExFreePool(buffer);
        return status;
    }
    *data = buffer;
    *data_length = length;
    return STATUS_SUCCESS;
}

void CmpFreeDetachedTree(CM_NODE *node)
{
  if (!node)
    return;

  CM_NODE *child = node->Child;
  while (child) {
    CM_NODE *next = child->Next;
    CmpFreeDetachedTree(child);
    child = next;
  }

  CM_VALUE *v = node->Values;
  while (v) {
    CM_VALUE *next = v->Next;
    if (v->Data)
      ExFreePool(v->Data);
    ExFreePool(v);
    v = next;
  }

  if (node->ChildHash)
    ExFreePool(node->ChildHash);

  if (node->Sd)
    SeSdDereference(node->Sd);

  if (node->Name && node->Name != node->InlineName)
    ExFreePool(node->Name);

  ExFreePool(node);
}

typedef struct LOAD_TREE_CTX {
  CM_HIVE *Hive;
  CM_NODE *Parent;
  ULONG Depth;
} LOAD_TREE_CTX;

static NTSTATUS load_tree_child(PVOID ctx_ptr, ULONG cell)
{
  LOAD_TREE_CTX *ctx = ctx_ptr;
  CM_NODE *child = nullptr;
  NTSTATUS status = CmpLoadHiveTree(ctx->Hive, cell, ctx->Depth + 1u, &child);
  if (!NT_SUCCESS(status))
    return status;

  child->Parent = ctx->Parent;
  CmpLinkChild(ctx->Parent, child);
  return STATUS_SUCCESS;
}

NTSTATUS CmpLoadHiveTree(CM_HIVE *hive, ULONG cell, ULONG depth,
                         CM_NODE **out)
{
  if (depth > MAX_HIVE_DEPTH)
    return STATUS_REGISTRY_CORRUPT;

  CM_HIVE_KEY *hk = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*hk),
                                    KI_TAG('C', 'm', 'H', 'k'));
  if (!hk)
    return STATUS_INSUFFICIENT_RESOURCES;

  NTSTATUS status = CmpReadKey(hive, cell, hk);
  if (!NT_SUCCESS(status)) {
    ExFreePool(hk);
    return status;
  }

  CM_NODE *node = CmpNewDetachedNode(nullptr, hk->Name, hk->NameLength);
  if (!node) {
    ExFreePool(hk);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  node->Flags = CM_NODE_CHILDREN_LOADED | CM_NODE_VALUES_LOADED;
  if (hk->Flags & CM_HIVE_KEY_LINK)
    node->Flags |= CM_NODE_LINK;
  node->LastWrite = hk->LastWrite;

  SD_BLOB *sd = nullptr;
  if (NT_SUCCESS(CmpReadSecurity(hive, cell, &sd)))
    node->Sd = sd;

  PWCHAR vname = ExAllocatePool2(POOL_FLAG_NON_PAGED, 256u * sizeof(WCHAR),
                                 KI_TAG('C', 'm', 'V', 'n'));
  if (!vname) {
    ExFreePool(hk);
    CmpFreeDetachedTree(node);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  CM_VALUE **vtail = &node->Values;
  for (ULONG i = 0; i < hk->ValueCount && NT_SUCCESS(status); i++) {
    USHORT nchars = 0;
    ULONG vtype = 0;
    ULONG vlen = 0;
    PUCHAR vdata = nullptr;

    status = CmpReadValue(hive, hk, i, vname, &nchars, &vtype, &vdata, &vlen);
    if (!NT_SUCCESS(status))
      break;

    CM_VALUE *v = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                  sizeof(CM_VALUE) + nchars * sizeof(WCHAR),
                                  KI_TAG('C', 'm', 'V', 'l'));
    if (!v) {
      ExFreePool(vdata);
      status = STATUS_INSUFFICIENT_RESOURCES;
      break;
    }

    memset(v, 0, sizeof(*v));
    v->Type = vtype;
    v->Data = vdata;
    v->DataLength = vlen;
    v->Written = TRUE;
    v->NameLength = nchars;
    if (nchars)
      memcpy(v->Name, vname, nchars * sizeof(WCHAR));

    *vtail = v;
    vtail = &v->Next;
  }

  ExFreePool(vname);

  if (NT_SUCCESS(status)) {
    LOAD_TREE_CTX ctx = {
      .Hive = hive,
      .Parent = node,
      .Depth = depth,
    };
    status = CmpForEachSubKey(hive, hk, load_tree_child, &ctx);
  }

  ExFreePool(hk);

  if (!NT_SUCCESS(status)) {
    CmpFreeDetachedTree(node);
    return status;
  }

  *out = node;
  return STATUS_SUCCESS;
}

typedef struct HIVE_SK_ENTRY {
  ULONG Cell;
  ULONG RefCount;
  SD_BLOB *Sd;
} HIVE_SK_ENTRY;

typedef struct CM_HIVE_WRITER {
  PUCHAR Data;
  ULONG Size;
  ULONG Capacity;
  ULONG BinOffset;
  ULONG BinSize;
  ULONG BinCursor;
  LARGE_INTEGER Timestamp;
  HIVE_SK_ENTRY *SkList;
  ULONG SkCount;
  ULONG SkCapacity;
  SD_BLOB *DefaultSd;
} CM_HIVE_WRITER;

static void writer_put16(PUCHAR p, USHORT v)
{
  memcpy(p, &v, 2);
}

static void writer_put32(PUCHAR p, ULONG v)
{
  memcpy(p, &v, 4);
}

static void writer_put64(PUCHAR p, ULONG64 v)
{
  memcpy(p, &v, 8);
}

static NTSTATUS writer_reserve(CM_HIVE_WRITER *w, ULONG needed)
{
  if (needed > MAX_HIVE_SIZE)
    return STATUS_INSUFFICIENT_RESOURCES;

  if (needed <= w->Capacity)
    return STATUS_SUCCESS;

  ULONG cap = w->Capacity ? w->Capacity : 16384u;
  while (cap < needed) {
    if (cap > MAX_HIVE_SIZE / 2u) {
      cap = MAX_HIVE_SIZE;
      break;
    }
    cap *= 2u;
  }

  if (cap < needed)
    return STATUS_INSUFFICIENT_RESOURCES;

  PUCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, cap,
                               KI_TAG('C', 'm', 'H', 'w'));
  if (!buf)
    return STATUS_INSUFFICIENT_RESOURCES;

  if (w->Data) {
    memcpy(buf, w->Data, w->Size);
    ExFreePool(w->Data);
  }

  w->Data = buf;
  w->Capacity = cap;
  return STATUS_SUCCESS;
}

static void writer_close_bin(CM_HIVE_WRITER *w)
{
  if (w->BinOffset == 0xFFFFFFFFu)
    return;

  if (w->BinCursor < w->BinSize) {
    LONG rem = (LONG)(w->BinSize - w->BinCursor);
    memcpy(w->Data + HBIN_START + w->BinOffset + w->BinCursor, &rem, 4);
    w->BinCursor = w->BinSize;
  }
}

static NTSTATUS writer_open_bin(CM_HIVE_WRITER *w, ULONG min_cell_bytes)
{
  writer_close_bin(w);

  ULONG need = HBIN_HEADER_SIZE + min_cell_bytes;
  ULONG bsize = (need + 0xFFFu) & ~0xFFFu;
  if (bsize < HBIN_START)
    bsize = HBIN_START;

  NTSTATUS status = writer_reserve(w, w->Size + bsize);
  if (!NT_SUCCESS(status))
    return status;

  ULONG bin_off = w->Size - HBIN_START;
  PUCHAR hdr = w->Data + w->Size;
  memset(hdr, 0, bsize);

  memcpy(hdr, "hbin", 4);
  writer_put32(hdr + 0x04, bin_off);
  writer_put32(hdr + 0x08, bsize);
  writer_put64(hdr + 0x14, (ULONG64)w->Timestamp.QuadPart);

  w->BinOffset = bin_off;
  w->BinSize = bsize;
  w->BinCursor = HBIN_HEADER_SIZE;
  w->Size += bsize;
  return STATUS_SUCCESS;
}

static NTSTATUS writer_alloc_cell(CM_HIVE_WRITER *w, ULONG payload_size,
                                  PULONG out_cell)
{
  ULONG cell_size = (4u + payload_size + 7u) & ~7u;
  if (cell_size < 8u)
    cell_size = 8u;

  if (w->BinOffset == 0xFFFFFFFFu || w->BinCursor + cell_size > w->BinSize) {
    NTSTATUS status = writer_open_bin(w, cell_size);
    if (!NT_SUCCESS(status))
      return status;
  }

  ULONG cell = w->BinOffset + w->BinCursor;
  LONG neg_size = -(LONG)cell_size;
  PUCHAR dst = w->Data + HBIN_START + cell;
  memset(dst, 0, cell_size);
  memcpy(dst, &neg_size, 4);

  w->BinCursor += cell_size;
  *out_cell = cell;
  return STATUS_SUCCESS;
}

static PUCHAR writer_cell_ptr(CM_HIVE_WRITER *w, ULONG cell)
{
  return w->Data + HBIN_START + cell + 4u;
}

static BOOLEAN name_is_ascii(const WCHAR *name, ULONG chars)
{
  for (ULONG i = 0; i < chars; i++) {
    if (name[i] > 0x7Fu)
      return FALSE;
  }

  return TRUE;
}

static void encode_name(PUCHAR dst, const WCHAR *name, ULONG chars,
                        BOOLEAN ascii)
{
  if (ascii) {
    for (ULONG i = 0; i < chars; i++)
      dst[i] = (UCHAR)name[i];
  }
  else if (chars) {
    memcpy(dst, name, chars * sizeof(WCHAR));
  }
}

static ULONG lh_name_hash(const WCHAR *name, ULONG chars)
{
  ULONG h = 0;

  for (ULONG i = 0; i < chars; i++)
    h = h * 37u + (ULONG)(WCHAR)towupper(name[i]);

  return h;
}

static NTSTATUS writer_get_sk(CM_HIVE_WRITER *w, CM_NODE *node,
                              PULONG out_cell)
{
  SD_BLOB *sd = nullptr;
  NTSTATUS status = CmpEffectiveSd(node, &sd);
  if (!NT_SUCCESS(status) || !sd) {
    if (!w->DefaultSd) {
      status = SeSdSystemDefault(CmKeyType->Init.GenericMapping, TRUE,
                                 &w->DefaultSd);
      if (!NT_SUCCESS(status))
        return status;
    }
    sd = SeSdReference(w->DefaultSd);
  }

  for (ULONG i = 0; i < w->SkCount; i++) {
    SD_BLOB *cur = w->SkList[i].Sd;
    if (cur->Length == sd->Length &&
        memcmp(cur->Data, sd->Data, sd->Length) == 0) {
      w->SkList[i].RefCount++;
      writer_put32(writer_cell_ptr(w, w->SkList[i].Cell) + 0x0C,
                   w->SkList[i].RefCount);
      SeSdDereference(sd);
      *out_cell = w->SkList[i].Cell;
      return STATUS_SUCCESS;
    }
  }

  if (w->SkCount == w->SkCapacity) {
    ULONG ncap = w->SkCapacity ? w->SkCapacity * 2u : 16u;
    HIVE_SK_ENTRY *nlist = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                           ncap * sizeof(*nlist),
                                           KI_TAG('C', 'm', 'S', 'l'));
    if (!nlist) {
      SeSdDereference(sd);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (w->SkList) {
      memcpy(nlist, w->SkList, w->SkCount * sizeof(*nlist));
      ExFreePool(w->SkList);
    }
    w->SkList = nlist;
    w->SkCapacity = ncap;
  }

  ULONG sk_cell = 0;
  status = writer_alloc_cell(w, 0x14u + sd->Length, &sk_cell);
  if (!NT_SUCCESS(status)) {
    SeSdDereference(sd);
    return status;
  }

  PUCHAR p = writer_cell_ptr(w, sk_cell);
  p[0] = 's';
  p[1] = 'k';
  writer_put16(p + 0x02, 0);
  writer_put32(p + 0x04, sk_cell);
  writer_put32(p + 0x08, sk_cell);
  writer_put32(p + 0x0C, 1u);
  writer_put32(p + 0x10, sd->Length);
  memcpy(p + 0x14, sd->Data, sd->Length);

  w->SkList[w->SkCount].Cell = sk_cell;
  w->SkList[w->SkCount].RefCount = 1u;
  w->SkList[w->SkCount].Sd = sd;
  w->SkCount++;

  *out_cell = sk_cell;
  return STATUS_SUCCESS;
}

static NTSTATUS writer_emit_value(CM_HIVE_WRITER *w, const CM_VALUE *v,
                                  PULONG out_vk)
{
  ULONG data_size_field = 0;
  ULONG data_offset_field = 0xFFFFFFFFu;
  NTSTATUS status = STATUS_SUCCESS;

  if (v->DataLength <= 4u) {
    data_size_field = 0x80000000u | v->DataLength;
    data_offset_field = 0;
    if (v->DataLength)
      memcpy(&data_offset_field, v->Data, v->DataLength);
  }
  else if (v->DataLength <= BIG_DATA_SEGMENT) {
    ULONG data_cell = 0;
    status = writer_alloc_cell(w, v->DataLength, &data_cell);
    if (!NT_SUCCESS(status))
      return status;
    memcpy(writer_cell_ptr(w, data_cell), v->Data, v->DataLength);
    data_size_field = v->DataLength;
    data_offset_field = data_cell;
  }
  else {
    ULONG seg_count =
      (v->DataLength + BIG_DATA_SEGMENT - 1u) / BIG_DATA_SEGMENT;
    if (seg_count > 0xFFFFu)
      return STATUS_INVALID_PARAMETER;

    ULONG *seg_cells = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                       seg_count * sizeof(ULONG),
                                       KI_TAG('C', 'm', 'D', 'b'));
    if (!seg_cells)
      return STATUS_INSUFFICIENT_RESOURCES;

    ULONG done = 0;
    for (ULONG i = 0; i < seg_count && NT_SUCCESS(status); i++) {
      ULONG chunk = v->DataLength - done < BIG_DATA_SEGMENT
                      ? v->DataLength - done
                      : BIG_DATA_SEGMENT;
      status = writer_alloc_cell(w, chunk, &seg_cells[i]);
      if (NT_SUCCESS(status))
        memcpy(writer_cell_ptr(w, seg_cells[i]), v->Data + done, chunk);
      done += chunk;
    }

    ULONG list_cell = 0;
    if (NT_SUCCESS(status))
      status = writer_alloc_cell(w, seg_count * 4u, &list_cell);
    if (NT_SUCCESS(status))
      memcpy(writer_cell_ptr(w, list_cell), seg_cells, seg_count * 4u);

    ExFreePool(seg_cells);

    ULONG db_cell = 0;
    if (NT_SUCCESS(status))
      status = writer_alloc_cell(w, 8u, &db_cell);
    if (!NT_SUCCESS(status))
      return status;

    PUCHAR db = writer_cell_ptr(w, db_cell);
    db[0] = 'd';
    db[1] = 'b';
    writer_put16(db + 2, (USHORT)seg_count);
    writer_put32(db + 4, list_cell);

    data_size_field = v->DataLength;
    data_offset_field = db_cell;
  }

  BOOLEAN ascii = name_is_ascii(v->Name, v->NameLength);
  ULONG name_bytes = ascii ? v->NameLength : v->NameLength * sizeof(WCHAR);

  ULONG vk_cell = 0;
  status = writer_alloc_cell(w, 0x14u + name_bytes, &vk_cell);
  if (!NT_SUCCESS(status))
    return status;

  PUCHAR p = writer_cell_ptr(w, vk_cell);
  p[0] = 'v';
  p[1] = 'k';
  writer_put16(p + 0x02, (USHORT)name_bytes);
  writer_put32(p + 0x04, data_size_field);
  writer_put32(p + 0x08, data_offset_field);
  writer_put32(p + 0x0C, v->Type);
  writer_put16(p + 0x10, ascii ? 1u : 0u);
  writer_put16(p + 0x12, 0);
  encode_name(p + 0x14, v->Name, v->NameLength, ascii);

  *out_vk = vk_cell;
  return STATUS_SUCCESS;
}

typedef struct MERGED_CHILD {
  CM_NODE *High;
  CM_NODE *Low;
  ULONG Cell;
  ULONG Hash;
} MERGED_CHILD;

static NTSTATUS writer_emit_subkey_list(CM_HIVE_WRITER *w,
                                        const MERGED_CHILD *children,
                                        ULONG count, PULONG out_cell)
{
  if (!count) {
    *out_cell = 0xFFFFFFFFu;
    return STATUS_SUCCESS;
  }

  if (count <= LH_MAX_ENTRIES) {
    ULONG cell = 0;
    NTSTATUS status = writer_alloc_cell(w, 4u + count * 8u, &cell);
    if (!NT_SUCCESS(status))
      return status;

    PUCHAR p = writer_cell_ptr(w, cell);
    p[0] = 'l';
    p[1] = 'h';
    writer_put16(p + 2, (USHORT)count);
    for (ULONG i = 0; i < count; i++) {
      writer_put32(p + 4u + i * 8u, children[i].Cell);
      writer_put32(p + 8u + i * 8u, children[i].Hash);
    }

    *out_cell = cell;
    return STATUS_SUCCESS;
  }

  ULONG chunks = (count + LH_MAX_ENTRIES - 1u) / LH_MAX_ENTRIES;
  if (chunks > 0xFFFFu)
    return STATUS_INSUFFICIENT_RESOURCES;

  ULONG *lh_cells = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                    chunks * sizeof(ULONG),
                                    KI_TAG('C', 'm', 'R', 'i'));
  if (!lh_cells)
    return STATUS_INSUFFICIENT_RESOURCES;

  NTSTATUS status = STATUS_SUCCESS;
  for (ULONG c = 0; c < chunks && NT_SUCCESS(status); c++) {
    ULONG base = c * LH_MAX_ENTRIES;
    ULONG n = count - base < LH_MAX_ENTRIES ? count - base : LH_MAX_ENTRIES;
    status = writer_emit_subkey_list(w, children + base, n, &lh_cells[c]);
  }

  ULONG ri_cell = 0;
  if (NT_SUCCESS(status))
    status = writer_alloc_cell(w, 4u + chunks * 4u, &ri_cell);

  if (NT_SUCCESS(status)) {
    PUCHAR p = writer_cell_ptr(w, ri_cell);
    p[0] = 'r';
    p[1] = 'i';
    writer_put16(p + 2, (USHORT)chunks);
    for (ULONG c = 0; c < chunks; c++)
      writer_put32(p + 4u + c * 4u, lh_cells[c]);
    *out_cell = ri_cell;
  }

  ExFreePool(lh_cells);
  return status;
}

static NTSTATUS writer_emit_node(CM_HIVE_WRITER *w, CM_NODE *high,
                                 CM_NODE *low, ULONG parent_cell,
                                 BOOLEAN is_root, ULONG depth,
                                 PULONG out_cell)
{
  if (depth > MAX_HIVE_DEPTH)
    return STATUS_NAME_TOO_LONG;

  CM_NODE *primary = high ? high : low;
  if (!primary)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = STATUS_SUCCESS;
  if (high) {
    status = CmpLoadChildren(high);
    if (NT_SUCCESS(status))
      status = CmpLoadValues(high);
  }
  if (NT_SUCCESS(status) && low) {
    status = CmpLoadChildren(low);
    if (NT_SUCCESS(status))
      status = CmpLoadValues(low);
  }
  if (!NT_SUCCESS(status))
    return status;

  BOOLEAN ascii = name_is_ascii(primary->Name, primary->NameLength);
  ULONG name_bytes =
    ascii ? primary->NameLength : primary->NameLength * sizeof(WCHAR);

  ULONG nk_cell = 0;
  status = writer_alloc_cell(w, 0x4Cu + name_bytes, &nk_cell);
  if (!NT_SUCCESS(status))
    return status;

  ULONG sk_cell = 0xFFFFFFFFu;
  status = writer_get_sk(w, primary, &sk_cell);
  if (!NT_SUCCESS(status))
    return status;

  ULONG val_count = 0;
  for (CM_VALUE *v = high ? high->Values : nullptr; v; v = v->Next)
    val_count++;
  for (CM_VALUE *v = low ? low->Values : nullptr; v; v = v->Next) {
    if (!high || !CmpFindValue(high, v->Name, v->NameLength))
      val_count++;
  }

  ULONG value_list_cell = 0xFFFFFFFFu;
  ULONG max_val_name = 0;
  ULONG max_val_data = 0;

  if (val_count) {
    ULONG *vk_cells = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                      val_count * sizeof(ULONG),
                                      KI_TAG('C', 'm', 'V', 'k'));
    if (!vk_cells)
      return STATUS_INSUFFICIENT_RESOURCES;

    ULONG idx = 0;
    for (CM_VALUE *v = high ? high->Values : nullptr;
         v && NT_SUCCESS(status); v = v->Next) {
      status = writer_emit_value(w, v, &vk_cells[idx++]);
      if (v->NameLength * sizeof(WCHAR) > max_val_name)
        max_val_name = v->NameLength * sizeof(WCHAR);
      if (v->DataLength > max_val_data)
        max_val_data = v->DataLength;
    }

    for (CM_VALUE *v = low ? low->Values : nullptr;
         v && NT_SUCCESS(status); v = v->Next) {
      if (high && CmpFindValue(high, v->Name, v->NameLength))
        continue;
      status = writer_emit_value(w, v, &vk_cells[idx++]);
      if (v->NameLength * sizeof(WCHAR) > max_val_name)
        max_val_name = v->NameLength * sizeof(WCHAR);
      if (v->DataLength > max_val_data)
        max_val_data = v->DataLength;
    }

    if (NT_SUCCESS(status))
      status = writer_alloc_cell(w, val_count * 4u, &value_list_cell);
    if (NT_SUCCESS(status))
      memcpy(writer_cell_ptr(w, value_list_cell), vk_cells, val_count * 4u);

    ExFreePool(vk_cells);
    if (!NT_SUCCESS(status))
      return status;
  }

  ULONG sub_cap = 0;
  for (CM_NODE *c = high ? high->Child : nullptr; c; c = c->Next) {
    if (!(c->Flags & CM_NODE_DELETED))
      sub_cap++;
  }
  for (CM_NODE *c = low ? low->Child : nullptr; c; c = c->Next) {
    if (!(c->Flags & CM_NODE_DELETED))
      sub_cap++;
  }

  ULONG sub_count = 0;
  ULONG subkey_list_cell = 0xFFFFFFFFu;
  ULONG max_sub_name = 0;

  if (sub_cap) {
    MERGED_CHILD *subs = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                         sub_cap * sizeof(*subs),
                                         KI_TAG('C', 'm', 'S', 'b'));
    if (!subs)
      return STATUS_INSUFFICIENT_RESOURCES;

    CM_NODE *hc = high ? high->Child : nullptr;
    CM_NODE *lc = low ? low->Child : nullptr;
    while (hc || lc) {
      while (hc && (hc->Flags & CM_NODE_DELETED))
        hc = hc->Next;
      while (lc && (lc->Flags & CM_NODE_DELETED))
        lc = lc->Next;
      if (!hc && !lc)
        break;

      CM_NODE *pick_h = nullptr;
      CM_NODE *pick_l = nullptr;
      if (hc && lc) {
        LONG cmp = CmpCompareNames(hc->Name, hc->NameLength,
                                   lc->Name, lc->NameLength);
        if (cmp < 0) {
          pick_h = hc;
          hc = hc->Next;
        }
        else if (cmp > 0) {
          pick_l = lc;
          lc = lc->Next;
        }
        else {
          pick_h = hc;
          pick_l = lc;
          hc = hc->Next;
          lc = lc->Next;
        }
      }
      else if (hc) {
        pick_h = hc;
        hc = hc->Next;
      }
      else {
        pick_l = lc;
        lc = lc->Next;
      }

      CM_NODE *pnode = pick_h ? pick_h : pick_l;
      subs[sub_count].High = pick_h;
      subs[sub_count].Low = pick_l;
      subs[sub_count].Cell = 0xFFFFFFFFu;
      subs[sub_count].Hash = lh_name_hash(pnode->Name, pnode->NameLength);
      if (pnode->NameLength * sizeof(WCHAR) > max_sub_name)
        max_sub_name = pnode->NameLength * sizeof(WCHAR);
      sub_count++;
    }

    for (ULONG i = 0; i < sub_count && NT_SUCCESS(status); i++) {
      status = writer_emit_node(w, subs[i].High, subs[i].Low, nk_cell,
                                FALSE, depth + 1u, &subs[i].Cell);
    }

    if (NT_SUCCESS(status))
      status = writer_emit_subkey_list(w, subs, sub_count, &subkey_list_cell);

    ExFreePool(subs);
    if (!NT_SUCCESS(status))
      return status;
  }

  USHORT nk_flags = 0;
  if (is_root)
    nk_flags |= 0x0004u | 0x0008u;
  if (primary->Flags & CM_NODE_LINK)
    nk_flags |= CM_HIVE_KEY_LINK;
  if (ascii)
    nk_flags |= CM_HIVE_NAME_ASCII;

  PUCHAR nk = writer_cell_ptr(w, nk_cell);
  nk[0] = 'n';
  nk[1] = 'k';
  writer_put16(nk + 0x02, nk_flags);
  writer_put64(nk + 0x04, (ULONG64)primary->LastWrite.QuadPart);
  writer_put32(nk + 0x0C, 0);
  writer_put32(nk + 0x10, parent_cell);
  writer_put32(nk + 0x14, sub_count);
  writer_put32(nk + 0x18, 0);
  writer_put32(nk + 0x1C, subkey_list_cell);
  writer_put32(nk + 0x20, 0xFFFFFFFFu);
  writer_put32(nk + 0x24, val_count);
  writer_put32(nk + 0x28, value_list_cell);
  writer_put32(nk + 0x2C, sk_cell);
  writer_put32(nk + 0x30, 0xFFFFFFFFu);
  writer_put32(nk + 0x34, max_sub_name);
  writer_put32(nk + 0x38, 0);
  writer_put32(nk + 0x3C, max_val_name);
  writer_put32(nk + 0x40, max_val_data);
  writer_put32(nk + 0x44, 0);
  writer_put16(nk + 0x48, (USHORT)name_bytes);
  writer_put16(nk + 0x4A, 0);
  encode_name(nk + 0x4C, primary->Name, primary->NameLength, ascii);

  *out_cell = nk_cell;
  return STATUS_SUCCESS;
}

static void writer_cleanup(CM_HIVE_WRITER *w, BOOLEAN keep_data)
{
  for (ULONG i = 0; i < w->SkCount; i++)
    SeSdDereference(w->SkList[i].Sd);

  if (w->SkList)
    ExFreePool(w->SkList);

  if (w->DefaultSd)
    SeSdDereference(w->DefaultSd);

  if (!keep_data && w->Data)
    ExFreePool(w->Data);
}

NTSTATUS CmpSerializeHive(CM_NODE *high, CM_NODE *low, PUCHAR *out_data,
                          PULONG out_size)
{
  if ((!high && !low) || !out_data || !out_size)
    return STATUS_INVALID_PARAMETER;

  CM_HIVE_WRITER w = {};
  w.BinOffset = 0xFFFFFFFFu;
  KeQuerySystemTime(&w.Timestamp);

  NTSTATUS status = writer_reserve(&w, HBIN_START * 2u);
  if (!NT_SUCCESS(status))
    return status;

  memset(w.Data, 0, HBIN_START);
  w.Size = HBIN_START;

  ULONG root_cell = 0xFFFFFFFFu;
  status = writer_emit_node(&w, high, low, 0xFFFFFFFFu, TRUE, 0, &root_cell);
  if (!NT_SUCCESS(status)) {
    writer_cleanup(&w, FALSE);
    return status;
  }

  for (ULONG i = 0; i < w.SkCount; i++) {
    ULONG next = w.SkList[(i + 1u) % w.SkCount].Cell;
    ULONG prev = w.SkList[(i + w.SkCount - 1u) % w.SkCount].Cell;
    PUCHAR sk = writer_cell_ptr(&w, w.SkList[i].Cell);
    writer_put32(sk + 0x04, next);
    writer_put32(sk + 0x08, prev);
  }

  writer_close_bin(&w);

  PUCHAR base = w.Data;
  memcpy(base, "regf", 4);
  writer_put32(base + 0x04, 1u);
  writer_put32(base + 0x08, 1u);
  writer_put64(base + 0x0C, (ULONG64)w.Timestamp.QuadPart);
  writer_put32(base + 0x14, 1u);
  writer_put32(base + 0x18, 5u);
  writer_put32(base + 0x1C, 0);
  writer_put32(base + 0x20, 1u);
  writer_put32(base + 0x24, root_cell);
  writer_put32(base + 0x28, w.Size - HBIN_START);
  writer_put32(base + 0x2C, 1u);

  CM_NODE *primary = high ? high : low;
  ULONG fname_chars = primary->NameLength < 31u ? primary->NameLength : 31u;
  if (fname_chars)
    memcpy(base + 0x30, primary->Name, fname_chars * sizeof(WCHAR));

  writer_put32(base + 0x1FC, regf_checksum(base));

  *out_data = w.Data;
  *out_size = w.Size;
  writer_cleanup(&w, TRUE);
  return STATUS_SUCCESS;
}

NTSTATUS CmpWriteHiveToFile(PFILE_OBJECT file, const UCHAR *data, ULONG size)
{
  if (!file || (!data && size))
    return STATUS_INVALID_PARAMETER;

  ULONG done = 0;
  while (done < size) {
    ULONG chunk = size - done > 0x10000u ? 0x10000u : size - done;
    ULONG written = 0;
    NTSTATUS status = IoWriteFileObject(file, data + done, chunk, done,
                                        &written);
    if (!NT_SUCCESS(status))
      return status;
    if (written != chunk)
      return STATUS_DISK_FULL;
    done += written;
  }

  FILE_END_OF_FILE_INFORMATION eof = {};
  eof.EndOfFile.QuadPart = (LONGLONG)size;
  IO_STACK_LOCATION params = {};
  params.Parameters.SetFile.Length = sizeof(eof);
  params.Parameters.SetFile.FileInformationClass = FileEndOfFileInformation;
  NTSTATUS status = IopSynchronousRequest(file, IRP_MJ_SET_INFORMATION, 0,
                                          &eof, sizeof(eof), &params, nullptr);
  if (!NT_SUCCESS(status))
    return status;

  return IopSynchronousRequest(file, IRP_MJ_FLUSH_BUFFERS, 0, nullptr, 0,
                               nullptr, nullptr);
}
